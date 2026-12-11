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

static char *read_all(int fd, size_t *outn) {
    size_t cap = 1024, n = 0;
    char *buf = malloc(cap);
    if (!buf) return NULL;
    for (;;) {
        int r;
        if (n + 512 + 1 > cap) {
            char *nb;
            if (lb_size_grow(cap, n + 512 + 1, &cap) != 0) {
                free(buf);
                return NULL;
            }
            nb = realloc(buf, cap);
            if (!nb) {
                free(buf);
                return NULL;
            }
            buf = nb;
        }
        r = lb_read(fd, buf + n, 512);
        if (r < 0) {
            free(buf);
            return NULL;
        }
        if (r == 0) break;
        n += (size_t)r;
    }
    buf[n] = 0;
    if (outn) *outn = n;
    return buf;
}

static char *read_path(const char *path, size_t *outn) {
    int fd = lb_open(path, LB_O_RDONLY, 0);
    char *buf;
    if (fd < 0) return NULL;
    buf = read_all(fd, outn);
    lb_close(fd);
    return buf;
}

static int write_path(const char *path, const char *data, size_t n) {
    int fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0644);
    int rc;
    if (fd < 0) return -1;
    rc = lb_write_all(fd, data, n);
    lb_close(fd);
    return rc;
}

static void ensure_cron_dir(lb_ctx_t *ctx) {
    char path[LB_PATH_MAX];
    if (lb_path_resolve(ctx, "var", path, sizeof(path)) == 0) lb_mkdir(path);
    if (lb_path_resolve(ctx, "var/spool", path, sizeof(path)) == 0) lb_mkdir(path);
    if (lb_path_resolve(ctx, "var/spool/cron", path, sizeof(path)) == 0) lb_mkdir(path);
}

static int cron_path(lb_ctx_t *ctx, char *path, size_t n) {
    return lb_path_resolve(ctx, "var/spool/cron/crontab", path, n);
}

int lb_applet_crontab(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    int i;
    int list = 0, remove = 0;
    const char *file = NULL;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-l") == 0) list = 1;
        else if (strcmp(argv[i], "-r") == 0) remove = 1;
        else if (strcmp(argv[i], "-") == 0) file = "-";
        else if (argv[i][0] != '-') file = argv[i];
    }
    ensure_cron_dir(ctx);
    if (cron_path(ctx, path, sizeof(path)) != 0) return 1;
    if (list) {
        char *text = read_path(path, NULL);
        if (!text) return fail_cmd(ctx, "crontab");
        lb_puts_fd(ctx->fd_out, text);
        free(text);
        return 0;
    }
    if (remove) {
        lb_unlink(path);
        return 0;
    }
    if (!file) return 1;
    if (strcmp(file, "-") == 0) {
        size_t n = 0;
        char *text = read_all(ctx->fd_in, &n);
        int rc;
        if (!text) return 1;
        rc = write_path(path, text, n);
        free(text);
        return rc == 0 ? 0 : 1;
    }
    {
        char src[LB_PATH_MAX];
        size_t n = 0;
        char *text;
        int rc;
        if (lb_path_resolve(ctx, file, src, sizeof(src)) != 0) return 1;
        text = read_path(src, &n);
        if (!text) return fail_cmd(ctx, "crontab");
        rc = write_path(path, text, n);
        free(text);
        return rc == 0 ? 0 : 1;
    }
}

static int field_due(const char *field, int value) {
    if (!field) return 0;
    if (strcmp(field, "*") == 0) return 1;
    return atoi(field) == value;
}

int lb_applet_crond(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    char *text;
    char *line;
    (void)argc;
    (void)argv;
    if (cron_path(ctx, path, sizeof(path)) != 0) return 1;
    text = read_path(path, NULL);
    if (!text) return fail_cmd(ctx, "crond");
    line = text;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        char copy[1024];
        char *tok[6];
        int nt = 0;
        char *p;
        if (nl) *nl = 0;
        snprintf(copy, sizeof(copy), "%s", line);
        p = copy;
        while (*p && nt < 5) {
            while (*p == ' ' || *p == '\t') p++;
            if (!*p) break;
            tok[nt++] = p;
            while (*p && *p != ' ' && *p != '\t') p++;
            if (*p) *p++ = 0;
        }
        while (*p == ' ' || *p == '\t') p++;
        if (nt == 5 && copy[0] != '#' && *p) {
            if (strcmp(tok[0], "*") == 0 || field_due(tok[0], atoi(tok[0]))) {
                lb_sh_exec_script(ctx, p);
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    free(text);
    return 0;
}

int lb_applet_inetd(lb_ctx_t *ctx, int argc, char **argv) {
    const char *file = NULL;
    char path[LB_PATH_MAX];
    lb_stat_t st;
    int i;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        file = argv[i];
    }
    if (!file) file = "etc/inetd.conf";
    if (lb_path_resolve(ctx, file, path, sizeof(path)) != 0) return 1;
    if (lb_stat(path, &st) != 0) return fail_cmd(ctx, "inetd");
    return 0;
}

int lb_applet_telnetd(lb_ctx_t *ctx, int argc, char **argv) {
    int port = 23;
    int i, fd, bound = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) port = atoi(argv[++i]);
    }
    fd = lb_tcp_listen(NULL, port, &bound);
    if (fd < 0) return fail_cmd(ctx, "telnetd");
    if (!lb_isatty(ctx->fd_in)) {
        lb_close(fd);
        return 0;
    }
    for (;;) {
        int c = lb_tcp_accept(fd);
        if (c < 0) break;
        lb_close(c);
    }
    lb_close(fd);
    return 0;
}

