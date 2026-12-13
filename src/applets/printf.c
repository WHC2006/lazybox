#include "internal.h"
#include "textio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* printf: the format is reused while arguments remain, as POSIX says. The
 * conversion spec is handed to snprintf unchanged once its type is known, so
 * flags, width and precision behave the way a script expects. */
static const char *put_escaped(lb_ctx_t *ctx, const char *p) {
    char out[8];
    switch (*p) {
        case 'n': return lb_puts_fd(ctx->fd_out, "\n") == 0 ? p + 1 : NULL;
        case 't': return lb_puts_fd(ctx->fd_out, "\t") == 0 ? p + 1 : NULL;
        case 'r': return lb_puts_fd(ctx->fd_out, "\r") == 0 ? p + 1 : NULL;
        case 'a': return lb_puts_fd(ctx->fd_out, "\a") == 0 ? p + 1 : NULL;
        case 'b': return lb_puts_fd(ctx->fd_out, "\b") == 0 ? p + 1 : NULL;
        case 'f': return lb_puts_fd(ctx->fd_out, "\f") == 0 ? p + 1 : NULL;
        case 'v': return lb_puts_fd(ctx->fd_out, "\v") == 0 ? p + 1 : NULL;
        case '\\': return lb_puts_fd(ctx->fd_out, "\\") == 0 ? p + 1 : NULL;
        case 'c': return NULL; /* \c: stop all output */
        case 'x': {
            unsigned v = 0;
            int n = 0;
            const char *q = p + 1;
            while (n < 2 && ((*q >= '0' && *q <= '9') || (*q >= 'a' && *q <= 'f') ||
                             (*q >= 'A' && *q <= 'F'))) {
                v = v * 16u + (unsigned)(*q <= '9' ? *q - '0' : (*q | 32) - 'a' + 10);
                q++;
                n++;
            }
            if (n == 0) return lb_puts_fd(ctx->fd_out, "x") == 0 ? p + 1 : NULL;
            out[0] = (char)v;
            return lb_write_all(ctx->fd_out, out, 1) == 0 ? q : NULL;
        }
        default:
            if (*p >= '0' && *p <= '7') {
                unsigned v = 0;
                int n = 0;
                const char *q = p;
                while (n < 3 && *q >= '0' && *q <= '7') {
                    v = v * 8u + (unsigned)(*q - '0');
                    q++;
                    n++;
                }
                out[0] = (char)v;
                return lb_write_all(ctx->fd_out, out, 1) == 0 ? q : NULL;
            }
            out[0] = '\\';
            if (lb_write_all(ctx->fd_out, out, 1) != 0) return NULL;
            return p; /* re-dispatch the unknown byte as itself */
    }
}

int lb_applet_printf(lb_ctx_t *ctx, int argc, char **argv) {
    const char *fmt;
    int argi = 2;
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "printf: missing format\n");
        return 1;
    }
    fmt = argv[1];
    for (;;) {
        const char *p = fmt;
        int consumed = 0;
        while (*p) {
            if (*p == '\\') {
                const char *next = put_escaped(ctx, p + 1);
                if (!next) return p[1] == 'c' ? 0 : 1; /* \c stops output */
                p = next;
                continue;
            }
            if (*p != '%') {
                if (lb_write_all(ctx->fd_out, p, 1) != 0) return 1;
                p++;
                continue;
            }
            if (p[1] == '%') {
                if (lb_puts_fd(ctx->fd_out, "%") != 0) return 1;
                p += 2;
                continue;
            }
            {
                char spec[32], buf[512];
                size_t n = 0;
                const char *q = p + 1;
                const char *val;
                char conv;
                spec[n++] = '%';
                while (*q && strchr("-+ #0", *q) && n < sizeof(spec) - 4)
                    spec[n++] = *q++;
                while (*q >= '0' && *q <= '9' && n < sizeof(spec) - 4)
                    spec[n++] = *q++;
                if (*q == '.') {
                    spec[n++] = *q++;
                    while (*q >= '0' && *q <= '9' && n < sizeof(spec) - 4)
                        spec[n++] = *q++;
                }
                conv = *q;
                if (!conv) {
                    lb_puts_fd(ctx->fd_err, "printf: incomplete conversion\n");
                    return 1;
                }
                val = argi < argc ? argv[argi] : NULL;
                if (val) {
                    argi++;
                    consumed = 1;
                }
                if (conv == 'b') {
                    /* bash: the argument carries its own escapes */
                    const char *t = val ? val : "";
                    while (*t) {
                        if (*t == '\\') {
                            const char *next = put_escaped(ctx, t + 1);
                            if (!next) return 0;
                            t = next;
                            continue;
                        }
                        if (lb_write_all(ctx->fd_out, t, 1) != 0) return 1;
                        t++;
                    }
                } else if (conv == 's' || conv == 'c') {
                    if (conv == 's' && n == 1) {
                        /* plain %s: stream full string (no 512-byte snprintf cap) */
                        const char *s = val ? val : "";
                        if (s[0] && lb_write_all(ctx->fd_out, s, strlen(s)) != 0) return 1;
                    } else if (conv == 's') {
                        char *dyn = NULL;
                        size_t need = (val ? strlen(val) : 0) + 64;
                        spec[n++] = 's';
                        spec[n] = 0;
                        dyn = malloc(need);
                        if (!dyn) return 1;
                        snprintf(dyn, need, spec, val ? val : "");
                        if (lb_puts_fd(ctx->fd_out, dyn) != 0) {
                            free(dyn);
                            return 1;
                        }
                        free(dyn);
                    } else {
                        spec[n++] = 'c';
                        spec[n] = 0;
                        snprintf(buf, sizeof(buf), spec, (val && val[0]) ? val[0] : 0);
                        if (lb_puts_fd(ctx->fd_out, buf) != 0) return 1;
                    }
                } else if (strchr("diouxX", conv)) {
                    long long v = val ? strtoll(val, NULL, 0) : 0;
                    spec[n++] = conv;
                    spec[n] = 0;
                    if (conv == 'd' || conv == 'i')
                        snprintf(buf, sizeof(buf), spec, v);
                    else
                        snprintf(buf, sizeof(buf), spec, (unsigned long long)v);
                    if (lb_puts_fd(ctx->fd_out, buf) != 0) return 1;
                } else if (strchr("eEfgG", conv)) {
                    double d = val ? strtod(val, NULL) : 0.0;
                    spec[n++] = conv;
                    spec[n] = 0;
                    snprintf(buf, sizeof(buf), spec, d);
                    if (lb_puts_fd(ctx->fd_out, buf) != 0) return 1;
                } else {
                    /* Not a conversion we know: print it as written. */
                    if (lb_write_all(ctx->fd_out, p, (size_t)(q - p + 1)) != 0)
                        return 1;
                }
                p = q + 1;
            }
        }
        /* POSIX: repeat only while arguments are left AND the pass used one,
         * otherwise "printf 'hi' a" would loop for ever. */
        if (!consumed || argi >= argc) return 0;
    }
}
