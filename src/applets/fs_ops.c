#include "internal.h"

#include "regex.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int cmp_name(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}

static void fmt_mode(const lb_stat_t *st, char out[11]) {
    unsigned m = st->mode;
    out[0] = st->is_lnk ? 'l' : (st->is_dir ? 'd' : '-');
    out[1] = (m & 0400) ? 'r' : '-';
    out[2] = (m & 0200) ? 'w' : '-';
    out[3] = (m & 0100) ? 'x' : '-';
    out[4] = (m & 0040) ? 'r' : '-';
    out[5] = (m & 0020) ? 'w' : '-';
    out[6] = (m & 0010) ? 'x' : '-';
    out[7] = (m & 0004) ? 'r' : '-';
    out[8] = (m & 0002) ? 'w' : '-';
    out[9] = (m & 0001) ? 'x' : '-';
    out[10] = 0;
}

/* Civil date from Unix UTC seconds. */
static void fmt_time(int64_t t, char *out, size_t n) {
    int64_t days, rem, z, era, doe, yoe, y, doy, mp, d, m;
    int hh, mm;
    if (t < 0) t = 0;
    days = t / 86400;
    rem = t % 86400;
    hh = (int)(rem / 3600);
    mm = (int)((rem % 3600) / 60);
    z = days + 719468;
    era = (z >= 0 ? z : z - 146096) / 146097;
    doe = z - era * 146097;
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    y = yoe + era * 400;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp + (mp < 10 ? 3 : -9);
    y += (m <= 2);
    snprintf(out, n, "%04d-%02d-%02d %02d:%02d", (int)y, (int)m, (int)d, hh, mm);
}

static int print_one(lb_ctx_t *ctx, const char *path, const char *name, int longfmt) {
    lb_stat_t st;
    char line[LB_PATH_MAX + 80];
    char mode[11];
    char when[32];
    if (lb_lstat(path, &st) != 0) {
        snprintf(line, sizeof(line), "ls: %s: %s\n", name, lb_last_error());
        lb_puts_fd(ctx->fd_err, line);
        return 1;
    }
    if (!longfmt) {
        snprintf(line, sizeof(line), "%s\n", name);
        return lb_puts_fd(ctx->fd_out, line) == 0 ? 0 : 1;
    }
    fmt_mode(&st, mode);
    fmt_time(st.mtime, when, sizeof(when));
    if (st.is_lnk) {
        char target[LB_PATH_MAX];
        if (lb_readlink(path, target, sizeof(target)) == 0) {
            snprintf(line, sizeof(line), "%s %lld %s %s -> %s\n", mode, (long long)st.size, when, name, target);
            return lb_puts_fd(ctx->fd_out, line) == 0 ? 0 : 1;
        }
    }
    snprintf(line, sizeof(line), "%s %lld %s %s\n", mode, (long long)st.size, when, name);
    return lb_puts_fd(ctx->fd_out, line) == 0 ? 0 : 1;
}

static int list_dir(lb_ctx_t *ctx, const char *path, int longfmt, int all, int recursive, int depth);