static int serve_dir(lb_ctx_t *ctx, int argc, char **argv, const char *name) {
    const char *dir = NULL;
    char path[LB_PATH_MAX];
    lb_stat_t st;
    int i;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        dir = argv[i];
    }
    if (!dir) return 0;
    if (lb_path_resolve(ctx, dir, path, sizeof(path)) != 0) return 1;
    if (lb_stat(path, &st) != 0 || !st.is_dir) return fail_cmd(ctx, name);
    return 0;
}

int lb_applet_tftpd(lb_ctx_t *ctx, int argc, char **argv) {
    return serve_dir(ctx, argc, argv, "tftpd");
}

int lb_applet_ftpd(lb_ctx_t *ctx, int argc, char **argv) {
    return serve_dir(ctx, argc, argv, "ftpd");
}

int lb_applet_acpid(lb_ctx_t *ctx, int argc, char **argv) {
    (void)ctx;
    (void)argc;
    (void)argv;
    return 0;
}

int lb_applet_watchdog(lb_ctx_t *ctx, int argc, char **argv) {
    const char *dev = NULL;
    char path[LB_PATH_MAX];
    lb_stat_t st;
    int i;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-t") == 0 && i + 1 < argc) {
            i++;
            continue;
        }
        if (argv[i][0] == '-') continue;
        dev = argv[i];
    }
    if (!dev) return 1;
    if (lb_path_resolve(ctx, dev, path, sizeof(path)) != 0) return 1;
    if (lb_stat(path, &st) != 0) return fail_cmd(ctx, "watchdog");
    return 0;
}

int lb_applet_inotifyd(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    lb_stat_t st;
    if (argc < 3) return 1;
    if (lb_path_resolve(ctx, argv[2], path, sizeof(path)) != 0) return 1;
    if (lb_stat(path, &st) != 0) return fail_cmd(ctx, "inotifyd");
    return 0;
}

static int run_rest(lb_ctx_t *ctx, int argc, char **argv, int start) {
    if (start >= argc) return 1;
    return lb_exec_argv(ctx, argc - start, argv + start);
}

int lb_applet_chpst(lb_ctx_t *ctx, int argc, char **argv) {
    int i = 1;
    while (i < argc && argv[i][0] == '-') {
        if ((strcmp(argv[i], "-u") == 0 || strcmp(argv[i], "-U") == 0 ||
             strcmp(argv[i], "/") == 0) && i + 1 < argc)
            i += 2;
        else i++;
    }
    return run_rest(ctx, argc, argv, i);
}

int lb_applet_envdir(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    lb_dir_t *d;
    lb_dirent_t ent;
    if (argc < 3) return 1;
    if (lb_path_resolve(ctx, argv[1], path, sizeof(path)) != 0) return 1;
    d = lb_opendir(path);
    if (!d) return fail_cmd(ctx, "envdir");
    while (lb_readdir(d, &ent) == 1) {
        char child[LB_PATH_MAX];
        char *text;
        size_t n = 0;
        if (ent.name[0] == '.') continue;
        if (lb_path_join(path, ent.name, child, sizeof(child)) != 0) continue;
        text = read_path(child, &n);
        if (!text) continue;
        while (n && (text[n - 1] == '\n' || text[n - 1] == '\r')) text[--n] = 0;
        lb_var_set(ctx, ent.name, text, 1);
        free(text);
    }
    lb_closedir(d);
    return run_rest(ctx, argc, argv, 2);
}

int lb_applet_envuidgid(lb_ctx_t *ctx, int argc, char **argv) {
    int uid = 0, gid = 0;
    char buf[32];
    if (argc < 3) return 1;
    if (lb_lookup_user(argv[1], &uid, &gid) != 0) {
        uid = atoi(argv[1]);
        gid = uid;
    }
    snprintf(buf, sizeof(buf), "%d", uid);
    lb_var_set(ctx, "UID", buf, 1);
    snprintf(buf, sizeof(buf), "%d", gid);
    lb_var_set(ctx, "GID", buf, 1);
    return run_rest(ctx, argc, argv, 2);
}

int lb_applet_setuidgid(lb_ctx_t *ctx, int argc, char **argv) {
    int uid = 0, gid = 0;
    if (argc < 3) return 1;
    if (lb_lookup_user(argv[1], &uid, &gid) == 0) {
        lb_setgid(gid);
        lb_setuid(uid);
    }
    return run_rest(ctx, argc, argv, 2);
}

