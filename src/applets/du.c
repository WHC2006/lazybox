#include "internal.h"
#include "cmdutil.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static unsigned long du_walk(const char *path) {
    lb_stat_t st;
    unsigned long total = 0;
    if (lb_lstat(path, &st) != 0) return 0;
    total += (unsigned long)((st.size + 1023) / 1024);
    if (st.is_dir && !st.is_lnk) {
        lb_dir_t *dir = lb_opendir(path);
        lb_dirent_t ent;
        if (!dir) return total;
        while (lb_readdir(dir, &ent) == 1) {
            char child[LB_PATH_MAX];
            if (lb_path_join(path, ent.name, child, sizeof(child)) != 0) continue;
            total += du_walk(child);
        }
        lb_closedir(dir);
    }
    return total;
}

static int du_mib;

static void du_print(lb_ctx_t *ctx, unsigned long n, const char *name, int human) {
    char line[LB_PATH_MAX + 48];
    if (du_mib) n = (n + 1023) / 1024;
    if (human) {
        if (n >= 1024UL * 1024UL) snprintf(line, sizeof(line), "%.1fG\t%s\n", (double)n / (1024.0 * 1024.0), name);
        else if (n >= 1024UL) snprintf(line, sizeof(line), "%.1fM\t%s\n", (double)n / 1024.0, name);
        else snprintf(line, sizeof(line), "%lu\t%s\n", n, name);
    } else {
        snprintf(line, sizeof(line), "%lu\t%s\n", n, name);
    }
    lb_puts_fd(ctx->fd_out, line);
}

static void du_files(lb_ctx_t *ctx, const char *path, const char *shown, int human) {
    lb_stat_t st;
    lb_dir_t *dir;
    lb_dirent_t ent;
    if (lb_lstat(path, &st) != 0) return;
    if (!st.is_dir || st.is_lnk) {
        du_print(ctx, (unsigned long)st.size, shown, human);
        return;
    }
    dir = lb_opendir(path);
    if (!dir) return;
    while (lb_readdir(dir, &ent) == 1) {
        char child[LB_PATH_MAX];
        char shown_child[LB_PATH_MAX];
        if (lb_path_join(path, ent.name, child, sizeof(child)) != 0) continue;
        snprintf(shown_child, sizeof(shown_child), "%s/%s", shown, ent.name);
        du_files(ctx, child, shown_child, human);
    }
    lb_closedir(dir);
    du_print(ctx, du_walk(path), shown, human);
}

int lb_applet_du(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0, human = 0, summary = 0, all = 0, grand = 0;
    int paths = 0;
    unsigned long total = 0;
    du_mib = 0;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] != '-' || !argv[i][1]) {
            paths++;
            continue;
        }
        if (strchr(argv[i], 'h')) human = 1;
        if (strchr(argv[i], 's')) summary = 1;
        if (strchr(argv[i], 'a')) all = 1;
        if (strchr(argv[i], 'm')) du_mib = 1;
        if (strchr(argv[i], 'k')) du_mib = 0;
        if (strchr(argv[i], 'c')) grand = 1;
    }
    (void)summary;
    if (paths == 0) {
        char path[LB_PATH_MAX];
        unsigned long n;
        if (lb_path_resolve(ctx, ".", path, sizeof(path)) != 0) return 1;
        n = du_walk(path);
        if (all) du_files(ctx, path, ".", human);
        else du_print(ctx, n, ".", human);
        if (grand) du_print(ctx, n, "total", human);
        return 0;
    }
    for (i = 1; i < argc; i++) {
        char path[LB_PATH_MAX];
        unsigned long n;
        if (argv[i][0] == '-' && argv[i][1]) continue;
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) {
            rc = 1;
            continue;
        }
        n = du_walk(path);
        total += n;
        if (all) du_files(ctx, path, argv[i], human);
        else du_print(ctx, n, argv[i], human);
    }
    if (grand) du_print(ctx, total, "total", human);
    return rc;
}
