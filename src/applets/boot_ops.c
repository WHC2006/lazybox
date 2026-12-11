#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int read_file_text(const char *path, char **out);

static int resolve_path(lb_ctx_t *ctx, const char *in, char *out, size_t n) {
    return lb_path_resolve(ctx, in, out, n);
}

static int fail_cmd(lb_ctx_t *ctx, const char *name) {
    char line[256];
    snprintf(line, sizeof(line), "%s: %s\n", name, lb_last_error());
    lb_puts_fd(ctx->fd_err, line);
    return 1;
}

static unsigned long mount_flags(const char *opts, char *data, size_t n) {
    unsigned long flags = 0;
    const char *p = opts ? opts : "";
    if (data && n) data[0] = 0;
    while (*p) {
        char item[64];
        size_t i = 0;
        while (*p == ',') p++;
        while (*p && *p != ',' && i + 1 < sizeof(item)) item[i++] = *p++;
        item[i] = 0;
        if (!item[0]) continue;
        if (strcmp(item, "ro") == 0) flags |= 1;
        else if (strcmp(item, "rw") == 0) flags &= ~1UL;
        else if (strcmp(item, "nosuid") == 0) flags |= 2;
        else if (strcmp(item, "nodev") == 0) flags |= 4;
        else if (strcmp(item, "noexec") == 0) flags |= 8;
        else if (strcmp(item, "remount") == 0) flags |= 32;
        else if (strcmp(item, "bind") == 0) flags |= 4096;
        else if (data && n) {
            if (data[0]) strncat(data, ",", n - strlen(data) - 1);
            strncat(data, item, n - strlen(data) - 1);
        }
    }
    return flags;
}

int lb_applet_mount(lb_ctx_t *ctx, int argc, char **argv) {
    const char *type = "";
    const char *opts = "";
    int i = 1;
    char src[LB_PATH_MAX], dst[LB_PATH_MAX];
    char data[256];
    unsigned long flags;
    if (argc < 2) {
        char buf[8192];
        if (lb_mounts(buf, sizeof(buf)) != 0) return fail_cmd(ctx, "mount");
        return lb_puts_fd(ctx->fd_out, buf) == 0 ? 0 : 1;
    }
    for (; i < argc; i++) {
        if (strcmp(argv[i], "-t") == 0 && i + 1 < argc) type = argv[++i];
        else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) opts = argv[++i];
        else break;
    }
    if (i + 1 >= argc) {
        lb_puts_fd(ctx->fd_err, "mount: need device and directory\n");
        return 1;
    }
    if (resolve_path(ctx, argv[i], src, sizeof(src)) != 0) return 1;
    if (resolve_path(ctx, argv[i + 1], dst, sizeof(dst)) != 0) return 1;
    flags = mount_flags(opts, data, sizeof(data));
    if (strchr(argv[i], '/') == NULL && strchr(argv[i], '\\') == NULL) {
        snprintf(src, sizeof(src), "%s", argv[i]);
    }
    if (lb_mount(src, dst, type, flags, data) != 0) return fail_cmd(ctx, "mount");
    return 0;
}

int lb_applet_umount(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "umount: missing path\n");
        return 1;
    }
    if (resolve_path(ctx, argv[1], path, sizeof(path)) != 0) return 1;
    if (lb_umount(path) != 0) return fail_cmd(ctx, "umount");
    return 0;
}

static int run_after_root(lb_ctx_t *ctx, int argc, char **argv, int start) {
    if (start >= argc) {
        char *shargv[2];
        shargv[0] = "sh";
        shargv[1] = NULL;
        return lb_exec_argv(ctx, 1, shargv);
    }
    return lb_exec_argv(ctx, argc - start, argv + start);
}

int lb_applet_chroot(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "chroot: missing directory\n");
        return 1;
    }
    if (resolve_path(ctx, argv[1], path, sizeof(path)) != 0) return 1;
    if (lb_chroot(path) != 0) return fail_cmd(ctx, "chroot");
    lb_chdir_path("/");
    return run_after_root(ctx, argc, argv, 2);
}

