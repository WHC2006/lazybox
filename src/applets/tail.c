#include "internal.h"
#include "textio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char **lines;
    int n;
    int cap;
    int limit;     /* >0 last N lines; 0 none; <0 from-mode */
    int from_line; /* from-mode: first line to print (1-based) */
} tail_state_t;

static int tail_collect(lb_ctx_t *ctx, const char *line, int lineno, void *ud) {
    tail_state_t *st = ud;
    char *copy;
    (void)ctx;
    (void)lineno;
    if (st->limit == 0) return 0; /* tail -n 0 */
    if (st->limit < 0) {
        /* from-mode: keep every line, print from st->from_line */
        if (lineno < st->from_line) return 0;
    }
    copy = malloc(strlen(line) + 1);
    if (!copy) return 1;
    strcpy(copy, line);
    if (st->limit < 0 || st->n < st->limit) {
        if (st->n == st->cap) {
            int nc = st->cap ? st->cap * 2 : 16;
            char **nl = realloc(st->lines, (size_t)nc * sizeof(char *));
            if (!nl) {
                free(copy);
                return 1;
            }
            st->lines = nl;
            st->cap = nc;
        }
        st->lines[st->n++] = copy;
    } else {
        free(st->lines[0]);
        memmove(st->lines, st->lines + 1, (size_t)(st->n - 1) * sizeof(char *));
        st->lines[st->n - 1] = copy;
    }
    return 0;
}

static int tail_run(lb_ctx_t *ctx, int fd, void *ud) {
    tail_state_t *st = ud;
    int i, rc;
    st->n = 0;
    rc = lb_read_lines(fd, tail_collect, ctx, st);
    for (i = 0; i < st->n; i++) {
        lb_puts_fd(ctx->fd_out, st->lines[i]);
        lb_puts_fd(ctx->fd_out, "\n");
        free(st->lines[i]);
    }
    st->n = 0;
    return rc;
}

static void tail_init(tail_state_t *st, int n) {
    memset(st, 0, sizeof(*st));
    if (lb_ht_from) {
        st->limit = -1;
        st->from_line = n > 0 ? n : 1;
    } else {
        st->limit = n;
    }
}

int lb_applet_tail(lb_ctx_t *ctx, int argc, char **argv) {
    lb_getopt_t g;
    int n, optind, rc;
    tail_state_t st;
    if (lb_ht_parse_n(&g, argc, argv, "n:c:qvf", &n, &optind) != 0) {
        lb_puts_fd(ctx->fd_err, "tail: invalid option\n");
        return 1;
    }
    if (optind < argc) {
        int fi, files = argc - optind, rc = 0;
        for (fi = optind; fi < argc; fi++) {
            char path[LB_PATH_MAX];
            int fd;
            tail_state_t one;
            lb_ht_header(ctx, argv[fi], files, fi != optind);
            if (lb_path_resolve(ctx, argv[fi], path, sizeof(path)) != 0) {
                rc = 1;
                continue;
            }
            fd = lb_open(path, LB_O_RDONLY, 0);
            if (fd < 0) {
                char msg[LB_PATH_MAX + 64];
                snprintf(msg, sizeof(msg), "tail: cannot open '%s' for reading: %s\n",
                         argv[fi], lb_last_error());
                lb_puts_fd(ctx->fd_err, msg);
                rc = 1;
                continue;
            }
            tail_init(&one, n);
            if (lb_ht_bytes >= 0 && !lb_ht_follow) {
                /* byte mode: delegate this single file to the shared copier */
                char *sub[2];
                sub[0] = argv[0];
                sub[1] = argv[fi];
                if (lb_ht_copy_bytes(ctx, 2, sub, 1, lb_ht_bytes, 1) != 0) rc = 1;
                lb_close(fd);
                continue;
            }
            if (tail_run(ctx, fd, &one) != 0) rc = 1;
            free(one.lines);
            if (lb_ht_follow) {
                char buf[4096];
                for (;;) {
                    int r = lb_read(fd, buf, sizeof(buf));
                    if (r <= 0) break;
                    lb_write_all(ctx->fd_out, buf, (size_t)r);
                }
            }
            lb_close(fd);
        }
        return rc;
    }
    if (lb_ht_follow) {
        tail_state_t one;
        char buf[4096];
        tail_init(&one, n);
        tail_run(ctx, ctx->fd_in, &one);
        free(one.lines);
        for (;;) {
            int r = lb_read(ctx->fd_in, buf, sizeof(buf));
            if (r <= 0) break;
            lb_write_all(ctx->fd_out, buf, (size_t)r);
        }
        return 0;
    }
    if (lb_ht_bytes >= 0) return lb_ht_copy_bytes(ctx, argc, argv, optind, lb_ht_bytes, 1);
    tail_init(&st, n);
    rc = lb_foreach_input(ctx, argc, argv, optind, NULL, &st, tail_run);
    free(st.lines);
    return rc;
}
