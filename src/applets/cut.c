#include "internal.h"
#include "textio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int field_wanted(const char *list, int idx) {
    const char *p = list;
    while (*p) {
        int lo, hi;
        char *end;
        if (*p == '-') { /* -M : 1..M */
            lo = 1;
            hi = (int)strtol(p + 1, &end, 10);
            p = end;
        } else {
            lo = (int)strtol(p, &end, 10);
            p = end;
            if (*p == '-') { /* N-M or N- */
                p++;
                if (*p >= '0' && *p <= '9') {
                    hi = (int)strtol(p, &end, 10);
                    p = end;
                } else {
                    hi = 1 << 30;
                }
            } else {
                hi = lo;
            }
        }
        if (idx >= lo && idx <= hi) return 1;
        while (*p && *p != ',') p++;
        if (*p == ',') p++;
    }
    return 0;
}

typedef struct {
    char delim;
    const char *fields;
    const char *chars;
    int skip;
} cut_state_t;

static int cut_line(lb_ctx_t *ctx, const char *line, int lineno, void *ud) {
    cut_state_t *st = ud;
    int first = 1;
    (void)lineno;
    if (st->skip && st->fields && !strchr(line, st->delim)) return 0;
    if (st->chars) {
        int i;
        for (i = 0; line[i]; i++) {
            if (field_wanted(st->chars, i + 1)) lb_write_all(ctx->fd_out, line + i, 1);
        }
        return lb_puts_fd(ctx->fd_out, "\n") == 0 ? 0 : 1;
    }
    {
        int idx = 1;
        const char *p = line;
        while (*p) {
            const char *start = p;
            while (*p && *p != st->delim) p++;
            if (field_wanted(st->fields, idx)) {
                if (!first) lb_write_all(ctx->fd_out, &st->delim, 1);
                lb_write_all(ctx->fd_out, start, (size_t)(p - start));
                first = 0;
            }
            idx++;
            if (*p == st->delim) p++;
        }
    }
    return lb_puts_fd(ctx->fd_out, "\n") == 0 ? 0 : 1;
}

int lb_applet_cut(lb_ctx_t *ctx, int argc, char **argv) {
    lb_getopt_t g;
    int opt;
    cut_state_t st;
    memset(&st, 0, sizeof(st));
    st.delim = '\t';
    lb_getopt_init(&g, argc, argv, "d:f:c:sb:");
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'd') st.delim = g.optarg[0];
        else if (opt == 'f') st.fields = g.optarg;
        else if (opt == 'c' || opt == 'b') st.chars = g.optarg;
        else if (opt == 's') st.skip = 1;
        else {
            lb_puts_fd(ctx->fd_err, "cut: invalid option\n");
            return 1;
        }
    }
    if (!st.fields && !st.chars) {
        lb_puts_fd(ctx->fd_err, "cut: missing list\n");
        return 1;
    }
    return lb_foreach_input(ctx, argc, argv, g.optind, cut_line, &st, NULL);
}
