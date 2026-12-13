#include "internal.h"
#include "packio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fail_cmd(lb_ctx_t *ctx, const char *name) {
    char line[256];
    snprintf(line, sizeof(line), "%s: %s\n", name, lb_last_error());
    lb_puts_fd(ctx->fd_err, line);
    return 1;
}

static unsigned long parse_num(const char *s) {
    unsigned long v = (unsigned long)strtoul(s, NULL, 10);
    if (strstr(s, "k") || strstr(s, "K")) v *= 1024;
    else if (strstr(s, "m") || strstr(s, "M")) v *= 1024 * 1024;
    return v;
}

int lb_applet_dd(lb_ctx_t *ctx, int argc, char **argv) {
    const char *in_name = NULL, *out_name = NULL;
    unsigned long bs = 512, count = 0, skip = 0, seek = 0;
    int in_fd = ctx->fd_in, out_fd = ctx->fd_out;
    int close_in = 0, close_out = 0;
    unsigned long copied = 0;
    char *buf;
    int i;
    char path[LB_PATH_MAX];
    for (i = 1; i < argc; i++) {
        if (strncmp(argv[i], "if=", 3) == 0) in_name = argv[i] + 3;
        else if (strncmp(argv[i], "of=", 3) == 0) out_name = argv[i] + 3;
        else if (strncmp(argv[i], "bs=", 3) == 0) bs = parse_num(argv[i] + 3);
        else if (strncmp(argv[i], "count=", 6) == 0) count = parse_num(argv[i] + 6);
        else if (strncmp(argv[i], "skip=", 5) == 0) skip = parse_num(argv[i] + 5);
        else if (strncmp(argv[i], "seek=", 5) == 0) seek = parse_num(argv[i] + 5);
    }
    if (bs == 0) bs = 512;
    if (in_name) {
        if (lb_path_resolve(ctx, in_name, path, sizeof(path)) != 0) return 1;
        in_fd = lb_open(path, LB_O_RDONLY, 0);
        if (in_fd < 0) return fail_cmd(ctx, "dd");
        close_in = 1;
    }
    if (out_name) {
        if (lb_path_resolve(ctx, out_name, path, sizeof(path)) != 0) {
            if (close_in) lb_close(in_fd);
            return 1;
        }
        out_fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0666);
        if (out_fd < 0) {
            if (close_in) lb_close(in_fd);
            return fail_cmd(ctx, "dd");
        }
        close_out = 1;
    }
    buf = malloc(bs ? bs : 512);
    if (!buf) return 1;
    for (i = 0; i < (int)skip; i++) {
        unsigned long left = bs;
        while (left) {
            int r = lb_read(in_fd, buf, left > 4096 ? 4096 : (size_t)left);
            if (r <= 0) break;
            left -= (unsigned long)r;
        }
    }
    if (seek && close_out) {
        unsigned long skip_bytes = seek * bs;
        unsigned long left = skip_bytes;
        /* recreate is already truncated; write zeros for seek */
        memset(buf, 0, bs);
        while (left) {
            size_t chunk = left > bs ? (size_t)bs : (size_t)left;
            if (lb_write_all(out_fd, buf, chunk) != 0) break;
            left -= (unsigned long)chunk;
        }
    }
    while (count == 0 || copied < count) {
        int r = lb_read(in_fd, buf, (size_t)bs);
        if (r < 0) {
            free(buf);
            if (close_in) lb_close(in_fd);
            if (close_out) lb_close(out_fd);
            return fail_cmd(ctx, "dd");
        }
        if (r == 0) break;
        if (lb_write_all(out_fd, buf, (size_t)r) != 0) {
            free(buf);
            if (close_in) lb_close(in_fd);
            if (close_out) lb_close(out_fd);
            return 1;
        }
        copied++;
        if ((unsigned long)r < bs && count == 0) break;
    }
    free(buf);
    if (close_in) lb_close(in_fd);
    if (close_out) lb_close(out_fd);
    return 0;
}