int lb_applet_pivot_root(lb_ctx_t *ctx, int argc, char **argv) {
    char a[LB_PATH_MAX], b[LB_PATH_MAX];
    if (argc < 3) {
        lb_puts_fd(ctx->fd_err, "pivot_root: need new root and old root\n");
        return 1;
    }
    if (resolve_path(ctx, argv[1], a, sizeof(a)) != 0) return 1;
    if (resolve_path(ctx, argv[2], b, sizeof(b)) != 0) return 1;
    if (lb_pivot_root(a, b) != 0) return fail_cmd(ctx, "pivot_root");
    return 0;
}

int lb_applet_switch_root(lb_ctx_t *ctx, int argc, char **argv) {
    char root[LB_PATH_MAX];
    char dest[LB_PATH_MAX];
    const char *dirs[] = {"/dev", "/proc", "/sys"};
    int i;
    if (argc < 3) {
        lb_puts_fd(ctx->fd_err, "switch_root: need new root and command\n");
        return 1;
    }
    if (resolve_path(ctx, argv[1], root, sizeof(root)) != 0) return 1;
    for (i = 0; i < 3; i++) {
        snprintf(dest, sizeof(dest), "%s%s", root, dirs[i]);
        lb_mkdir(dest);
        lb_mount_move(dirs[i], dest);
    }
    if (lb_chdir_path(root) != 0) return fail_cmd(ctx, "switch_root");
    if (lb_chroot(".") != 0) return fail_cmd(ctx, "switch_root");
    lb_chdir_path("/");
    return run_after_root(ctx, argc, argv, 2);
}

int lb_applet_mknod(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    unsigned mode = 0666;
    unsigned major = 0, minor = 0;
    const char *type;
    if (argc < 3) {
        lb_puts_fd(ctx->fd_err, "mknod: missing operand\n");
        return 1;
    }
    if (resolve_path(ctx, argv[1], path, sizeof(path)) != 0) return 1;
    type = argv[2];
    if (type[0] == 'b') mode |= 0060000;
    else if (type[0] == 'c' || type[0] == 'u') mode |= 0020000;
    else if (type[0] == 'p') mode |= 0010000;
    else {
        lb_puts_fd(ctx->fd_err, "mknod: invalid type\n");
        return 1;
    }
    if (argc >= 5) {
        major = (unsigned)atoi(argv[3]);
        minor = (unsigned)atoi(argv[4]);
    }
    if (lb_mknod(path, mode, major, minor) != 0) return fail_cmd(ctx, "mknod");
    return 0;
}

int lb_applet_insmod(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    char params[512];
    int i;
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "insmod: missing module\n");
        return 1;
    }
    if (resolve_path(ctx, argv[1], path, sizeof(path)) != 0) return 1;
    params[0] = 0;
    for (i = 2; i < argc; i++) {
        if (params[0]) strncat(params, " ", sizeof(params) - strlen(params) - 1);
        strncat(params, argv[i], sizeof(params) - strlen(params) - 1);
    }
    if (lb_insmod(path, params) != 0) return fail_cmd(ctx, "insmod");
    return 0;
}

static int find_module(const char *name, char *out, size_t n) {
    char uname_r[128] = "";
    char *rel = NULL;
    lb_stat_t st;
    if (lb_stat(name, &st) == 0) {
        snprintf(out, n, "%s", name);
        return 0;
    }
    if (read_file_text("/proc/sys/kernel/osrelease", &rel) == 0 && rel) {
        size_t len = strlen(rel);
        if (len && rel[len - 1] == '\n') rel[len - 1] = 0;
        snprintf(uname_r, sizeof(uname_r), "%s", rel);
        free(rel);
    }
    snprintf(out, n, "/lib/modules/%s/%s.ko", uname_r, name);
    if (lb_stat(out, &st) == 0) return 0;
    snprintf(out, n, "/lib/modules/%s.ko", name);
    if (lb_stat(out, &st) == 0) return 0;
    return -1;
}

int lb_applet_modprobe(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    char resolved[LB_PATH_MAX];
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "modprobe: missing module\n");
        return 1;
    }
    if (resolve_path(ctx, argv[1], resolved, sizeof(resolved)) == 0 && find_module(resolved, path, sizeof(path)) == 0) {
        if (lb_insmod(path, "") != 0) return fail_cmd(ctx, "modprobe");
        return 0;
    }
    if (find_module(argv[1], path, sizeof(path)) != 0) {
        lb_puts_fd(ctx->fd_err, "modprobe: module not found\n");
        return 1;
    }
    if (lb_insmod(path, "") != 0) return fail_cmd(ctx, "modprobe");
    return 0;
}

