#include "internal.h"
#include "fsutil.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int copy_then_remove(const char *src, const char *dst) {
    if (lb_fs_copy_path(src, dst, 1) != 0) return -1;
    return lb_fs_remove_path_dir(src, 1, 0, 0);
}

int lb_applet_mv(lb_ctx_t *ctx, int argc, char **argv) {
    lb_getopt_t g;
    int opt, i, rc = 0, nsrc, noclobber = 0, verbose = 0, no_target_dir = 0;
    char dest[LB_PATH_MAX];
    lb_stat_t ds;
    int dest_dir = 0;
    lb_getopt_init(&g, argc, argv, "fnvT");
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'f') continue;
        else if (opt == 'n') noclobber = 1;
        else if (opt == 'v') verbose = 1;
        else if (opt == 'T') no_target_dir = 1;
        else {
            lb_puts_fd(ctx->fd_err, "mv: invalid option\n");
            return 1;
        }
    }
    nsrc = argc - g.optind;
    if (nsrc < 2) {
        lb_puts_fd(ctx->fd_err, "mv: missing operand\n");
        return 1;
    }
    if (lb_path_resolve(ctx, argv[argc - 1], dest, sizeof(dest)) != 0) return 1;
    if (!no_target_dir && lb_stat(dest, &ds) == 0 && ds.is_dir) dest_dir = 1;
    if (nsrc > 2 && !dest_dir) {
        lb_puts_fd(ctx->fd_err, "mv: destination is not a directory\n");
        return 1;
    }
    for (i = g.optind; i < argc - 1; i++) {
        char src[LB_PATH_MAX], target[LB_PATH_MAX];
        lb_stat_t exists;
        if (lb_path_resolve(ctx, argv[i], src, sizeof(src)) != 0 ||
            lb_fs_dest_for(src, dest, dest_dir, target, sizeof(target)) != 0) {
            rc = 1;
            continue;
        }
        if (noclobber && lb_lstat(target, &exists) == 0) continue;
        if (lb_rename(src, target) != 0 && copy_then_remove(src, target) != 0) {
            char line[LB_PATH_MAX + 64];
            snprintf(line, sizeof(line), "mv: %s: %s\n", argv[i], lb_last_error());
            lb_puts_fd(ctx->fd_err, line);
            rc = 1;
        } else if (verbose) {
            char line[LB_PATH_MAX * 2 + 16];
            snprintf(line, sizeof(line), "renamed '%s' -> '%s'\n", argv[i], target);
            lb_puts_fd(ctx->fd_out, line);
        }
    }
    return rc;
}
