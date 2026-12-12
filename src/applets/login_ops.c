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

static int read_line(int fd, char *buf, size_t n) {
    size_t i = 0;
    if (n == 0) return -1;
    for (;;) {
        char c;
        int r = lb_read(fd, &c, 1);
        if (r < 0) return -1;
        if (r == 0) {
            buf[i] = 0;
            return i ? (int)i : -1;
        }
        if (c == '\n') break;
        if (c == '\r') continue;
        if (i + 1 < n) buf[i++] = c;
    }
    buf[i] = 0;
    return (int)i;
}

static char *slurp_fd(int fd, size_t *outn) {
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

static int ensure_log_dir(lb_ctx_t *ctx) {
    char path[LB_PATH_MAX];
    if (lb_path_resolve(ctx, "var", path, sizeof(path)) == 0) lb_mkdir(path);
    if (lb_path_resolve(ctx, "var/log", path, sizeof(path)) == 0) lb_mkdir(path);
    return 0;
}

static int append_log(lb_ctx_t *ctx, const char *text, size_t n) {
    char path[LB_PATH_MAX];
    int fd, rc;
    ensure_log_dir(ctx);
    if (lb_path_resolve(ctx, "var/log/messages", path, sizeof(path)) != 0) return -1;
    fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_APPEND, 0644);
    if (fd < 0) return -1;
    rc = n ? lb_write_all(fd, text, n) : 0;
    if (n && text[n - 1] != '\n') lb_write_all(fd, "\n", 1);
    lb_close(fd);
    return rc;
}

static int login_user(lb_ctx_t *ctx, const char *user, int argc, char **argv, int start) {
    char pw[256];
    if (!user || !user[0]) return 1;
    if (!lb_pw_empty(ctx, user)) {
        if (read_line(ctx->fd_in, pw, sizeof(pw)) < 0) return 1;
        if (lb_pw_check(ctx, user, pw) != 0) {
            lb_puts_fd(ctx->fd_err, "login: authentication failed\n");
            return 1;
        }
    } else if (!lb_isatty(ctx->fd_in)) {
        /* empty password still consumes a password line when one is supplied */
    }
    if (start < argc) return lb_exec_argv(ctx, argc - start, argv + start);
    return 0;
}

int lb_applet_login(lb_ctx_t *ctx, int argc, char **argv) {
    const char *user = NULL;
    char name[128];
    int start = 1;
    if (argc >= 2 && argv[1][0] != '-') {
        user = argv[1];
        start = 2;
    } else {
        lb_puts_fd(ctx->fd_out, "login: ");
        if (read_line(ctx->fd_in, name, sizeof(name)) < 0) return 1;
        user = name;
        start = argc;
    }
    return login_user(ctx, user, argc, argv, start);
}

int lb_applet_getty(lb_ctx_t *ctx, int argc, char **argv) {
    char name[128];
    (void)argc;
    (void)argv;
    lb_puts_fd(ctx->fd_out, "login: ");
    if (read_line(ctx->fd_in, name, sizeof(name)) < 0) return 0;
    return login_user(ctx, name, 0, NULL, 0);
}

int lb_applet_syslogd(lb_ctx_t *ctx, int argc, char **argv) {
    int foreground = 0;
    int i;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-n") == 0) foreground = 1;
    }
    if (foreground || !lb_isatty(ctx->fd_in)) {
        char line[1024];
        while (read_line(ctx->fd_in, line, sizeof(line)) >= 0) {
            if (append_log(ctx, line, strlen(line)) != 0) return fail_cmd(ctx, "syslogd");
        }
        return 0;
    }
    for (;;) {
        char line[1024];
        if (read_line(ctx->fd_in, line, sizeof(line)) < 0) break;
        append_log(ctx, line, strlen(line));
    }
    return 0;
}

int lb_applet_klogd(lb_ctx_t *ctx, int argc, char **argv) {
    char buf[65536];
    int n;
    (void)argc;
    (void)argv;
    n = lb_dmesg(buf, sizeof(buf));
    if (n < 0) return fail_cmd(ctx, "klogd");
    if (append_log(ctx, buf, (size_t)n) != 0) return fail_cmd(ctx, "klogd");
    if (lb_isatty(ctx->fd_out)) {
        /* foreground collection stops after the current kernel log */
    }
    return 0;
}

