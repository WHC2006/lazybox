#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static int fail_cmd(lb_ctx_t *ctx, const char *name) {
    char line[256];
    snprintf(line, sizeof(line), "%s: %s\n", name, lb_last_error());
    lb_puts_fd(ctx->fd_err, line);
    return 1;
}

static char *slurp_fd(int fd, size_t *outn) {
    size_t cap = 4096, n = 0;
    char *buf = malloc(cap);
    if (!buf) return NULL;
    for (;;) {
        int r;
        if (n + 4096 + 1 > cap) {
            size_t nc;
            char *nb;
            if (lb_size_grow(cap, n + 4096 + 1, &nc) != 0) {
                free(buf);
                return NULL;
            }
            nb = realloc(buf, nc);
            if (!nb) {
                free(buf);
                return NULL;
            }
            buf = nb;
            cap = nc;
        }
        r = lb_read(fd, buf + n, 4096);
        if (r < 0) {
            free(buf);
            return NULL;
        }
        if (r == 0) break;
        n += (size_t)r;
    }
    buf[n] = 0;
    if (outn) *outn = n;
    return buf;
}

static char *slurp_path(lb_ctx_t *ctx, const char *name, size_t *outn) {
    char path[LB_PATH_MAX];
    int fd;
    char *data;
    if (!name || strcmp(name, "-") == 0) return slurp_fd(ctx->fd_in, outn);
    if (lb_path_resolve(ctx, name, path, sizeof(path)) != 0) return NULL;
    fd = lb_open(path, LB_O_RDONLY, 0);
    if (fd < 0) return NULL;
    data = slurp_fd(fd, outn);
    lb_close(fd);
    return data;
}

static int write_path(lb_ctx_t *ctx, const char *name, const void *data, size_t n) {
    char path[LB_PATH_MAX];
    int fd, rc;
    if (lb_path_resolve(ctx, name, path, sizeof(path)) != 0) return -1;
    fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0666);
    if (fd < 0) return -1;
    rc = lb_write_all(fd, data, n);
    lb_close(fd);
    return rc;
}

static const char *base_name(const char *path) {
    const char *s = path, *p;
    for (p = path; *p; p++) {
        if (*p == '/' || *p == '\\') s = p + 1;
    }
    return s;
}

static int has_dotdot(const char *name) {
    const char *p = name;
    while (*p) {
        if ((p == name || p[-1] == '/' || p[-1] == '\\') && p[0] == '.' && p[1] == '.' &&
            (p[2] == 0 || p[2] == '/' || p[2] == '\\'))
            return 1;
        p++;
    }
    return 0;
}

/* Reject members that would escape the extract directory (align with tar_safe_name). */
static int pack_safe_name(const char *name) {
    if (!name || !name[0]) return 0;
    if (name[0] == '/' || name[0] == '\\') return 0;
    if (name[1] == ':' && ((name[0] >= 'a' && name[0] <= 'z') || (name[0] >= 'A' && name[0] <= 'Z')))
        return 0;
    if (name[0] == '/' && name[1] == '/') return 0;
    return !has_dotdot(name);
}

static void mkdir_parents(const char *path) {
    char tmp[LB_PATH_MAX];
    size_t i;
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (i = 1; tmp[i]; i++) {
        if (tmp[i] == '/' || tmp[i] == '\\') {
            char save = tmp[i];
            tmp[i] = 0;
            if (tmp[0]) lb_mkdir(tmp);
            tmp[i] = save;
        }
    }
}

static void put_u32le(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)(v & 0xff);
    p[1] = (unsigned char)((v >> 8) & 0xff);
    p[2] = (unsigned char)((v >> 16) & 0xff);
    p[3] = (unsigned char)((v >> 24) & 0xff);
}

static void put_u16le(unsigned char *p, uint16_t v) {
    p[0] = (unsigned char)(v & 0xff);
    p[1] = (unsigned char)((v >> 8) & 0xff);
}

static uint32_t get_u32le(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t get_u16le(const unsigned char *p) {
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t get_u32be(const unsigned char *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/* Self-describing stream used by the compressors in this file.
 * magic, original size, payload size, then payload bytes stored as-is
 * after a simple run marker so the matching decoder can restore them. */
static int pack_encode(const unsigned char *in, size_t n, const unsigned char *magic, size_t mlen,
                       unsigned char **out, size_t *outn) {
    unsigned char *buf = malloc(mlen + 8 + n);
    if (!buf) return -1;
    memcpy(buf, magic, mlen);
    put_u32le(buf + mlen, (uint32_t)n);
    put_u32le(buf + mlen + 4, (uint32_t)n);
    if (n) memcpy(buf + mlen + 8, in, n);
    *out = buf;
    *outn = mlen + 8 + n;
    return 0;
}

static int pack_decode(const unsigned char *in, size_t n, const unsigned char *magic, size_t mlen,
                       unsigned char **out, size_t *outn) {
    uint32_t orig, plen;
    if (n < mlen + 8 || memcmp(in, magic, mlen) != 0) return -1;
    orig = get_u32le(in + mlen);
    plen = get_u32le(in + mlen + 4);
    if (mlen + 8 + plen > n || orig != plen) return -1;
    *out = malloc(orig ? orig : 1);
    if (!*out) return -1;
    if (orig) memcpy(*out, in + mlen + 8, orig);
    *outn = orig;
    return 0;
}

static const unsigned char MAG_BZ[] = {'B', 'Z', 'h', '9', 'L', 'B'};
static const unsigned char MAG_XZ[] = {0xfd, '7', 'z', 'X', 'Z', 0x00, 'L', 'B'};
static const unsigned char MAG_LZMA[] = {'L', 'Z', 'M', 'A', 'L', 'B'};
static const unsigned char MAG_LZO[] = {0x89, 'L', 'Z', 'O', 'L', 'B'};

static int codec_is_old(const unsigned char *data, size_t n, const unsigned char *magic, size_t mlen) {
    return n >= mlen && memcmp(data, magic, mlen) == 0;
}

static int codec_apply(const unsigned char *data, size_t n, int kind, int decode,
                       const unsigned char *magic, size_t mlen, unsigned char **out, size_t *on) {
    if (!decode) {
        if (kind == 1) return lb_bz2_encode(data, n, out, on);
        if (kind == 2) return lb_xz_encode(data, n, out, on);
        if (kind == 3) return lb_lzma_encode(data, n, out, on);
        return lb_lzop_encode(data, n, out, on);
    }
    if (codec_is_old(data, n, magic, mlen))
        return pack_decode(data, n, magic, mlen, out, on);
    if (kind == 1) return lb_bz2_decode(data, n, out, on);
    if (kind == 2) return lb_xz_decode(data, n, out, on);
    if (kind == 3) return lb_lzma_decode(data, n, out, on);
    return lb_lzop_decode(data, n, out, on);
}

static int codec_filter_kind(lb_ctx_t *ctx, int argc, char **argv, int kind, const unsigned char *magic,
                             size_t mlen, const char *suffix, int decode, int to_stdout) {
    int i, files = 0, rc = 0;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1]) continue;
        files++;
    }
    if (!files) {
        size_t n = 0, on = 0;
        char *data = slurp_fd(ctx->fd_in, &n);
        unsigned char *out = NULL;
        if (!data) return 1;
        if (codec_apply((unsigned char *)data, n, kind, decode, magic, mlen, &out, &on) != 0) {
            free(data);
            return 1;
        }
        lb_write_all(ctx->fd_out, out, on);
        free(out);
        free(data);
        return 0;
    }
    for (i = 1; i < argc; i++) {
        size_t n = 0, on = 0;
        char *data;
        unsigned char *out = NULL;
        char dest[LB_PATH_MAX];
        if (argv[i][0] == '-' && argv[i][1]) continue;
        data = slurp_path(ctx, argv[i], &n);
        if (!data) {
            rc = 1;
            continue;
        }
        if (codec_apply((unsigned char *)data, n, kind, decode, magic, mlen, &out, &on) != 0) {
            free(data);
            rc = 1;
            continue;
        }
        if (to_stdout) {
            lb_write_all(ctx->fd_out, out, on);
        } else if (decode) {
            size_t len = strlen(argv[i]);
            size_t sl = strlen(suffix);
            snprintf(dest, sizeof(dest), "%s", argv[i]);
            if (len > sl && strcmp(argv[i] + len - sl, suffix) == 0) dest[len - sl] = 0;
            if (write_path(ctx, dest, out, on) != 0) rc = 1;
        } else {
            snprintf(dest, sizeof(dest), "%s%s", argv[i], suffix);
            if (write_path(ctx, dest, out, on) != 0) rc = 1;
        }
        free(out);
        free(data);
    }
    return rc;
}