static int list_dir(lb_ctx_t *ctx, const char *path, int longfmt, int all, int recursive, int depth) {
    lb_dir_t *dir = lb_opendir(path);
    char **names = NULL;
    int n = 0, cap = 0, i, rc = 0;
    lb_dirent_t ent;
    if (!dir) {
        char line[LB_PATH_MAX + 64];
        snprintf(line, sizeof(line), "ls: %s: %s\n", path, lb_last_error());
        lb_puts_fd(ctx->fd_err, line);
        return 1;
    }
    while (lb_readdir(dir, &ent) == 1) {
        char *copy;
        if (!all && ent.name[0] == '.') continue;
        if (n == cap) {
            int ncap = cap ? cap * 2 : 16;
            char **nn = realloc(names, (size_t)ncap * sizeof(char *));
            if (!nn) {
                rc = 1;
                break;
            }
            names = nn;
            cap = ncap;
        }
        copy = malloc(strlen(ent.name) + 1);
        if (!copy) {
            rc = 1;
            break;
        }
        strcpy(copy, ent.name);
        names[n++] = copy;
    }
    lb_closedir(dir);
    if (names) qsort(names, (size_t)n, sizeof(char *), cmp_name);
    for (i = 0; i < n; i++) {
        char full[LB_PATH_MAX];
        lb_stat_t st;
        if (lb_path_join(path, names[i], full, sizeof(full)) != 0) rc = 1;
        else if (print_one(ctx, full, names[i], longfmt) != 0) rc = 1;
        else if (recursive && depth < 32 && lb_stat(full, &st) == 0 && st.is_dir) {
            lb_puts_fd(ctx->fd_out, "\n");
            lb_puts_fd(ctx->fd_out, full);
            lb_puts_fd(ctx->fd_out, ":\n");
            if (list_dir(ctx, full, longfmt, all, recursive, depth + 1) != 0) rc = 1;
        }
        free(names[i]);
    }
    free(names);
    return rc;
}

int lb_applet_ls(lb_ctx_t *ctx, int argc, char **argv) {
    lb_getopt_t g;
    int longfmt = 0, all = 0, dir_as_file = 0, recursive = 0, opt, rc = 0, i, npaths = 0;
    lb_getopt_init(&g, argc, argv, "la1dR");
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'l') longfmt = 1;
        else if (opt == 'a') all = 1;
        else if (opt == '1') longfmt = 0;
        else if (opt == 'd') dir_as_file = 1;
        else if (opt == 'R') recursive = 1;
        else {
            lb_puts_fd(ctx->fd_err, "ls: invalid option\n");
            return 1;
        }
    }
    for (i = g.optind; i < argc; i++) npaths++;
    if (npaths == 0) {
        char path[LB_PATH_MAX];
        if (lb_path_resolve(ctx, ".", path, sizeof(path)) != 0) return 1;
        return list_dir(ctx, path, longfmt, all, recursive, 0);
    }
    for (i = g.optind; i < argc; i++) {
        char path[LB_PATH_MAX];
        lb_stat_t st;
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) {
            rc = 1;
            continue;
        }
        if (lb_stat(path, &st) != 0) {
            char line[LB_PATH_MAX + 64];
            snprintf(line, sizeof(line), "ls: %s: %s\n", argv[i], lb_last_error());
            lb_puts_fd(ctx->fd_err, line);
            rc = 1;
            continue;
        }
        if (st.is_dir && !dir_as_file) {
            if (npaths > 1) {
                lb_puts_fd(ctx->fd_out, argv[i]);
                lb_puts_fd(ctx->fd_out, ":\n");
            }
            if (list_dir(ctx, path, longfmt, all, recursive, 0) != 0) rc = 1;
        } else if (print_one(ctx, path, argv[i], longfmt) != 0) {
            rc = 1;
        }
    }
    return rc;
}

static const char *base_name(const char *path) {
    const char *s = path;
    const char *p;
    for (p = path; *p; p++) {
        if (*p == '/' || *p == '\\') s = p + 1;
    }
    return s;
}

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
    int opt, parents = 0, i, rc = 0;
    lb_getopt_init(&g, argc, argv, "p");
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'p') parents = 1;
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
        }
    }
    return rc;
}

int lb_applet_touch(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0;
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "touch: missing operand\n");
        return 1;
    }
    for (i = 1; i < argc; i++) {
        char path[LB_PATH_MAX];
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0 || lb_touch(path) != 0) {
            char line[LB_PATH_MAX + 64];
            snprintf(line, sizeof(line), "touch: %s: %s\n", argv[i], lb_last_error());
            lb_puts_fd(ctx->fd_err, line);
            rc = 1;
        }
    }
    return rc;
}

