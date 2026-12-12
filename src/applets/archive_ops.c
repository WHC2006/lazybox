#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/* ------------------------------------------------------------------ CRC32 */

static uint32_t crc_tab[256];
static int crc_ready;

static void crc_init(void) {
    uint32_t i, j, c;
    if (crc_ready) return;
    for (i = 0; i < 256; i++) {
        c = i;
        for (j = 0; j < 8; j++) c = (c & 1) ? 0xedb88320u ^ (c >> 1) : (c >> 1);
        crc_tab[i] = c;
    }
    crc_ready = 1;
}

static uint32_t crc32_buf(const unsigned char *p, size_t n) {
    uint32_t c = 0xffffffffu;
    size_t i;
    crc_init();
    for (i = 0; i < n; i++) c = crc_tab[(c ^ p[i]) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffffu;
}

/* -------------------------------------------------------------- byte buffers */

typedef struct {
    unsigned char *p;
    size_t n;
    size_t cap;
} mbuf_t;

static int mbuf_put(mbuf_t *b, const void *data, size_t n) {
    if (b->n + n > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 65536;
        unsigned char *np;
        while (nc < b->n + n) nc *= 2;
        np = realloc(b->p, nc);
        if (!np) return -1;
        b->p = np;
        b->cap = nc;
    }
    if (n) memcpy(b->p + b->n, data, n);
    b->n += n;
    return 0;
}

static int mbuf_byte(mbuf_t *b, unsigned char c) { return mbuf_put(b, &c, 1); }

/* ---------------------------------------------------------------- deflate */

/* Bit writer, least significant bit first (RFC 1951 fixed Huffman only: the
 * encoder sends every token as a literal or a distance/length pair, which
 * keeps the code simple and still compresses. */

typedef struct {
    mbuf_t out;
    uint32_t acc;
    int nbits;
    int err;
} bw_t;

static void bw_bits(bw_t *w, uint32_t val, int n) {
    w->acc |= (val & ((1u << n) - 1u)) << w->nbits;
    w->nbits += n;
    while (w->nbits >= 8) {
        if (mbuf_byte(&w->out, (unsigned char)(w->acc & 0xff)) != 0) w->err = 1;
        w->acc >>= 8;
        w->nbits -= 8;
    }
}

static uint32_t rev_bits(uint32_t v, int n) {
    uint32_t r = 0;
    int i;
    for (i = 0; i < n; i++) {
        r = (r << 1) | (v & 1u);
        v >>= 1;
    }
    return r;
}

/* Fixed Huffman code for a literal/length symbol. */
static void bw_sym(bw_t *w, int sym) {
    if (sym < 144) bw_bits(w, rev_bits(0x30u + (uint32_t)sym, 8), 8);
    else if (sym < 256) bw_bits(w, rev_bits(0x190u + (uint32_t)(sym - 144), 9), 9);
    else if (sym < 280) bw_bits(w, rev_bits((uint32_t)(sym - 256), 7), 7);
    else bw_bits(w, rev_bits(0xC0u + (uint32_t)(sym - 280), 8), 8);
}

static const unsigned short LEN_BASE[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,
                                            15, 17, 19, 23, 27, 31, 35, 43, 51,  59,
                                            67, 83, 99, 115, 131, 163, 195, 227, 258};
static const unsigned char LEN_EXTRA[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                            2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const unsigned short DIST_BASE[30] = {1,    2,    3,    4,    5,    7,     9,    13,
                                             17,   25,   33,   49,   65,   97,    129,  193,
                                             257,  385,  513,  769,  1025, 1537,  2049, 3073,
                                             4097, 6145, 8193, 12289, 16385, 24577};
static const unsigned char DIST_EXTRA[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                             6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

static void bw_match(bw_t *w, int len, int dist) {
    int i;
    for (i = 28; i >= 0; i--)
        if (len >= LEN_BASE[i]) break;
    if (i < 0) i = 0;
    bw_sym(w, 257 + i);
    if (LEN_EXTRA[i]) bw_bits(w, (uint32_t)(len - LEN_BASE[i]), LEN_EXTRA[i]);
    for (i = 29; i >= 0; i--)
        if (dist >= DIST_BASE[i]) break;
    if (i < 0) i = 0;
    bw_bits(w, rev_bits((uint32_t)i, 5), 5);
    if (DIST_EXTRA[i]) bw_bits(w, (uint32_t)(dist - DIST_BASE[i]), DIST_EXTRA[i]);
}

#define GZ_HSIZE 8192

/* deflate a whole buffer as one final fixed-Huffman block */
static int deflate_all_level(const unsigned char *in, size_t n, mbuf_t *out, int level) {
    int probe_limit = 8 + level * 12;
    size_t min_match = level <= 2 ? 4 : 3;
    int *head = malloc(GZ_HSIZE * sizeof(int));
    int *prev = n ? malloc(n * sizeof(int)) : NULL;
    size_t pos = 0;
    int i;
    bw_t w;
    memset(&w, 0, sizeof(w));
    if (!head || (n && !prev)) {
        free(head);
        free(prev);
        return -1;
    }
    for (i = 0; i < GZ_HSIZE; i++) head[i] = -1;
    bw_bits(&w, 1, 1); /* BFINAL */
    bw_bits(&w, 1, 2); /* fixed Huffman */
    while (pos < n) {
        size_t best_len = 0, best_dist = 0;
        if (pos + 2 < n) {
            uint32_t h = ((uint32_t)in[pos] << 10) ^ ((uint32_t)in[pos + 1] << 5) ^ in[pos + 2];
            int cand = head[h & (GZ_HSIZE - 1)];
            int probes = 0;
            size_t maxlen = n - pos;
            if (maxlen > 258) maxlen = 258;
            while (cand >= 0 && probes < probe_limit) {
                size_t dist = pos - (size_t)cand;
                size_t l = 0;
                if (dist > 32768) break;
                while (l < maxlen && in[cand + l] == in[pos + l]) l++;
                if (l > best_len) {
                    best_len = l;
                    best_dist = dist;
                    if (best_len == maxlen) break;
                }
                cand = prev[cand];
                probes++;
            }
        }
        if (best_len >= min_match) {
            size_t k;
            bw_match(&w, (int)best_len, (int)best_dist);
            for (k = 0; k < best_len; k++) {
                size_t p = pos + k;
                if (p + 2 < n) {
                    uint32_t h = ((uint32_t)in[p] << 10) ^ ((uint32_t)in[p + 1] << 5) ^ in[p + 2];
                    prev[p] = head[h & (GZ_HSIZE - 1)];
                    head[h & (GZ_HSIZE - 1)] = (int)p;
                }
            }
            pos += best_len;
        } else {
            bw_sym(&w, in[pos]);
            if (pos + 2 < n) {
                uint32_t h = ((uint32_t)in[pos] << 10) ^ ((uint32_t)in[pos + 1] << 5) ^ in[pos + 2];
                prev[pos] = head[h & (GZ_HSIZE - 1)];
                head[h & (GZ_HSIZE - 1)] = (int)pos;
            }
            pos++;
        }
    }
    bw_sym(&w, 256); /* end of block */
    if (w.nbits > 0) {
        if (mbuf_byte(&w.out, (unsigned char)(w.acc & 0xff)) != 0) w.err = 1;
        w.acc = 0;
        w.nbits = 0;
    }
    free(head);
    free(prev);
    if (w.err) {
        free(w.out.p);
        return -1;
    }
    *out = w.out;
    return 0;
}

/* ---------------------------------------------------------------- inflate */

typedef struct {
    const unsigned char *p;
    size_t n;
    size_t pos;
    uint32_t acc;
    int nbits;
    int err;
} br_t;

static uint32_t br_bits(br_t *r, int need) {
    uint32_t v;
    while (r->nbits < need) {
        if (r->pos >= r->n) {
            r->err = 1;
            return 0;
        }
        r->acc |= (uint32_t)r->p[r->pos++] << r->nbits;
        r->nbits += 8;
    }
    v = r->acc & ((1u << need) - 1u);
    r->acc >>= need;
    r->nbits -= need;
    return v;
}

static void br_align(br_t *r) {
    r->acc = 0;
    r->nbits = 0;
}

typedef struct {
    short count[16];
    short sym[288];
} huff_t;

static void huff_build(huff_t *h, const unsigned char *lens, int n) {
    int i;
    short offs[16];
    memset(h, 0, sizeof(*h));
    for (i = 0; i < n; i++) h->count[lens[i]]++;
    h->count[0] = 0;
    offs[1] = 0;
    for (i = 1; i < 15; i++) offs[i + 1] = (short)(offs[i] + h->count[i]);
    for (i = 0; i < n; i++)
        if (lens[i]) h->sym[offs[lens[i]]++] = (short)i;
}

static int huff_decode(br_t *r, const huff_t *h) {
    int code = 0, first = 0, index = 0, len;
    for (len = 1; len < 16; len++) {
        int count;
        code |= (int)br_bits(r, 1);
        if (r->err) return -1;
        count = h->count[len];
        if (code - count < first) return h->sym[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

static int inflate_all(const unsigned char *in, size_t n, mbuf_t *out) {
    br_t r;
    int last = 0;
    memset(&r, 0, sizeof(r));
    r.p = in;
    r.n = n;
    while (!last && !r.err) {
        int type;
        last = (int)br_bits(&r, 1);
        type = (int)br_bits(&r, 2);
        if (r.err) break;
        if (type == 0) {
            unsigned len, nlen;
            br_align(&r);
            if (r.pos + 4 > r.n) {
                r.err = 1;
                break;
            }
            len = (unsigned)r.p[r.pos] | ((unsigned)r.p[r.pos + 1] << 8);
            nlen = (unsigned)r.p[r.pos + 2] | ((unsigned)r.p[r.pos + 3] << 8);
            r.pos += 4;
            if ((len ^ 0xffffu) != nlen || r.pos + len > r.n) {
                r.err = 1;
                break;
            }
            if (mbuf_put(out, r.p + r.pos, len) != 0) {
                r.err = 1;
                break;
            }
            r.pos += len;
        } else if (type == 1 || type == 2) {
            huff_t lit, dhuff;
            int i;
            if (type == 1) {
                unsigned char lens[288];
                for (i = 0; i < 144; i++) lens[i] = 8;
                for (; i < 256; i++) lens[i] = 9;
                for (; i < 280; i++) lens[i] = 7;
                for (; i < 288; i++) lens[i] = 8;
                huff_build(&lit, lens, 288);
                for (i = 0; i < 30; i++) lens[i] = 5;
                huff_build(&dhuff, lens, 30);
            } else {
                static const unsigned char ord[19] = {16, 17, 18, 0, 8,  7, 9,  6, 10, 5,
                                                      11, 4,  12, 3, 13, 2, 14, 1, 15};
                unsigned char lens[320];
                int hlit = (int)br_bits(&r, 5) + 257;
                int hdist = (int)br_bits(&r, 5) + 1;
                int hclen = (int)br_bits(&r, 4) + 4;
                huff_t cl;
                if (r.err || hlit > 286 || hdist > 30) {
                    r.err = 1;
                    break;
                }
                memset(lens, 0, sizeof(lens));
                for (i = 0; i < hclen; i++) lens[ord[i]] = (unsigned char)br_bits(&r, 3);
                huff_build(&cl, lens, 19);
                i = 0;
                while (i < hlit + hdist) {
                    int sym = huff_decode(&r, &cl);
                    if (sym < 0) {
                        r.err = 1;
                        break;
                    }
                    if (sym < 16) {
                        lens[i++] = (unsigned char)sym;
                    } else {
                        int rep, val = 0;
                        if (sym == 16) {
                            if (i == 0) {
                                r.err = 1;
                                break;
                            }
                            val = lens[i - 1];
                            rep = 3 + (int)br_bits(&r, 2);
                        } else if (sym == 17) {
                            rep = 3 + (int)br_bits(&r, 3);
                        } else {
                            rep = 11 + (int)br_bits(&r, 7);
                        }
                        while (rep-- > 0 && i < hlit + hdist) lens[i++] = (unsigned char)val;
                    }
                }
                if (r.err) break;
                huff_build(&lit, lens, hlit);
                huff_build(&dhuff, lens + hlit, hdist);
            }
            for (;;) {
                int sym = huff_decode(&r, &lit);
                if (sym < 0) {
                    r.err = 1;
                    break;
                }
                if (sym < 256) {
                    if (mbuf_byte(out, (unsigned char)sym) != 0) {
                        r.err = 1;
                        break;
                    }
                } else if (sym == 256) {
                    break;
                } else {
                    int li = sym - 257, di, len, d;
                    size_t dist;
                    if (li >= 29) {
                        r.err = 1;
                        break;
                    }
                    len = LEN_BASE[li] + (int)br_bits(&r, LEN_EXTRA[li]);
                    di = huff_decode(&r, &dhuff);
                    if (di < 0 || di >= 30) {
                        r.err = 1;
                        break;
                    }
                    dist = DIST_BASE[di] + (size_t)br_bits(&r, DIST_EXTRA[di]);
                    if (dist > out->n) {
                        r.err = 1;
                        break;
                    }
                    for (d = 0; d < len; d++) {
                        unsigned char c = out->p[out->n - dist];
                        if (mbuf_byte(out, c) != 0) {
                            r.err = 1;
                            break;
                        }
                    }
                    if (r.err) break;
                }
            }
        } else {
            r.err = 1;
        }
    }
    return r.err ? -1 : 0;
}

static int read_all_fd(int fd, mbuf_t *b) {
    char chunk[32768];
    for (;;) {
        int r = lb_read(fd, chunk, sizeof(chunk));
        if (r < 0) return -1;
        if (r == 0) return 0;
        if (mbuf_put(b, chunk, (size_t)r) != 0) return -1;
    }
}

static int write_all_fd(int fd, const void *p, size_t n) { return lb_write_all(fd, p, n); }

static void put_u32le(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)(v & 0xff);
    p[1] = (unsigned char)((v >> 8) & 0xff);
    p[2] = (unsigned char)((v >> 16) & 0xff);
    p[3] = (unsigned char)((v >> 24) & 0xff);
}

static uint32_t get_u32le(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* ------------------------------------------------------------------ gzip */

static int gz_compress_level(const unsigned char *in, size_t n, mbuf_t *out, int level);

static int gz_compress_buf(const unsigned char *in, size_t n, mbuf_t *out) {
    return gz_compress_level(in, n, out, 6);
}

static int gz_compress_level(const unsigned char *in, size_t n, mbuf_t *out, int level) {
    unsigned char hdr[10] = {0x1f, 0x8b, 8, 0, 0, 0, 0, 0, 0, 3};
    unsigned char tail[8];
    mbuf_t body;
    if (level < 1) level = 1;
    if (level > 9) level = 9;
    hdr[8] = (unsigned char)(level <= 2 ? 4 : (level >= 8 ? 2 : 0));
    memset(&body, 0, sizeof(body));
    if (mbuf_put(out, hdr, sizeof(hdr)) != 0) return -1;
    if (deflate_all_level(in, n, &body, level) != 0) return -1;
    if (mbuf_put(out, body.p, body.n) != 0) {
        free(body.p);
        return -1;
    }
    free(body.p);
    put_u32le(tail, crc32_buf(in, n));
    put_u32le(tail + 4, (uint32_t)(n & 0xffffffffu));
    return mbuf_put(out, tail, sizeof(tail));
}

static int gz_decompress_buf(const unsigned char *in, size_t n, mbuf_t *out) {
    size_t off = 10;
    int flags;
    if (n < 18 || in[0] != 0x1f || in[1] != 0x8b || in[2] != 8) return -1;
    flags = in[3];
    if (flags & 4) { /* FEXTRA */
        size_t xlen;
        if (off + 2 > n) return -1;
        xlen = (size_t)in[off] | ((size_t)in[off + 1] << 8);
        off += 2 + xlen;
    }
    if (flags & 8) { /* FNAME */
        while (off < n && in[off]) off++;
        off++;
    }
    if (flags & 16) { /* FCOMMENT */
        while (off < n && in[off]) off++;
        off++;
    }
    if (flags & 2) off += 2; /* FHCRC */
    if (off + 8 > n) return -1;
    if (inflate_all(in + off, n - off - 8, out) != 0) return -1;
    {
        uint32_t want_crc = get_u32le(in + n - 8);
        uint32_t want_len = get_u32le(in + n - 4);
        if (want_crc != crc32_buf(out->p, out->n)) return -1;
        if (want_len != (uint32_t)(out->n & 0xffffffffu)) return -1;
    }
    return 0;
}

int lb_inflate_raw(const unsigned char *in, size_t n, unsigned char **out, size_t *outn) {
    mbuf_t b;
    memset(&b, 0, sizeof(b));
    if (inflate_all(in, n, &b) != 0) {
        free(b.p);
        return -1;
    }
    *out = b.p ? b.p : calloc(1, 1);
    *outn = b.n;
    return *out ? 0 : -1;
}

int lb_gunzip_mem(const unsigned char *in, size_t n, unsigned char **out, size_t *outn) {
    mbuf_t b;
    memset(&b, 0, sizeof(b));
    if (gz_decompress_buf(in, n, &b) != 0) {
        free(b.p);
        return -1;
    }
    *out = b.p ? b.p : calloc(1, 1);
    *outn = b.n;
    return *out ? 0 : -1;
}

static int gzip_add_file(char ***files, int *nf, int *cap, const char *name) {
    char *copy;
    if (*nf == *cap) {
        int nc = *cap ? *cap * 2 : 16;
        char **nv = realloc(*files, (size_t)nc * sizeof(char *));
        if (!nv) return -1;
        *files = nv;
        *cap = nc;
    }
    copy = malloc(strlen(name) + 1);
    if (!copy) return -1;
    strcpy(copy, name);
    (*files)[(*nf)++] = copy;
    return 0;
}

static int gzip_walk(lb_ctx_t *ctx, const char *shown, char ***files, int *nf, int *cap, int decompress) {
    char path[LB_PATH_MAX];
    lb_stat_t st;
    lb_dir_t *dir;
    lb_dirent_t ent;
    if (lb_path_resolve(ctx, shown, path, sizeof(path)) != 0) return -1;
    if (lb_stat(path, &st) != 0) return gzip_add_file(files, nf, cap, shown);
    if (!st.is_dir) return gzip_add_file(files, nf, cap, shown);
    dir = lb_opendir(path);
    if (!dir) return -1;
    while (lb_readdir(dir, &ent) == 1) {
        char child[LB_PATH_MAX];
        if (strcmp(ent.name, ".") == 0 || strcmp(ent.name, "..") == 0) continue;
        snprintf(child, sizeof(child), "%s/%s", shown, ent.name);
        if (gzip_walk(ctx, child, files, nf, cap, decompress) != 0) {
            lb_closedir(dir);
            return -1;
        }
    }
    lb_closedir(dir);
    (void)decompress;
    return 0;
}

/* gzip [-d] [-c] [-k] [-1..-9] [-l] [-t] [-f] [-r] [FILE...] */
int lb_applet_gzip(lb_ctx_t *ctx, int argc, char **argv) {
    int decompress, to_stdout, keep, force, recursive, listing, testing;
    int level = 6, i, rc = 0, nf = 0, cap = 0;
    char **files = NULL;
    const char *self = argc > 0 ? argv[0] : "gzip";
    decompress = strcmp(self, "gunzip") == 0 || strcmp(self, "zcat") == 0;
    to_stdout = strcmp(self, "zcat") == 0;
    keep = 0;
    force = 0;
    recursive = 0;
    listing = 0;
    testing = 0;
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) continue;
        if (strcmp(a, "--") == 0) {
            i++;
            break;
        }
        if (strcmp(a, "--decompress") == 0 || strcmp(a, "--uncompress") == 0) decompress = 1;
        else if (strcmp(a, "--stdout") == 0 || strcmp(a, "--to-stdout") == 0) to_stdout = 1;
        else if (strcmp(a, "--keep") == 0) keep = 1;
        else if (a[1] >= '1' && a[1] <= '9' && !a[2]) level = a[1] - '0';
        else if (strcmp(a, "--list") == 0) listing = 1;
        else if (strcmp(a, "--test") == 0) testing = 1;
        else if (strcmp(a, "--force") == 0) force = 1;
        else if (strcmp(a, "--recursive") == 0) recursive = 1;
        else {
            const char *o;
            for (o = a + 1; *o; o++) {
                if (*o >= '1' && *o <= '9') level = *o - '0';
                else if (*o == 'd') decompress = 1;
                else if (*o == 'c') to_stdout = 1;
                else if (*o == 'k') keep = 1;
                else if (*o == 'f') force = 1;
                else if (*o == 'v') continue;
                else if (*o == 'l') listing = 1;
                else if (*o == 't') testing = 1;
                else if (*o == 'r') recursive = 1;
                else {
                    lb_puts_fd(ctx->fd_err, "gzip: usage: gzip [-dc] [FILE...]\n");
                    return 1;
                }
            }
        }
    }
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1]) continue;
        if (recursive) gzip_walk(ctx, argv[i], &files, &nf, &cap, decompress);
        else gzip_add_file(&files, &nf, &cap, argv[i]);
    }
    if (nf == 0) {
        mbuf_t in, out;
        memset(&in, 0, sizeof(in));
        memset(&out, 0, sizeof(out));
        if (read_all_fd(ctx->fd_in, &in) != 0) {
            free(in.p);
            return 1;
        }
        if (testing) decompress = 1;
        if ((decompress ? gz_decompress_buf(in.p, in.n, &out) : gz_compress_level(in.p, in.n, &out, level)) != 0) {
            lb_puts_fd(ctx->fd_err, decompress ? "gzip: not in gzip format\n" : "gzip: cannot compress\n");
            free(in.p);
            free(out.p);
            return 1;
        }
        if (!testing && write_all_fd(ctx->fd_out, out.p, out.n) != 0) rc = 1;
        free(in.p);
        free(out.p);
        free(files);
        return rc;
    }
    if (listing) {
        lb_puts_fd(ctx->fd_out, "  compressed uncompressed  ratio uncompressed_name\n");
        for (i = 0; i < nf; i++) {
            char path[LB_PATH_MAX], line[LB_PATH_MAX + 80];
            mbuf_t in;
            lb_stat_t st;
            uint32_t usize = 0;
            double ratio = 0;
            memset(&in, 0, sizeof(in));
            if (lb_path_resolve(ctx, files[i], path, sizeof(path)) != 0 || lb_stat(path, &st) != 0) {
                rc = 1;
                continue;
            }
            {
                int fd = lb_open(path, LB_O_RDONLY, 0);
                if (fd < 0 || read_all_fd(fd, &in) != 0) {
                    if (fd >= 0) lb_close(fd);
                    free(in.p);
                    rc = 1;
                    continue;
                }
                lb_close(fd);
            }
            if (in.n >= 4) usize = get_u32le(in.p + in.n - 4);
            if (usize) ratio = 100.0 * (1.0 - (double)st.size / (double)usize);
            snprintf(line, sizeof(line), "%12lld %12u %5.1f%% %s\n", (long long)st.size, usize, ratio, files[i]);
            lb_puts_fd(ctx->fd_out, line);
            free(in.p);
        }
        for (i = 0; i < nf; i++) free(files[i]);
        free(files);
        return rc;
    }
    for (i = 0; i < nf; i++) {
        char path[LB_PATH_MAX], dest[LB_PATH_MAX];
        mbuf_t in, out;
        int fd;
        size_t nl;
        memset(&in, 0, sizeof(in));
        memset(&out, 0, sizeof(out));
        if (lb_path_resolve(ctx, files[i], path, sizeof(path)) != 0) {
            rc = 1;
            continue;
        }
        fd = lb_open(path, LB_O_RDONLY, 0);
        if (fd < 0) {
            char line[LB_PATH_MAX + 64];
            snprintf(line, sizeof(line), "gzip: %s: %s\n", files[i], lb_last_error());
            lb_puts_fd(ctx->fd_err, line);
            rc = 1;
            continue;
        }
        if (read_all_fd(fd, &in) != 0) {
            lb_close(fd);
            free(in.p);
            rc = 1;
            continue;
        }
        lb_close(fd);
        if (testing) decompress = 1;
        if ((decompress ? gz_decompress_buf(in.p, in.n, &out) : gz_compress_level(in.p, in.n, &out, level)) != 0) {
            char line[LB_PATH_MAX + 64];
            snprintf(line, sizeof(line), "gzip: %s: %s\n", files[i],
                     decompress ? "not in gzip format" : "cannot compress");
            lb_puts_fd(ctx->fd_err, line);
            free(in.p);
            free(out.p);
            rc = 1;
            continue;
        }
        if (testing) {
            free(in.p);
            free(out.p);
            continue;
        }
        if (to_stdout) {
            if (write_all_fd(ctx->fd_out, out.p, out.n) != 0) rc = 1;
        } else {
            nl = strlen(path);
            if (decompress) {
                if (nl > 3 && strcmp(path + nl - 3, ".gz") == 0) {
                    memcpy(dest, path, nl - 3);
                    dest[nl - 3] = 0;
                } else if (nl > 4 && strcmp(path + nl - 4, ".tgz") == 0) {
                    memcpy(dest, path, nl - 4);
                    dest[nl - 4] = 0;
                    strcat(dest, ".tar");
                } else {
                    lb_puts_fd(ctx->fd_err, "gzip: unknown suffix -- ignored\n");
                    free(in.p);
                    free(out.p);
                    rc = 1;
                    continue;
                }
            } else {
                if (nl + 4 >= sizeof(dest)) {
                    free(in.p);
                    free(out.p);
                    rc = 1;
                    continue;
                }
                memcpy(dest, path, nl);
                strcpy(dest + nl, ".gz");
            }
            {
                lb_stat_t dstst;
                int ofd;
                if (!force && lb_stat(dest, &dstst) == 0) {
                    char line[LB_PATH_MAX + 64];
                    snprintf(line, sizeof(line), "gzip: %s already exists\n", dest);
                    lb_puts_fd(ctx->fd_err, line);
                    free(in.p);
                    free(out.p);
                    rc = 1;
                    continue;
                }
                ofd = lb_open(dest, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0644);
                if (ofd < 0) {
                    char line[LB_PATH_MAX + 64];
                    snprintf(line, sizeof(line), "gzip: %s: %s\n", dest, lb_last_error());
                    lb_puts_fd(ctx->fd_err, line);
                    rc = 1;
                } else {
                    if (write_all_fd(ofd, out.p, out.n) != 0) rc = 1;
                    lb_close(ofd);
                    if (!keep) lb_unlink(path);
                }
            }
        }
        free(in.p);
        free(out.p);
    }
    for (i = 0; i < nf; i++) free(files[i]);
    free(files);
    return rc;
}

/* ------------------------------------------------------------------- tar */

#define TAR_BLOCK 512

static void tar_octal(char *field, size_t len, long long v) {
    char buf[32];
    size_t n;
    snprintf(buf, sizeof(buf), "%llo", v < 0 ? 0 : v);
    n = strlen(buf);
    memset(field, '0', len);
    if (n + 1 > len) n = len - 1;
    memcpy(field + (len - 1 - n), buf, n);
    field[len - 1] = 0;
}

static long long tar_parse_octal(const char *field, size_t len) {
    long long v = 0;
    size_t i = 0;
    while (i < len && (field[i] == ' ' || field[i] == 0)) i++;
    for (; i < len && field[i] >= '0' && field[i] <= '7'; i++) v = v * 8 + (field[i] - '0');
    return v;
}

static int tar_pad(mbuf_t *b) {
    static const char zero[TAR_BLOCK] = {0};
    size_t rem = b->n % TAR_BLOCK;
    if (rem == 0) return 0;
    return mbuf_put(b, zero, TAR_BLOCK - rem);
}

static int tar_header(mbuf_t *b, const char *name, long long size, long long mtime, char type,
                      long long mode) {
    unsigned char h[TAR_BLOCK];
    unsigned sum = 0;
    int i;
    memset(h, 0, sizeof(h));
    snprintf((char *)h, 100, "%s", name);
    tar_octal((char *)h + 100, 8, mode ? mode : 0644);
    tar_octal((char *)h + 108, 8, 0);
    tar_octal((char *)h + 116, 8, 0);
    tar_octal((char *)h + 124, 12, size);
    tar_octal((char *)h + 136, 12, mtime);
    h[156] = (unsigned char)type;
    memcpy(h + 257, "ustar", 6);
    h[263] = '0';
    h[264] = '0';
    memset(h + 148, ' ', 8);
    for (i = 0; i < TAR_BLOCK; i++) sum += h[i];
    snprintf((char *)h + 148, 8, "%06o", sum);
    h[154] = 0;
    h[155] = ' ';
    return mbuf_put(b, h, sizeof(h));
}

/* strip "./" and leading slashes, collapse trailing '/' unless a directory */
static void arc_name(const char *in, char *out, size_t n) {
    const char *p = in;
    size_t w = 0;
    while (p[0] == '.' && p[1] == '/') p += 2;
    while (*p == '/') p++;
    while (*p && w + 1 < n) {
        if (p[0] == '/' && p[1] == '/') {
            p++;
            continue;
        }
        out[w++] = *p++;
    }
    while (w > 1 && out[w - 1] == '/') w--;
    out[w] = 0;
    if (!out[0]) snprintf(out, n, ".");
}

static int mkdir_parents(const char *path) {
    char tmp[LB_PATH_MAX];
    size_t i, n;
    lb_stat_t st;
    snprintf(tmp, sizeof(tmp), "%s", path);
    n = strlen(tmp);
    for (i = 1; i < n; i++) {
        if (tmp[i] != '/' && tmp[i] != '\\') continue;
        tmp[i] = 0;
        if (tmp[0] && lb_stat(tmp, &st) != 0) lb_mkdir(tmp);
        tmp[i] = '/';
    }
    return 0;
}

static int tar_add(mbuf_t *b, lb_ctx_t *ctx, const char *fs_path, const char *name, int depth);

static int tar_add_dir(mbuf_t *b, lb_ctx_t *ctx, const char *fs_path, const char *name, int depth) {
    lb_dir_t *d = lb_opendir(fs_path);
    lb_dirent_t ent;
    if (!d) return -1;
    while (lb_readdir(d, &ent) == 1) {
        char child_fs[LB_PATH_MAX], child_name[LB_PATH_MAX];
        if (strcmp(ent.name, ".") == 0 || strcmp(ent.name, "..") == 0) continue;
        if (lb_path_join(fs_path, ent.name, child_fs, sizeof(child_fs)) != 0) continue;
        snprintf(child_name, sizeof(child_name), "%s/%s", name, ent.name);
        if (tar_add(b, ctx, child_fs, child_name, depth + 1) != 0) {
            lb_closedir(d);
            return -1;
        }
    }
    lb_closedir(d);
    return 0;
}

static int tar_follow;
static int tar_preserve;
static const char *tar_excludes[64];
static int tar_nexclude;
static int tar_strip;

static int tar_name_match(const char *pat, const char *name) {
    const char *base = name;
    const char *p;
    for (p = name; *p; p++)
        if (*p == '/' || *p == '\\') base = p + 1;
    /* Simple glob: *, ?, and literal. Match against full path and basename. */
    {
        const char *candidates[2];
        int c;
        candidates[0] = name;
        candidates[1] = base;
        for (c = 0; c < 2; c++) {
            const char *s = candidates[c];
            const char *pp = pat;
            const char *star = NULL, *mark = NULL;
            for (;;) {
                if (*pp == '*') {
                    star = ++pp;
                    mark = s;
                    continue;
                }
                if (!*pp) return 1;
                if (*s && (*pp == '?' || *pp == *s)) {
                    pp++;
                    s++;
                    continue;
                }
                if (star) {
                    pp = star;
                    s = ++mark;
                    continue;
                }
                break;
            }
        }
    }
    return 0;
}

static int tar_excluded(const char *name) {
    int i;
    for (i = 0; i < tar_nexclude; i++) {
        if (tar_name_match(tar_excludes[i], name)) return 1;
    }
    return 0;
}

static void tar_strip_name(char *name, int n) {
    int left = n;
    char *p = name;
    if (n <= 0) return;
    while (left > 0 && *p) {
        char *slash = strchr(p, '/');
        if (!slash) {
            name[0] = 0;
            return;
        }
        p = slash + 1;
        left--;
    }
    if (p != name) memmove(name, p, strlen(p) + 1);
}

static int tar_add(mbuf_t *b, lb_ctx_t *ctx, const char *fs_path, const char *name, int depth) {
    lb_stat_t st;
    char clean[LB_PATH_MAX];
    if (depth > 64) return 0;
    if (tar_excluded(name)) return 0;
    if ((tar_follow ? lb_stat(fs_path, &st) : lb_lstat(fs_path, &st)) != 0) return -1;
    if (!tar_follow && st.is_lnk) {
        char target[LB_PATH_MAX];
        char clean_link[LB_PATH_MAX];
        if (lb_readlink(fs_path, target, sizeof(target)) != 0) return -1;
        arc_name(name, clean_link, sizeof(clean_link));
        if (tar_header(b, clean_link, 0, st.mtime, '2', st.mode ? (long long)st.mode : 0777) != 0) return -1;
        if (b->n >= TAR_BLOCK) {
            unsigned char *h = b->p + b->n - TAR_BLOCK;
            unsigned sum = 0;
            int i;
            snprintf((char *)h + 157, 100, "%s", target);
            memset(h + 148, ' ', 8);
            for (i = 0; i < TAR_BLOCK; i++) sum += h[i];
            snprintf((char *)h + 148, 8, "%06o", sum);
            h[154] = 0;
            h[155] = ' ';
        }
        return 0;
    }
    arc_name(name, clean, sizeof(clean));
    if (st.is_dir) {
        size_t nl = strlen(clean);
        char dirname[LB_PATH_MAX];
        if (nl + 2 >= sizeof(dirname)) return -1;
        memcpy(dirname, clean, nl);
        dirname[nl] = '/';
        dirname[nl + 1] = 0;
        if (tar_header(b, dirname, 0, st.mtime, '5', st.mode ? (long long)st.mode : 0755) != 0) return -1;
        return tar_add_dir(b, ctx, fs_path, clean, depth);
    }
    {
        int fd = lb_open(fs_path, LB_O_RDONLY, 0);
        mbuf_t data;
        int rc = 0;
        if (fd < 0) return -1;
        memset(&data, 0, sizeof(data));
        if (read_all_fd(fd, &data) != 0) rc = -1;
        lb_close(fd);
        if (rc == 0) {
            if (tar_header(b, clean, (long long)data.n, st.mtime, '0', st.mode ? (long long)st.mode : 0644) != 0)
                rc = -1;
            else if (mbuf_put(b, data.p, data.n) != 0 || tar_pad(b) != 0)
                rc = -1;
        }
        free(data.p);
        return rc;
    }
}

/* Reject anything that would escape the target directory. */
static int tar_safe_name(const char *name) {
    const char *p = name;
    if (!name[0]) return 0;
    if (name[0] == '/' || name[0] == '\\') return 0;
    if (name[1] == ':' && ((name[0] >= 'a' && name[0] <= 'z') || (name[0] >= 'A' && name[0] <= 'Z')))
        return 0;
    while (*p) {
        if (p[0] == '.' && p[1] == '.' && (p[2] == 0 || p[2] == '/' || p[2] == '\\')) return 0;
        p++;
    }
    return 1;
}

static int tar_to_stdout;
static int tar_keep;

static int tar_walk(mbuf_t *b, lb_ctx_t *ctx, const char *base, int create, int verbose, int list,
                    const char *target) {
    size_t off = 0;
    int rc = 0;
    if (create) {
        char fs_path[LB_PATH_MAX];
        if (base && base[0]) {
            char joined[LB_PATH_MAX];
            if (lb_path_resolve(ctx, base, joined, sizeof(joined)) != 0) return -1;
            if (lb_path_join(joined, target, fs_path, sizeof(fs_path)) != 0) return -1;
        } else if (lb_path_resolve(ctx, target, fs_path, sizeof(fs_path)) != 0) {
            return -1;
        }
        if (tar_add(b, ctx, fs_path, target, 0) != 0) return -1;
        return 0;
    }
    while (off + TAR_BLOCK <= b->n) {
        const unsigned char *h = b->p + off;
        char name[LB_PATH_MAX];
        long long size;
        char type;
        if (h[0] == 0) break;
        snprintf(name, sizeof(name), "%s", (const char *)h);
        size = tar_parse_octal((const char *)h + 124, 12);
        type = (char)h[156];
        off += TAR_BLOCK;
        if (!list && !tar_to_stdout) tar_strip_name(name, tar_strip);
        if (name[0] == 0) {
            if (size > 0) {
                off += (size_t)size;
                if (off % TAR_BLOCK) off += TAR_BLOCK - (off % TAR_BLOCK);
            }
            continue;
        }
        if (verbose) {
            char line[LB_PATH_MAX + 128];
            char mode[12];
            int i;
            for (i = 0; i < 9; i++) {
                static const char bits[9] = {'r', 'w', 'x', 'r', 'w', 'x', 'r', 'w', 'x'};
                long long m = tar_parse_octal((const char *)h + 100, 8);
                mode[i] = (m & (1LL << (8 - i))) ? bits[i] : '-';
            }
            mode[9] = 0;
            snprintf(line, sizeof(line), "%c%s %8lld %s\n", type == '5' ? 'd' : '-', mode, size, name);
            lb_puts_fd(ctx->fd_out, line);
        } else if (list) {
            lb_puts_fd(ctx->fd_out, name);
            lb_puts_fd(ctx->fd_out, "\n");
        }
        if (!tar_safe_name(name)) {
            char line[LB_PATH_MAX + 64];
            snprintf(line, sizeof(line), "tar: skipping unsafe name '%s'\n", name);
            lb_puts_fd(ctx->fd_err, line);
            rc = 1;
        } else if (type == '5') {
            char joined[LB_PATH_MAX];
            size_t nl = strlen(name);
            if (base && base[0]) {
                char root[LB_PATH_MAX];
                if (lb_path_resolve(ctx, base, root, sizeof(root)) == 0 &&
                    lb_path_join(root, name, joined, sizeof(joined)) != 0)
                    joined[0] = 0;
            } else if (lb_path_resolve(ctx, name, joined, sizeof(joined)) != 0) {
                joined[0] = 0;
            }
            if (joined[0]) {
                while (nl > 1 && joined[strlen(joined) - 1] == '/') joined[strlen(joined) - 1] = 0;
                mkdir_parents(joined);
                lb_mkdir(joined);
                if (tar_preserve) lb_chmod(joined, (unsigned)tar_parse_octal((const char *)h + 100, 8));
            }
        } else if (type == '2') {
            char joined[LB_PATH_MAX];
            char target[101];
            memcpy(target, h + 157, 100);
            target[100] = 0;
            if (base && base[0]) {
                char root[LB_PATH_MAX];
                if (lb_path_resolve(ctx, base, root, sizeof(root)) == 0 &&
                    lb_path_join(root, name, joined, sizeof(joined)) != 0)
                    joined[0] = 0;
            } else if (lb_path_resolve(ctx, name, joined, sizeof(joined)) != 0) {
                joined[0] = 0;
            }
            if (joined[0] && !list) {
                mkdir_parents(joined);
                lb_unlink(joined);
                if (lb_symlink(target, joined) != 0) rc = 1;
            }
        } else if (type == '0' || type == 0) {
            char joined[LB_PATH_MAX];
            if (base && base[0]) {
                char root[LB_PATH_MAX];
                if (lb_path_resolve(ctx, base, root, sizeof(root)) == 0 &&
                    lb_path_join(root, name, joined, sizeof(joined)) != 0)
                    joined[0] = 0;
            } else if (lb_path_resolve(ctx, name, joined, sizeof(joined)) != 0) {
                joined[0] = 0;
            }
            if (tar_to_stdout && !list) {
                if (size > 0 && off + (size_t)size <= b->n)
                    write_all_fd(ctx->fd_out, b->p + off, (size_t)size);
            } else if (joined[0]) {
                int fd;
                lb_stat_t exists;
                if (tar_keep && lb_stat(joined, &exists) == 0) {
                    if (size > 0) {
                        off += (size_t)size;
                        if (off % TAR_BLOCK) off += TAR_BLOCK - (off % TAR_BLOCK);
                    }
                    continue;
                }
                mkdir_parents(joined);
                fd = lb_open(joined, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0644);
                if (fd < 0) {
                    char line[LB_PATH_MAX + 64];
                    snprintf(line, sizeof(line), "tar: %s: %s\n", name, lb_last_error());
                    lb_puts_fd(ctx->fd_err, line);
                    rc = 1;
                } else {
                    if (size > 0 && off + (size_t)size <= b->n) {
                        if (write_all_fd(fd, b->p + off, (size_t)size) != 0) rc = 1;
                    }
                    lb_close(fd);
                    if (tar_preserve) lb_chmod(joined, (unsigned)tar_parse_octal((const char *)h + 100, 8));
                }
            }
        } else if (verbose) {
            lb_puts_fd(ctx->fd_err, "tar: unsupported entry type, skipped\n");
        }
        if (size > 0) {
            off += (size_t)size;
            if (off % TAR_BLOCK) off += TAR_BLOCK - (off % TAR_BLOCK);
        }
    }
    return rc;
}

/* tar [-c|-x|-t] [-z] [-v] [-f ARCHIVE] [-C DIR] [NAME...] */
static int tar_load_names(lb_ctx_t *ctx, const char *listfile, const char **names, char **owned, int *nnames,
                          int maxn) {
    char path[LB_PATH_MAX];
    char line[LB_PATH_MAX];
    size_t i = 0;
    int fd;
    if (lb_path_resolve(ctx, listfile, path, sizeof(path)) != 0) return -1;
    fd = lb_open(path, LB_O_RDONLY, 0);
    if (fd < 0) return -1;
    for (;;) {
        char c;
        int r = lb_read(fd, &c, 1);
        if (r < 0) {
            lb_close(fd);
            return -1;
        }
        if (r == 0 || c == '\n') {
            if (i > 0) {
                char *dup;
                line[i] = 0;
                if (*nnames >= maxn) {
                    lb_close(fd);
                    return -1;
                }
                dup = malloc(i + 1);
                if (!dup) {
                    lb_close(fd);
                    return -1;
                }
                memcpy(dup, line, i + 1);
                owned[*nnames] = dup;
                names[(*nnames)++] = dup;
                i = 0;
            }
            if (r == 0) break;
            continue;
        }
        if (c == '\r') continue;
        if (i + 1 < sizeof(line)) line[i++] = c;
    }
    lb_close(fd);
    return 0;
}

int lb_applet_tar(lb_ctx_t *ctx, int argc, char **argv) {
    int create = 0, extract = 0, list = 0, gz = 0, bz = 0, xz = 0, verbose = 0;
    tar_follow = 0;
    tar_preserve = 0;
    tar_to_stdout = 0;
    tar_keep = 0;
    tar_nexclude = 0;
    tar_strip = 0;
    const char *archive = NULL;
    const char *base = NULL;
    int i, rc = 0, nnames = 0;
    const char *names[256];
    char *owned[256];
    mbuf_t in, out;
    memset(owned, 0, sizeof(owned));

    /* Traditional tar: first arg may be option letters without a leading '-' (czf). */
    if (argc > 1 && argv[1][0] != '-') {
        int only_opts = 1;
        const char *o;
        for (o = argv[1]; *o; o++) {
            if (!strchr("cxtzjJhvpOkfCT", *o)) {
                only_opts = 0;
                break;
            }
        }
        if (only_opts && argv[1][0] && strlen(argv[1]) < 62) {
            char *dashed = malloc(strlen(argv[1]) + 2);
            if (dashed) {
                dashed[0] = '-';
                memcpy(dashed + 1, argv[1], strlen(argv[1]) + 1);
                argv[1] = dashed;
            }
        }
    }
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] == '-' && a[1] == '-') {
            if (strncmp(a, "--file=", 7) == 0) archive = a + 7;
            else if (strcmp(a, "--file") == 0 && i + 1 < argc) archive = argv[++i];
            else if (strncmp(a, "--directory=", 12) == 0) base = a + 12;
            else if (strcmp(a, "--directory") == 0 && i + 1 < argc) base = argv[++i];
            else if (strcmp(a, "--gzip") == 0) gz = 1;
            else if (strcmp(a, "--create") == 0) create = 1;
            else if (strcmp(a, "--extract") == 0 || strcmp(a, "--get") == 0) extract = 1;
            else if (strcmp(a, "--list") == 0) list = 1;
            else if (strcmp(a, "--verbose") == 0) verbose = 1;
            else if (strncmp(a, "--exclude=", 10) == 0) {
                if (tar_nexclude < (int)(sizeof(tar_excludes) / sizeof(tar_excludes[0])))
                    tar_excludes[tar_nexclude++] = a + 10;
            } else if (strcmp(a, "--exclude") == 0 && i + 1 < argc) {
                if (tar_nexclude < (int)(sizeof(tar_excludes) / sizeof(tar_excludes[0])))
                    tar_excludes[tar_nexclude++] = argv[++i];
            } else if (strncmp(a, "--strip-components=", 19) == 0) {
                tar_strip = atoi(a + 19);
            } else if (strcmp(a, "--strip-components") == 0 && i + 1 < argc) {
                tar_strip = atoi(argv[++i]);
            } else {
                lb_puts_fd(ctx->fd_err, "tar: unknown option -- see busybox tar\n");
                return 1;
            }
            continue;
        }
        if (a[0] == '-' && a[1]) {
            const char *o;
            for (o = a + 1; *o; o++) {
                if (*o == 'c') create = 1;
                else if (*o == 'x') extract = 1;
                else if (*o == 't') list = 1;
                else if (*o == 'z') gz = 1;
                else if (*o == 'j') bz = 1;
                else if (*o == 'J') xz = 1;
                else if (*o == 'h') tar_follow = 1;
                else if (*o == 'p') tar_preserve = 1;
                else if (*o == 'v') verbose = 1;
                else if (*o == 'O') tar_to_stdout = 1;
                else if (*o == 'k') tar_keep = 1;
                else if (*o == 'f') {
                    if (o[1]) {
                        archive = o + 1;
                        o += strlen(o) - 1;
                    } else if (i + 1 < argc) {
                        archive = argv[++i];
                    }
                } else if (*o == 'C') {
                    if (o[1]) {
                        base = o + 1;
                        o += strlen(o) - 1;
                    } else if (i + 1 < argc) {
                        base = argv[++i];
                    }
                } else if (*o == 'T') {
                    const char *listfile = NULL;
                    if (o[1]) {
                        listfile = o + 1;
                        o += strlen(o) - 1;
                    } else if (i + 1 < argc) {
                        listfile = argv[++i];
                    }
                    if (!listfile || tar_load_names(ctx, listfile, names, owned, &nnames,
                                                    (int)(sizeof(names) / sizeof(names[0]))) != 0) {
                        lb_puts_fd(ctx->fd_err, "tar: cannot read -T list\n");
                        for (i = 0; i < nnames; i++) free(owned[i]);
                        return 1;
                    }
                } else {
                    lb_puts_fd(ctx->fd_err, "tar: unknown option\n");
                    return 1;
                }
            }
            continue;
        }
        if (nnames < (int)(sizeof(names) / sizeof(names[0]))) names[nnames++] = a;
    }
    if (create + extract + list != 1) {
        lb_puts_fd(ctx->fd_err, "tar: pick exactly one of -c, -x, -t\n");
        return 1;
    }
    memset(&in, 0, sizeof(in));
    memset(&out, 0, sizeof(out));
    if (create) {
        mbuf_t raw;
        if (nnames == 0) {
            lb_puts_fd(ctx->fd_err, "tar: -c needs a NAME\n");
            return 1;
        }
        memset(&raw, 0, sizeof(raw));
        for (i = 0; i < nnames; i++)
            if (tar_walk(&raw, ctx, base, 1, verbose, 0, names[i]) != 0) {
                char line[LB_PATH_MAX + 64];
                snprintf(line, sizeof(line), "tar: %s: cannot add\n", names[i]);
                lb_puts_fd(ctx->fd_err, line);
                rc = 1;
            }
        {
            /* two zero blocks end an archive (GNU warns when only one is there) */
            static const char endblk[1024] = {0};
            if (mbuf_put(&raw, endblk, sizeof(endblk)) != 0) rc = 1;
        }
        if (tar_pad(&raw) != 0) rc = 1;
        if (gz) {
            if (gz_compress_buf(raw.p, raw.n, &out) != 0) rc = 1;
        } else if (bz) {
            unsigned char *enc = NULL;
            size_t encn = 0;
            if (lb_bz2_encode(raw.p, raw.n, &enc, &encn) != 0) rc = 1;
            else if (mbuf_put(&out, enc, encn) != 0) rc = 1;
            free(enc);
        } else if (xz) {
            unsigned char *enc = NULL;
            size_t encn = 0;
            if (lb_xz_encode(raw.p, raw.n, &enc, &encn) != 0) rc = 1;
            else if (mbuf_put(&out, enc, encn) != 0) rc = 1;
            free(enc);
        } else if (mbuf_put(&out, raw.p, raw.n) != 0) {
            rc = 1;
        }
        free(raw.p);
        if (archive) {
            char path[LB_PATH_MAX];
            int fd;
            if (lb_path_resolve(ctx, archive, path, sizeof(path)) != 0) {
                free(out.p);
                return 1;
            }
            fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0644);
            if (fd < 0) {
                char line[LB_PATH_MAX + 64];
                snprintf(line, sizeof(line), "tar: %s: %s\n", archive, lb_last_error());
                lb_puts_fd(ctx->fd_err, line);
                free(out.p);
                return 1;
            }
            if (write_all_fd(fd, out.p, out.n) != 0) rc = 1;
            lb_close(fd);
        } else if (write_all_fd(ctx->fd_out, out.p, out.n) != 0) {
            rc = 1;
        }
        free(out.p);
        for (i = 0; i < nnames; i++) free(owned[i]);
        return rc;
    }
    /* read the archive */
    if (archive) {
        char path[LB_PATH_MAX];
        int fd;
        if (lb_path_resolve(ctx, archive, path, sizeof(path)) != 0) {
            for (i = 0; i < nnames; i++) free(owned[i]);
            return 1;
        }
        fd = lb_open(path, LB_O_RDONLY, 0);
        if (fd < 0) {
            char line[LB_PATH_MAX + 64];
            snprintf(line, sizeof(line), "tar: %s: %s\n", archive, lb_last_error());
            lb_puts_fd(ctx->fd_err, line);
            for (i = 0; i < nnames; i++) free(owned[i]);
            return 1;
        }
        if (read_all_fd(fd, &in) != 0) rc = 1;
        lb_close(fd);
    } else if (read_all_fd(ctx->fd_in, &in) != 0) {
        rc = 1;
    }
    if (rc != 0) {
        free(in.p);
        for (i = 0; i < nnames; i++) free(owned[i]);
        return 1;
    }
    if (bz || (in.n > 3 && in.p[0] == 'B' && in.p[1] == 'Z' && in.p[2] == 'h')) {
        unsigned char *plain = NULL;
        size_t plainn = 0;
        if (lb_bz2_decode(in.p, in.n, &plain, &plainn) != 0) {
            lb_puts_fd(ctx->fd_err, "tar: not a bzip2 stream\n");
            free(in.p);
            return 1;
        }
        free(in.p);
        in.p = plain;
        in.n = plainn;
        in.cap = plainn;
    } else if (xz || (in.n > 6 && in.p[0] == 0xfd && in.p[1] == '7' && in.p[2] == 'z')) {
        unsigned char *plain = NULL;
        size_t plainn = 0;
        if (lb_xz_decode(in.p, in.n, &plain, &plainn) != 0) {
            lb_puts_fd(ctx->fd_err, "tar: not an xz stream\n");
            free(in.p);
            return 1;
        }
        free(in.p);
        in.p = plain;
        in.n = plainn;
        in.cap = plainn;
    } else if (gz || (in.n > 2 && in.p[0] == 0x1f && in.p[1] == 0x8b)) {
        mbuf_t plain;
        memset(&plain, 0, sizeof(plain));
        if (gz_decompress_buf(in.p, in.n, &plain) != 0) {
            lb_puts_fd(ctx->fd_err, "tar: not a gzip stream\n");
            free(in.p);
            return 1;
        }
        free(in.p);
        in = plain;
    }
    if (nnames == 0) {
        names[nnames++] = NULL;
    }
    for (i = 0; i < nnames; i++) {
        if (tar_walk(&in, ctx, base, 0, verbose, list, names[i] ? names[i] : "") != 0) rc = 1;
    }
    free(in.p);
    for (i = 0; i < nnames; i++) free(owned[i]);
    return rc;
}
