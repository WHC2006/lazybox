#include "internal.h"

#include "regex.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

typedef struct {
    int longfmt, all, almost, dir_as_file, recursive;
    int human, inode, numeric, reverse, by_time, by_size, classify;
} ls_opt_t;

typedef struct {
    char *name;
    int64_t size;
    int64_t mtime;
} ls_ent_t;

static ls_opt_t ls_sort;

static void fmt_human(int64_t size, char *out, size_t n) {
    if (size >= 1024LL * 1024 * 1024)
        snprintf(out, n, "%.1fG", (double)size / (1024.0 * 1024.0 * 1024.0));
    else if (size >= 1024 * 1024)
        snprintf(out, n, "%.1fM", (double)size / (1024.0 * 1024.0));
    else if (size >= 1024)
        snprintf(out, n, "%.1fK", (double)size / 1024.0);
    else
        snprintf(out, n, "%lld", (long long)size);
}

static int cmp_ls(const void *a, const void *b) {
    const ls_ent_t *ea = a;
    const ls_ent_t *eb = b;
    int c;
    if (ls_sort.by_time) {
        if (ea->mtime > eb->mtime) c = -1;
        else if (ea->mtime < eb->mtime) c = 1;
        else c = strcmp(ea->name, eb->name);
    } else if (ls_sort.by_size) {
        if (ea->size > eb->size) c = -1;
        else if (ea->size < eb->size) c = 1;
        else c = strcmp(ea->name, eb->name);
    } else {
        c = strcmp(ea->name, eb->name);
    }
    return ls_sort.reverse ? -c : c;
}

static int print_one_opt(lb_ctx_t *ctx, const char *path, const char *name, const ls_opt_t *opt) {
    lb_stat_t st;
    char line[LB_PATH_MAX + 160];
    char mode[11];
    char when[32];
    char sizebuf[32];
    char shown[LB_PATH_MAX + 4];
    char prefix[80];
    if (lb_lstat(path, &st) != 0) {
        snprintf(line, sizeof(line), "ls: %s: %s\n", name, lb_last_error());
        lb_puts_fd(ctx->fd_err, line);
        return 1;
    }
    snprintf(shown, sizeof(shown), "%s", name);
    if (opt->classify) {
        if (st.is_dir) strcat(shown, "/");
        else if (!st.is_lnk && (st.mode & 0111)) strcat(shown, "*");
    }
    prefix[0] = 0;
    if (opt->inode) snprintf(prefix, sizeof(prefix), "%lld ", (long long)st.ino);
    if (opt->human) fmt_human(st.size, sizebuf, sizeof(sizebuf));
    else snprintf(sizebuf, sizeof(sizebuf), "%lld", (long long)st.size);
    if (!opt->longfmt && !opt->human) {
        snprintf(line, sizeof(line), "%s%s\n", prefix, shown);
        return lb_puts_fd(ctx->fd_out, line) == 0 ? 0 : 1;
    }
    if (!opt->longfmt) {
        snprintf(line, sizeof(line), "%s%s %s\n", prefix, sizebuf, shown);
        return lb_puts_fd(ctx->fd_out, line) == 0 ? 0 : 1;
    }
    fmt_mode(&st, mode);
    fmt_time(st.mtime, when, sizeof(when));
    if (st.is_lnk) {
        char target[LB_PATH_MAX];
        if (lb_readlink(path, target, sizeof(target)) == 0) {
            if (opt->numeric)
                snprintf(line, sizeof(line), "%s%s %d %d %s %s %s -> %s\n", prefix, mode, st.uid, st.gid, sizebuf, when, shown, target);
            else
                snprintf(line, sizeof(line), "%s%s %s %s %s -> %s\n", prefix, mode, sizebuf, when, shown, target);
            return lb_puts_fd(ctx->fd_out, line) == 0 ? 0 : 1;
        }
    }
    if (opt->numeric)
        snprintf(line, sizeof(line), "%s%s %d %d %s %s %s\n", prefix, mode, st.uid, st.gid, sizebuf, when, shown);
    else
        snprintf(line, sizeof(line), "%s%s %s %s %s\n", prefix, mode, sizebuf, when, shown);
    return lb_puts_fd(ctx->fd_out, line) == 0 ? 0 : 1;
}

static int list_dir(lb_ctx_t *ctx, const char *path, const ls_opt_t *opt, int depth);