int lb_applet_logread(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    int fd;
    char buf[4096];
    (void)argc;
    (void)argv;
    if (lb_path_resolve(ctx, "var/log/messages", path, sizeof(path)) != 0) return 1;
    fd = lb_open(path, LB_O_RDONLY, 0);
    if (fd < 0) return fail_cmd(ctx, "logread");
    for (;;) {
        int r = lb_read(fd, buf, sizeof(buf));
        if (r < 0) {
            lb_close(fd);
            return 1;
        }
        if (r == 0) break;
        lb_write_all(ctx->fd_out, buf, (size_t)r);
    }
    lb_close(fd);
    return 0;
}

static void scan_sys(const char *dir, int depth) {
    lb_dir_t *d;
    lb_dirent_t ent;
    if (depth > 3) return;
    d = lb_opendir(dir);
    if (!d) return;
    while (lb_readdir(d, &ent) == 1) {
        char child[LB_PATH_MAX];
        lb_stat_t st;
        if (lb_path_join(dir, ent.name, child, sizeof(child)) != 0) continue;
        if (lb_stat(child, &st) != 0) continue;
        if (st.is_dir) scan_sys(child, depth + 1);
    }
    lb_closedir(d);
}

int lb_applet_mdev(lb_ctx_t *ctx, int argc, char **argv) {
    int i;
    int scan = 0;
    (void)ctx;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-s") == 0) scan = 1;
    }
    if (scan || argc == 1) scan_sys("/sys", 0);
    return 0;
}

int lb_applet_uevent(lb_ctx_t *ctx, int argc, char **argv) {
    size_t n = 0;
    char *text = slurp_fd(ctx->fd_in, &n);
    const char *action = "add";
    (void)argc;
    (void)argv;
    if (!text) return 1;
    if (strstr(text, "ACTION=remove")) action = "remove";
    else if (strstr(text, "remove")) action = "remove";
    lb_puts_fd(ctx->fd_out, action);
    lb_puts_fd(ctx->fd_out, "\n");
    free(text);
    return 0;
}

static int ends_ko(const char *name) {
    size_t n = strlen(name);
    return n > 3 && strcmp(name + n - 3, ".ko") == 0;
}

static void depmod_walk(const char *dir, char **out, size_t *used, size_t *cap) {
    lb_dir_t *d = lb_opendir(dir);
    lb_dirent_t ent;
    if (!d) return;
    while (lb_readdir(d, &ent) == 1) {
        char child[LB_PATH_MAX];
        lb_stat_t st;
        if (lb_path_join(dir, ent.name, child, sizeof(child)) != 0) continue;
        if (lb_lstat(child, &st) != 0) continue;
        if (st.is_dir) depmod_walk(child, out, used, cap);
        else if (ends_ko(ent.name)) {
            char line[LB_PATH_MAX + 4];
            size_t len;
            snprintf(line, sizeof(line), "%s:\n", ent.name);
            len = strlen(line);
            if (*used + len + 1 > *cap) {
                char *nb;
                *cap = (*cap ? *cap * 2 : 1024) + len;
                nb = realloc(*out, *cap);
                if (!nb) continue;
                *out = nb;
            }
            memcpy(*out + *used, line, len);
            *used += len;
            (*out)[*used] = 0;
        }
    }
    lb_closedir(d);
}

int lb_applet_depmod(lb_ctx_t *ctx, int argc, char **argv) {
    const char *dir = ".";
    char path[LB_PATH_MAX];
    char dep[LB_PATH_MAX];
    char *out = NULL;
    size_t used = 0, cap = 0;
    int fd;
    int i;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        dir = argv[i];
    }
    if (lb_path_resolve(ctx, dir, path, sizeof(path)) != 0) return 1;
    depmod_walk(path, &out, &used, &cap);
    if (lb_path_join(path, "modules.dep", dep, sizeof(dep)) != 0) {
        free(out);
        return 1;
    }
    fd = lb_open(dep, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0644);
    if (fd < 0) {
        free(out);
        return fail_cmd(ctx, "depmod");
    }
    if (out && used) lb_write_all(fd, out, used);
    lb_close(fd);
    free(out);
    return 0;
}