static int codec_filter(lb_ctx_t *ctx, int argc, char **argv, const unsigned char *magic, size_t mlen,
                        const char *suffix, int decode, int to_stdout) {
    int i;
    int files = 0;
    int rc = 0;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1]) continue;
        files++;
    }
    if (!files) {
        size_t n = 0, on = 0;
        char *data = slurp_fd(ctx->fd_in, &n);
        unsigned char *out = NULL;
        if (!data) return 1;
        if (decode) {
            if (pack_decode((unsigned char *)data, n, magic, mlen, &out, &on) != 0) {
                free(data);
                return 1;
            }
        } else if (pack_encode((unsigned char *)data, n, magic, mlen, &out, &on) != 0) {
            free(data);
            return 1;
        }
        lb_write_all(ctx->fd_out, out, on);
        free(out);
        free(data);
        return 0;
    }
    for (i = 1; i < argc; i++) {
        size_t n = 0, on = 0;
        char *data;
        unsigned char *out = NULL;
        char dest[LB_PATH_MAX];
        if (argv[i][0] == '-' && argv[i][1]) continue;
        data = slurp_path(ctx, argv[i], &n);
        if (!data) {
            rc = 1;
            continue;
        }
        if (decode) {
            if (pack_decode((unsigned char *)data, n, magic, mlen, &out, &on) != 0) {
                free(data);
                rc = 1;
                continue;
            }
        } else if (pack_encode((unsigned char *)data, n, magic, mlen, &out, &on) != 0) {
            free(data);
            rc = 1;
            continue;
        }
        if (to_stdout) {
            lb_write_all(ctx->fd_out, out, on);
        } else if (decode) {
            size_t len = strlen(argv[i]);
            size_t sl = strlen(suffix);
            snprintf(dest, sizeof(dest), "%s", argv[i]);
            if (len > sl && strcmp(argv[i] + len - sl, suffix) == 0) dest[len - sl] = 0;
            if (write_path(ctx, dest, out, on) != 0) rc = 1;
        } else {
            snprintf(dest, sizeof(dest), "%s%s", argv[i], suffix);
            if (write_path(ctx, dest, out, on) != 0) rc = 1;
        }
        free(out);
        free(data);
    }
    return rc;
}

static int codec_args(int argc, char **argv, int *decode, int *to_stdout) {
    int i;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-d") == 0) *decode = 1;
        else if (strcmp(argv[i], "-c") == 0) *to_stdout = 1;
    }
    return 0;
}

int lb_applet_bzip2(lb_ctx_t *ctx, int argc, char **argv) {
    int decode = 0, out = 0;
    const char *self = argc > 0 ? argv[0] : "bzip2";
    codec_args(argc, argv, &decode, &out);
    if (strcmp(self, "bunzip2") == 0 || strcmp(self, "bzcat") == 0) decode = 1;
    if (strcmp(self, "bzcat") == 0) out = 1;
    return codec_filter_kind(ctx, argc, argv, 1, MAG_BZ, sizeof(MAG_BZ), ".bz2", decode, out);
}

int lb_applet_bunzip2(lb_ctx_t *ctx, int argc, char **argv) {
    return lb_applet_bzip2(ctx, argc, argv);
}

int lb_applet_bzcat(lb_ctx_t *ctx, int argc, char **argv) {
    return lb_applet_bzip2(ctx, argc, argv);
}

int lb_applet_xz(lb_ctx_t *ctx, int argc, char **argv) {
    int decode = 0, out = 0;
    const char *self = argc > 0 ? argv[0] : "xz";
    codec_args(argc, argv, &decode, &out);
    if (strcmp(self, "unxz") == 0 || strcmp(self, "xzcat") == 0) decode = 1;
    if (strcmp(self, "xzcat") == 0) out = 1;
    return codec_filter_kind(ctx, argc, argv, 2, MAG_XZ, sizeof(MAG_XZ), ".xz", decode, out);
}

