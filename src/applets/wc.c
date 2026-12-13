#include "internal.h"
#include "textio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int lines, words, bytes;
    int show_l, show_w, show_c, show_L;
    int max_len, cur_len, t_max;
    const char *name;
    long t_lines, t_words, t_bytes;
    int files;
} wc_state_t;

static int wc_count_fd(lb_ctx_t *ctx, int fd, void *ud) {
    wc_state_t *st = ud;
    char buf[4096];
    int in_word = 0;
    st->lines = st->words = st->bytes = 0;
    st->max_len = st->cur_len = 0;
    for (;;) {
        int r = lb_read(fd, buf, sizeof(buf));
        int i;
        if (r < 0) return 1;
        if (r == 0) break;
        st->bytes += r;
        for (i = 0; i < r; i++) {
            unsigned char c = (unsigned char)buf[i];
            if (c == '\n') {
                st->lines++;
                if (st->cur_len > st->max_len) st->max_len = st->cur_len;
                st->cur_len = 0;
            } else {
                st->cur_len++;
            }
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') in_word = 0;
            else if (!in_word) {
                in_word = 1;
                st->words++;
            }
        }
    }
    if (st->cur_len > st->max_len) st->max_len = st->cur_len;
    if (st->max_len > st->t_max) st->t_max = st->max_len;
    st->t_lines += st->lines;
    st->t_words += st->words;
    st->t_bytes += st->bytes;
    {
        char out[128];
        int n = 0;
        out[0] = 0;
        if (st->show_l) n += snprintf(out + n, sizeof(out) - (size_t)n, "%s%d", n ? " " : "", st->lines);
        if (st->show_w) n += snprintf(out + n, sizeof(out) - (size_t)n, "%s%d", n ? " " : "", st->words);
        if (st->show_c) n += snprintf(out + n, sizeof(out) - (size_t)n, "%s%d", n ? " " : "", st->bytes);
        if (st->show_L) n += snprintf(out + n, sizeof(out) - (size_t)n, "%s%d", n ? " " : "", st->max_len);
        (void)ctx;
        lb_puts_fd(ctx->fd_out, out);
        if (st->name) {
            lb_puts_fd(ctx->fd_out, " ");
            lb_puts_fd(ctx->fd_out, st->name);
        }
        lb_puts_fd(ctx->fd_out, "\n");
    }
    return 0;
}

int lb_applet_wc(lb_ctx_t *ctx, int argc, char **argv) {
    lb_getopt_t g;
    int opt, i, rc = 0;
    wc_state_t st;
    memset(&st, 0, sizeof(st));
    lb_getopt_init(&g, argc, argv, "lwcmL");
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'l') st.show_l = 1;
        else if (opt == 'w') st.show_w = 1;
        else if (opt == 'c' || opt == 'm') st.show_c = 1;
        else if (opt == 'L') st.show_L = 1;
        else {
            lb_puts_fd(ctx->fd_err, "wc: invalid option\n");
            return 1;
        }
    }
    if (!st.show_l && !st.show_w && !st.show_c && !st.show_L) st.show_l = st.show_w = st.show_c = 1;
    if (g.optind >= argc) {
        st.name = NULL;
        return wc_count_fd(ctx, ctx->fd_in, &st);
    }
    st.files = argc - g.optind;
    for (i = g.optind; i < argc; i++) {
        char path[LB_PATH_MAX];
        int fd;
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) {
            rc = 1;
            continue;
        }
        fd = lb_open(path, LB_O_RDONLY, 0);
        if (fd < 0) {
            lb_puts_fd(ctx->fd_err, "wc: cannot open\n");
            rc = 1;
            continue;
        }
        st.name = argv[i];
        if (wc_count_fd(ctx, fd, &st) != 0) rc = 1;
        lb_close(fd);
    }
    return rc;
}