int lb_applet_softlimit(lb_ctx_t *ctx, int argc, char **argv) {
    int i = 1;
    while (i < argc && argv[i][0] == '-') {
        if (i + 1 < argc && argv[i][1] && argv[i][2] == 0) i += 2;
        else i++;
    }
    return run_rest(ctx, argc, argv, i);
}

static int run_service(lb_ctx_t *ctx, const char *dir) {
    char path[LB_PATH_MAX];
    char run[LB_PATH_MAX];
    lb_stat_t st;
    if (lb_path_resolve(ctx, dir, path, sizeof(path)) != 0) return 1;
    if (lb_path_join(path, "run", run, sizeof(run)) != 0) return 1;
    if (lb_stat(run, &st) != 0) return 1;
    return lb_sh_run_file(ctx, run);
}

int lb_applet_runsv(lb_ctx_t *ctx, int argc, char **argv) {
    if (argc < 2) return 1;
    return run_service(ctx, argv[1]);
}

int lb_applet_runsvdir(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    lb_dir_t *d;
    lb_dirent_t ent;
    int rc = 0;
    if (argc < 2) return 1;
    if (lb_path_resolve(ctx, argv[1], path, sizeof(path)) != 0) return 1;
    d = lb_opendir(path);
    if (!d) return fail_cmd(ctx, "runsvdir");
    while (lb_readdir(d, &ent) == 1) {
        char child[LB_PATH_MAX];
        lb_stat_t st;
        if (ent.name[0] == '.') continue;
        if (lb_path_join(path, ent.name, child, sizeof(child)) != 0) continue;
        if (lb_stat(child, &st) == 0 && st.is_dir) {
            int r = run_service(ctx, child);
            if (r != 0) rc = r;
        }
    }
    lb_closedir(d);
    return rc;
}

static int set_state(lb_ctx_t *ctx, const char *dir, const char *state) {
    char path[LB_PATH_MAX];
    char file[LB_PATH_MAX];
    if (lb_path_resolve(ctx, dir, path, sizeof(path)) != 0) return 1;
    if (lb_path_join(path, "status", file, sizeof(file)) != 0) return 1;
    return write_path(file, state, strlen(state)) == 0 ? 0 : 1;
}

int lb_applet_sv(lb_ctx_t *ctx, int argc, char **argv) {
    const char *cmd;
    const char *dir;
    if (argc < 3) return 1;
    cmd = argv[1];
    dir = argv[2];
    if (strcmp(cmd, "status") == 0) {
        char path[LB_PATH_MAX];
        char file[LB_PATH_MAX];
        char *text;
        if (lb_path_resolve(ctx, dir, path, sizeof(path)) != 0) return 1;
        if (lb_path_join(path, "status", file, sizeof(file)) != 0) return 1;
        text = read_path(file, NULL);
        lb_puts_fd(ctx->fd_out, text ? text : "down");
        lb_puts_fd(ctx->fd_out, "\n");
        free(text);
        return 0;
    }
    if (strcmp(cmd, "up") == 0) return set_state(ctx, dir, "up");
    if (strcmp(cmd, "down") == 0) return set_state(ctx, dir, "down");
    if (strcmp(cmd, "once") == 0) return set_state(ctx, dir, "once");
    return 1;
}

int lb_applet_svc(lb_ctx_t *ctx, int argc, char **argv) {
    const char *state = NULL;
    const char *dir = NULL;
    int i;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-u") == 0) state = "up";
        else if (strcmp(argv[i], "-d") == 0) state = "down";
        else if (strcmp(argv[i], "-o") == 0) state = "once";
        else if (argv[i][0] != '-') dir = argv[i];
    }
    if (!state || !dir) return 1;
    return set_state(ctx, dir, state);
}

int lb_applet_svok(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    char run[LB_PATH_MAX];
    lb_stat_t st;
    if (argc < 2) return 1;
    if (lb_path_resolve(ctx, argv[1], path, sizeof(path)) != 0) return 1;
    if (lb_path_join(path, "run", run, sizeof(run)) != 0) return 1;
    if (lb_stat(run, &st) != 0) return 1;
    return 0;
}

int lb_applet_svlogd(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    char file[LB_PATH_MAX];
    size_t n = 0;
    char *text;
    int fd;
    if (argc < 2) return 1;
    if (lb_path_resolve(ctx, argv[1], path, sizeof(path)) != 0) return 1;
    lb_mkdir(path);
    if (lb_path_join(path, "current", file, sizeof(file)) != 0) return 1;
    text = read_all(ctx->fd_in, &n);
    if (!text) return 1;
    fd = lb_open(file, LB_O_WRONLY | LB_O_CREAT | LB_O_APPEND, 0644);
    if (fd < 0) {
        free(text);
        return fail_cmd(ctx, "svlogd");
    }
    lb_write_all(fd, text, n);
    lb_close(fd);
    free(text);
    return 0;
}
