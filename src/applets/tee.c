#include "internal.h"
#include "textio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* tee [-a] [file...] — copy stdin to stdout and to every file. */
int lb_applet_tee(lb_ctx_t *ctx, int argc, char **argv) {
    int append = 0, i, rc = 0;
    int fds[16], nf = 0;
    char buf[32768];
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-a") == 0) { append = 1; continue; }
        if (nf >= (int)(sizeof(fds) / sizeof(fds[0]))) break;
        {
            char path[LB_PATH_MAX];
            if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) {
                lb_puts_fd(ctx->fd_err, "tee: cannot open ");
                lb_puts_fd(ctx->fd_err, argv[i]);
                lb_puts_fd(ctx->fd_err, "\n");
                rc = 1;
                continue;
            }
            fds[nf] = lb_open(path, LB_O_WRONLY | LB_O_CREAT | (append ? LB_O_APPEND : LB_O_TRUNC), 0666);
            if (fds[nf] < 0) {
                lb_puts_fd(ctx->fd_err, "tee: cannot open ");
                lb_puts_fd(ctx->fd_err, argv[i]);
                lb_puts_fd(ctx->fd_err, "\n");
                rc = 1;
                continue;
            }
        }
        nf++;
    }
    for (;;) {
        int r = lb_read(ctx->fd_in, buf, sizeof(buf));
        if (r < 0) { rc = 1; break; }
        if (r == 0) break;
        if (lb_write_all(ctx->fd_out, buf, (size_t)r) != 0) { rc = 1; break; }
        for (i = 0; i < nf; i++)
            if (lb_write_all(fds[i], buf, (size_t)r) != 0) rc = 1;
    }
    for (i = 0; i < nf; i++) lb_close(fds[i]);
    return rc;
}