static int list_dir(lb_ctx_t *ctx, const char *path, const ls_opt_t *opt, int depth) {
    lb_dir_t *dir = lb_opendir(path);
    ls_ent_t *ents = NULL;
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
        char full[LB_PATH_MAX];
        lb_stat_t st;
        if (!opt->all && !opt->almost && ent.name[0] == '.') continue;
        if (opt->almost && !opt->all && (strcmp(ent.name, ".") == 0 || strcmp(ent.name, "..") == 0)) continue;
        if (n == cap) {
            int ncap = cap ? cap * 2 : 16;
            ls_ent_t *nn = realloc(ents, (size_t)ncap * sizeof(ls_ent_t));
            if (!nn) {
                rc = 1;
                break;
            }
            ents = nn;
            cap = ncap;
        }
        copy = malloc(strlen(ent.name) + 1);
        if (!copy) {
            rc = 1;
            break;
        }
        strcpy(copy, ent.name);
        ents[n].name = copy;
        ents[n].size = 0;
        ents[n].mtime = 0;
        if (lb_path_join(path, ent.name, full, sizeof(full)) == 0 && lb_lstat(full, &st) == 0) {
            ents[n].size = st.size;
            ents[n].mtime = st.mtime;
        }
        n++;
    }
    lb_closedir(dir);
    ls_sort = *opt;
    if (ents) qsort(ents, (size_t)n, sizeof(ls_ent_t), cmp_ls);
    for (i = 0; i < n; i++) {
        char full[LB_PATH_MAX];
        lb_stat_t st;
        if (lb_path_join(path, ents[i].name, full, sizeof(full)) != 0) rc = 1;
        else if (print_one_opt(ctx, full, ents[i].name, opt) != 0) rc = 1;
        else if (opt->recursive && depth < 32 && lb_stat(full, &st) == 0 && st.is_dir) {
            lb_puts_fd(ctx->fd_out, "\n");
            lb_puts_fd(ctx->fd_out, full);
            lb_puts_fd(ctx->fd_out, ":\n");
            if (list_dir(ctx, full, opt, depth + 1) != 0) rc = 1;
        }
        free(ents[i].name);
    }
    free(ents);
    return rc;
}

int lb_applet_ls(lb_ctx_t *ctx, int argc, char **argv) {
    lb_getopt_t g;
    ls_opt_t optv;
    int opt, rc = 0, i, npaths = 0;
    memset(&optv, 0, sizeof(optv));
    lb_getopt_init(&g, argc, argv, "la1dRAhinrtSF");
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'l') optv.longfmt = 1;
        else if (opt == 'a') optv.all = 1;
        else if (opt == '1') optv.longfmt = 0;
        else if (opt == 'd') optv.dir_as_file = 1;
        else if (opt == 'R') optv.recursive = 1;
        else if (opt == 'A') optv.almost = 1;
        else if (opt == 'h') optv.human = 1;
        else if (opt == 'i') optv.inode = 1;
        else if (opt == 'n') optv.numeric = 1;
        else if (opt == 'r') optv.reverse = 1;
        else if (opt == 't') optv.by_time = 1;
        else if (opt == 'S') optv.by_size = 1;
        else if (opt == 'F') optv.classify = 1;
        else {
            lb_puts_fd(ctx->fd_err, "ls: invalid option\n");
            return 1;
        }
    }
    for (i = g.optind; i < argc; i++) npaths++;
    if (npaths == 0) {
        char path[LB_PATH_MAX];
        if (lb_path_resolve(ctx, ".", path, sizeof(path)) != 0) return 1;
        return list_dir(ctx, path, &optv, 0);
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
        if (st.is_dir && !optv.dir_as_file) {
            if (npaths > 1) {
                lb_puts_fd(ctx->fd_out, argv[i]);
                lb_puts_fd(ctx->fd_out, ":\n");
            }
            if (list_dir(ctx, path, &optv, 0) != 0) rc = 1;
        } else if (print_one_opt(ctx, path, argv[i], &optv) != 0) {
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
    int i, rc = 0, nocreate = 0, start = 1;
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "touch: missing operand\n");
        return 1;
    }
    if (strcmp(argv[1], "-c") == 0) {
        nocreate = 1;
        start = 2;
    }
    for (i = start; i < argc; i++) {
        char path[LB_PATH_MAX];
        lb_stat_t st;
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) {
            rc = 1;
            continue;
        }
        if (nocreate && lb_stat(path, &st) != 0) continue;
        if (lb_touch(path) != 0) {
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
    lb_getopt_init(&g, argc, argv, "rRfa");
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'r' || opt == 'R' || opt == 'a') recursive = 1;
        else if (opt == 'f') continue;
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