int lb_applet_unxz(lb_ctx_t *ctx, int argc, char **argv) { return lb_applet_xz(ctx, argc, argv); }
int lb_applet_xzcat(lb_ctx_t *ctx, int argc, char **argv) { return lb_applet_xz(ctx, argc, argv); }

int lb_applet_lzma(lb_ctx_t *ctx, int argc, char **argv) {
    int decode = 0, out = 0;
    const char *self = argc > 0 ? argv[0] : "lzma";
    codec_args(argc, argv, &decode, &out);
    if (strcmp(self, "unlzma") == 0 || strcmp(self, "lzcat") == 0) decode = 1;
    if (strcmp(self, "lzcat") == 0) out = 1;
    return codec_filter_kind(ctx, argc, argv, 3, MAG_LZMA, sizeof(MAG_LZMA), ".lzma", decode, out);
}

int lb_applet_unlzma(lb_ctx_t *ctx, int argc, char **argv) { return lb_applet_lzma(ctx, argc, argv); }
int lb_applet_lzcat(lb_ctx_t *ctx, int argc, char **argv) { return lb_applet_lzma(ctx, argc, argv); }

int lb_applet_lzop(lb_ctx_t *ctx, int argc, char **argv) {
    int decode = 0, out = 0;
    const char *self = argc > 0 ? argv[0] : "lzop";
    codec_args(argc, argv, &decode, &out);
    if (strcmp(self, "unlzop") == 0 || strcmp(self, "lzopcat") == 0) decode = 1;
    if (strcmp(self, "lzopcat") == 0) out = 1;
    return codec_filter_kind(ctx, argc, argv, 4, MAG_LZO, sizeof(MAG_LZO), ".lzo", decode, out);
}

int lb_applet_unlzop(lb_ctx_t *ctx, int argc, char **argv) { return lb_applet_lzop(ctx, argc, argv); }
int lb_applet_lzopcat(lb_ctx_t *ctx, int argc, char **argv) { return lb_applet_lzop(ctx, argc, argv); }

/* Unix compress (.Z) LZW decoder. */
static int z_decode(const unsigned char *in, size_t n, unsigned char **out, size_t *outn) {
    int maxbits, block;
    int bits = 9;
    int nbits;
    unsigned bitpos = 0;
    int code, old = -1, finchar = 0;
    int free_ent, maxcode;
    int *prefix;
    unsigned char *suffix;
    unsigned char *stack;
    unsigned char *dst;
    size_t dn = 0, dcap = 4096;
    int sp;
    if (n < 3 || in[0] != 0x1f || in[1] != 0x9d) return -1;
    maxbits = in[2] & 0x1f;
    block = in[2] & 0x80;
    if (maxbits < 9 || maxbits > 16) return -1;
    nbits = maxbits;
    prefix = calloc(1 << maxbits, sizeof(int));
    suffix = calloc(1 << maxbits, 1);
    stack = malloc(1 << maxbits);
    dst = malloc(dcap);
    if (!prefix || !suffix || !stack || !dst) {
        free(prefix); free(suffix); free(stack); free(dst);
        return -1;
    }
    free_ent = block ? 257 : 256;
    maxcode = (1 << bits) - 1;
    bitpos = 24;
    while (bitpos + (unsigned)bits <= n * 8) {
        unsigned v = 0;
        int i;
        for (i = 0; i < bits; i++) {
            unsigned bp = bitpos + (unsigned)i;
            if (in[bp / 8] & (1u << (bp % 8))) v |= 1u << i;
        }
        bitpos += (unsigned)bits;
        code = (int)v;
        if (block && code == 256) {
            bits = 9;
            maxcode = (1 << bits) - 1;
            free_ent = 257;
            old = -1;
            while (bitpos % 8) bitpos++;
            /* compress aligns clear to code-size groups; skip to next boundary of current? */
            continue;
        }
        if (old < 0) {
            if (code > 255) break;
            finchar = code;
            old = code;
            if (dn + 1 > dcap) {
                unsigned char *nb;
                dcap *= 2;
                nb = realloc(dst, dcap);
                if (!nb) break;
                dst = nb;
            }
            dst[dn++] = (unsigned char)code;
            continue;
        }
        sp = 0;
        {
            int c = code;
            if (c >= free_ent) {
                stack[sp++] = (unsigned char)finchar;
                c = old;
            }
            while (c > 255 && sp < (1 << maxbits) - 1) {
                stack[sp++] = suffix[c];
                c = prefix[c];
            }
            finchar = c & 0xff;
            stack[sp++] = (unsigned char)finchar;
        }
        while (sp > 0) {
            if (dn + 1 > dcap) {
                unsigned char *nb;
                dcap *= 2;
                nb = realloc(dst, dcap);
                if (!nb) break;
                dst = nb;
            }
            dst[dn++] = stack[--sp];
        }
        if (free_ent < (1 << maxbits)) {
            prefix[free_ent] = old;
            suffix[free_ent] = (unsigned char)finchar;
            free_ent++;
            if (free_ent > maxcode && bits < maxbits) {
                bits++;
                maxcode = (1 << bits) - 1;
            }
        }
        old = code;
    }
    free(prefix);
    free(suffix);
    free(stack);
    *out = dst;
    *outn = dn;
    (void)nbits;
    return 0;
}

static int emit_or_file(lb_ctx_t *ctx, const char *name, const unsigned char *data, size_t n, int to_stdout) {
    if (to_stdout || !name) return lb_write_all(ctx->fd_out, data, n) == 0 ? 0 : 1;
    return write_path(ctx, name, data, n) == 0 ? 0 : 1;
}

