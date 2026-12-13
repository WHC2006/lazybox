#include "internal.h"
#include "fsutil.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int lb_applet_cp(lb_ctx_t *ctx, int argc, char **argv) {
    lb_getopt_t g;
    int opt, recursive = 0, i, rc = 0, nsrc, no_target_dir = 0;
    char dest[LB_PATH_MAX];
    lb_stat_t ds;
    int dest_dir = 0;
    lb_fs_cp_preserve = lb_fs_cp_noclobber = lb_fs_cp_verbose = lb_fs_cp_follow = lb_fs_cp_links = 0;
    lb_getopt_init(&g, argc, argv, "rRfanpvLPT");
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'r' || opt == 'R' || opt == 'a') {
            recursive = 1;
            if (opt == 'a') lb_fs_cp_preserve = 1;
        } else if (opt == 'f') continue;
        else if (opt == 'p') lb_fs_cp_preserve = 1;
        else if (opt == 'n') lb_fs_cp_noclobber = 1;
        else if (opt == 'v') lb_fs_cp_verbose = 1;
        else if (opt == 'L') lb_fs_cp_follow = 1;
        else if (opt == 'P') lb_fs_cp_links = 1;
        else if (opt == 'T') no_target_dir = 1;
        else {
            lb_puts_fd(ctx->fd_err, "cp: invalid option\n");
            return 1;
        }
    }
    if (recursive) {
        /* -a also preserves mode and times */
    }
    nsrc = argc - g.optind;
    if (nsrc < 2) {
        lb_puts_fd(ctx->fd_err, "cp: missing operand\n");
        return 1;
    }
    if (lb_path_resolve(ctx, argv[argc - 1], dest, sizeof(dest)) != 0) return 1;
    if (!no_target_dir && lb_stat(dest, &ds) == 0 && ds.is_dir) dest_dir = 1;
    if (nsrc > 2 && !dest_dir) {
        lb_puts_fd(ctx->fd_err, "cp: destination is not a directory\n");
        return 1;
    }
    for (i = g.optind; i < argc - 1; i++) {
        char src[LB_PATH_MAX], target[LB_PATH_MAX];
        if (lb_path_resolve(ctx, argv[i], src, sizeof(src)) != 0 ||
            lb_fs_dest_for(src, dest, dest_dir, target, sizeof(target)) != 0 ||
            lb_fs_copy_path(src, target, recursive) != 0) {
            char line[LB_PATH_MAX + 64];
            snprintf(line, sizeof(line), "cp: %s: %s\n", argv[i], lb_last_error());
            lb_puts_fd(ctx->fd_err, line);
            rc = 1;
        } else if (lb_fs_cp_verbose) {
            char line[LB_PATH_MAX * 2 + 8];
            snprintf(line, sizeof(line), "'%s' -> '%s'\n", argv[i], target);
            lb_puts_fd(ctx->fd_out, line);
        }
    }
    return rc;
}
