#include "internal.h"
#include "fsutil.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int lb_applet_rm(lb_ctx_t *ctx, int argc, char **argv) {
    lb_getopt_t g;
    int opt, recursive = 0, force = 0, dirs = 0, interactive = 0, verbose = 0, i, rc = 0;
    lb_getopt_init(&g, argc, argv, "rfRdiv");
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'r' || opt == 'R') recursive = 1;
        else if (opt == 'f') force = 1;
        else if (opt == 'd') dirs = 1;
        else if (opt == 'i') interactive = 1;
        else if (opt == 'v') verbose = 1;
        else {
            lb_puts_fd(ctx->fd_err, "rm: invalid option\n");
            return 1;
        }
    }
    if (g.optind >= argc) {
        if (force) return 0;
        lb_puts_fd(ctx->fd_err, "rm: missing operand\n");
        return 1;
    }
    for (i = g.optind; i < argc; i++) {
        char path[LB_PATH_MAX];
        if (interactive && !force && lb_isatty(ctx->fd_in)) {
            char ans[16];
            int n;
            char ask[LB_PATH_MAX + 32];
            snprintf(ask, sizeof(ask), "rm: remove '%s'? ", argv[i]);
            lb_puts_fd(ctx->fd_err, ask);
            n = lb_read(ctx->fd_in, ans, sizeof(ans) - 1);
            if (n <= 0 || (ans[0] != 'y' && ans[0] != 'Y')) continue;
        }
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0 ||
            lb_fs_remove_path_dir(path, recursive, force, dirs) != 0) {
            char line[LB_PATH_MAX + 64];
            snprintf(line, sizeof(line), "rm: %s: %s\n", argv[i], lb_last_error());
            lb_puts_fd(ctx->fd_err, line);
            rc = 1;
        } else if (verbose) {
            char line[LB_PATH_MAX + 16];
            snprintf(line, sizeof(line), "removed '%s'\n", argv[i]);
            lb_puts_fd(ctx->fd_out, line);
        }
    }
    return rc;
}