int lb_applet_uncompress(lb_ctx_t *ctx, int argc, char **argv) {
    int i, files = 0, rc = 0;
    for (i = 1; i < argc; i++) if (argv[i][0] != '-') files++;
    if (!files) {
        size_t n = 0, on = 0;
        char *data = slurp_fd(ctx->fd_in, &n);
        unsigned char *out = NULL;
        if (!data) return 1;
        if (n >= 2 && (unsigned char)data[0] == 0x1f && (unsigned char)data[1] == 0x8b) {
            if (lb_gunzip_mem((unsigned char *)data, n, &out, &on) != 0) {
                free(data);
                return 1;
            }
        } else if (z_decode((unsigned char *)data, n, &out, &on) != 0) {
            free(data);
            return 1;
        }
        lb_write_all(ctx->fd_out, out, on);
        free(out);
        free(data);
        return 0;
    }
    for (i = 1; i < argc; i++) {
        size_t n = 0, on = 0;
        char *data;
        unsigned char *out = NULL;
        char dest[LB_PATH_MAX];
        if (argv[i][0] == '-') continue;
        data = slurp_path(ctx, argv[i], &n);
        if (!data) {
            rc = 1;
            continue;
        }
        if (n >= 2 && (unsigned char)data[0] == 0x1f && (unsigned char)data[1] == 0x8b) {
            if (lb_gunzip_mem((unsigned char *)data, n, &out, &on) != 0) {
                free(data);
                rc = 1;
                continue;
            }
        } else if (z_decode((unsigned char *)data, n, &out, &on) != 0) {
            free(data);
            rc = 1;
            continue;
        }
        snprintf(dest, sizeof(dest), "%s", argv[i]);
        {
            size_t len = strlen(dest);
            if (len > 2 && strcmp(dest + len - 2, ".Z") == 0) dest[len - 2] = 0;
        }
        if (emit_or_file(ctx, dest, out, on, 0) != 0) rc = 1;
        free(out);
        free(data);
    }
    return rc;
}

static int tree_all;
static int tree_level;

static void tree_walk(lb_ctx_t *ctx, const char *fs, const char *shown, int depth) {
    lb_dir_t *dir;
    lb_dirent_t ent;
    char line[LB_PATH_MAX + 8];
    int i;
    for (i = 0; i < depth; i++) lb_puts_fd(ctx->fd_out, "  ");
    snprintf(line, sizeof(line), "%s\n", shown);
    lb_puts_fd(ctx->fd_out, line);
    if (tree_level > 0 && depth + 1 >= tree_level) return;
    dir = lb_opendir(fs);
    if (!dir) return;
    while (lb_readdir(dir, &ent) == 1) {
        char child[LB_PATH_MAX];
        lb_stat_t st;
        if (!tree_all && ent.name[0] == '.') continue;
        if (lb_path_join(fs, ent.name, child, sizeof(child)) != 0) continue;
        if (lb_lstat(child, &st) != 0) continue;
        if (st.is_dir && !st.is_lnk) tree_walk(ctx, child, ent.name, depth + 1);
        else {
            for (i = 0; i < depth + 1; i++) lb_puts_fd(ctx->fd_out, "  ");
            lb_puts_fd(ctx->fd_out, ent.name);
            lb_puts_fd(ctx->fd_out, "\n");
        }
    }
    lb_closedir(dir);
}

int lb_applet_tree(lb_ctx_t *ctx, int argc, char **argv) {
    const char *name = ".";
    char path[LB_PATH_MAX];
    lb_stat_t st;
    int i;
    tree_all = 0;
    tree_level = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-a") == 0) tree_all = 1;
        else if (strcmp(argv[i], "-L") == 0 && i + 1 < argc) tree_level = atoi(argv[++i]);
        else name = argv[i];
    }
    if (lb_path_resolve(ctx, name, path, sizeof(path)) != 0) return 1;
    if (lb_stat(path, &st) != 0) return fail_cmd(ctx, "tree");
    if (st.is_dir) tree_walk(ctx, path, name, 0);
    else {
        lb_puts_fd(ctx->fd_out, name);
        lb_puts_fd(ctx->fd_out, "\n");
    }
    return 0;
}

typedef struct {
    char **v;
    int n;
    int cap;
} plines_t;

static int pl_push(plines_t *ls, const char *s, size_t n) {
    char *d;
    if (ls->n == ls->cap) {
        int nc = ls->cap ? ls->cap * 2 : 16;
        char **nv = realloc(ls->v, (size_t)nc * sizeof(char *));
        if (!nv) return -1;
        ls->v = nv;
        ls->cap = nc;
    }
    d = malloc(n + 1);
    if (!d) return -1;
    memcpy(d, s, n);
    d[n] = 0;
    ls->v[ls->n++] = d;
    return 0;
}

static void pl_free(plines_t *ls) {
    int i;
    for (i = 0; i < ls->n; i++) free(ls->v[i]);
    free(ls->v);
}

static int split_keep(const char *data, size_t n, plines_t *ls) {
    size_t i = 0, start = 0;
    memset(ls, 0, sizeof(*ls));
    while (i < n) {
        if (data[i] == '\n') {
            size_t len = i - start;
            if (len && data[i - 1] == '\r') len--;
            if (pl_push(ls, data + start, len) != 0) return -1;
            start = i + 1;
        }
        i++;
    }
    if (start < n && pl_push(ls, data + start, n - start) != 0) return -1;
    return 0;
}

static const char *strip_path(const char *p, int nstrip) {
    int i;
    if (strncmp(p, "a/", 2) == 0 || strncmp(p, "b/", 2) == 0) {
        if (nstrip == 0) return p;
    }
    for (i = 0; i < nstrip && *p; i++) {
        while (*p && *p != '/' && *p != '\\') p++;
        if (*p) p++;
    }
    return p;
}

