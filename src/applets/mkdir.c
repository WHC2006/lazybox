#include "internal.h"
#include "fsutil.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int mkdir_one(const char *path, int parents) {
    lb_stat_t st;
    if (lb_stat(path, &st) == 0) return st.is_dir ? 0 : -1;
    if (parents) {
        char parent[LB_PATH_MAX];
        size_t n = strlen(path);
        size_t i;
        if (n + 1 > sizeof(parent)) return -1;
        memcpy(parent, path, n + 1);
        while (n > 1 && (parent[n - 1] == '/' || parent[n - 1] == '\\')) parent[--n] = 0;
        i = n;
        while (i > 0 && parent[i - 1] != '/' && parent[i - 1] != '\\') i--;
        if (i > 1) {
            parent[i - 1] = 0;
            if (parent[0] && mkdir_one(parent, 1) != 0) return -1;
        }
        if (lb_stat(path, &st) == 0) return st.is_dir ? 0 : -1;
    }
    return lb_mkdir(path);
}

int lb_applet_mkdir(lb_ctx_t *ctx, int argc, char **argv) {
    lb_getopt_t g;
    int opt, parents = 0, verbose = 0, mode = -1, i, rc = 0;
    lb_getopt_init(&g, argc, argv, "pm:v");
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'p') parents = 1;
        else if (opt == 'v') verbose = 1;
        else if (opt == 'm') mode = (int)strtol(g.optarg ? g.optarg : "755", NULL, 8);
        else {
            lb_puts_fd(ctx->fd_err, "mkdir: invalid option\n");
            return 1;
        }
    }
    if (g.optind >= argc) {
        lb_puts_fd(ctx->fd_err, "mkdir: missing operand\n");
        return 1;
    }
    for (i = g.optind; i < argc; i++) {
        char path[LB_PATH_MAX];
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0 || mkdir_one(path, parents) != 0) {
            char line[LB_PATH_MAX + 64];
            snprintf(line, sizeof(line), "mkdir: %s: %s\n", argv[i], lb_last_error());
            lb_puts_fd(ctx->fd_err, line);
            rc = 1;
        } else {
            if (mode >= 0) lb_chmod(path, (unsigned)mode);
            if (verbose) {
                char line[LB_PATH_MAX + 32];
                snprintf(line, sizeof(line), "mkdir: created directory '%s'\n", argv[i]);
                lb_puts_fd(ctx->fd_out, line);
            }
        }
    }
    return rc;
}