int lb_applet_rmmod(lb_ctx_t *ctx, int argc, char **argv) {
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "rmmod: missing module\n");
        return 1;
    }
    if (lb_rmmod(argv[1]) != 0) return fail_cmd(ctx, "rmmod");
    return 0;
}

int lb_applet_losetup(lb_ctx_t *ctx, int argc, char **argv) {
    char dev[LB_PATH_MAX], file[LB_PATH_MAX];
    char buf[4096];
    if (argc < 2 || strcmp(argv[1], "-a") == 0) {
        if (lb_losetup_list(buf, sizeof(buf)) != 0) return fail_cmd(ctx, "losetup");
        return lb_puts_fd(ctx->fd_out, buf) == 0 ? 0 : 1;
    }
    if (strcmp(argv[1], "-d") == 0 && argc >= 3) {
        if (resolve_path(ctx, argv[2], dev, sizeof(dev)) != 0) return 1;
        if (lb_losetup(dev, "", 0) != 0) return fail_cmd(ctx, "losetup");
        return 0;
    }
    if (argc < 3) {
        lb_puts_fd(ctx->fd_err, "losetup: need device and file\n");
        return 1;
    }
    if (resolve_path(ctx, argv[1], dev, sizeof(dev)) != 0) return 1;
    if (resolve_path(ctx, argv[2], file, sizeof(file)) != 0) return 1;
    if (lb_losetup(dev, file, 1) != 0) return fail_cmd(ctx, "losetup");
    return 0;
}

int lb_applet_sync(lb_ctx_t *ctx, int argc, char **argv) {
    (void)ctx;
    (void)argc;
    (void)argv;
    return lb_sync() == 0 ? 0 : 1;
}

static int read_file_text(const char *path, char **out) {
    int fd = lb_open(path, LB_O_RDONLY, 0);
    char *data = NULL;
    size_t len = 0, cap = 0;
    char buf[1024];
    if (fd < 0) return -1;
    for (;;) {
        int r = lb_read(fd, buf, sizeof(buf));
        if (r < 0) {
            lb_close(fd);
            free(data);
            return -1;
        }
        if (r == 0) break;
        if (len + (size_t)r + 1 > cap) {
            size_t nc = cap ? cap * 2 : 1024;
            char *nd;
            while (nc < len + (size_t)r + 1) nc *= 2;
            nd = realloc(data, nc);
            if (!nd) {
                lb_close(fd);
                free(data);
                return -1;
            }
            data = nd;
            cap = nc;
        }
        memcpy(data + len, buf, (size_t)r);
        len += (size_t)r;
    }
    lb_close(fd);
    if (!data) data = calloc(1, 1);
    else data[len] = 0;
    *out = data;
    return data ? 0 : -1;
}

int lb_applet_init(lb_ctx_t *ctx, int argc, char **argv) {
    char *text = NULL;
    (void)argc;
    (void)argv;
    if (lb_getpid() != 1) {
        lb_puts_fd(ctx->fd_err, "init: must run as PID 1\n");
        return 1;
    }
    if (read_file_text("/etc/inittab", &text) == 0 && text) {
        char *line = text;
        while (line && *line) {
            char *nl = strchr(line, '\n');
            char *cmd;
            if (nl) *nl = 0;
            cmd = line;
            while (*cmd && *cmd != ':') cmd++;
            if (*cmd == ':') {
                cmd++;
                while (*cmd && *cmd != ':') cmd++;
                if (*cmd == ':') {
                    cmd++;
                    while (*cmd && *cmd != ':') cmd++;
                    if (*cmd == ':') cmd++;
                }
            }
            if (*cmd) lb_sh_exec_script(ctx, cmd);
            line = nl ? nl + 1 : NULL;
        }
        free(text);
    } else {
        char *shargv[1];
        shargv[0] = "sh";
        lb_exec_argv(ctx, 1, shargv);
    }
    for (;;) {
        int pid = 0, status = 0;
        if (lb_wait_any(&pid, &status) != 0) lb_sleep_ms(200);
    }
}