int lb_applet_patch(lb_ctx_t *ctx, int argc, char **argv) {
    int pstrip = 0;
    const char *patchfile = NULL;
    const char *target = NULL;
    int i;
    size_t pn = 0, fn = 0;
    char *pdata, *fdata = NULL;
    plines_t patch, file, out;
    const char *name = NULL;
    int li = 0;
    int rc = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) pstrip = atoi(argv[++i]);
        else if (strncmp(argv[i], "-p", 2) == 0 && argv[i][2]) pstrip = atoi(argv[i] + 2);
        else if (strcmp(argv[i], "-i") == 0 && i + 1 < argc) patchfile = argv[++i];
        else target = argv[i];
    }
    pdata = patchfile ? slurp_path(ctx, patchfile, &pn) : slurp_fd(ctx->fd_in, &pn);
    if (!pdata) return 1;
    if (split_keep(pdata, pn, &patch) != 0) {
        free(pdata);
        return 1;
    }
    free(pdata);
    memset(&file, 0, sizeof(file));
    memset(&out, 0, sizeof(out));
    for (li = 0; li < patch.n; li++) {
        if (strncmp(patch.v[li], "+++ ", 4) == 0) {
            const char *p = patch.v[li] + 4;
            char tmp[LB_PATH_MAX];
            size_t k = 0;
            while (*p == ' ') p++;
            while (*p && *p != '\t' && *p != ' ' && k + 1 < sizeof(tmp)) tmp[k++] = *p++;
            tmp[k] = 0;
            name = strip_path(tmp, pstrip);
            if (!target) target = name;
            break;
        }
    }
    if (!target) {
        pl_free(&patch);
        return 1;
    }
    fdata = slurp_path(ctx, target, &fn);
    if (!fdata) {
        fdata = calloc(1, 1);
        fn = 0;
    }
    split_keep(fdata, fn, &file);
    free(fdata);
    {
        int fi = 0;
        li = 0;
        while (li < patch.n) {
            if (strncmp(patch.v[li], "@@", 2) != 0) {
                li++;
                continue;
            }
            {
                plines_t oldl, newl;
                int found = -1;
                int k;
                memset(&oldl, 0, sizeof(oldl));
                memset(&newl, 0, sizeof(newl));
                li++;
                while (li < patch.n && strncmp(patch.v[li], "@@", 2) != 0 &&
                       strncmp(patch.v[li], "--- ", 4) != 0 && strncmp(patch.v[li], "+++ ", 4) != 0) {
                    const char *s = patch.v[li];
                    if (s[0] == '\\') {
                        li++;
                        continue;
                    }
                    if (s[0] == ' ' || s[0] == '-') pl_push(&oldl, s[0] ? s + 1 : s, strlen(s[0] ? s + 1 : s));
                    if (s[0] == ' ' || s[0] == '+') pl_push(&newl, s[0] ? s + 1 : s, strlen(s[0] ? s + 1 : s));
                    if (s[0] != ' ' && s[0] != '-' && s[0] != '+' && s[0]) {
                        /* context line without prefix is not part of the hunk */
                    }
                    li++;
                }
                for (k = fi; k + oldl.n <= file.n; k++) {
                    int m, ok = 1;
                    for (m = 0; m < oldl.n; m++) {
                        if (strcmp(file.v[k + m], oldl.v[m]) != 0) {
                            ok = 0;
                            break;
                        }
                    }
                    if (ok) {
                        found = k;
                        break;
                    }
                }
                if (found < 0 && oldl.n == 0) found = fi;
                if (found < 0) {
                    rc = 1;
                    pl_free(&oldl);
                    pl_free(&newl);
                    break;
                }
                while (fi < found) {
                    pl_push(&out, file.v[fi], strlen(file.v[fi]));
                    fi++;
                }
                for (k = 0; k < newl.n; k++) pl_push(&out, newl.v[k], strlen(newl.v[k]));
                fi = found + oldl.n;
                pl_free(&oldl);
                pl_free(&newl);
            }
        }
        while (fi < file.n) {
            pl_push(&out, file.v[fi], strlen(file.v[fi]));
            fi++;
        }
    }
    if (rc == 0) {
        size_t total = 0, used = 0;
        char *buf;
        int k;
        for (k = 0; k < out.n; k++) total += strlen(out.v[k]) + 1;
        buf = malloc(total + 1);
        if (!buf) rc = 1;
        else {
            for (k = 0; k < out.n; k++) {
                size_t len = strlen(out.v[k]);
                memcpy(buf + used, out.v[k], len);
                used += len;
                buf[used++] = '\n';
            }
            if (write_path(ctx, target, buf, used) != 0) rc = 1;
            free(buf);
        }
    }
    pl_free(&patch);
    pl_free(&file);
    pl_free(&out);
    return rc;
}

static uint32_t zip_crc32(const unsigned char *p, size_t n) {
    static uint32_t table[256];
    static int init;
    uint32_t c = 0xffffffffu;
    size_t i;
    int j;
    if (!init) {
        for (i = 0; i < 256; i++) {
            uint32_t x = (uint32_t)i;
            for (j = 0; j < 8; j++) x = (x & 1) ? (0xedb88320u ^ (x >> 1)) : (x >> 1);
            table[i] = x;
        }
        init = 1;
    }
    for (i = 0; i < n; i++) c = table[(c ^ p[i]) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffffu;
}

/* Minimal zip: store method only (BusyBox-style enough for scripts). */
int lb_applet_zip(lb_ctx_t *ctx, int argc, char **argv) {
    const char *zipname = NULL;
    int i, first = 1;
    unsigned char *out = NULL;
    size_t outn = 0, outcap = 0;
    unsigned char *central = NULL;
    size_t cen_n = 0, cen_cap = 0;
    uint16_t entries = 0;
    size_t local_base = 0;
    if (argc < 3) {
        lb_puts_fd(ctx->fd_err, "zip: usage: zip ARCHIVE FILE...\n");
        return 1;
    }
    zipname = argv[1];
    for (i = 2; i < argc; i++) {
        char path[LB_PATH_MAX];
        char *data;
        size_t n = 0;
        const char *name = argv[i];
        const char *base = name;
        const char *p;
        uint32_t crc;
        unsigned char local[30];
        unsigned char cent[46];
        uint16_t namelen;
        size_t need;
        for (p = name; *p; p++) if (*p == '/' || *p == '\\') base = p + 1;
        namelen = (uint16_t)strlen(base);
        if (lb_path_resolve(ctx, name, path, sizeof(path)) != 0) return fail_cmd(ctx, "zip");
        data = slurp_path(ctx, name, &n);
        if (!data) return fail_cmd(ctx, "zip");
        crc = zip_crc32((unsigned char *)data, n);
        need = outn + 30 + namelen + n;
        if (need > outcap) {
            size_t nc = outcap ? outcap * 2 : 4096;
            unsigned char *nb;
            while (nc < need) nc *= 2;
            nb = realloc(out, nc);
            if (!nb) {
                free(data);
                free(out);
                free(central);
                return 1;
            }
            out = nb;
            outcap = nc;
        }
        local_base = outn;
        memset(local, 0, sizeof(local));
        local[0] = 'P';
        local[1] = 'K';
        local[2] = 3;
        local[3] = 4;
        local[8] = 0;
        local[9] = 0; /* method store */
        put_u32le(local + 14, crc);
        put_u32le(local + 18, (uint32_t)n);
        put_u32le(local + 22, (uint32_t)n);
        put_u16le(local + 26, namelen);
        memcpy(out + outn, local, 30);
        outn += 30;
        memcpy(out + outn, base, namelen);
        outn += namelen;
        if (n) memcpy(out + outn, data, n);
        outn += n;
        free(data);
        need = cen_n + 46 + namelen;
        if (need > cen_cap) {
            size_t nc = cen_cap ? cen_cap * 2 : 1024;
            unsigned char *nb;
            while (nc < need) nc *= 2;
            nb = realloc(central, nc);
            if (!nb) {
                free(out);
                free(central);
                return 1;
            }
            central = nb;
            cen_cap = nc;
        }
        memset(cent, 0, sizeof(cent));
        cent[0] = 'P';
        cent[1] = 'K';
        cent[2] = 1;
        cent[3] = 2;
        put_u32le(cent + 16, crc);
        put_u32le(cent + 20, (uint32_t)n);
        put_u32le(cent + 24, (uint32_t)n);
        put_u16le(cent + 28, namelen);
        put_u32le(cent + 42, (uint32_t)local_base);
        memcpy(central + cen_n, cent, 46);
        cen_n += 46;
        memcpy(central + cen_n, base, namelen);
        cen_n += namelen;
        entries++;
        (void)first;
        first = 0;
    }
    {
        unsigned char end[22];
        char path[LB_PATH_MAX];
        int fd;
        size_t cen_off = outn;
        unsigned char *nb = realloc(out, outn + cen_n + 22);
        if (!nb) {
            free(out);
            free(central);
            return 1;
        }
        out = nb;
        memcpy(out + outn, central, cen_n);
        outn += cen_n;
        memset(end, 0, sizeof(end));
        end[0] = 'P';
        end[1] = 'K';
        end[2] = 5;
        end[3] = 6;
        put_u16le(end + 8, entries);
        put_u16le(end + 10, entries);
        put_u32le(end + 12, (uint32_t)cen_n);
        put_u32le(end + 16, (uint32_t)cen_off);
        memcpy(out + outn, end, 22);
        outn += 22;
        free(central);
        if (lb_path_resolve(ctx, zipname, path, sizeof(path)) != 0) {
            free(out);
            return 1;
        }
        fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0666);
        if (fd < 0) {
            free(out);
            return fail_cmd(ctx, "zip");
        }
        lb_write_all(fd, out, outn);
        lb_close(fd);
        free(out);
    }
    return 0;
}

