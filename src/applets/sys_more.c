#include "internal.h"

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

static int df_one(lb_ctx_t *ctx, const char *shown, const char *path) {
    unsigned long total = 0, avail = 0;
    char line[LB_PATH_MAX + 80];
    if (lb_fs_usage(path, &total, &avail) != 0) return fail_cmd(ctx, "df");
    snprintf(line, sizeof(line), "%s %lu %lu\n", shown, total, avail);
    return lb_puts_fd(ctx->fd_out, line) == 0 ? 0 : 1;
}

int lb_applet_df(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0;
    if (argc < 2) {
        char path[LB_PATH_MAX];
        if (lb_path_resolve(ctx, ".", path, sizeof(path)) != 0) return 1;
        return df_one(ctx, ".", path);
    }
    for (i = 1; i < argc; i++) {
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
    int i, rc = 0;
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "stat: missing operand\n");
        return 1;
    }
    for (i = 1; i < argc; i++) {
        char path[LB_PATH_MAX];
        lb_stat_t st;
        char line[LB_PATH_MAX + 128];
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0 || lb_lstat(path, &st) != 0) {
            fail_cmd(ctx, "stat");
            rc = 1;
            continue;
        }
        snprintf(line, sizeof(line), "File: %s\nSize: %lld\nMode: %o\nUid: %d\nGid: %d\n",
                 argv[i], (long long)st.size, st.mode & 07777, st.uid, st.gid);
        lb_puts_fd(ctx->fd_out, line);
    }
    return rc;
}

int lb_applet_readlink(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    char target[LB_PATH_MAX];
    const char *name;
    int canon = 0;
    if (argc < 2) return 1;
    name = argv[1];
    if (strcmp(argv[1], "-f") == 0) {
        if (argc < 3) return 1;
        canon = 1;
        name = argv[2];
    }
    if (lb_path_resolve(ctx, name, path, sizeof(path)) != 0) return 1;
    if (canon) {
        if (lb_realpath(path, target, sizeof(target)) != 0) return fail_cmd(ctx, "readlink");
    } else if (lb_readlink(path, target, sizeof(target)) != 0) {
        return fail_cmd(ctx, "readlink");
    }
    lb_puts_fd(ctx->fd_out, target);
    lb_puts_fd(ctx->fd_out, "\n");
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
    const char *src = argc > 1 ? argv[1] : "tmp.XXXXXX";
    int attempt;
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
        fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0600);
        if (fd < 0) continue;
        lb_close(fd);
        lb_puts_fd(ctx->fd_out, shown);
        lb_puts_fd(ctx->fd_out, "\n");
        return 0;
    }
    lb_puts_fd(ctx->fd_err, "mktemp: cannot create file\n");
    return 1;
}

int lb_applet_id(lb_ctx_t *ctx, int argc, char **argv) {
    int uid = 0, euid = 0, gid = 0, egid = 0;
    char user[128];
    char line[256];
    (void)argc;
    (void)argv;
    if (lb_identity(&uid, &euid, &gid, &egid, user, sizeof(user)) != 0) return fail_cmd(ctx, "id");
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