static int copy_file(const char *src, const char *dst) {
    int in, out;
    char buf[32768];
    in = lb_open(src, LB_O_RDONLY, 0);
    if (in < 0) return -1;
    out = lb_open(dst, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0666);
    if (out < 0) {
        lb_close(in);
        return -1;
    }
    for (;;) {
        int r = lb_read(in, buf, sizeof(buf));
        if (r < 0) {
            lb_close(in);
            lb_close(out);
            return -1;
        }
        if (r == 0) break;
        if (lb_write_all(out, buf, (size_t)r) != 0) {
            lb_close(in);
            lb_close(out);
            return -1;
        }
    }
    lb_close(in);
    lb_close(out);
    return 0;
}

static int copy_path(const char *src, const char *dst, int recursive) {
    lb_stat_t st;
    if (lb_lstat(src, &st) != 0) return -1;
    if (st.is_dir) {
        lb_dir_t *dir;
        lb_dirent_t ent;
        if (!recursive) return -1;
        if (lb_mkdir(dst) != 0) {
            lb_stat_t ds;
            if (lb_stat(dst, &ds) != 0 || !ds.is_dir) return -1;
        }
        dir = lb_opendir(src);
        if (!dir) return -1;
        while (lb_readdir(dir, &ent) == 1) {
            char s2[LB_PATH_MAX], d2[LB_PATH_MAX];
            if (lb_path_join(src, ent.name, s2, sizeof(s2)) != 0 ||
                lb_path_join(dst, ent.name, d2, sizeof(d2)) != 0 ||
                copy_path(s2, d2, 1) != 0) {
                lb_closedir(dir);
                return -1;
            }
        }
        lb_closedir(dir);
        return 0;
    }
    return copy_file(src, dst);
}

static int dest_for(const char *src, const char *dest, int dest_is_dir, char *out, size_t n) {
    if (dest_is_dir) return lb_path_join(dest, base_name(src), out, n);
    if (strlen(dest) + 1 > n) return -1;
    memcpy(out, dest, strlen(dest) + 1);
    return 0;
}

int lb_applet_cp(lb_ctx_t *ctx, int argc, char **argv) {
    lb_getopt_t g;
    int opt, recursive = 0, i, rc = 0, nsrc;
    char dest[LB_PATH_MAX];
    lb_stat_t ds;
    int dest_dir = 0;
    lb_getopt_init(&g, argc, argv, "rR");
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'r' || opt == 'R') recursive = 1;
        else {
            lb_puts_fd(ctx->fd_err, "cp: invalid option\n");
            return 1;
        }
    }
    nsrc = argc - g.optind;
    if (nsrc < 2) {
        lb_puts_fd(ctx->fd_err, "cp: missing operand\n");
        return 1;
    }
    if (lb_path_resolve(ctx, argv[argc - 1], dest, sizeof(dest)) != 0) return 1;
    if (lb_stat(dest, &ds) == 0 && ds.is_dir) dest_dir = 1;
    if (nsrc > 2 && !dest_dir) {
        lb_puts_fd(ctx->fd_err, "cp: destination is not a directory\n");
        return 1;
    }
    for (i = g.optind; i < argc - 1; i++) {
        char src[LB_PATH_MAX], target[LB_PATH_MAX];
        if (lb_path_resolve(ctx, argv[i], src, sizeof(src)) != 0 ||
            dest_for(src, dest, dest_dir, target, sizeof(target)) != 0 ||
            copy_path(src, target, recursive) != 0) {
            char line[LB_PATH_MAX + 64];
            snprintf(line, sizeof(line), "cp: %s: %s\n", argv[i], lb_last_error());
            lb_puts_fd(ctx->fd_err, line);
            rc = 1;
        }
    }
    return rc;
}

static int remove_path(const char *path, int recursive, int force) {
    lb_stat_t st;
    if (lb_lstat(path, &st) != 0) return force ? 0 : -1;
    if (st.is_dir && !st.is_lnk) {
        lb_dir_t *dir;
        lb_dirent_t ent;
        if (!recursive) return -1;
        dir = lb_opendir(path);
        if (!dir) return force ? 0 : -1;
        while (lb_readdir(dir, &ent) == 1) {
            char child[LB_PATH_MAX];
            if (lb_path_join(path, ent.name, child, sizeof(child)) != 0 ||
                remove_path(child, 1, force) != 0) {
                lb_closedir(dir);
                return -1;
            }
        }
        lb_closedir(dir);
        return lb_rmdir(path);
    }
    return lb_unlink(path);
}