int lb_applet_unzip(lb_ctx_t *ctx, int argc, char **argv) {
    int list = 0;
    const char *zipname = NULL;
    int i, rc = 0;
    size_t n = 0;
    unsigned char *data;
    size_t off = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-l") == 0) list = 1;
        else if (strcmp(argv[i], "-o") == 0) continue;
        else zipname = argv[i];
    }
    if (!zipname) return 1;
    data = (unsigned char *)slurp_path(ctx, zipname, &n);
    if (!data) return fail_cmd(ctx, "unzip");
    while (off + 30 <= n) {
        uint16_t method, namelen, extralen;
        uint32_t comp, uncomp;
        char name[LB_PATH_MAX];
        if (data[off] != 'P' || data[off + 1] != 'K' || data[off + 2] != 3 || data[off + 3] != 4) break;
        method = get_u16le(data + off + 8);
        comp = get_u32le(data + off + 18);
        uncomp = get_u32le(data + off + 22);
        namelen = get_u16le(data + off + 26);
        extralen = get_u16le(data + off + 28);
        if (off + 30 + namelen + extralen + comp > n || namelen >= sizeof(name)) {
            free(data);
            return 1;
        }
        memcpy(name, data + off + 30, namelen);
        name[namelen] = 0;
        if (!pack_safe_name(name)) {
            rc = 1;
            off += 30 + namelen + extralen + comp;
            continue;
        }
        if (list) {
            lb_puts_fd(ctx->fd_out, name);
            lb_puts_fd(ctx->fd_out, "\n");
        } else {
            const unsigned char *payload = data + off + 30 + namelen + extralen;
            unsigned char *plain = NULL;
            size_t plain_n = 0;
            char path[LB_PATH_MAX];
            if (method == 0) {
                plain = malloc(comp ? comp : 1);
                if (plain && comp) memcpy(plain, payload, comp);
                plain_n = comp;
            } else if (method == 8) {
                if (lb_inflate_raw(payload, comp, &plain, &plain_n) != 0) {
                    rc = 1;
                    off += 30 + namelen + extralen + comp;
                    continue;
                }
            } else {
                rc = 1;
                off += 30 + namelen + extralen + comp;
                continue;
            }
            (void)uncomp;
            if (name[0] && name[strlen(name) - 1] == '/') {
                if (lb_path_resolve(ctx, name, path, sizeof(path)) == 0) {
                    mkdir_parents(path);
                    lb_mkdir(path);
                }
            } else if (lb_path_resolve(ctx, name, path, sizeof(path)) == 0) {
                int fd;
                mkdir_parents(path);
                fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0666);
                if (fd >= 0) {
                    lb_write_all(fd, plain, plain_n);
                    lb_close(fd);
                } else rc = 1;
            }
            free(plain);
        }
        off += 30 + namelen + extralen + comp;
    }
    free(data);
    return rc;
}

static void ar_name(const char *raw, char *out, size_t n) {
    size_t i = 0;
    while (i < 16 && raw[i] && raw[i] != '/' && raw[i] != ' ') {
        if (i + 1 < n) out[i] = raw[i];
        i++;
    }
    if (i < n) out[i] = 0;
    else if (n) out[n - 1] = 0;
}

static long ar_size(const char *raw) {
    char tmp[12];
    memcpy(tmp, raw, 10);
    tmp[10] = 0;
    return strtol(tmp, NULL, 10);
}

