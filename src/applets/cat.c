#include "internal.h"
#include "textio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int copy_fd(lb_ctx_t *ctx, int in) {
    char buf[32768];
    for (;;) {
        int r = lb_read(in, buf, sizeof(buf));
        if (r < 0) return 1;
        if (r == 0) return 0;
        if (lb_write_all(ctx->fd_out, buf, (size_t)r) != 0) return 1;
    }
}

static int cat_number, cat_show_ends, cat_show_tabs, cat_show_nonprint, cat_squeeze;

static int cat_prev_blank;

static int cat_emit(lb_ctx_t *ctx, unsigned char c, int at_eol) {
    char tmp[8];
    if (cat_show_tabs && c == '\t') return lb_puts_fd(ctx->fd_out, "^I");
    if (c == '\n') {
        if (cat_show_ends && lb_puts_fd(ctx->fd_out, "$") != 0) return 1;
        return lb_write_all(ctx->fd_out, "\n", 1);
    }
    if (cat_show_nonprint && c != '\t') {
        if (c < 32) {
            tmp[0] = '^';
            tmp[1] = (char)(c + 64);
            tmp[2] = 0;
            return lb_puts_fd(ctx->fd_out, tmp);
        }
        if (c == 127) return lb_puts_fd(ctx->fd_out, "^?");
        if (c > 127) {
            snprintf(tmp, sizeof(tmp), "M-");
            if (lb_puts_fd(ctx->fd_out, tmp) != 0) return 1;
            c = (unsigned char)(c - 128);
            if (c < 32) {
                tmp[0] = '^';
                tmp[1] = (char)(c + 64);
                tmp[2] = 0;
                return lb_puts_fd(ctx->fd_out, tmp);
            }
        }
    }
    (void)at_eol;
    return lb_write_all(ctx->fd_out, &c, 1) == 0 ? 0 : 1;
}

static int cat_copy(lb_ctx_t *ctx, int in) {
    char buf[4096];
    int at_line = 1;
    int line = 1;
    int blank_run = 0;
    if (!cat_number && !cat_show_ends && !cat_show_tabs && !cat_show_nonprint && !cat_squeeze)
        return copy_fd(ctx, in);
    for (;;) {
        int r = lb_read(in, buf, sizeof(buf));
        int i;
        if (r < 0) return 1;
        if (r == 0) return 0;
        for (i = 0; i < r; i++) {
            unsigned char c = (unsigned char)buf[i];
            if (cat_squeeze && c == '\n' && at_line) {
                blank_run++;
                if (blank_run > 1) continue;
            } else if (c != '\n') {
                blank_run = 0;
            } else {
                blank_run = 0;
            }
            if (cat_number && at_line) {
                char prefix[32];
                snprintf(prefix, sizeof(prefix), "%6d\t", line++);
                if (lb_puts_fd(ctx->fd_out, prefix) != 0) return 1;
            }
            if (cat_emit(ctx, c, c == '\n') != 0) return 1;
            at_line = c == '\n';
        }
    }
}

int lb_applet_cat(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0, start = 1;
    cat_number = cat_show_ends = cat_show_tabs = cat_show_nonprint = cat_squeeze = 0;
    cat_prev_blank = 0;
    while (start < argc && argv[start][0] == '-' && argv[start][1]) {
        const char *o;
        if (strcmp(argv[start], "--") == 0) {
            start++;
            break;
        }
        for (o = argv[start] + 1; *o; o++) {
            if (*o == 'n') cat_number = 1;
            else if (*o == 'E') cat_show_ends = 1;
            else if (*o == 'T') cat_show_tabs = 1;
            else if (*o == 'v') cat_show_nonprint = 1;
            else if (*o == 's') cat_squeeze = 1;
            else if (*o == 'A') {
                cat_show_ends = 1;
                cat_show_tabs = 1;
                cat_show_nonprint = 1;
            } else if (*o == 'e') {
                cat_show_ends = 1;
                cat_show_nonprint = 1;
            } else if (*o == 't') {
                cat_show_tabs = 1;
                cat_show_nonprint = 1;
            } else {
                lb_puts_fd(ctx->fd_err, "cat: invalid option\n");
                return 1;
            }
        }
        start++;
    }
    if (start >= argc) return cat_copy(ctx, ctx->fd_in);
    for (i = start; i < argc; i++) {
        char path[LB_PATH_MAX];
        int fd;
        if (strcmp(argv[i], "-") == 0) {
            if (cat_copy(ctx, ctx->fd_in) != 0) rc = 1;
            continue;
        }
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) {
            rc = 1;
            continue;
        }
        fd = lb_open(path, LB_O_RDONLY, 0);
        if (fd < 0) {
            char line[LB_PATH_MAX + 64];
            snprintf(line, sizeof(line), "cat: %s: %s\n", argv[i], lb_last_error());
            lb_puts_fd(ctx->fd_err, line);
            rc = 1;
            continue;
        }
        if (cat_copy(ctx, fd) != 0) rc = 1;
        lb_close(fd);
    }
    return rc;
}