int lb_applet_ps(lb_ctx_t *ctx, int argc, char **argv) {
    lb_ps_t *list = NULL;
    int n = 0, i;
    (void)argc;
    (void)argv;
    if (lb_ps_list(&list, &n) != 0) return fail_cmd(ctx, "ps");
    lb_puts_fd(ctx->fd_out, "PID PPID COMMAND\n");
    for (i = 0; i < n; i++) {
        char line[128];
        snprintf(line, sizeof(line), "%d %d %s\n", list[i].pid, list[i].ppid, list[i].name);
        lb_puts_fd(ctx->fd_out, line);
    }
    lb_ps_free(list);
    return 0;
}

static int signal_of(const char *s) {
    static const struct {
        const char *name;
        int sig;
    } names[] = {
        {"HUP", 1}, {"INT", 2}, {"QUIT", 3}, {"KILL", 9}, {"TERM", 15},
        {"STOP", 19}, {"CONT", 18}, {"TSTP", 20}, {NULL, 0}
    };
    int i;
    if (!s) return 15;
    if (s[0] >= '0' && s[0] <= '9') return atoi(s);
    if (strncmp(s, "SIG", 3) == 0) s += 3;
    for (i = 0; names[i].name; i++) {
        if (strcmp(names[i].name, s) == 0) return names[i].sig;
    }
    return -1;
}

int lb_applet_kill(lb_ctx_t *ctx, int argc, char **argv) {
    int sig = 15;
    int i = 1;
    int rc = 0;
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "kill: missing pid\n");
        return 1;
    }
    if (strcmp(argv[1], "-l") == 0) {
        lb_puts_fd(ctx->fd_out, "HUP INT QUIT KILL TERM CONT STOP TSTP\n");
        return 0;
    }
    if (argv[1][0] == '-') {
        const char *s = argv[1] + 1;
        sig = signal_of(s);
        if (sig < 0) {
            lb_puts_fd(ctx->fd_err, "kill: unknown signal\n");
            return 1;
        }
        i = 2;
    }
    for (; i < argc; i++) {
        int pid = atoi(argv[i]);
        if (lb_kill(pid, sig) != 0) {
            rc = 1;
            fail_cmd(ctx, "kill");
        }
    }
    return rc;
}

static int name_match(const char *proc, const char *want) {
    const char *base = proc;
    const char *p;
    for (p = proc; *p; p++) {
        if (*p == '/' || *p == '\\') base = p + 1;
    }
    return strcmp(base, want) == 0 || strcmp(proc, want) == 0;
}

int lb_applet_killall(lb_ctx_t *ctx, int argc, char **argv) {
    lb_ps_t *list = NULL;
    int n = 0, i, found = 0;
    if (argc < 2) return 1;
    if (lb_ps_list(&list, &n) != 0) return fail_cmd(ctx, "killall");
    for (i = 0; i < n; i++) {
        if (!name_match(list[i].name, argv[1])) continue;
        if (list[i].pid == lb_getpid()) continue;
        lb_kill(list[i].pid, 15);
        found = 1;
    }
    lb_ps_free(list);
    return found ? 0 : 1;
}

int lb_applet_pidof(lb_ctx_t *ctx, int argc, char **argv) {
    lb_ps_t *list = NULL;
    int n = 0, i, found = 0;
    if (argc < 2) return 1;
    if (lb_ps_list(&list, &n) != 0) return fail_cmd(ctx, "pidof");
    for (i = 0; i < n; i++) {
        char line[32];
        if (!name_match(list[i].name, argv[1])) continue;
        snprintf(line, sizeof(line), "%s%d", found ? " " : "", list[i].pid);
        lb_puts_fd(ctx->fd_out, line);
        found = 1;
    }
    lb_ps_free(list);
    if (found) lb_puts_fd(ctx->fd_out, "\n");
    return found ? 0 : 1;
}

static int do_reboot(lb_ctx_t *ctx, int action) {
    lb_sync();
    if (lb_reboot(action) != 0) return fail_cmd(ctx, "reboot");
    return 0;
}