static int copy_then_remove(const char *src, const char *dst) {
    if (copy_path(src, dst, 1) != 0) return -1;
    return remove_path(src, 1, 0);
}

int lb_applet_mv(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0, nsrc = argc - 1;
    char dest[LB_PATH_MAX];
    lb_stat_t ds;
    int dest_dir = 0;
    if (nsrc < 2) {
        lb_puts_fd(ctx->fd_err, "mv: missing operand\n");
        return 1;
    }
    if (lb_path_resolve(ctx, argv[argc - 1], dest, sizeof(dest)) != 0) return 1;
    if (lb_stat(dest, &ds) == 0 && ds.is_dir) dest_dir = 1;
    if (nsrc > 2 && !dest_dir) {
        lb_puts_fd(ctx->fd_err, "mv: destination is not a directory\n");
        return 1;
    }
    for (i = 1; i < argc - 1; i++) {
        char src[LB_PATH_MAX], target[LB_PATH_MAX];
        if (lb_path_resolve(ctx, argv[i], src, sizeof(src)) != 0 ||
            dest_for(src, dest, dest_dir, target, sizeof(target)) != 0) {
            rc = 1;
            continue;
        }
        if (lb_rename(src, target) != 0 && copy_then_remove(src, target) != 0) {
            char line[LB_PATH_MAX + 64];
            snprintf(line, sizeof(line), "mv: %s: %s\n", argv[i], lb_last_error());
            lb_puts_fd(ctx->fd_err, line);
            rc = 1;
        }
    }
    return rc;
}

int lb_applet_rm(lb_ctx_t *ctx, int argc, char **argv) {
    lb_getopt_t g;
    int opt, recursive = 0, force = 0, i, rc = 0;
    lb_getopt_init(&g, argc, argv, "rfR");
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'r' || opt == 'R') recursive = 1;
        else if (opt == 'f') force = 1;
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
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0 ||
            remove_path(path, recursive, force) != 0) {
            char line[LB_PATH_MAX + 64];
            snprintf(line, sizeof(line), "rm: %s: %s\n", argv[i], lb_last_error());
            lb_puts_fd(ctx->fd_err, line);
            rc = 1;
        }
    }
    return rc;
}

static int name_match(const char *pat, const char *name) {
    const char *star = NULL;
    const char *mark = NULL;
    while (*name) {
        if (*pat == '?') {
            pat++;
            name++;
            continue;
        }
        if (*pat == '*') {
            star = ++pat;
            mark = name;
            continue;
        }
        if (*pat && *pat == *name) {
            pat++;
            name++;
            continue;
        }
        if (star) {
            pat = star;
            name = ++mark;
            continue;
        }
        return 0;
    }
    while (*pat == '*') pat++;
    return *pat == 0;
}

typedef struct {
    const char *name_pat;
    int type; /* 0 any, 1 file, 2 dir */
    regex_t *re;
    const char *shown_root;
    int maxdepth;
    int depth;
    char **exec_argv;
    int exec_argc;
} find_opt_t;