static int remove_path_dir(const char *path, int recursive, int force, int dirs) {
    lb_stat_t st;
    if (lb_lstat(path, &st) != 0) return force ? 0 : -1;
    if (st.is_dir && !st.is_lnk) {
        lb_dir_t *dir;
        lb_dirent_t ent;
        if (!recursive) return dirs ? lb_rmdir(path) : -1;
        dir = lb_opendir(path);
        if (!dir) return force ? 0 : -1;
        while (lb_readdir(dir, &ent) == 1) {
            char child[LB_PATH_MAX];
            if (lb_path_join(path, ent.name, child, sizeof(child)) != 0 ||
                remove_path_dir(child, 1, force, dirs) != 0) {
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
    return remove_path_dir(src, 1, 0, 0);
}

int lb_applet_mv(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0, nsrc, start = 1;
    char dest[LB_PATH_MAX];
    lb_stat_t ds;
    int dest_dir = 0;
    if (argc > 1 && strcmp(argv[1], "-f") == 0) start = 2;
    nsrc = argc - start;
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
    for (i = start; i < argc - 1; i++) {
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
    int opt, recursive = 0, force = 0, dirs = 0, i, rc = 0;
    lb_getopt_init(&g, argc, argv, "rfRd");
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'r' || opt == 'R') recursive = 1;
        else if (opt == 'f') force = 1;
        else if (opt == 'd') dirs = 1;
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
            remove_path_dir(path, recursive, force, dirs) != 0) {
            char line[LB_PATH_MAX + 64];
            snprintf(line, sizeof(line), "rm: %s: %s\n", argv[i], lb_last_error());
            lb_puts_fd(ctx->fd_err, line);
            rc = 1;
        }
    }
    return rc;
}

static int name_match(const char *pat, const char *name); 

static int name_match_ci(const char *pat, const char *name, int icase) {
    char pbuf[LB_PATH_MAX];
    char nbuf[LB_PATH_MAX];
    size_t i;
    if (!icase) return name_match(pat, name);
    for (i = 0; pat[i] && i + 1 < sizeof(pbuf); i++) {
        char c = pat[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        pbuf[i] = c;
    }
    pbuf[i] = 0;
    for (i = 0; name[i] && i + 1 < sizeof(nbuf); i++) {
        char c = name[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        nbuf[i] = c;
    }
    nbuf[i] = 0;
    return name_match(pbuf, nbuf);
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
    const char *iname_pat;
    const char *path_pat;
    int type; /* 0 any, 1 file, 2 dir, 3 link */
    regex_t *re;
    const char *shown_root;
    int maxdepth;
    int mindepth;
    int print0;
    int empty;
    int depth;
    char **exec_argv;
    int exec_argc;
} find_opt_t;

static int find_empty(const char *real, const lb_stat_t *st) {
    if (st->is_dir && !st->is_lnk) {
        lb_dir_t *dir = lb_opendir(real);
        lb_dirent_t ent;
        int any = 0;
        if (!dir) return 0;
        if (lb_readdir(dir, &ent) == 1) any = 1;
        lb_closedir(dir);
        return !any;
    }
    return st->size == 0;
}

static int find_walk(lb_ctx_t *ctx, const char *real, const char *shown, find_opt_t *opt, int depth) {
    lb_stat_t st;
    const char *base = base_name(shown);
    int match = 1;
    if (lb_lstat(real, &st) != 0) return 1;
    if (opt->name_pat && !name_match(opt->name_pat, base)) match = 0;
    if (opt->iname_pat && !name_match_ci(opt->iname_pat, base, 1)) match = 0;
    if (opt->path_pat && !name_match(opt->path_pat, shown)) match = 0;
    if (opt->type == 1 && !st.is_reg) match = 0;
    if (opt->type == 2 && !st.is_dir) match = 0;
    if (opt->type == 3 && !st.is_lnk) match = 0;
    if (opt->empty && !find_empty(real, &st)) match = 0;
    if (depth < opt->mindepth) match = 0;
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
            if (opt->print0) lb_write_all(ctx->fd_out, "", 1);
            else lb_puts_fd(ctx->fd_out, "\n");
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
        } else if (strcmp(argv[i], "-iname") == 0 && i + 1 < argc) {
            opt.iname_pat = argv[++i];
        } else if (strcmp(argv[i], "-path") == 0 && i + 1 < argc) {
            opt.path_pat = argv[++i];
        } else if (strcmp(argv[i], "-mindepth") == 0 && i + 1 < argc) {
            opt.mindepth = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-print") == 0) {
            opt.print0 = 0;
        } else if (strcmp(argv[i], "-print0") == 0) {
            opt.print0 = 1;
        } else if (strcmp(argv[i], "-empty") == 0) {
            opt.empty = 1;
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
            else if (strcmp(argv[i], "l") == 0) opt.type = 3;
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