int lb_applet_reboot(lb_ctx_t *ctx, int argc, char **argv) {
    (void)argc;
    (void)argv;
    return do_reboot(ctx, 0);
}
int lb_applet_poweroff(lb_ctx_t *ctx, int argc, char **argv) {
    (void)argc;
    (void)argv;
    return do_reboot(ctx, 1);
}
int lb_applet_halt(lb_ctx_t *ctx, int argc, char **argv) {
    (void)argc;
    (void)argv;
    return do_reboot(ctx, 2);
}

int lb_applet_dmesg(lb_ctx_t *ctx, int argc, char **argv) {
    char *buf = malloc(128 * 1024);
    int n;
    (void)argc;
    (void)argv;
    if (!buf) return 1;
    n = lb_dmesg(buf, 128 * 1024);
    if (n < 0) {
        free(buf);
        return fail_cmd(ctx, "dmesg");
    }
    lb_puts_fd(ctx->fd_out, buf);
    free(buf);
    return 0;
}

static int apply_symbolic(unsigned cur, const char *spec, unsigned *out) {
    unsigned mode = cur & 07777;
    const char *p = spec;
    int who = 0;
    int op;
    unsigned bits = 0;
    while (*p == 'u' || *p == 'g' || *p == 'o' || *p == 'a') {
        if (*p == 'u') who |= 4;
        else if (*p == 'g') who |= 2;
        else if (*p == 'o') who |= 1;
        else who |= 7;
        p++;
    }
    if (!who) who = 7;
    op = *p;
    if (op != '+' && op != '-' && op != '=') return -1;
    p++;
    while (*p) {
        unsigned b = 0;
        if (*p == 'r') b = 4;
        else if (*p == 'w') b = 2;
        else if (*p == 'x') b = 1;
        else return -1;
        bits |= b;
        p++;
    }
    {
        unsigned mask = 0, val = 0;
        if (who & 4) {
            mask |= 0700;
            val |= bits << 6;
        }
        if (who & 2) {
            mask |= 0070;
            val |= bits << 3;
        }
        if (who & 1) {
            mask |= 0007;
            val |= bits;
        }
        if (op == '+') mode |= val;
        else if (op == '-') mode &= ~val;
        else mode = (mode & ~mask) | val;
    }
    *out = mode;
    return 0;
}

int lb_applet_chmod(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0;
    if (argc < 3) {
        lb_puts_fd(ctx->fd_err, "chmod: missing operand\n");
        return 1;
    }
    for (i = 2; i < argc; i++) {
        char path[LB_PATH_MAX];
        unsigned mode = 0;
        if (resolve_path(ctx, argv[i], path, sizeof(path)) != 0) {
            rc = 1;
            continue;
        }
        if (argv[1][0] >= '0' && argv[1][0] <= '7') {
            mode = (unsigned)strtol(argv[1], NULL, 8);
        } else {
            lb_stat_t st;
            if (lb_stat(path, &st) != 0) {
                rc = 1;
                fail_cmd(ctx, "chmod");
                continue;
            }
            if (apply_symbolic(st.mode, argv[1], &mode) != 0) {
                lb_puts_fd(ctx->fd_err, "chmod: invalid mode\n");
                return 1;
            }
        }
        if (lb_chmod(path, mode) != 0) {
            rc = 1;
            fail_cmd(ctx, "chmod");
        }
    }
    return rc;
}

int lb_applet_chown(lb_ctx_t *ctx, int argc, char **argv) {
    int uid = -1, gid = -1;
    char spec[128];
    char *colon;
    int i, rc = 0;
    if (argc < 3) return 1;
    snprintf(spec, sizeof(spec), "%s", argv[1]);
    colon = strchr(spec, ':');
    if (colon) {
        *colon = 0;
        if (colon[1] && lb_lookup_group(colon + 1, &gid) != 0) return fail_cmd(ctx, "chown");
    }
    if (spec[0] && lb_lookup_user(spec, &uid, colon ? NULL : NULL) != 0) return fail_cmd(ctx, "chown");
    for (i = 2; i < argc; i++) {
        char path[LB_PATH_MAX];
        if (resolve_path(ctx, argv[i], path, sizeof(path)) != 0) {
            rc = 1;
            continue;
        }
        if (lb_chown(path, uid, gid) != 0) {
            rc = 1;
            fail_cmd(ctx, "chown");
        }
    }
    return rc;
}

