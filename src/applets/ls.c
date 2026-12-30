#include "internal.h"
#include "fsutil.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void fmt_mode(const lb_stat_t *st, char out[11]) {
    unsigned m = st->mode;
    unsigned type = m & 0170000;
    if (st->is_lnk || type == 0120000) out[0] = 'l';
    else if (st->is_dir || type == 0040000) out[0] = 'd';
    else if (type == 0020000) out[0] = 'c';
    else if (type == 0060000) out[0] = 'b';
    else if (type == 0010000) out[0] = 'p';
    else if (type == 0140000) out[0] = 's';
    else out[0] = '-';
    out[1] = (m & 0400) ? 'r' : '-';
    out[2] = (m & 0200) ? 'w' : '-';
    out[3] = (m & 0100) ? 'x' : '-';
    out[4] = (m & 0040) ? 'r' : '-';
    out[5] = (m & 0020) ? 'w' : '-';
    out[6] = (m & 0010) ? 'x' : '-';
    out[7] = (m & 0004) ? 'r' : '-';
    out[8] = (m & 0002) ? 'w' : '-';
    out[9] = (m & 0001) ? 'x' : '-';
    if (m & 04000) out[3] = (m & 0100) ? 's' : 'S';
    if (m & 02000) out[6] = (m & 0010) ? 's' : 'S';
    if (m & 01000) out[9] = (m & 0001) ? 't' : 'T';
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
    int columns, across, slash, quote, follow, follow_cmd, use_atime, use_ctime;
    int one;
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

static int64_t ls_time(const char *path, const lb_stat_t *st, const ls_opt_t *opt) {
    long long atime = 0, mtime = 0, ctime = 0;
    if (opt->use_atime || opt->use_ctime) {
        if (lb_file_times(path, &atime, &mtime, &ctime) == 0)
            return opt->use_atime ? atime : ctime;
    }
    return st->mtime;
}

static void ls_shown(char *shown, size_t n, const char *name, const lb_stat_t *st, const ls_opt_t *opt) {
    if (opt->quote) snprintf(shown, n, "\"%s\"", name);
    else snprintf(shown, n, "%s", name);
    if (opt->classify) {
        if (st->is_dir) strcat(shown, "/");
        else if (!st->is_lnk && (st->mode & 0111)) strcat(shown, "*");
    } else if (opt->slash && st->is_dir) {
        strcat(shown, "/");
    }
}

