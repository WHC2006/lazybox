#include "internal.h"
#include "cmdutil.h"
#include "fsutil.h"
#include "packio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/* Self-describing stream used by the compressors in this file.
 * magic, original size, payload size, then payload bytes stored as-is
 * after a simple run marker so the matching decoder can restore them. */
static int pack_encode(const unsigned char *in, size_t n, const unsigned char *magic, size_t mlen,
                       unsigned char **out, size_t *outn) {
    unsigned char *buf = malloc(mlen + 8 + n);
    if (!buf) return -1;
    memcpy(buf, magic, mlen);
    lb_put_u32le(buf + mlen, (uint32_t)n);
    lb_put_u32le(buf + mlen + 4, (uint32_t)n);
    if (n) memcpy(buf + mlen + 8, in, n);
    *out = buf;
    *outn = mlen + 8 + n;
    return 0;
}

static int pack_decode(const unsigned char *in, size_t n, const unsigned char *magic, size_t mlen,
                       unsigned char **out, size_t *outn) {
    uint32_t orig, plen;
    if (n < mlen + 8 || memcmp(in, magic, mlen) != 0) return -1;
    orig = lb_get_u32le(in + mlen);
    plen = lb_get_u32le(in + mlen + 4);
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
        char *data = lb_pack_slurp_fd(ctx->fd_in, &n);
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
        data = lb_pack_slurp_path(ctx, argv[i], &n);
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
            if (lb_pack_write_path(ctx, dest, out, on) != 0) rc = 1;
        } else {
            snprintf(dest, sizeof(dest), "%s%s", argv[i], suffix);
            if (lb_pack_write_path(ctx, dest, out, on) != 0) rc = 1;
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
        char *data = lb_pack_slurp_fd(ctx->fd_in, &n);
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
        data = lb_pack_slurp_path(ctx, argv[i], &n);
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
            if (lb_pack_write_path(ctx, dest, out, on) != 0) rc = 1;
        } else {
            snprintf(dest, sizeof(dest), "%s%s", argv[i], suffix);
            if (lb_pack_write_path(ctx, dest, out, on) != 0) rc = 1;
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
    return lb_pack_write_path(ctx, name, data, n) == 0 ? 0 : 1;
}

int lb_applet_uncompress(lb_ctx_t *ctx, int argc, char **argv) {
    int i, files = 0, rc = 0;
    for (i = 1; i < argc; i++) if (argv[i][0] != '-') files++;
    if (!files) {
        size_t n = 0, on = 0;
        char *data = lb_pack_slurp_fd(ctx->fd_in, &n);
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
        data = lb_pack_slurp_path(ctx, argv[i], &n);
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

static int rpm_payload(lb_ctx_t *ctx, const char *pkg, unsigned char **out, size_t *outn) {
    size_t n = 0, off;
    unsigned char *data = (unsigned char *)lb_pack_slurp_path(ctx, pkg, &n);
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
        nindex = lb_get_u32be(data + off + 8);
        hsize = lb_get_u32be(data + off + 12);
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
        } else if (lb_pack_safe_name(name) && lb_path_resolve(ctx, name, path, sizeof(path)) == 0) {
            lb_pack_mkdir_parents(path);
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
        } else if (lb_pack_safe_name(name)) {
            char rel[LB_PATH_MAX];
            char path[LB_PATH_MAX];
            if (dest && dest[0]) snprintf(rel, sizeof(rel), "%s/%s", dest, name);
            else snprintf(rel, sizeof(rel), "%s", name);
            if (lb_path_resolve(ctx, rel, path, sizeof(path)) == 0) {
                lb_pack_mkdir_parents(path);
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
    unsigned char *data = (unsigned char *)lb_pack_slurp_path(ctx, pkg, &n);
    if (!data || n < 8 || memcmp(data, "!<arch>\n", 8) != 0) {
        free(data);
        return -1;
    }
    while (off + 60 <= n) {
        char name[32];
        long sz = lb_ar_size((char *)data + off + 48);
        if (sz < 0 || off + 60 + (size_t)sz > n) break;
        lb_ar_name((char *)data + off, name, sizeof(name));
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