int lb_applet_chgrp(lb_ctx_t *ctx, int argc, char **argv) {
    int gid = -1;
    int i, rc = 0;
    if (argc < 3) return 1;
    if (lb_lookup_group(argv[1], &gid) != 0) return fail_cmd(ctx, "chgrp");
    for (i = 2; i < argc; i++) {
        char path[LB_PATH_MAX];
        if (resolve_path(ctx, argv[i], path, sizeof(path)) != 0) {
            rc = 1;
            continue;
        }
        if (lb_chown(path, -1, gid) != 0) {
            rc = 1;
            fail_cmd(ctx, "chgrp");
        }
    }
    return rc;
}

int lb_applet_ln(lb_ctx_t *ctx, int argc, char **argv) {
    int symbolic = 0, force = 0;
    int i = 1;
    char target[LB_PATH_MAX], name[LB_PATH_MAX];
    const char *src, *dst;
    for (; i < argc; i++) {
        if (strcmp(argv[i], "-s") == 0) symbolic = 1;
        else if (strcmp(argv[i], "-f") == 0) force = 1;
        else break;
    }
    if (i + 1 >= argc) {
        lb_puts_fd(ctx->fd_err, "ln: missing operand\n");
        return 1;
    }
    src = argv[i];
    dst = argv[i + 1];
    if (resolve_path(ctx, dst, name, sizeof(name)) != 0) return 1;
    if (symbolic) {
        snprintf(target, sizeof(target), "%s", src);
        if (force) lb_unlink(name);
        if (lb_symlink(target, name) != 0) return fail_cmd(ctx, "ln");
    } else {
        if (resolve_path(ctx, src, target, sizeof(target)) != 0) return 1;
        if (force) lb_unlink(name);
        if (lb_link(target, name) != 0) return fail_cmd(ctx, "ln");
    }
    return 0;
}

int lb_applet_hostname(lb_ctx_t *ctx, int argc, char **argv) {
    char buf[256];
    if (argc >= 2) {
        if (lb_hostname(buf, sizeof(buf), argv[1]) != 0) return fail_cmd(ctx, "hostname");
        return 0;
    }
    if (lb_hostname(buf, sizeof(buf), NULL) != 0) return fail_cmd(ctx, "hostname");
    lb_puts_fd(ctx->fd_out, buf);
    lb_puts_fd(ctx->fd_out, "\n");
    return 0;
}

int lb_applet_free(lb_ctx_t *ctx, int argc, char **argv) {
    unsigned long total = 0, avail = 0;
    char line[128];
    (void)argc;
    (void)argv;
    if (lb_meminfo(&total, &avail) != 0) return fail_cmd(ctx, "free");
    snprintf(line, sizeof(line), "Mem: %lu %lu\n", total, avail);
    return lb_puts_fd(ctx->fd_out, line) == 0 ? 0 : 1;
}

int lb_applet_uptime(lb_ctx_t *ctx, int argc, char **argv) {
    double sec = 0;
    char line[64];
    (void)argc;
    (void)argv;
    if (lb_uptime(&sec) != 0) return fail_cmd(ctx, "uptime");
    snprintf(line, sizeof(line), "up %d seconds\n", (int)sec);
    return lb_puts_fd(ctx->fd_out, line) == 0 ? 0 : 1;
}