static int df_human;
static int df_inodes;
static int df_type;
static int df_posix;

static void size_human(unsigned long kb, char *out, size_t n) {
    if (kb >= 1024UL * 1024UL) snprintf(out, n, "%.1fG", (double)kb / (1024.0 * 1024.0));
    else if (kb >= 1024UL) snprintf(out, n, "%.1fM", (double)kb / 1024.0);
    else snprintf(out, n, "%luK", kb);
}

static int df_one(lb_ctx_t *ctx, const char *shown, const char *path) {
    unsigned long total = 0, avail = 0, inodes = 0, ifree = 0;
    char line[LB_PATH_MAX + 160];
    char a[32], b[32];
    char fstype[64];
    fstype[0] = 0;
    if (lb_fs_info(path, &total, &avail, &inodes, &ifree, fstype, sizeof(fstype)) != 0) return fail_cmd(ctx, "df");
    if (df_inodes) {
        snprintf(line, sizeof(line), "%s %lu %lu %lu\n", shown, inodes, inodes > ifree ? inodes - ifree : 0, ifree);
        return lb_puts_fd(ctx->fd_out, line) == 0 ? 0 : 1;
    }
    if (df_posix) {
        unsigned long used = total > avail ? total - avail : 0;
        int pct = total ? (int)((used * 100UL) / total) : 0;
        if (df_type)
            snprintf(line, sizeof(line), "%s %s %lu %lu %lu %d%% %s\n", shown, fstype, total, used, avail, pct, shown);
        else
            snprintf(line, sizeof(line), "%s %lu %lu %lu %d%% %s\n", shown, total, used, avail, pct, shown);
        return lb_puts_fd(ctx->fd_out, line) == 0 ? 0 : 1;
    }
    if (df_human) {
        size_human(total, a, sizeof(a));
        size_human(avail, b, sizeof(b));
        if (df_type) snprintf(line, sizeof(line), "%s %s %s %s\n", shown, fstype, a, b);
        else snprintf(line, sizeof(line), "%s %s %s\n", shown, a, b);
    } else {
        if (df_type) snprintf(line, sizeof(line), "%s %s %lu %lu\n", shown, fstype, total, avail);
        else snprintf(line, sizeof(line), "%s %lu %lu\n", shown, total, avail);
    }
    return lb_puts_fd(ctx->fd_out, line) == 0 ? 0 : 1;
}

int lb_applet_df(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0, start = 1;
    df_human = 0;
    df_inodes = 0;
    df_type = 0;
    df_posix = 0;
    while (start < argc && argv[start][0] == '-' && argv[start][1]) {
        const char *o;
        for (o = argv[start] + 1; *o; o++) {
            if (*o == 'h') df_human = 1;
            else if (*o == 'i') df_inodes = 1;
            else if (*o == 'T') df_type = 1;
            else if (*o == 'P') df_posix = 1;
        }
        start++;
    }
    if (start >= argc) {
        char path[LB_PATH_MAX];
        if (lb_path_resolve(ctx, ".", path, sizeof(path)) != 0) return 1;
        return df_one(ctx, ".", path);
    }
    for (i = start; i < argc; i++) {
        char path[LB_PATH_MAX];
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) {
            rc = 1;
            continue;
        }
        if (df_one(ctx, argv[i], path) != 0) rc = 1;
    }
    return rc;
}