static int print_one_follow(lb_ctx_t *ctx, const char *path, const char *name, const ls_opt_t *opt, int follow) {
    lb_stat_t st;
    char line[LB_PATH_MAX * 2 + 192];
    char mode[11];
    char when[32];
    char sizebuf[32];
    char shown[LB_PATH_MAX + 4];
    char prefix[80];
    if ((follow ? lb_stat(path, &st) : lb_lstat(path, &st)) != 0) {
        snprintf(line, sizeof(line), "ls: %s: %s\n", name, lb_last_error());
        lb_puts_fd(ctx->fd_err, line);
        return 1;
    }
    ls_shown(shown, sizeof(shown), name, &st, opt);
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
    fmt_time(ls_time(path, &st, opt), when, sizeof(when));
    if (st.is_lnk) {
        char target[LB_PATH_MAX];
        if (lb_readlink(path, target, sizeof(target)) == 0) {
            snprintf(line, sizeof(line), "%s%s %d %d %d %s %s %s -> %s\n", prefix, mode, st.nlink, st.uid, st.gid,
                     sizebuf, when, shown, target);
            return lb_puts_fd(ctx->fd_out, line) == 0 ? 0 : 1;
        }
    }
    snprintf(line, sizeof(line), "%s%s %d %d %d %s %s %s\n", prefix, mode, st.nlink, st.uid, st.gid, sizebuf, when,
             shown);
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
        if (lb_path_join(path, ent.name, full, sizeof(full)) == 0 &&
            (opt->follow ? lb_stat(full, &st) : lb_lstat(full, &st)) == 0) {
            ents[n].size = st.size;
            ents[n].mtime = ls_time(full, &st, opt);
        }
        n++;
    }
    lb_closedir(dir);
    if (opt->all && !opt->almost) {
        /* PAL readdir omits . and ..; ls -a must show them (GNU/BusyBox) */
        const char *dots[2] = {".", ".."};
        int di;
        for (di = 0; di < 2; di++) {
            int exists = 0, j;
            char *copy;
            for (j = 0; j < n; j++) if (strcmp(ents[j].name, dots[di]) == 0) exists = 1;
            if (exists) continue;
            if (n == cap) {
                int ncap = cap ? cap * 2 : 16;
                ls_ent_t *nn = realloc(ents, (size_t)ncap * sizeof(ls_ent_t));
                if (!nn) { rc = 1; break; }
                ents = nn;
                cap = ncap;
            }
            copy = malloc(strlen(dots[di]) + 1);
            if (!copy) { rc = 1; break; }
            strcpy(copy, dots[di]);
            ents[n].name = copy;
            ents[n].size = 0;
            ents[n].mtime = 0;
            n++;
        }
    }
    ls_sort = *opt;
    if (ents) qsort(ents, (size_t)n, sizeof(ls_ent_t), cmp_ls);
    if ((opt->columns || opt->across) && !opt->longfmt) {
        int width = 80, rows, cols, maxlen = 1, r, c;
        int trows = 0, tcols = 0;
        if (lb_term_size(ctx->fd_out, &trows, &tcols) == 0 && tcols > 0) width = tcols;
        (void)trows;
        for (i = 0; i < n; i++) {
            int len = (int)strlen(ents[i].name) + 2;
            if (len > maxlen) maxlen = len;
        }
        cols = width / maxlen;
        if (cols < 1) cols = 1;
        rows = (n + cols - 1) / cols;
        if (rows < 1) rows = 1;
        for (r = 0; r < rows; r++) {
            for (c = 0; c < cols; c++) {
                int idx = opt->across ? r * cols + c : c * rows + r;
                char full[LB_PATH_MAX];
                lb_stat_t st;
                char shown[LB_PATH_MAX + 4];
                char cell[LB_PATH_MAX + 8];
                if (idx >= n) continue;
                if (lb_path_join(path, ents[idx].name, full, sizeof(full)) != 0) continue;
                if ((opt->follow ? lb_stat(full, &st) : lb_lstat(full, &st)) != 0) continue;
                ls_shown(shown, sizeof(shown), ents[idx].name, &st, opt);
                snprintf(cell, sizeof(cell), "%-*s", maxlen, shown);
                lb_puts_fd(ctx->fd_out, cell);
            }
            lb_puts_fd(ctx->fd_out, "\n");
        }
    }
    for (i = 0; i < n; i++) {
        char full[LB_PATH_MAX];
        lb_stat_t st;
        if (lb_path_join(path, ents[i].name, full, sizeof(full)) != 0) rc = 1;
        else if (!((opt->columns || opt->across) && !opt->longfmt) &&
                 print_one_follow(ctx, full, ents[i].name, opt, opt->follow) != 0) rc = 1;
        if (opt->recursive && depth < 32 && strcmp(ents[i].name, ".") != 0 &&
            strcmp(ents[i].name, "..") != 0 &&
            lb_path_join(path, ents[i].name, full, sizeof(full)) == 0 &&
            lb_stat(full, &st) == 0 && st.is_dir) {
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
    lb_getopt_init(&g, argc, argv, "la1dRAhinrtSFCxpQLHuc");
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'l') optv.longfmt = 1;
        else if (opt == 'a') optv.all = 1;
        else if (opt == '1') {
            optv.longfmt = 0;
            optv.one = 1;
            optv.columns = 0;
            optv.across = 0;
        } else if (opt == 'C') optv.columns = 1;
        else if (opt == 'x') optv.across = 1;
        else if (opt == 'p') optv.slash = 1;
        else if (opt == 'Q') optv.quote = 1;
        else if (opt == 'L') optv.follow = 1;
        else if (opt == 'H') optv.follow_cmd = 1;
        else if (opt == 'u') optv.use_atime = 1;
        else if (opt == 'c') optv.use_ctime = 1;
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
        if (optv.follow_cmd && st.is_lnk) lb_stat(path, &st);
        if (st.is_dir && !optv.dir_as_file) {
            if (npaths > 1) {
                lb_puts_fd(ctx->fd_out, argv[i]);
                lb_puts_fd(ctx->fd_out, ":\n");
            }
            if (list_dir(ctx, path, &optv, 0) != 0) rc = 1;
        } else if (print_one_follow(ctx, path, argv[i], &optv, optv.follow || optv.follow_cmd) != 0) {
            rc = 1;
        }
    }
    return rc;
}
