#include "internal.h"
#include "cmdutil.h"
#include "fsutil.h"
#include "packio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static int tree_all;

static int tree_level;

static void tree_walk(lb_ctx_t *ctx, const char *fs, const char *shown, int depth) {
    lb_dir_t *dir;
    lb_dirent_t ent;
    char line[LB_PATH_MAX + 8];
    int i;
    for (i = 0; i < depth; i++) lb_puts_fd(ctx->fd_out, "  ");
    snprintf(line, sizeof(line), "%s\n", shown);
    lb_puts_fd(ctx->fd_out, line);
    if (tree_level > 0 && depth + 1 >= tree_level) return;
    dir = lb_opendir(fs);
    if (!dir) return;
    while (lb_readdir(dir, &ent) == 1) {
        char child[LB_PATH_MAX];
        lb_stat_t st;
        if (!tree_all && ent.name[0] == '.') continue;
        if (lb_path_join(fs, ent.name, child, sizeof(child)) != 0) continue;
        if (lb_lstat(child, &st) != 0) continue;
        if (st.is_dir && !st.is_lnk) tree_walk(ctx, child, ent.name, depth + 1);
        else {
            for (i = 0; i < depth + 1; i++) lb_puts_fd(ctx->fd_out, "  ");
            lb_puts_fd(ctx->fd_out, ent.name);
            lb_puts_fd(ctx->fd_out, "\n");
        }
    }
    lb_closedir(dir);
}

int lb_applet_tree(lb_ctx_t *ctx, int argc, char **argv) {
    const char *name = ".";
    char path[LB_PATH_MAX];
    lb_stat_t st;
    int i;
    tree_all = 0;
    tree_level = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-a") == 0) tree_all = 1;
        else if (strcmp(argv[i], "-L") == 0 && i + 1 < argc) tree_level = atoi(argv[++i]);
        else name = argv[i];
    }
    if (lb_path_resolve(ctx, name, path, sizeof(path)) != 0) return 1;
    if (lb_stat(path, &st) != 0) return lb_fail_cmd(ctx, "tree");
    if (st.is_dir) tree_walk(ctx, path, name, 0);
    else {
        lb_puts_fd(ctx->fd_out, name);
        lb_puts_fd(ctx->fd_out, "\n");
    }
    return 0;
}
