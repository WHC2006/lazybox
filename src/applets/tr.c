#include "internal.h"
#include "textio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int append_range(unsigned char *out, int n, unsigned char a, unsigned char b) {
    unsigned char c;
    if (a > b) return n;
    for (c = a; c <= b && n < 512; c++) out[n++] = c;
    return n;
}

static int append_class(unsigned char *out, int n, const char *name) {
    int c;
    if (strcmp(name, "upper") == 0) {
        for (c = 'A'; c <= 'Z' && n < 512; c++) out[n++] = (unsigned char)c;
    } else if (strcmp(name, "lower") == 0) {
        for (c = 'a'; c <= 'z' && n < 512; c++) out[n++] = (unsigned char)c;
    } else if (strcmp(name, "digit") == 0) {
        for (c = '0'; c <= '9' && n < 512; c++) out[n++] = (unsigned char)c;
    } else if (strcmp(name, "space") == 0) {
        const char *s = " \t\n\r\f\v";
        while (*s && n < 512) out[n++] = (unsigned char)*s++;
    } else if (strcmp(name, "alpha") == 0) {
        for (c = 'A'; c <= 'Z' && n < 512; c++) out[n++] = (unsigned char)c;
        for (c = 'a'; c <= 'z' && n < 512; c++) out[n++] = (unsigned char)c;
    } else if (strcmp(name, "alnum") == 0) {
        for (c = '0'; c <= '9' && n < 512; c++) out[n++] = (unsigned char)c;
        for (c = 'A'; c <= 'Z' && n < 512; c++) out[n++] = (unsigned char)c;
        for (c = 'a'; c <= 'z' && n < 512; c++) out[n++] = (unsigned char)c;
    } else {
        return -1;
    }
    return n;
}

static int expand_set(const char *spec, unsigned char *map) {
    size_t i = 0;
    int n = 0;
    unsigned char out[512];
    while (spec[i] && n < 512) {
        if (spec[i] == '[' && spec[i + 1] == ':') {
            char name[32];
            size_t j = 0;
            size_t k = i + 2;
            while (spec[k] && !(spec[k] == ':' && spec[k + 1] == ']') && j + 1 < sizeof(name)) {
                name[j++] = spec[k++];
            }
            name[j] = 0;
            if (spec[k] == ':' && spec[k + 1] == ']') {
                int nn = append_class(out, n, name);
                if (nn < 0) {
                    /* unknown class: treat literally */
                    out[n++] = (unsigned char)spec[i++];
                    continue;
                }
                n = nn;
                i = k + 2;
                continue;
            }
        }
        if (spec[i + 1] == '-' && spec[i + 2]) {
            n = append_range(out, n, (unsigned char)spec[i], (unsigned char)spec[i + 2]);
            i += 3;
        } else {
            out[n++] = (unsigned char)spec[i++];
        }
    }
    for (i = 0; i < (size_t)n; i++) map[i] = out[i];
    return n;
}

int lb_applet_tr(lb_ctx_t *ctx, int argc, char **argv) {
    int del = 0, squeeze = 0, complement = 0;
    int argi = 1;
    unsigned char set1[512], set2[512];
    int n1, n2 = 0;
    unsigned char table[256];
    unsigned char drop[256];
    int i;
    char buf[4096];
    while (argi < argc && argv[argi][0] == '-' && argv[argi][1]) {
        const char *o;
        for (o = argv[argi] + 1; *o; o++) {
            if (*o == 'd') del = 1;
            else if (*o == 's') squeeze = 1;
            else if (*o == 'c' || *o == 'C') complement = 1;
            else {
                lb_puts_fd(ctx->fd_err, "tr: invalid option\n");
                return 1;
            }
        }
        argi++;
    }
    if (argi >= argc) {
        lb_puts_fd(ctx->fd_err, "tr: missing operand\n");
        return 1;
    }
    n1 = expand_set(argv[argi++], set1);
    if (!del) {
        if (argi >= argc) {
            if (!squeeze) {
                lb_puts_fd(ctx->fd_err, "tr: missing operand\n");
                return 1;
            }
            /* tr -s SET: squeeze repeats of SET, no translation */
        } else {
            n2 = expand_set(argv[argi], set2);
        }
    }
    for (i = 0; i < 256; i++) {
        table[i] = (unsigned char)i;
        drop[i] = 0;
    }
    if (del) {
        for (i = 0; i < n1; i++) drop[set1[i]] = 1;
        if (complement) {
            for (i = 0; i < 256; i++) drop[i] = (unsigned char)!drop[i];
        }
    } else {
        unsigned char inset[256];
        memset(inset, 0, sizeof(inset));
        for (i = 0; i < n1; i++) inset[set1[i]] = 1;
        for (i = 0; i < 256; i++) {
            int hit = complement ? !inset[i] : inset[i];
            if (!hit) continue;
            if (n2) table[i] = set2[i < n2 ? i : n2 - 1];
        }
        if (!complement) {
            for (i = 0; i < n1; i++) {
                unsigned char to = n2 ? set2[i < n2 ? i : n2 - 1] : set1[i];
                table[set1[i]] = to;
            }
        }
    }
    {
        int prev = -1;
        unsigned char squeeze_set[256];
        memset(squeeze_set, 0, sizeof(squeeze_set));
        if (squeeze) {
            int nset = del ? n1 : (n2 ? n2 : n1);
            unsigned char *src = del ? set1 : (n2 ? set2 : set1);
            for (i = 0; i < nset; i++) squeeze_set[src[i]] = 1;
            if (complement && del) {
                for (i = 0; i < 256; i++) squeeze_set[i] = (unsigned char)!squeeze_set[i];
            }
        }
        for (;;) {
            int r = lb_read(ctx->fd_in, buf, sizeof(buf));
            int w = 0;
            if (r < 0) return 1;
            if (r == 0) break;
            for (i = 0; i < r; i++) {
                unsigned char c = (unsigned char)buf[i];
                unsigned char outc;
                if (drop[c]) continue;
                outc = table[c];
                if (squeeze && squeeze_set[outc] && prev == outc) continue;
                buf[w++] = (char)outc;
                prev = outc;
            }
            if (w && lb_write_all(ctx->fd_out, buf, (size_t)w) != 0) return 1;
        }
    }
    return 0;
}
