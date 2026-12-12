#include "internal.h"

#include "regex.h"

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

static int print_one_follow(lb_ctx_t *ctx, const char *path, const char *name, const ls_opt_t *opt, int follow);

static int print_one_opt(lb_ctx_t *ctx, const char *path, const char *name, const ls_opt_t *opt) {
    return print_one_follow(ctx, path, name, opt, opt->follow);
}

static int print_one_follow(lb_ctx_t *ctx, const char *path, const char *name, const ls_opt_t *opt, int follow) {
    lb_stat_t st;
    char line[LB_PATH_MAX + 160];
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
            snprintf(line, sizeof(line), "%s%s %d %d %d %s %s %s -> %s\n", prefix, mode, st.nlink, st.uid, st.gid, sizebuf, when, shown, target);
            return lb_puts_fd(ctx->fd_out, line) == 0 ? 0 : 1;
        }
    }
    snprintf(line, sizeof(line), "%s%s %d %d %d %s %s %s\n", prefix, mode, st.nlink, st.uid, st.gid, sizebuf, when, shown);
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
        if (opt->recursive && depth < 32 && lb_path_join(path, ents[i].name, full, sizeof(full)) == 0 &&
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

static long long touch_parse_t(const char *s) {
    char buf[32];
    int len = (int)strlen(s);
    int year, mon, day, hh, mm, ss = 0;
    long long days, y;
    int mdays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int i;
    snprintf(buf, sizeof(buf), "%s", s);
    if (len >= 3 && buf[len - 3] == '.') {
        ss = atoi(buf + len - 2);
        buf[len - 3] = 0;
        len -= 3;
    }
    if (len == 8) {
        year = 2000;
        mon = (buf[0] - '0') * 10 + buf[1] - '0';
        day = (buf[2] - '0') * 10 + buf[3] - '0';
        hh = (buf[4] - '0') * 10 + buf[5] - '0';
        mm = (buf[6] - '0') * 10 + buf[7] - '0';
    } else if (len == 10) {
        year = (buf[0] - '0') * 10 + buf[1] - '0';
        year += year < 69 ? 2000 : 1900;
        mon = (buf[2] - '0') * 10 + buf[3] - '0';
        day = (buf[4] - '0') * 10 + buf[5] - '0';
        hh = (buf[6] - '0') * 10 + buf[7] - '0';
        mm = (buf[8] - '0') * 10 + buf[9] - '0';
    } else if (len == 12) {
        year = ((buf[0] - '0') * 1000 + (buf[1] - '0') * 100 + (buf[2] - '0') * 10 + buf[3] - '0');
        mon = (buf[4] - '0') * 10 + buf[5] - '0';
        day = (buf[6] - '0') * 10 + buf[7] - '0';
        hh = (buf[8] - '0') * 10 + buf[9] - '0';
        mm = (buf[10] - '0') * 10 + buf[11] - '0';
    } else return -1;
    if (mon < 1 || mon > 12) return -1;
    days = 0;
    for (y = 1970; y < year; y++) days += ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0) ? 366 : 365;
    if ((year % 4 == 0 && year % 100 != 0) || year % 400 == 0) mdays[1] = 29;
    for (i = 0; i < mon - 1; i++) days += mdays[i];
    days += day - 1;
    return days * 86400 + hh * 3600 + mm * 60 + ss;
}