int lb_applet_stat(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0, start = 1;
    const char *fmt = NULL;
    int terse = 0;
    if (argc >= 2 && strcmp(argv[1], "-t") == 0) {
        terse = 1;
        start = 2;
    }
    if (argc >= 3 && strcmp(argv[1], "-c") == 0) {
        fmt = argv[2];
        start = 3;
    }
    if (argc >= 4 && strcmp(argv[1], "-t") == 0 && strcmp(argv[2], "-c") == 0) {
        terse = 1;
        fmt = argv[3];
        start = 4;
    }
    if (start >= argc) {
        lb_puts_fd(ctx->fd_err, "stat: missing operand\n");
        return 1;
    }
    for (i = start; i < argc; i++) {
        char path[LB_PATH_MAX];
        lb_stat_t st;
        char line[LB_PATH_MAX + 128];
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0 || lb_lstat(path, &st) != 0) {
            fail_cmd(ctx, "stat");
            rc = 1;
            continue;
        }
        if (fmt) {
            const char *p = fmt;
            while (*p) {
                if (p[0] == '%' && p[1]) {
                    if (p[1] == 'n') lb_puts_fd(ctx->fd_out, argv[i]);
                    else if (p[1] == 's') {
                        snprintf(line, sizeof(line), "%lld", (long long)st.size);
                        lb_puts_fd(ctx->fd_out, line);
                    } else if (p[1] == 'a') {
                        snprintf(line, sizeof(line), "%o", st.mode & 07777);
                        lb_puts_fd(ctx->fd_out, line);
                    } else if (p[1] == 'u') {
                        snprintf(line, sizeof(line), "%d", st.uid);
                        lb_puts_fd(ctx->fd_out, line);
                    } else if (p[1] == 'g') {
                        snprintf(line, sizeof(line), "%d", st.gid);
                        lb_puts_fd(ctx->fd_out, line);
                    } else if (p[1] == 'F') {
                        const char *kind = st.is_lnk ? "symbolic link" : st.is_dir ? "directory" : "regular file";
                        lb_puts_fd(ctx->fd_out, kind);
                    } else if (p[1] == 'i') {
                        snprintf(line, sizeof(line), "%lld", (long long)st.ino);
                        lb_puts_fd(ctx->fd_out, line);
                    } else if (p[1] == 'h') {
                        snprintf(line, sizeof(line), "%d", st.nlink);
                        lb_puts_fd(ctx->fd_out, line);
                    } else if (p[1] == 'x' || p[1] == 'y' || p[1] == 'z') {
                        long long at = 0, mt = st.mtime, ct = 0;
                        lb_file_times(path, &at, &mt, &ct);
                        if (p[1] == 'x') snprintf(line, sizeof(line), "%lld", at);
                        else if (p[1] == 'y') snprintf(line, sizeof(line), "%lld", mt);
                        else snprintf(line, sizeof(line), "%lld", ct);
                        lb_puts_fd(ctx->fd_out, line);
                    }
                    p += 2;
                    continue;
                }
                lb_write_all(ctx->fd_out, p, 1);
                p++;
            }
            lb_puts_fd(ctx->fd_out, "\n");
            continue;
        }
        if (terse) {
            snprintf(line, sizeof(line), "%s %lld %o %d %d %lld %d\n",
                     argv[i], (long long)st.size, st.mode & 07777, st.uid, st.gid,
                     (long long)st.ino, st.nlink);
        } else {
            snprintf(line, sizeof(line), "File: %s\nSize: %lld\nMode: %o\nUid: %d\nGid: %d\n",
                     argv[i], (long long)st.size, st.mode & 07777, st.uid, st.gid);
        }
        lb_puts_fd(ctx->fd_out, line);
    }
    return rc;
}

int lb_applet_readlink(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    char target[LB_PATH_MAX];
    const char *name = NULL;
    int canon = 0, nonewline = 0, must_exist = 0, missing_ok = 0;
    int i;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] != '-' || !argv[i][1]) {
            name = argv[i];
            break;
        }
        if (strchr(argv[i], 'f')) canon = 1;
        if (strchr(argv[i], 'n')) nonewline = 1;
        if (strchr(argv[i], 'e')) {
            must_exist = 1;
            canon = 1;
        }
        if (strchr(argv[i], 'm')) {
            missing_ok = 1;
            canon = 1;
        }
    }
    if (!name) return 1;
    if (lb_path_resolve(ctx, name, path, sizeof(path)) != 0) return 1;
    if (must_exist) {
        lb_stat_t st;
        if (lb_stat(path, &st) != 0) return 1;
    }
    if (canon) {
        if (lb_realpath(path, target, sizeof(target)) != 0) {
            if (!missing_ok) return fail_cmd(ctx, "readlink");
            snprintf(target, sizeof(target), "%s", path);
        }
    } else if (lb_readlink(path, target, sizeof(target)) != 0) {
        return fail_cmd(ctx, "readlink");
    }
    lb_puts_fd(ctx->fd_out, target);
    if (!nonewline) lb_puts_fd(ctx->fd_out, "\n");
    return 0;
}