int lb_applet_modinfo(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    lb_stat_t st;
    int fd;
    char *data;
    size_t n = 0;
    char line[LB_PATH_MAX + 32];
    if (argc < 2) return 1;
    if (lb_path_resolve(ctx, argv[1], path, sizeof(path)) != 0) return 1;
    if (lb_stat(path, &st) != 0) return fail_cmd(ctx, "modinfo");
    snprintf(line, sizeof(line), "filename: %s\n", argv[1]);
    lb_puts_fd(ctx->fd_out, line);
    snprintf(line, sizeof(line), "size: %lld\n", (long long)st.size);
    lb_puts_fd(ctx->fd_out, line);
    fd = lb_open(path, LB_O_RDONLY, 0);
    if (fd >= 0) {
        data = slurp_fd(fd, &n);
        lb_close(fd);
        if (data) {
            char *p = data;
            size_t i;
            for (i = 0; i + 5 < n; i++) {
                if (memcmp(data + i, "name=", 5) == 0) {
                    p = data + i;
                    break;
                }
            }
            if (p != data || (n >= 5 && memcmp(data, "name=", 5) == 0)) {
                size_t k = 0;
                char name[128];
                while (p[k] && p[k] != '\n' && p[k] != '\0' && k + 1 < sizeof(name)) {
                    name[k] = p[k];
                    k++;
                }
                name[k] = 0;
                if (k) {
                    lb_puts_fd(ctx->fd_out, name);
                    lb_puts_fd(ctx->fd_out, "\n");
                }
            }
            free(data);
        }
    }
    return 0;
}

static int name_cmp(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}

int lb_applet_run_parts(lb_ctx_t *ctx, int argc, char **argv) {
    const char *dir = NULL;
    char path[LB_PATH_MAX];
    lb_dir_t *d;
    lb_dirent_t ent;
    char **names = NULL;
    int n = 0, cap = 0, i;
    int rc = 0;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        dir = argv[i];
    }
    if (!dir) return 1;
    if (lb_path_resolve(ctx, dir, path, sizeof(path)) != 0) return 1;
    d = lb_opendir(path);
    if (!d) return fail_cmd(ctx, "run-parts");
    while (lb_readdir(d, &ent) == 1) {
        char **nn;
        if (ent.name[0] == '.') continue;
        if (n == cap) {
            cap = cap ? cap * 2 : 8;
            nn = realloc(names, (size_t)cap * sizeof(char *));
            if (!nn) break;
            names = nn;
        }
        names[n] = malloc(strlen(ent.name) + 1);
        if (!names[n]) break;
        strcpy(names[n], ent.name);
        n++;
    }
    lb_closedir(d);
    if (n) qsort(names, (size_t)n, sizeof(char *), name_cmp);
    for (i = 0; i < n; i++) {
        char child[LB_PATH_MAX];
        lb_stat_t st;
        if (lb_path_join(path, names[i], child, sizeof(child)) == 0 &&
            lb_stat(child, &st) == 0 && !st.is_dir) {
            int r = lb_sh_run_file(ctx, child);
            if (r != 0) rc = r;
        }
        free(names[i]);
    }
    free(names);
    return rc;
}

static int spawn_cmd(lb_ctx_t *ctx, int argc, char **argv, int background, lb_proc_t *proc) {
    lb_spawn_opts_t opt;
    char self[LB_PATH_MAX];
    const char **av;
    int i, n;
    int applet;
    if (argc <= 0) return -1;
    applet = lb_applet_lookup(argv[0]) != NULL;
    n = applet ? argc + 2 : argc;
    av = calloc((size_t)n + 1, sizeof(char *));
    if (!av) return -1;
    if (applet) {
        if (lb_self_exe(self, sizeof(self)) != 0) {
            free(av);
            return -1;
        }
        av[0] = self;
        av[1] = "--applet";
        for (i = 0; i < argc; i++) av[i + 2] = argv[i];
    } else {
        for (i = 0; i < argc; i++) av[i] = argv[i];
    }
    memset(&opt, 0, sizeof(opt));
    opt.argv = av;
    opt.cwd = ctx->cwd;
    opt.fd_in = ctx->fd_in;
    opt.fd_out = ctx->fd_out;
    opt.fd_err = ctx->fd_err;
    opt.inherit_in = ctx->fd_in;
    opt.inherit_out = ctx->fd_out;
    opt.inherit_err = ctx->fd_err;
    opt.background = background;
    i = lb_spawn(&opt, proc);
    free(av);
    return i;
}