static int find_walk(lb_ctx_t *ctx, const char *real, const char *shown, find_opt_t *opt, int depth) {
    lb_stat_t st;
    const char *base = base_name(shown);
    int match = 1;
    if (lb_lstat(real, &st) != 0) return 1;
    if (opt->name_pat && !name_match(opt->name_pat, base)) match = 0;
    if (opt->type == 1 && !st.is_reg) match = 0;
    if (opt->type == 2 && !st.is_dir) match = 0;
    if (opt->re && regexec(opt->re, shown, 0, NULL, 0) != 0) match = 0;
    if (match) {
        if (opt->exec_argc > 0) {
            char **av = calloc((size_t)opt->exec_argc + 1, sizeof(char *));
            char **owned = calloc((size_t)opt->exec_argc + 1, sizeof(char *));
            int i;
            if (av && owned) {
                for (i = 0; i < opt->exec_argc; i++) {
                    if (strcmp(opt->exec_argv[i], "{}") == 0) {
                        owned[i] = malloc(strlen(shown) + 1);
                        if (owned[i]) strcpy(owned[i], shown);
                        av[i] = owned[i];
                    } else {
                        av[i] = opt->exec_argv[i];
                    }
                }
                lb_exec_argv(ctx, opt->exec_argc, av);
                for (i = 0; i < opt->exec_argc; i++) free(owned[i]);
            }
            free(av);
            free(owned);
        } else {
            lb_puts_fd(ctx->fd_out, shown);
            lb_puts_fd(ctx->fd_out, "\n");
        }
    }
    if (st.is_dir && !st.is_lnk && (opt->maxdepth < 0 || depth < opt->maxdepth)) {
        lb_dir_t *dir = lb_opendir(real);
        lb_dirent_t ent;
        if (!dir) return 1;
        while (lb_readdir(dir, &ent) == 1) {
            char child_real[LB_PATH_MAX];
            char child_shown[LB_PATH_MAX];
            if (lb_path_join(real, ent.name, child_real, sizeof(child_real)) != 0) continue;
            if (snprintf(child_shown, sizeof(child_shown), "%s/%s", shown, ent.name) >= (int)sizeof(child_shown))
                continue;
            find_walk(ctx, child_real, child_shown, opt, depth + 1);
        }
        lb_closedir(dir);
    }
    return 0;
}

int lb_applet_find(lb_ctx_t *ctx, int argc, char **argv) {
    const char *start = ".";
    int i = 1;
    find_opt_t opt;
    regex_t re;
    char real[LB_PATH_MAX];
    memset(&opt, 0, sizeof(opt));
    opt.maxdepth = -1;
    if (i < argc && argv[i][0] != '-') start = argv[i++];
    while (i < argc) {
        if (strcmp(argv[i], "-name") == 0 && i + 1 < argc) {
            opt.name_pat = argv[++i];
        } else if (strcmp(argv[i], "-maxdepth") == 0 && i + 1 < argc) {
            opt.maxdepth = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-exec") == 0) {
            int start_exec = i + 1;
            int end_exec = start_exec;
            while (end_exec < argc && strcmp(argv[end_exec], ";") != 0) end_exec++;
            if (end_exec >= argc || end_exec == start_exec) {
                lb_puts_fd(ctx->fd_err, "find: -exec needs a command ending with ;\n");
                if (opt.re) regfree(&re);
                return 1;
            }
            opt.exec_argv = argv + start_exec;
            opt.exec_argc = end_exec - start_exec;
            i = end_exec;
        } else if (strcmp(argv[i], "-type") == 0 && i + 1 < argc) {
            i++;
            if (strcmp(argv[i], "f") == 0) opt.type = 1;
            else if (strcmp(argv[i], "d") == 0) opt.type = 2;
            else {
                lb_puts_fd(ctx->fd_err, "find: invalid type\n");
                return 1;
            }
        } else if (strcmp(argv[i], "-regex") == 0 && i + 1 < argc) {
            if (regcomp(&re, argv[++i], REG_EXTENDED) != 0) {
                lb_puts_fd(ctx->fd_err, "find: invalid regex\n");
                return 1;
            }
            opt.re = &re;
        } else {
            lb_puts_fd(ctx->fd_err, "find: unknown predicate\n");
            if (opt.re) regfree(&re);
            return 1;
        }
        i++;
    }
    if (lb_path_resolve(ctx, start, real, sizeof(real)) != 0) {
        if (opt.re) regfree(&re);
        return 1;
    }
    find_walk(ctx, real, start, &opt, 0);
    if (opt.re) regfree(&re);
    return 0;
}