int lb_applet_ifconfig(lb_ctx_t *ctx, int argc, char **argv) {
    char buf[8192];
    int i;
    if (argc < 2) {
        if (lb_ifconfig_list(buf, sizeof(buf)) != 0) return fail_cmd(ctx, "ifconfig");
        return lb_puts_fd(ctx->fd_out, buf) == 0 ? 0 : 1;
    }
    if (argc == 2) {
        char *line, *save = NULL;
        if (lb_ifconfig_list(buf, sizeof(buf)) != 0) return fail_cmd(ctx, "ifconfig");
        for (line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
            size_t ln = strlen(argv[1]);
            if (strncmp(line, argv[1], ln) == 0 && (line[ln] == ' ' || line[ln] == 0)) {
                lb_puts_fd(ctx->fd_out, line);
                lb_puts_fd(ctx->fd_out, "\n");
            }
        }
        return 0;
    }
    for (i = 2; i < argc; i++) {
        if (strcmp(argv[i], "up") == 0) {
            if (lb_ifconfig_set(argv[1], NULL, 1) != 0) return fail_cmd(ctx, "ifconfig");
        } else if (strcmp(argv[i], "down") == 0) {
            if (lb_ifconfig_set(argv[1], NULL, 0) != 0) return fail_cmd(ctx, "ifconfig");
        } else if (strcmp(argv[i], "inet") == 0 && i + 1 < argc) {
            if (lb_ifconfig_set(argv[1], argv[++i], 1) != 0) return fail_cmd(ctx, "ifconfig");
        } else if (strchr(argv[i], '.')) {
            if (lb_ifconfig_set(argv[1], argv[i], 1) != 0) return fail_cmd(ctx, "ifconfig");
        }
    }
    return 0;
}

int lb_applet_ip(lb_ctx_t *ctx, int argc, char **argv) {
    char buf[8192];
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "ip: missing operand\n");
        return 1;
    }
    if (strcmp(argv[1], "link") == 0) {
        if (argc >= 5 && strcmp(argv[2], "set") == 0) {
            int up = -1;
            const char *dev = argv[3];
            if (strcmp(dev, "dev") == 0 && argc >= 6) dev = argv[4];
            if (strcmp(argv[argc - 1], "up") == 0) up = 1;
            if (strcmp(argv[argc - 1], "down") == 0) up = 0;
            if (lb_ifconfig_set(dev, NULL, up) != 0) return fail_cmd(ctx, "ip");
            return 0;
        }
        if (lb_ifconfig_list(buf, sizeof(buf)) != 0) return fail_cmd(ctx, "ip");
        return lb_puts_fd(ctx->fd_out, buf) == 0 ? 0 : 1;
    }
    if (strcmp(argv[1], "addr") == 0) {
        if (argc >= 5 && strcmp(argv[2], "add") == 0) {
            const char *dev = argv[argc - 1];
            if (argc >= 6 && strcmp(argv[4], "dev") == 0) dev = argv[5];
            if (lb_ip_addr_add(dev, argv[3]) != 0) return fail_cmd(ctx, "ip");
            return 0;
        }
        if (lb_ifconfig_list(buf, sizeof(buf)) != 0) return fail_cmd(ctx, "ip");
        return lb_puts_fd(ctx->fd_out, buf) == 0 ? 0 : 1;
    }
    if (strcmp(argv[1], "route") == 0) {
        if (lb_ip_route(buf, sizeof(buf)) != 0) return fail_cmd(ctx, "ip");
        return lb_puts_fd(ctx->fd_out, buf) == 0 ? 0 : 1;
    }
    lb_puts_fd(ctx->fd_err, "ip: unknown object\n");
    return 1;
}

int lb_applet_udhcpc(lb_ctx_t *ctx, int argc, char **argv) {
    const char *iface = NULL;
    char out[256];
    int i;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-i") == 0 && i + 1 < argc) iface = argv[++i];
    }
    if (!iface) {
        lb_puts_fd(ctx->fd_err, "udhcpc: need -i interface\n");
        return 1;
    }
    if (lb_dhcp(iface, out, sizeof(out)) != 0) return fail_cmd(ctx, "udhcpc");
    return lb_puts_fd(ctx->fd_out, out) == 0 ? 0 : 1;
}

int lb_applet_ping(lb_ctx_t *ctx, int argc, char **argv) {
    int count = 4;
    const char *host = NULL;
    char out[2048];
    int i;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-c") == 0 && i + 1 < argc) count = atoi(argv[++i]);
        else host = argv[i];
    }
    if (!host) {
        lb_puts_fd(ctx->fd_err, "ping: missing host\n");
        return 1;
    }
    if (lb_ping(host, count, out, sizeof(out)) != 0) {
        if (out[0]) lb_puts_fd(ctx->fd_out, out);
        return fail_cmd(ctx, "ping");
    }
    return lb_puts_fd(ctx->fd_out, out) == 0 ? 0 : 1;
}