int lb_applet_start_stop_daemon(lb_ctx_t *ctx, int argc, char **argv) {
    int start = 0, stop = 0, background = 0;
    const char *pidfile = NULL;
    const char *exe = NULL;
    char *cmd[64];
    int ncmd = 0;
    int i;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-S") == 0 || strcmp(argv[i], "--start") == 0) start = 1;
        else if (strcmp(argv[i], "-K") == 0 || strcmp(argv[i], "--stop") == 0) stop = 1;
        else if (strcmp(argv[i], "-b") == 0 || strcmp(argv[i], "--background") == 0) background = 1;
        else if ((strcmp(argv[i], "-p") == 0 || strcmp(argv[i], "--pidfile") == 0) && i + 1 < argc)
            pidfile = argv[++i];
        else if ((strcmp(argv[i], "-x") == 0 || strcmp(argv[i], "--exec") == 0) && i + 1 < argc)
            exe = argv[++i];
        else if (strcmp(argv[i], "-m") == 0 || strcmp(argv[i], "--make-pidfile") == 0) continue;
        else if (strcmp(argv[i], "--") == 0) {
            i++;
            while (i < argc && ncmd < 63) cmd[ncmd++] = argv[i++];
            break;
        } else if (argv[i][0] != '-' && ncmd < 63) {
            cmd[ncmd++] = argv[i];
        }
    }
    if (stop) {
        char path[LB_PATH_MAX];
        int fd;
        char buf[32];
        int r;
        int pid;
        if (!pidfile) return 1;
        if (lb_path_resolve(ctx, pidfile, path, sizeof(path)) != 0) return 1;
        fd = lb_open(path, LB_O_RDONLY, 0);
        if (fd < 0) return 1;
        r = lb_read(fd, buf, sizeof(buf) - 1);
        lb_close(fd);
        if (r <= 0) return 1;
        buf[r] = 0;
        pid = atoi(buf);
        if (pid > 0) lb_kill(pid, 15);
        lb_unlink(path);
        return 0;
    }
    if (!start) return 1;
    if (exe) {
        int k;
        char *run[64];
        lb_proc_t proc;
        int status = 0;
        run[0] = (char *)exe;
        for (k = 0; k < ncmd && k + 1 < 63; k++) run[k + 1] = cmd[k];
        if (spawn_cmd(ctx, ncmd + 1, run, background, &proc) != 0) return fail_cmd(ctx, "start-stop-daemon");
        if (pidfile) {
            char path[LB_PATH_MAX];
            char line[32];
            int fd;
            snprintf(line, sizeof(line), "%d\n", proc.id);
            if (lb_path_resolve(ctx, pidfile, path, sizeof(path)) == 0) {
                fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0644);
                if (fd >= 0) {
                    lb_write_all(fd, line, strlen(line));
                    lb_close(fd);
                }
            }
        }
        if (!background) {
            lb_wait(&proc, &status);
            return status;
        }
        return 0;
    }
    return 1;
}

int lb_applet_linuxrc(lb_ctx_t *ctx, int argc, char **argv) {
    return lb_applet_init(ctx, argc, argv);
}

int lb_applet_run_init(lb_ctx_t *ctx, int argc, char **argv) {
    return lb_applet_switch_root(ctx, argc, argv);
}

int lb_applet_bootchartd(lb_ctx_t *ctx, int argc, char **argv) {
    const char *dir = NULL;
    char outrel[LB_PATH_MAX];
    char path[LB_PATH_MAX];
    lb_procinfo_t *list = NULL;
    int n = 0, i;
    int fd;
    double up = 0;
    char line[160];
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-d") == 0 && i + 1 < argc) dir = argv[++i];
    }
    if (dir) {
        char dpath[LB_PATH_MAX];
        if (lb_path_resolve(ctx, dir, dpath, sizeof(dpath)) == 0) lb_mkdir(dpath);
        snprintf(outrel, sizeof(outrel), "%s/bootchart.out", dir);
    } else {
        snprintf(outrel, sizeof(outrel), "bootchart.out");
    }
    if (lb_path_resolve(ctx, outrel, path, sizeof(path)) != 0) return 1;
    fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0644);
    if (fd < 0) return fail_cmd(ctx, "bootchartd");
    lb_uptime(&up);
    snprintf(line, sizeof(line), "uptime %.2f\n", up);
    lb_write_all(fd, line, strlen(line));
    if (lb_procinfo_list(&list, &n) == 0) {
        for (i = 0; i < n; i++) {
            snprintf(line, sizeof(line), "%d %s\n", list[i].pid, list[i].name);
            lb_write_all(fd, line, strlen(line));
        }
        lb_procinfo_free(list);
    }
    lb_close(fd);
    return 0;
}

static int getent_is_num(const char *s) {
    const char *p = s;
    if (!p || !*p) return 0;
    while (*p) {
        if (*p < '0' || *p > '9') return 0;
        p++;
    }
    return 1;
}

static int getent_open_db(const char *db) {
    char path[LB_PATH_MAX];
    snprintf(path, sizeof(path), "/etc/%s", db);
    return lb_open(path, LB_O_RDONLY, 0);
}