int lb_applet_touch(lb_ctx_t *ctx, int argc, char **argv) {
    lb_getopt_t g;
    int opt, i, rc = 0, nocreate = 0;
    int only_a = 0, only_m = 0;
    int have_time = 0;
    long long when = 0, ref_a = 0, ref_m = 0;
    const char *ref = NULL;
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "touch: missing operand\n");
        return 1;
    }
    lb_getopt_init(&g, argc, argv, "camr:t:d:");
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'c') nocreate = 1;
        else if (opt == 'a') only_a = 1;
        else if (opt == 'm') only_m = 1;
        else if (opt == 'r') ref = g.optarg;
        else if (opt == 't') {
            when = touch_parse_t(g.optarg ? g.optarg : "");
            have_time = 1;
        } else if (opt == 'd') {
            when = lb_date_parse(g.optarg ? g.optarg : "");
            have_time = 1;
        } else {
            lb_puts_fd(ctx->fd_err, "touch: invalid option\n");
            return 1;
        }
    }
    if (ref) {
        char rpath[LB_PATH_MAX];
        if (lb_path_resolve(ctx, ref, rpath, sizeof(rpath)) != 0 ||
            lb_file_times(rpath, &ref_a, &ref_m, NULL) != 0)
            return 1;
    }
    if (g.optind >= argc) {
        lb_puts_fd(ctx->fd_err, "touch: missing operand\n");
        return 1;
    }
    for (i = g.optind; i < argc; i++) {
        char path[LB_PATH_MAX];
        lb_stat_t st;
        long long atime = 0, mtime = 0, old_a = 0, old_m = 0;
        int existed;
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) {
            rc = 1;
            continue;
        }
        existed = lb_stat(path, &st) == 0;
        if (existed) lb_file_times(path, &old_a, &old_m, NULL);
        if (nocreate && !existed) continue;
        if (lb_touch(path) != 0) {
            char line[LB_PATH_MAX + 64];
            snprintf(line, sizeof(line), "touch: %s: %s\n", argv[i], lb_last_error());
            lb_puts_fd(ctx->fd_err, line);
            rc = 1;
            continue;
        }
        if (!only_a && !only_m && !have_time && !ref) continue;
        lb_file_times(path, &atime, &mtime, NULL);
        if (ref) {
            atime = ref_a;
            mtime = ref_m;
        } else if (have_time) {
            atime = when;
            mtime = when;
        } else {
            long long now = lb_epoch_sec();
            atime = now;
            mtime = now;
        }
        if (only_a && !only_m) mtime = existed ? old_m : mtime;
        else if (only_m && !only_a) atime = existed ? old_a : atime;
        if (lb_utime(path, atime, mtime) != 0) rc = 1;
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

static int cp_preserve, cp_noclobber, cp_verbose, cp_follow, cp_links;

static int copy_path(const char *src, const char *dst, int recursive) {
    lb_stat_t st;
    if ((cp_follow ? lb_stat(src, &st) : lb_lstat(src, &st)) != 0) return -1;
    if (cp_noclobber) {
        lb_stat_t ds;
        if (lb_lstat(dst, &ds) == 0) return 0;
    }
    if (cp_links && st.is_lnk) {
        char target[LB_PATH_MAX];
        if (lb_readlink(src, target, sizeof(target)) != 0) return -1;
        lb_unlink(dst);
        if (lb_symlink(target, dst) != 0) return -1;
        if (cp_verbose) {
            /* printed by caller with names */
        }
        return 0;
    }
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
        if (cp_preserve) {
            long long atime = 0, mtime = 0;
            lb_chmod(dst, st.mode);
            if (lb_file_times(src, &atime, &mtime, NULL) == 0) lb_utime(dst, atime, mtime);
        }
        return 0;
    }
    if (copy_file(src, dst) != 0) return -1;
    if (cp_preserve) {
        long long atime = 0, mtime = 0;
        lb_chmod(dst, st.mode);
        if (lb_file_times(src, &atime, &mtime, NULL) == 0) lb_utime(dst, atime, mtime);
    }
    return 0;
}

static int dest_for(const char *src, const char *dest, int dest_is_dir, char *out, size_t n) {
    if (dest_is_dir) return lb_path_join(dest, base_name(src), out, n);
    if (strlen(dest) + 1 > n) return -1;
    memcpy(out, dest, strlen(dest) + 1);
    return 0;
}