int lb_applet_realpath(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0;
    if (argc < 2) return 1;
    for (i = 1; i < argc; i++) {
        char path[LB_PATH_MAX];
        char out[LB_PATH_MAX];
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0 ||
            lb_realpath(path, out, sizeof(out)) != 0) {
            fail_cmd(ctx, "realpath");
            rc = 1;
            continue;
        }
        lb_puts_fd(ctx->fd_out, out);
        lb_puts_fd(ctx->fd_out, "\n");
    }
    return rc;
}

int lb_applet_mktemp(lb_ctx_t *ctx, int argc, char **argv) {
    char templ[LB_PATH_MAX];
    char path[LB_PATH_MAX];
    char shown[LB_PATH_MAX];
    char built[LB_PATH_MAX];
    const char *src = NULL;
    const char *tmpdir = NULL;
    const char *prefix = "tmp.";
    int directory = 0;
    int i, attempt;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-d") == 0 || strcmp(argv[i], "--directory") == 0) {
            directory = 1;
        } else if (strcmp(argv[i], "-t") == 0) {
            /* force template under TMPDIR (GNU/BusyBox) */
        } else if (strcmp(argv[i], "--tmpdir") == 0) {
            if (i + 1 < argc && argv[i + 1][0] != '-') tmpdir = argv[++i];
        } else if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) {
            tmpdir = argv[++i];
        } else if (strncmp(argv[i], "--tmpdir=", 9) == 0) {
            tmpdir = argv[i] + 9;
        } else if (argv[i][0] == '-') {
            lb_puts_fd(ctx->fd_err, "mktemp: invalid option\n");
            return 1;
        } else {
            src = argv[i];
        }
    }
    if (!tmpdir) {
        if (lb_ctx_env_get(ctx, "TMPDIR", &tmpdir) != 0 || !tmpdir || !tmpdir[0]) {
            if (lb_ctx_env_get(ctx, "TMP", &tmpdir) != 0 || !tmpdir || !tmpdir[0]) {
                if (lb_ctx_env_get(ctx, "TEMP", &tmpdir) != 0 || !tmpdir || !tmpdir[0])
                    tmpdir = "/tmp";
            }
        }
    }
    if (!src) {
        snprintf(built, sizeof(built), "%s/%sXXXXXX", tmpdir, prefix);
        src = built;
    } else if (!strchr(src, '/') && !strchr(src, '\\')) {
        /* relative template → under TMPDIR */
        snprintf(built, sizeof(built), "%s/%s", tmpdir, src);
        src = built;
    }
    snprintf(shown, sizeof(shown), "%s", src);
    if (lb_path_resolve(ctx, src, templ, sizeof(templ)) != 0) return 1;
    for (attempt = 0; attempt < 64; attempt++) {
        char *p;
        unsigned seed = (unsigned)lb_getpid() * 1103515245u + (unsigned)lb_now_ms() + (unsigned)attempt * 97u;
        int fd;
        lb_stat_t st;
        snprintf(path, sizeof(path), "%s", templ);
        snprintf(shown, sizeof(shown), "%s", src);
        p = strstr(path, "XXXXXX");
        if (!p) {
            lb_puts_fd(ctx->fd_err, "mktemp: template needs XXXXXX\n");
            return 1;
        }
        {
            char *q = strstr(shown, "XXXXXX");
            int k;
            for (k = 0; k < 6; k++) {
                seed = seed * 1103515245u + 12345u;
                p[k] = (char)('a' + (seed % 26));
                if (q) q[k] = p[k];
            }
        }
        if (lb_stat(path, &st) == 0) continue;
        lb_pack_mkdir_parents(path);
        if (directory) {
            if (lb_mkdir(path) != 0) continue;
        } else {
            fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0600);
            if (fd < 0) continue;
            lb_close(fd);
        }
        /* Print the resolved path that was actually created. On Windows,
         * templates like /tmp/fooXXXXXX bind to a drive root; printing the
         * unresolved form breaks host shells (MSYS /tmp ≠ D:/tmp). */
        lb_puts_fd(ctx->fd_out, path);
        lb_puts_fd(ctx->fd_out, "\n");
        return 0;
    }
    lb_puts_fd(ctx->fd_err, directory ? "mktemp: cannot create directory\n" : "mktemp: cannot create file\n");
    return 1;
}