static int getent_match_passwd_group(const char *line, const char *key, int is_group) {
    char name[128];
    const char *p = line;
    size_t i = 0;
    int id = -1;
    (void)is_group;
    while (*p && *p != ':' && i + 1 < sizeof(name)) name[i++] = *p++;
    name[i] = 0;
    if (!*p) return 0;
    p++; /* skip passwd */
    while (*p && *p != ':') p++;
    if (*p == ':') {
        p++;
        id = atoi(p);
    }
    if (getent_is_num(key)) return id == atoi(key);
    return strcmp(name, key) == 0;
}

static int getent_match_hosts(const char *line, const char *key) {
    char tok[256];
    const char *p = line;
    while (*p) {
        size_t i = 0;
        while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == '#') break;
        while (*p && *p != ' ' && *p != '\t' && i + 1 < sizeof(tok)) tok[i++] = *p++;
        tok[i] = 0;
        if (tok[0] && strcmp(tok, key) == 0) return 1;
    }
    return 0;
}

static int getent_match_services(const char *line, const char *key) {
    char name[128];
    const char *p = line;
    size_t i = 0;
    int port;
    while (*p == ' ' || *p == '\t') p++;
    while (*p && *p != ' ' && *p != '\t' && *p != '/' && i + 1 < sizeof(name)) name[i++] = *p++;
    name[i] = 0;
    while (*p == ' ' || *p == '\t') p++;
    port = atoi(p);
    if (getent_is_num(key)) return port == atoi(key);
    return strcmp(name, key) == 0;
}

static int getent_match_word(const char *line, const char *key) {
    return getent_match_hosts(line, key);
}

static void getent_strip_comment(char *line) {
    char *h = strchr(line, '#');
    if (h) *h = 0;
    while (line[0] && (line[strlen(line) - 1] == ' ' || line[strlen(line) - 1] == '\t'))
        line[strlen(line) - 1] = 0;
}

/* getent DATABASE [KEY...] — file-backed NSS subset (passwd/group/hosts/services/...). */
int lb_applet_getent(lb_ctx_t *ctx, int argc, char **argv) {
    const char *db;
    int fd;
    char line[512];
    int found = 0;
    int i;
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "getent: missing database\n");
        return 1;
    }
    db = argv[1];
    if (strcmp(db, "passwd") != 0 && strcmp(db, "group") != 0 && strcmp(db, "shadow") != 0 &&
        strcmp(db, "hosts") != 0 && strcmp(db, "services") != 0 && strcmp(db, "protocols") != 0 &&
        strcmp(db, "networks") != 0) {
        lb_puts_fd(ctx->fd_err, "getent: unknown database\n");
        return 1;
    }
    fd = getent_open_db(db);
    if (fd < 0) {
        lb_puts_fd(ctx->fd_err, "getent: cannot open database\n");
        return 2;
    }
    while (read_line(fd, line, sizeof(line)) >= 0) {
        int hit = 0;
        getent_strip_comment(line);
        if (!line[0]) continue;
        if (argc < 3) {
            hit = 1;
        } else if (strcmp(db, "passwd") == 0 || strcmp(db, "group") == 0 || strcmp(db, "shadow") == 0) {
            for (i = 2; i < argc; i++) {
                if (strcmp(db, "shadow") == 0) {
                    char name[128];
                    size_t n = 0;
                    while (line[n] && line[n] != ':' && n + 1 < sizeof(name)) {
                        name[n] = line[n];
                        n++;
                    }
                    name[n] = 0;
                    if (strcmp(name, argv[i]) == 0) {
                        hit = 1;
                        break;
                    }
                } else if (getent_match_passwd_group(line, argv[i], strcmp(db, "group") == 0)) {
                    hit = 1;
                    break;
                }
            }
        } else if (strcmp(db, "services") == 0) {
            for (i = 2; i < argc; i++) {
                if (getent_match_services(line, argv[i])) {
                    hit = 1;
                    break;
                }
            }
        } else {
            for (i = 2; i < argc; i++) {
                if (getent_match_word(line, argv[i])) {
                    hit = 1;
                    break;
                }
            }
        }
        if (hit) {
            lb_puts_fd(ctx->fd_out, line);
            lb_puts_fd(ctx->fd_out, "\n");
            found = 1;
            if (argc >= 3) break;
        }
    }
    lb_close(fd);
    if (argc >= 3 && !found) return 2;
    return 0;
}