int lb_applet_cp(lb_ctx_t *ctx, int argc, char **argv) {
    lb_getopt_t g;
    int opt, recursive = 0, i, rc = 0, nsrc, no_target_dir = 0;
    char dest[LB_PATH_MAX];
    lb_stat_t ds;
    int dest_dir = 0;
    cp_preserve = cp_noclobber = cp_verbose = cp_follow = cp_links = 0;
    lb_getopt_init(&g, argc, argv, "rRfanpvLPT");
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'r' || opt == 'R' || opt == 'a') {
            recursive = 1;
            if (opt == 'a') cp_preserve = 1;
        } else if (opt == 'f') continue;
        else if (opt == 'p') cp_preserve = 1;
        else if (opt == 'n') cp_noclobber = 1;
        else if (opt == 'v') cp_verbose = 1;
        else if (opt == 'L') cp_follow = 1;
        else if (opt == 'P') cp_links = 1;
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
            dest_for(src, dest, dest_dir, target, sizeof(target)) != 0 ||
            copy_path(src, target, recursive) != 0) {
            char line[LB_PATH_MAX + 64];
            snprintf(line, sizeof(line), "cp: %s: %s\n", argv[i], lb_last_error());
            lb_puts_fd(ctx->fd_err, line);
            rc = 1;
        } else if (cp_verbose) {
            char line[LB_PATH_MAX * 2 + 8];
            snprintf(line, sizeof(line), "'%s' -> '%s'\n", argv[i], target);
            lb_puts_fd(ctx->fd_out, line);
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
            dest_for(src, dest, dest_dir, target, sizeof(target)) != 0) {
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
            remove_path_dir(path, recursive, force, dirs) != 0) {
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

enum {
    FP_NAME, FP_INAME, FP_PATH, FP_TYPE, FP_EMPTY, FP_MINDEPTH, FP_MAXDEPTH,
    FP_REGEX, FP_MTIME, FP_MMIN, FP_SIZE, FP_NEWER, FP_PERM,
    FP_USER, FP_GROUP, FP_XDEV,
    FP_PRUNE, FP_DELETE, FP_LS, FP_PRINT, FP_PRINT0, FP_EXEC,
    FP_AND, FP_OR, FP_NOT, FP_LP, FP_RP
};

typedef struct {
    int kind;
    char *s;
    long n;
    int cmp;
    int type;
    long long ref_mtime;
    char **exec_argv;
    int exec_argc;
} find_tok_t;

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
    find_tok_t *tok;
    int ntok;
    int prune;
    int want_delete;
    int has_action;
    const char *real;
    const char *shown;
    lb_stat_t st;
    int walk_depth;
    lb_ctx_t *ctx;
    int xdev;
    int64_t root_dev;
    int have_root_dev;
    int skip_action; /* short-circuit AND: evaluate but do not run side effects */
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

static int find_cmp_num(long long got, long long want, int cmp) {
    if (cmp > 0) return got > want;
    if (cmp < 0) return got < want;
    return got == want;
}

static long find_parse_num(const char *s, int *cmp, long *unit) {
    long v;
    *cmp = 0;
    if (unit) *unit = 1;
    if (!s) return 0;
    if (*s == '+') {
        *cmp = 1;
        s++;
    } else if (*s == '-') {
        *cmp = -1;
        s++;
    }
    v = atol(s);
    while (*s >= '0' && *s <= '9') s++;
    if (unit) {
        if (*s == 'c') *unit = 1;
        else if (*s == 'k') *unit = 1024;
        else if (*s == 'M') *unit = 1024 * 1024;
        else if (*s == 'G') *unit = 1024L * 1024L * 1024L;
        else *unit = 512;
    }
    return v;
}

static int find_or(find_opt_t *opt, int *ip);

static int find_pred(find_opt_t *opt, find_tok_t *t) {
    const char *base = base_name(opt->shown);
    switch (t->kind) {
    case FP_NAME: return name_match(t->s, base);
    case FP_INAME: return name_match_ci(t->s, base, 1);
    case FP_PATH: return name_match(t->s, opt->shown);
    case FP_TYPE:
        if (t->type == 1) return opt->st.is_reg;
        if (t->type == 2) return opt->st.is_dir;
        if (t->type == 3) return opt->st.is_lnk;
        return 0;
    case FP_EMPTY: return find_empty(opt->real, &opt->st);
    case FP_MINDEPTH: return opt->walk_depth >= t->n;
    case FP_MAXDEPTH: return opt->walk_depth <= t->n;
    case FP_REGEX: {
        regex_t re;
        int ok;
        if (regcomp(&re, t->s, REG_EXTENDED) != 0) return 0;
        ok = regexec(&re, opt->shown, 0, NULL, 0) == 0;
        regfree(&re);
        return ok;
    }
    case FP_MTIME: {
        long long mt = opt->st.mtime, at = 0, ct = 0;
        long long age;
        lb_file_times(opt->real, &at, &mt, &ct);
        age = lb_epoch_sec() - mt;
        return find_cmp_num(age / 86400, t->n, t->cmp);
    }
    case FP_MMIN: {
        long long mt = opt->st.mtime, at = 0, ct = 0;
        long long age;
        lb_file_times(opt->real, &at, &mt, &ct);
        age = lb_epoch_sec() - mt;
        return find_cmp_num(age / 60, t->n, t->cmp);
    }
    case FP_SIZE: {
        long long blocks;
        long unit = t->cmp == 99 ? 0 : 0;
        (void)unit;
        if (t->type == 'c') blocks = opt->st.size;
        else if (t->type == 'k') blocks = (opt->st.size + 1023) / 1024;
        else if (t->type == 'M') blocks = (opt->st.size + 1024 * 1024 - 1) / (1024 * 1024);
        else if (t->type == 'G') blocks = (opt->st.size + 1024LL * 1024 * 1024 - 1) / (1024LL * 1024 * 1024);
        else blocks = (opt->st.size + 511) / 512;
        return find_cmp_num(blocks, t->n, t->cmp);
    }
    case FP_NEWER: return opt->st.mtime > t->ref_mtime;
    case FP_USER: return opt->st.uid == (int)t->n;
    case FP_GROUP: return opt->st.gid == (int)t->n;
    case FP_XDEV: return 1;
    case FP_PERM: {
        unsigned mode = opt->st.mode & 07777;
        unsigned want = (unsigned)t->n;
        if (t->cmp == 1) return (mode & want) == want;
        if (t->cmp == 2) return (mode & want) != 0;
        return mode == want;
    }
    case FP_PRUNE:
        if (!opt->skip_action) opt->prune = 1;
        return 1;
    case FP_DELETE:
        if (!opt->skip_action) opt->want_delete = 1;
        return 1;
    case FP_LS: {
        if (!opt->skip_action) {
            char line[LB_PATH_MAX + 128];
            snprintf(line, sizeof(line), "%lld %o %d %d %lld %s\n",
                     (long long)opt->st.ino, opt->st.mode & 07777, opt->st.nlink,
                     opt->st.uid, (long long)opt->st.size, opt->shown);
            lb_puts_fd(opt->ctx->fd_out, line);
        }
        return 1;
    }
    case FP_PRINT:
        if (!opt->skip_action) {
            lb_puts_fd(opt->ctx->fd_out, opt->shown);
            lb_puts_fd(opt->ctx->fd_out, "\n");
        }
        return 1;
    case FP_PRINT0:
        if (!opt->skip_action) {
            lb_puts_fd(opt->ctx->fd_out, opt->shown);
            lb_write_all(opt->ctx->fd_out, "", 1);
        }
        return 1;
    case FP_EXEC: {
        char **av;
        char **owned;
        int i, rc;
        if (opt->skip_action) return 1;
        av = calloc((size_t)t->exec_argc + 1, sizeof(char *));
        owned = calloc((size_t)t->exec_argc + 1, sizeof(char *));
        if (!av || !owned) {
            free(av);
            free(owned);
            return 0;
        }
        for (i = 0; i < t->exec_argc; i++) {
            const char *src = t->exec_argv[i];
            const char *hit = strstr(src, "{}");
            if (strcmp(src, "{}") == 0) {
                owned[i] = malloc(strlen(opt->shown) + 1);
                if (owned[i]) strcpy(owned[i], opt->shown);
                av[i] = owned[i];
            } else if (hit) {
                size_t pre = (size_t)(hit - src);
                size_t post = strlen(hit + 2);
                size_t need = pre + strlen(opt->shown) + post + 1;
                owned[i] = malloc(need);
                if (owned[i]) {
                    memcpy(owned[i], src, pre);
                    memcpy(owned[i] + pre, opt->shown, strlen(opt->shown));
                    memcpy(owned[i] + pre + strlen(opt->shown), hit + 2, post + 1);
                    av[i] = owned[i];
                } else {
                    av[i] = (char *)src;
                }
            } else {
                av[i] = (char *)src;
            }
        }
        rc = lb_exec_argv(opt->ctx, t->exec_argc, av);
        for (i = 0; i < t->exec_argc; i++) free(owned[i]);
        free(av);
        free(owned);
        return rc == 0;
    }
    default:
        return 1;
    }
}

static int find_primary(find_opt_t *opt, int *ip) {
    find_tok_t *t;
    if (*ip >= opt->ntok) return 1;
    t = &opt->tok[*ip];
    if (t->kind == FP_NOT) {
        (*ip)++;
        return !find_primary(opt, ip);
    }
    if (t->kind == FP_LP) {
        int v;
        (*ip)++;
        v = find_or(opt, ip);
        if (*ip < opt->ntok && opt->tok[*ip].kind == FP_RP) (*ip)++;
        return v;
    }
    (*ip)++;
    return find_pred(opt, t);
}

static int find_and(find_opt_t *opt, int *ip) {
    int v = find_primary(opt, ip);
    while (*ip < opt->ntok) {
        int k = opt->tok[*ip].kind;
        int r;
        if (k == FP_OR || k == FP_RP) break;
        if (k == FP_AND) (*ip)++;
        /* GNU find short-circuits: failed -name must not run -exec/-print */
        if (!v) {
            int saved = opt->skip_action;
            opt->skip_action = 1;
            (void)find_primary(opt, ip);
            opt->skip_action = saved;
            continue;
        }
        r = find_primary(opt, ip);
        v = v && r;
    }
    return v;
}

static int find_or(find_opt_t *opt, int *ip) {
    int v = find_and(opt, ip);
    while (*ip < opt->ntok && opt->tok[*ip].kind == FP_OR) {
        int r;
        (*ip)++;
        r = find_and(opt, ip);
        v = v || r;
    }
    return v;
}

static int find_walk(lb_ctx_t *ctx, const char *real, const char *shown, find_opt_t *opt, int depth) {
    lb_stat_t st;
    const char *base = base_name(shown);
    int match = 1;
    if (lb_lstat(real, &st) != 0) return 1;
    if (!opt->have_root_dev) {
        opt->root_dev = st.dev;
        opt->have_root_dev = 1;
    }
    if (opt->ntok > 0) {
        int ip = 0;
        opt->ctx = ctx;
        opt->real = real;
        opt->shown = shown;
        opt->st = st;
        opt->walk_depth = depth;
        opt->prune = 0;
        opt->want_delete = 0;
        match = find_or(opt, &ip);
        if (match && !opt->has_action) {
            lb_puts_fd(ctx->fd_out, shown);
            lb_puts_fd(ctx->fd_out, "\n");
        }
        if (st.is_dir && !st.is_lnk && !opt->prune && (opt->maxdepth < 0 || depth < opt->maxdepth)) {
            lb_dir_t *dir = lb_opendir(real);
            lb_dirent_t ent;
            if (!dir) return 1;
            while (lb_readdir(dir, &ent) == 1) {
                char child_real[LB_PATH_MAX];
                char child_shown[LB_PATH_MAX];
                lb_stat_t cst;
                if (lb_path_join(real, ent.name, child_real, sizeof(child_real)) != 0) continue;
                if (snprintf(child_shown, sizeof(child_shown), "%s/%s", shown, ent.name) >= (int)sizeof(child_shown))
                    continue;
                if (opt->xdev && lb_lstat(child_real, &cst) == 0 && cst.dev != opt->root_dev) continue;
                find_walk(ctx, child_real, child_shown, opt, depth + 1);
            }
            lb_closedir(dir);
        }
        if (opt->want_delete) {
            if (st.is_dir && !st.is_lnk) lb_rmdir(real);
            else lb_unlink(real);
        }
        return 0;
    }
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
                    const char *src = opt->exec_argv[i];
                    const char *hit = strstr(src, "{}");
                    if (strcmp(src, "{}") == 0) {
                        owned[i] = malloc(strlen(shown) + 1);
                        if (owned[i]) strcpy(owned[i], shown);
                        av[i] = owned[i];
                    } else if (hit) {
                        size_t pre = (size_t)(hit - src);
                        size_t post = strlen(hit + 2);
                        size_t need = pre + strlen(shown) + post + 1;
                        owned[i] = malloc(need);
                        if (owned[i]) {
                            memcpy(owned[i], src, pre);
                            memcpy(owned[i] + pre, shown, strlen(shown));
                            memcpy(owned[i] + pre + strlen(shown), hit + 2, post + 1);
                            av[i] = owned[i];
                        } else av[i] = (char *)src;
                    } else {
                        av[i] = (char *)src;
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
            lb_stat_t cst;
            if (lb_path_join(real, ent.name, child_real, sizeof(child_real)) != 0) continue;
            if (snprintf(child_shown, sizeof(child_shown), "%s/%s", shown, ent.name) >= (int)sizeof(child_shown))
                continue;
            if (opt->xdev && lb_lstat(child_real, &cst) == 0 && cst.dev != opt->root_dev) continue;
            find_walk(ctx, child_real, child_shown, opt, depth + 1);
        }
        lb_closedir(dir);
    }
    return 0;
}