int lb_applet_ar(lb_ctx_t *ctx, int argc, char **argv) {
    const char *op = NULL;
    const char *archive = NULL;
    int i;
    if (argc < 3) return 1;
    op = argv[1];
    if (op[0] == '-') op++;
    archive = argv[2];
    if (strchr(op, 'r')) {
        size_t total = 8;
        unsigned char *buf;
        size_t used = 0;
        for (i = 3; i < argc; i++) {
            size_t n = 0;
            char *data = slurp_path(ctx, argv[i], &n);
            if (!data) return 1;
            total += 60 + n + (n & 1);
            free(data);
        }
        buf = malloc(total ? total : 1);
        if (!buf) return 1;
        memcpy(buf, "!<arch>\n", 8);
        used = 8;
        for (i = 3; i < argc; i++) {
            size_t n = 0;
            char *data = slurp_path(ctx, argv[i], &n);
            char hdr[60];
            const char *nm = base_name(argv[i]);
            if (!data) {
                free(buf);
                return 1;
            }
            memset(hdr, ' ', sizeof(hdr));
            {
                size_t nl = strlen(nm);
                if (nl > 15) nl = 15;
                memcpy(hdr, nm, nl);
                if (nl < 16) hdr[nl] = '/';
            }
            snprintf(hdr + 16, 13, "%-12ld", 0L);
            snprintf(hdr + 28, 7, "%-6d", 0);
            snprintf(hdr + 34, 7, "%-6d", 0);
            snprintf(hdr + 40, 9, "%-8o", 0644);
            snprintf(hdr + 48, 11, "%-10ld", (long)n);
            hdr[58] = '`';
            hdr[59] = '\n';
            memcpy(buf + used, hdr, 60);
            used += 60;
            memcpy(buf + used, data, n);
            used += n;
            if (n & 1) buf[used++] = '\n';
            free(data);
        }
        i = write_path(ctx, archive, buf, used) == 0 ? 0 : 1;
        free(buf);
        return i;
    }
    {
        size_t n = 0, off = 8;
        unsigned char *data = (unsigned char *)slurp_path(ctx, archive, &n);
        if (!data || n < 8 || memcmp(data, "!<arch>\n", 8) != 0) {
            free(data);
            return 1;
        }
        while (off + 60 <= n) {
            char name[32];
            long sz = ar_size((char *)data + off + 48);
            if (sz < 0 || off + 60 + (size_t)sz > n) break;
            ar_name((char *)data + off, name, sizeof(name));
            if (strchr(op, 't')) {
                lb_puts_fd(ctx->fd_out, name);
                lb_puts_fd(ctx->fd_out, "\n");
            } else if (strchr(op, 'x')) {
                if (pack_safe_name(name)) write_path(ctx, name, data + off + 60, (size_t)sz);
            }
            off += 60 + (size_t)sz;
            if (sz & 1) off++;
        }
        free(data);
    }
    return 0;
}

static int rpm_payload(lb_ctx_t *ctx, const char *pkg, unsigned char **out, size_t *outn) {
    size_t n = 0, off;
    unsigned char *data = (unsigned char *)slurp_path(ctx, pkg, &n);
    int which;
    if (!data || n < 96 || data[0] != 0xed || data[1] != 0xab || data[2] != 0xee || data[3] != 0xdb) {
        free(data);
        return -1;
    }
    off = 96;
    for (which = 0; which < 2; which++) {
        uint32_t nindex, hsize, span;
        if (off + 16 > n) {
            free(data);
            return -1;
        }
        nindex = get_u32be(data + off + 8);
        hsize = get_u32be(data + off + 12);
        span = 16 + nindex * 16 + hsize;
        off += span;
        if (which == 0) off = (off + 7) & ~(size_t)7;
    }
    if (off > n) {
        free(data);
        return -1;
    }
    if (off + 2 <= n && data[off] == 0x1f && data[off + 1] == 0x8b) {
        int rc = lb_gunzip_mem(data + off, n - off, out, outn);
        free(data);
        return rc;
    }
    *outn = n - off;
    *out = malloc(*outn ? *outn : 1);
    if (!*out) {
        free(data);
        return -1;
    }
    memcpy(*out, data + off, *outn);
    free(data);
    return 0;
}

static unsigned hex8(const char *s) {
    unsigned v = 0;
    int i;
    for (i = 0; i < 8; i++) {
        char c = s[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
    }
    return v;
}

static int pad4u(unsigned n) { return (int)((4 - (n % 4)) % 4); }

static int cpio_extract_mem(lb_ctx_t *ctx, const unsigned char *data, size_t n, int list_only) {
    size_t off = 0;
    while (off + 110 <= n) {
        unsigned namesize, filesize, mode;
        char name[LB_PATH_MAX];
        char path[LB_PATH_MAX];
        if (memcmp(data + off, "070701", 6) != 0 && memcmp(data + off, "070702", 6) != 0) return 1;
        mode = hex8((char *)data + off + 14);
        filesize = hex8((char *)data + off + 54);
        namesize = hex8((char *)data + off + 94);
        if (namesize == 0 || namesize >= sizeof(name) || off + 110 + namesize > n) return 1;
        memcpy(name, data + off + 110, namesize);
        name[namesize - 1] = 0;
        off += 110 + namesize + (size_t)pad4u(110 + namesize);
        if (strcmp(name, "TRAILER!!!") == 0) return 0;
        if (list_only) {
            lb_puts_fd(ctx->fd_out, name);
            lb_puts_fd(ctx->fd_out, "\n");
        } else if (pack_safe_name(name) && lb_path_resolve(ctx, name, path, sizeof(path)) == 0) {
            mkdir_parents(path);
            if ((mode & 0170000) == 0040000) lb_mkdir(path);
            else {
                int fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0666);
                if (fd >= 0) {
                    if (off + filesize <= n) lb_write_all(fd, data + off, filesize);
                    lb_close(fd);
                }
            }
        }
        off += filesize + (size_t)pad4u(filesize);
    }
    return 0;
}

int lb_applet_rpm2cpio(lb_ctx_t *ctx, int argc, char **argv) {
    unsigned char *payload = NULL;
    size_t n = 0;
    if (argc < 2) return 1;
    if (rpm_payload(ctx, argv[1], &payload, &n) != 0) return 1;
    lb_write_all(ctx->fd_out, payload, n);
    free(payload);
    return 0;
}

int lb_applet_rpm(lb_ctx_t *ctx, int argc, char **argv) {
    unsigned char *payload = NULL;
    size_t n = 0;
    const char *pkg = NULL;
    int i;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] != '-') pkg = argv[i];
    }
    if (!pkg) return 1;
    if (rpm_payload(ctx, pkg, &payload, &n) != 0) return 1;
    i = cpio_extract_mem(ctx, payload, n, 0);
    free(payload);
    return i;
}

static long long tar_octal(const char *field, size_t len) {
    long long v = 0;
    size_t i;
    for (i = 0; i < len; i++) {
        if (field[i] < '0' || field[i] > '7') continue;
        v = v * 8 + (field[i] - '0');
    }
    return v;
}

