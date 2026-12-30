#include "internal.h"
#include "textio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int limit;
    int stop;
} head_state_t;

static int head_line(lb_ctx_t *ctx, const char *line, int lineno, void *ud) {
    head_state_t *st = ud;
    if (lineno > st->limit) {
        st->stop = 1;
        return 0;
    }
    if (lb_puts_fd(ctx->fd_out, line) != 0) return 1;
    return lb_puts_fd(ctx->fd_out, "\n") == 0 ? 0 : 1;
}

static int head_neg_run(lb_ctx_t *ctx, int fd, int drop) {
    lb_lines_t ls;
    int i, upto;
    memset(&ls, 0, sizeof(ls));
    if (lb_read_lines(fd, lb_collect_line, ctx, &ls) != 0) {
        for (i = 0; i < ls.n; i++) free(ls.lines[i]);
        free(ls.lines);
        return 1;
    }
    upto = ls.n - drop;
    if (upto < 0) upto = 0;
    for (i = 0; i < upto; i++) {
        lb_puts_fd(ctx->fd_out, ls.lines[i]);
        lb_puts_fd(ctx->fd_out, "\n");
    }
    for (i = 0; i < ls.n; i++) free(ls.lines[i]);
    free(ls.lines);
    return 0;
}

int lb_applet_head(lb_ctx_t *ctx, int argc, char **argv) {
    lb_getopt_t g;
    int n, optind;
    head_state_t st;
    if (lb_ht_parse_n(&g, argc, argv, "n:c:qv", &n, &optind) != 0) {
        lb_puts_fd(ctx->fd_err, "head: invalid option\n");
        return 1;
    }
    if (optind < argc) {
        int fi, files = argc - optind, rc = 0;
        for (fi = optind; fi < argc; fi++) {
            char path[LB_PATH_MAX];
            int fd;
            head_state_t one;
            lb_ht_header(ctx, argv[fi], files, fi != optind);
            if (lb_path_resolve(ctx, argv[fi], path, sizeof(path)) != 0) {
                rc = 1;
                continue;
            }
            fd = lb_open(path, LB_O_RDONLY, 0);
            if (fd < 0) {
                char msg[LB_PATH_MAX + 64];
                snprintf(msg, sizeof(msg), "head: cannot open '%s' for reading: %s\n",
                         argv[fi], lb_last_error());
                lb_puts_fd(ctx->fd_err, msg);
                rc = 1;
                continue;
            }
            if (lb_ht_bytes >= 0 && lb_ht_neg) {
                char *sub[2];
                sub[0] = argv[0];
                sub[1] = argv[fi];
                if (lb_ht_copy_bytes(ctx, 2, sub, 1, lb_ht_bytes, 0) != 0) rc = 1;
            } else if (lb_ht_bytes >= 0) {
                char buf[4096];
                int left = lb_ht_bytes;
                while (left > 0) {
                    int want = left > (int)sizeof(buf) ? (int)sizeof(buf) : left;
                    int r = lb_read(fd, buf, (size_t)want);
                    if (r <= 0) break;
                    lb_write_all(ctx->fd_out, buf, (size_t)r);
                    left -= r;
                }
            } else if (lb_ht_neg) {
                if (head_neg_run(ctx, fd, n) != 0) rc = 1;
            } else {
                one.limit = n;
                one.stop = 0;
                lb_read_lines(fd, head_line, ctx, &one);
            }
            lb_close(fd);
        }
        return rc;
    }
    if (lb_ht_bytes >= 0) return lb_ht_copy_bytes(ctx, argc, argv, optind, lb_ht_bytes, 0);
    if (lb_ht_neg) return head_neg_run(ctx, ctx->fd_in, n);
    st.limit = n;
    st.stop = 0;
    return lb_foreach_input(ctx, argc, argv, optind, head_line, &st, NULL);
}