static int find_push(find_opt_t *opt, find_tok_t tok) {
    find_tok_t *nt = realloc(opt->tok, (size_t)(opt->ntok + 1) * sizeof(find_tok_t));
    if (!nt) return -1;
    opt->tok = nt;
    opt->tok[opt->ntok++] = tok;
    return 0;
}

int lb_applet_find(lb_ctx_t *ctx, int argc, char **argv) {
    const char *starts[32];
    int nstart = 0;
    int i = 1;
    find_opt_t opt;
    regex_t re;
    char real[LB_PATH_MAX];
    memset(&opt, 0, sizeof(opt));
    opt.maxdepth = -1;
    while (i < argc && argv[i][0] != '-' && strcmp(argv[i], "!") != 0 && strcmp(argv[i], "(") != 0 &&
           strcmp(argv[i], ")") != 0) {
        if (nstart < 32) starts[nstart++] = argv[i];
        i++;
    }
    if (nstart == 0) starts[nstart++] = ".";
    while (i < argc) {
        find_tok_t tok;
        memset(&tok, 0, sizeof(tok));
        if (strcmp(argv[i], "-a") == 0 || strcmp(argv[i], "-and") == 0) {
            tok.kind = FP_AND;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-o") == 0 || strcmp(argv[i], "-or") == 0) {
            tok.kind = FP_OR;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-not") == 0 || strcmp(argv[i], "!") == 0) {
            tok.kind = FP_NOT;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "(") == 0) {
            tok.kind = FP_LP;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], ")") == 0) {
            tok.kind = FP_RP;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-name") == 0 && i + 1 < argc) {
            tok.kind = FP_NAME;
            tok.s = argv[++i];
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-iname") == 0 && i + 1 < argc) {
            tok.kind = FP_INAME;
            tok.s = argv[++i];
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-path") == 0 && i + 1 < argc) {
            tok.kind = FP_PATH;
            tok.s = argv[++i];
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-mindepth") == 0 && i + 1 < argc) {
            tok.kind = FP_MINDEPTH;
            tok.n = atoi(argv[++i]);
            opt.mindepth = (int)tok.n;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-maxdepth") == 0 && i + 1 < argc) {
            tok.kind = FP_MAXDEPTH;
            tok.n = atoi(argv[++i]);
            opt.maxdepth = (int)tok.n;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-print") == 0) {
            tok.kind = FP_PRINT;
            opt.has_action = 1;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-print0") == 0) {
            tok.kind = FP_PRINT0;
            opt.has_action = 1;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-empty") == 0) {
            tok.kind = FP_EMPTY;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-xdev") == 0) {
            tok.kind = FP_XDEV;
            opt.xdev = 1;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-user") == 0 && i + 1 < argc) {
            int uid = 0, gid = 0;
            tok.kind = FP_USER;
            if (lb_lookup_user(argv[++i], &uid, &gid) != 0) {
                lb_puts_fd(ctx->fd_err, "find: unknown user\n");
                free(opt.tok);
                return 1;
            }
            tok.n = uid;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-group") == 0 && i + 1 < argc) {
            int gid = 0;
            tok.kind = FP_GROUP;
            if (lb_lookup_group(argv[++i], &gid) != 0) {
                lb_puts_fd(ctx->fd_err, "find: unknown group\n");
                free(opt.tok);
                return 1;
            }
            tok.n = gid;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-type") == 0 && i + 1 < argc) {
            tok.kind = FP_TYPE;
            i++;
            if (strcmp(argv[i], "f") == 0) tok.type = 1;
            else if (strcmp(argv[i], "d") == 0) tok.type = 2;
            else if (strcmp(argv[i], "l") == 0) tok.type = 3;
            else {
                lb_puts_fd(ctx->fd_err, "find: invalid type\n");
                free(opt.tok);
                return 1;
            }
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-regex") == 0 && i + 1 < argc) {
            tok.kind = FP_REGEX;
            tok.s = argv[++i];
            find_push(&opt, tok);
            i++;
            continue;
        }
        if ((strcmp(argv[i], "-mtime") == 0 || strcmp(argv[i], "-mmin") == 0 || strcmp(argv[i], "-size") == 0) &&
            i + 1 < argc) {
            const char *which = argv[i];
            const char *arg = argv[++i];
            int cmp = 0;
            long unit = 1;
            tok.n = find_parse_num(arg, &cmp, strcmp(which, "-size") == 0 ? &unit : NULL);
            tok.cmp = cmp;
            if (strcmp(which, "-mtime") == 0) tok.kind = FP_MTIME;
            else if (strcmp(which, "-mmin") == 0) tok.kind = FP_MMIN;
            else {
                const char *p = arg;
                tok.kind = FP_SIZE;
                if (*p == '+' || *p == '-') p++;
                while (*p >= '0' && *p <= '9') p++;
                tok.type = *p ? *p : 0;
                (void)unit;
            }
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-newer") == 0 && i + 1 < argc) {
            char path[LB_PATH_MAX];
            lb_stat_t st;
            tok.kind = FP_NEWER;
            if (lb_path_resolve(ctx, argv[++i], path, sizeof(path)) != 0 || lb_stat(path, &st) != 0) {
                lb_puts_fd(ctx->fd_err, "find: cannot stat -newer file\n");
                free(opt.tok);
                return 1;
            }
            tok.ref_mtime = st.mtime;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-perm") == 0 && i + 1 < argc) {
            const char *arg = argv[++i];
            tok.kind = FP_PERM;
            if (*arg == '-') {
                tok.cmp = 1;
                arg++;
            } else if (*arg == '/') {
                tok.cmp = 2;
                arg++;
            }
            tok.n = strtol(arg, NULL, 8);
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-prune") == 0) {
            tok.kind = FP_PRUNE;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-delete") == 0) {
            tok.kind = FP_DELETE;
            opt.has_action = 1;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-ls") == 0) {
            tok.kind = FP_LS;
            opt.has_action = 1;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-exec") == 0) {
            int start_exec = i + 1;
            int end_exec = start_exec;
            while (end_exec < argc && strcmp(argv[end_exec], ";") != 0) end_exec++;
            if (end_exec >= argc || end_exec == start_exec) {
                lb_puts_fd(ctx->fd_err, "find: -exec needs a command ending with ;\n");
                free(opt.tok);
                return 1;
            }
            tok.kind = FP_EXEC;
            tok.exec_argv = argv + start_exec;
            tok.exec_argc = end_exec - start_exec;
            opt.has_action = 1;
            find_push(&opt, tok);
            i = end_exec + 1;
            continue;
        }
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
            else if (strcmp(argv[i], "l") == 0) tok.type = 3;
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
            free(opt.tok);
            return 1;
        }
        i++;
    }
    {
        int s;
        for (s = 0; s < nstart; s++) {
            if (lb_path_resolve(ctx, starts[s], real, sizeof(real)) != 0) {
                free(opt.tok);
                return 1;
            }
            find_walk(ctx, real, starts[s], &opt, 0);
        }
    }
    free(opt.tok);
    if (opt.re) regfree(&re);
    return 0;
}