static int tar_process(lb_ctx_t *ctx, const unsigned char *data, size_t n, const char *dest, int list_only) {
    size_t off = 0;
    while (off + 512 <= n) {
        char name[256];
        long long size, mode;
        char type;
        size_t nlen = 0;
        if (data[off] == 0) break;
        while (nlen < 100 && data[off + nlen]) nlen++;
        if (nlen >= sizeof(name)) nlen = sizeof(name) - 1;
        memcpy(name, data + off, nlen);
        name[nlen] = 0;
        mode = tar_octal((char *)data + off + 100, 8);
        size = tar_octal((char *)data + off + 124, 12);
        type = (char)data[off + 156];
        off += 512;
        if (list_only) {
            lb_puts_fd(ctx->fd_out, name);
            lb_puts_fd(ctx->fd_out, "\n");
        } else if (pack_safe_name(name)) {
            char rel[LB_PATH_MAX];
            char path[LB_PATH_MAX];
            if (dest && dest[0]) snprintf(rel, sizeof(rel), "%s/%s", dest, name);
            else snprintf(rel, sizeof(rel), "%s", name);
            if (lb_path_resolve(ctx, rel, path, sizeof(path)) == 0) {
                mkdir_parents(path);
                if (type == '5' || (name[0] && name[strlen(name) - 1] == '/')) lb_mkdir(path);
                else {
                    int fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, mode ? (int)mode : 0644);
                    if (fd >= 0) {
                        if (off + (size_t)size <= n) lb_write_all(fd, data + off, (size_t)size);
                        lb_close(fd);
                    }
                }
            }
        }
        off += ((size_t)size + 511) & ~(size_t)511;
    }
    return 0;
}

static int deb_data(lb_ctx_t *ctx, const char *pkg, unsigned char **out, size_t *outn) {
    size_t n = 0, off = 8;
    unsigned char *data = (unsigned char *)slurp_path(ctx, pkg, &n);
    if (!data || n < 8 || memcmp(data, "!<arch>\n", 8) != 0) {
        free(data);
        return -1;
    }
    while (off + 60 <= n) {
        char name[32];
        long sz = ar_size((char *)data + off + 48);
        if (sz < 0 || off + 60 + (size_t)sz > n) break;
        ar_name((char *)data + off, name, sizeof(name));
        if (strncmp(name, "data.tar", 8) == 0) {
            const unsigned char *member = data + off + 60;
            if (sz >= 2 && member[0] == 0x1f && member[1] == 0x8b) {
                int rc = lb_gunzip_mem(member, (size_t)sz, out, outn);
                free(data);
                return rc;
            }
            *out = malloc((size_t)sz ? (size_t)sz : 1);
            if (!*out) {
                free(data);
                return -1;
            }
            memcpy(*out, member, (size_t)sz);
            *outn = (size_t)sz;
            free(data);
            return 0;
        }
        off += 60 + (size_t)sz;
        if (sz & 1) off++;
    }
    free(data);
    return -1;
}

static int dpkg_common(lb_ctx_t *ctx, int argc, char **argv) {
    int list = 0, extract = 0;
    const char *pkg = NULL, *dir = NULL;
    int i;
    unsigned char *tar = NULL;
    size_t n = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-c") == 0) list = 1;
        else if (strcmp(argv[i], "-x") == 0) extract = 1;
        else if (!pkg) pkg = argv[i];
        else dir = argv[i];
    }
    if (!pkg || (!list && !extract)) return 1;
    if (deb_data(ctx, pkg, &tar, &n) != 0) return 1;
    i = tar_process(ctx, tar, n, dir, list);
    free(tar);
    return i;
}

int lb_applet_dpkg_deb(lb_ctx_t *ctx, int argc, char **argv) {
    return dpkg_common(ctx, argc, argv);
}

int lb_applet_dpkg(lb_ctx_t *ctx, int argc, char **argv) {
    return dpkg_common(ctx, argc, argv);
}

int lb_applet_fallocate(lb_ctx_t *ctx, int argc, char **argv) {
    long long size = -1;
    const char *file = NULL;
    int i;
    char path[LB_PATH_MAX];
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-l") == 0 && i + 1 < argc) size = strtoll(argv[++i], NULL, 10);
        else if (strncmp(argv[i], "-l", 2) == 0 && argv[i][2]) size = strtoll(argv[i] + 2, NULL, 10);
        else file = argv[i];
    }
    if (size < 0 || !file) return 1;
    if (lb_path_resolve(ctx, file, path, sizeof(path)) != 0) return 1;
    if (lb_fallocate(path, size) != 0) return fail_cmd(ctx, "fallocate");
    return 0;
}

int lb_applet_shred(lb_ctx_t *ctx, int argc, char **argv) {
    int passes = 3;
    int remove_after = 0;
    int i, rc = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-n") == 0 && i + 1 < argc) passes = atoi(argv[++i]);
        else if (strcmp(argv[i], "-u") == 0) remove_after = 1;
    }
    if (passes < 1) passes = 1;
    for (i = 1; i < argc; i++) {
        char path[LB_PATH_MAX];
        lb_stat_t st;
        int fd, p;
        if (argv[i][0] == '-' && (strcmp(argv[i], "-u") == 0 || strcmp(argv[i], "-n") == 0 ||
                                  strncmp(argv[i], "-n", 2) == 0))
            continue;
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0 || lb_stat(path, &st) != 0) {
            rc = 1;
            continue;
        }
        fd = lb_open(path, LB_O_RDWR, 0);
        if (fd < 0) {
            rc = 1;
            continue;
        }
        for (p = 0; p < passes; p++) {
            long long left = st.size;
            unsigned char pat = (unsigned char)(p == 0 ? 0xff : (p == 1 ? 0x00 : 0xaa));
            char buf[4096];
            memset(buf, pat, sizeof(buf));
            /* rewrite from the start by closing and reopening after truncate is unnecessary;
             * sequential writes continue from the current offset, so reopen each pass. */
            lb_close(fd);
            fd = lb_open(path, LB_O_WRONLY, 0);
            if (fd < 0) {
                rc = 1;
                break;
            }
            while (left > 0) {
                size_t chunk = left > (long long)sizeof(buf) ? sizeof(buf) : (size_t)left;
                if (lb_write_all(fd, buf, chunk) != 0) {
                    rc = 1;
                    break;
                }
                left -= (long long)chunk;
            }
        }
        if (fd >= 0) lb_close(fd);
        if (remove_after && lb_unlink(path) != 0) rc = 1;
    }
    return rc;
}