int lb_applet_id(lb_ctx_t *ctx, int argc, char **argv) {
    int uid = 0, euid = 0, gid = 0, egid = 0;
    char user[128];
    char line[256];
    int want_u = 0, want_g = 0, want_n = 0, want_G = 0, want_r = 0, i;
    if (lb_identity(&uid, &euid, &gid, &egid, user, sizeof(user)) != 0) return fail_cmd(ctx, "id");
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-') continue;
        for (a++; *a; a++) {
            if (*a == 'u') want_u = 1;
            else if (*a == 'g') want_g = 1;
            else if (*a == 'n') want_n = 1;
            else if (*a == 'G') want_G = 1;
            else if (*a == 'r') want_r = 1;
        }
    }
    if (want_u) {
        if (want_n) snprintf(line, sizeof(line), "%s\n", user);
        else snprintf(line, sizeof(line), "%d\n", want_r ? uid : euid);
        return lb_puts_fd(ctx->fd_out, line) == 0 ? 0 : 1;
    }
    if (want_G) {
        char groups[512];
        if (want_n) {
            if (lb_groups(groups, sizeof(groups)) != 0) return fail_cmd(ctx, "id");
        } else if (lb_group_ids(groups, sizeof(groups)) != 0) {
            return fail_cmd(ctx, "id");
        }
        lb_puts_fd(ctx->fd_out, groups);
        if (!strchr(groups, '\n')) lb_puts_fd(ctx->fd_out, "\n");
        return 0;
    }
    if (want_g) {
        int shown = want_r ? gid : egid;
        if (want_n) {
            char gname[128];
            lb_group_name(shown, gname, sizeof(gname));
            snprintf(line, sizeof(line), "%s\n", gname);
        } else {
            snprintf(line, sizeof(line), "%d\n", shown);
        }
        return lb_puts_fd(ctx->fd_out, line) == 0 ? 0 : 1;
    }
    snprintf(line, sizeof(line), "uid=%d gid=%d euid=%d egid=%d %s\n", uid, gid, euid, egid, user);
    return lb_puts_fd(ctx->fd_out, line) == 0 ? 0 : 1;
}

int lb_applet_whoami(lb_ctx_t *ctx, int argc, char **argv) {
    char user[128];
    (void)argc;
    (void)argv;
    if (lb_identity(NULL, NULL, NULL, NULL, user, sizeof(user)) != 0) return fail_cmd(ctx, "whoami");
    lb_puts_fd(ctx->fd_out, user);
    lb_puts_fd(ctx->fd_out, "\n");
    return 0;
}

int lb_applet_tty(lb_ctx_t *ctx, int argc, char **argv) {
    char name[256];
    (void)argc;
    (void)argv;
    if (lb_ttyname(ctx->fd_in, name, sizeof(name)) != 0) {
        lb_puts_fd(ctx->fd_out, "not a tty\n");
        return 1;
    }
    lb_puts_fd(ctx->fd_out, name);
    lb_puts_fd(ctx->fd_out, "\n");
    return 0;
}
