#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32)
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/wait.h>
#include <unistd.h>
#ifndef RAMFS_MAGIC
#define RAMFS_MAGIC 0x858458f6
#endif
#ifndef TMPFS_MAGIC
#define TMPFS_MAGIC 0x01021994
#endif
#endif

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

static int mount_one(const char *src, const char *dst, const char *type, unsigned long flags, const char *data) {
    static const char *probe[] = {
        "ext4", "ext3", "ext2", "vfat", "exfat", "ntfs", "iso9660", "tmpfs",
        "proc", "sysfs", "devtmpfs", "devpts", "overlay", "squashfs", "xfs",
        "btrfs", "f2fs", "nfs", NULL
    };
    int i;
    if (type && type[0] && strcmp(type, "auto") != 0) return lb_mount(src, dst, type, flags, data);
    if (flags & 4096) return lb_mount(src, dst, "none", flags, data);
    for (i = 0; probe[i]; i++) {
        if (lb_mount(src, dst, probe[i], flags, data) == 0) return 0;
    }
    return -1;
}

static int mount_all(lb_ctx_t *ctx, const char *only_type, unsigned long extra) {
    char *text = NULL;
    char *line;
    int rc = 0;
    (void)ctx;
    if (read_file_text("/etc/fstab", &text) != 0 || !text) {
        lb_puts_fd(ctx->fd_err, "mount: cannot read /etc/fstab\n");
        return 1;
    }
    line = text;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        char dev[256], dir[256], type[64], opts[256];
        char src[LB_PATH_MAX], dst[LB_PATH_MAX];
        char data[256];
        unsigned long flags;
        if (nl) *nl = 0;
        while (*line == ' ' || *line == '\t') line++;
        if (*line && *line != '#') {
            if (sscanf(line, "%255s %255s %63s %255s", dev, dir, type, opts) == 4) {
                if ((!only_type || !only_type[0] || strcmp(only_type, type) == 0) &&
                    strstr(opts, "noauto") == NULL) {
                    if (resolve_path(ctx, dev, src, sizeof(src)) == 0 &&
                        resolve_path(ctx, dir, dst, sizeof(dst)) == 0) {
                        flags = mount_flags(opts, data, sizeof(data)) | extra;
                        if (strchr(dev, '/') == NULL && strchr(dev, '\\') == NULL)
                            snprintf(src, sizeof(src), "%s", dev);
                        if (mount_one(src, dst, type, flags, data) != 0) {
                            fail_cmd(ctx, "mount");
                            rc = 1;
                        }
                    } else {
                        rc = 1;
                    }
                }
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    free(text);
    return rc;
}

int lb_applet_mount(lb_ctx_t *ctx, int argc, char **argv) {
    const char *type = "";
    const char *opts = "";
    int i = 1;
    int all = 0;
    int readonly = 0;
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
        else if (strcmp(argv[i], "-a") == 0) all = 1;
        else if (strcmp(argv[i], "-r") == 0) readonly = 1;
        else break;
    }
    if (all) return mount_all(ctx, type, readonly ? 1UL : 0UL);
    if (i + 1 >= argc) {
        lb_puts_fd(ctx->fd_err, "mount: need device and directory\n");
        return 1;
    }
    if (resolve_path(ctx, argv[i], src, sizeof(src)) != 0) return 1;
    if (resolve_path(ctx, argv[i + 1], dst, sizeof(dst)) != 0) return 1;
    flags = mount_flags(opts, data, sizeof(data));
    if (readonly) flags |= 1;
    if (strchr(argv[i], '/') == NULL && strchr(argv[i], '\\') == NULL) {
        snprintf(src, sizeof(src), "%s", argv[i]);
    }
    if (mount_one(src, dst, type, flags, data) != 0) return fail_cmd(ctx, "mount");
    return 0;
}

/* BusyBox-ish: skip virtual roots that -a must not tear down. */
static int umount_skip_all(const char *mp) {
    return strcmp(mp, "/") == 0 || strcmp(mp, "/proc") == 0 || strcmp(mp, "/sys") == 0 ||
           strcmp(mp, "/dev") == 0 || strcmp(mp, "/dev/pts") == 0;
}

static int umount_decode_mp(const char *in, char *out, size_t n) {
    size_t o = 0;
    const char *p = in;
    while (*p && o + 1 < n) {
        if (p[0] == '\\' && p[1]) {
            if (p[1] == '0' && p[2] == '4' && p[3] == '0') {
                out[o++] = ' ';
                p += 4;
                continue;
            }
            out[o++] = p[1];
            p += 2;
            continue;
        }
        if (*p == ' ' || *p == '\t') break;
        out[o++] = *p++;
    }
    out[o] = 0;
    return o > 0 ? 0 : -1;
}

static int umount_one(lb_ctx_t *ctx, const char *path, int force, int lazy, int remount_ro) {
    int flags = 0;
    char resolved[LB_PATH_MAX];
    if (resolve_path(ctx, path, resolved, sizeof(resolved)) != 0) return 1;
    if (force) flags |= LB_UMOUNT_FORCE;
    if (lazy) flags |= LB_UMOUNT_LAZY;
    if (lb_umount2(resolved, flags) == 0) return 0;
    if (remount_ro) {
        /* MS_RDONLY|MS_REMOUNT — same numeric flags as mount applet. */
        if (lb_mount(resolved, resolved, "", 1UL | 32UL, NULL) == 0) return 0;
    }
    fail_cmd(ctx, "umount");
    return 1;
}

static int umount_all(lb_ctx_t *ctx, int force, int lazy, int remount_ro) {
    char buf[65536];
    char *lines[512];
    int n = 0, i, rc = 0;
    char *p, *nl;

    if (lb_mounts(buf, sizeof(buf)) != 0) return fail_cmd(ctx, "umount");
    p = buf;
    while (p && *p && n < (int)(sizeof(lines) / sizeof(lines[0]))) {
        nl = strchr(p, '\n');
        if (nl) *nl = 0;
        if (*p) lines[n++] = p;
        p = nl ? nl + 1 : NULL;
    }
    /* Reverse order: deepest mounts first. */
    for (i = n - 1; i >= 0; i--) {
        char mp[LB_PATH_MAX];
        const char *line = lines[i];
        const char *sp = strchr(line, ' ');
        if (!sp) continue;
        if (umount_decode_mp(sp + 1, mp, sizeof(mp)) != 0) continue;
        if (umount_skip_all(mp)) continue;
        if (umount_one(ctx, mp, force, lazy, remount_ro) != 0) rc = 1;
    }
    return rc;
}

int lb_applet_umount(lb_ctx_t *ctx, int argc, char **argv) {
    int i = 1;
    int all = 0, remount_ro = 0, force = 0, lazy = 0;
    int rc = 0, any = 0;

    while (i < argc && argv[i][0] == '-') {
        const char *a = argv[i];
        if (strcmp(a, "--") == 0) {
            i++;
            break;
        }
        if (strcmp(a, "-a") == 0) all = 1;
        else if (strcmp(a, "-r") == 0) remount_ro = 1;
        else if (strcmp(a, "-f") == 0) force = 1;
        else if (strcmp(a, "-l") == 0) lazy = 1;
        else if (a[1] && a[1] != '-') {
            /* clustered: -ar, -arf, ... */
            const char *c;
            for (c = a + 1; *c; c++) {
                if (*c == 'a') all = 1;
                else if (*c == 'r') remount_ro = 1;
                else if (*c == 'f') force = 1;
                else if (*c == 'l') lazy = 1;
                else {
                    lb_puts_fd(ctx->fd_err, "umount: invalid option\n");
                    return 1;
                }
            }
        } else {
            lb_puts_fd(ctx->fd_err, "umount: invalid option\n");
            return 1;
        }
        i++;
    }

    if (all) return umount_all(ctx, force, lazy, remount_ro);
    if (i >= argc) {
        lb_puts_fd(ctx->fd_err, "umount: missing path\n");
        return 1;
    }
    for (; i < argc; i++) {
        any = 1;
        if (umount_one(ctx, argv[i], force, lazy, remount_ro) != 0) rc = 1;
    }
    return any ? rc : 1;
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
    snprintf(ctx->cwd, sizeof(ctx->cwd), "/");
    lb_drive_cwd_clear(ctx);
    lb_var_set(ctx, "PWD", ctx->cwd, 1);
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

#if !defined(_WIN32)
/* BusyBox: recursively remove contents of the initramfs root device only. */
static void switch_root_delete_contents(const char *directory, dev_t rootdev) {
    struct stat st;
    DIR *dir;
    struct dirent *d;

    if (lstat(directory, &st) != 0 || st.st_dev != rootdev) return;
    if (!S_ISDIR(st.st_mode)) {
        unlink(directory);
        return;
    }
    dir = opendir(directory);
    if (!dir) return;
    while ((d = readdir(dir)) != NULL) {
        char path[LB_PATH_MAX];
        if (strcmp(d->d_name, ".") == 0 || strcmp(d->d_name, "..") == 0) continue;
        if (snprintf(path, sizeof(path), "%s/%s", directory, d->d_name) >= (int)sizeof(path)) continue;
        switch_root_delete_contents(path, rootdev);
    }
    closedir(dir);
    rmdir(directory);
}

static int switch_root_reopen_console(const char *console) {
    int fd;
    if (!console || !console[0]) return 0;
    fd = open(console, O_RDWR);
    if (fd < 0) return -1;
    dup2(fd, 0);
    dup2(fd, 1);
    dup2(fd, 2);
    if (fd > 2) close(fd);
    return 0;
}
#endif

int lb_applet_switch_root(lb_ctx_t *ctx, int argc, char **argv) {
    const char *console = NULL;
    char root[LB_PATH_MAX];
    int i = 1;
#if !defined(_WIN32)
    struct stat st_root, st_new;
    struct statfs stfs;
    dev_t rootdev;
#endif

    while (i < argc && argv[i][0] == '-') {
        if (strcmp(argv[i], "-c") == 0 && i + 1 < argc) {
            console = argv[++i];
            i++;
            continue;
        }
        if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        }
        lb_puts_fd(ctx->fd_err, "switch_root: invalid option\n");
        return 1;
    }
    if (i + 1 >= argc) {
        lb_puts_fd(ctx->fd_err, "switch_root: need new root and command\n");
        return 1;
    }
    if (resolve_path(ctx, argv[i], root, sizeof(root)) != 0) return 1;

#if defined(_WIN32)
    (void)console;
    (void)root;
    lb_puts_fd(ctx->fd_err, "switch_root: unsupported\n");
    return 1;
#else
    /* Align with BusyBox: chdir newroot, then sanity-check before wiping /. */
    if (chdir(root) != 0) {
        lb_puts_fd(ctx->fd_err, "switch_root: cannot chdir to new root\n");
        return 1;
    }
    if (stat("/", &st_root) != 0 || stat(".", &st_new) != 0) {
        lb_puts_fd(ctx->fd_err, "switch_root: cannot stat root\n");
        return 1;
    }
    if (st_new.st_dev == st_root.st_dev) {
        lb_puts_fd(ctx->fd_err, "switch_root: new root must be a mountpoint\n");
        return 1;
    }
    rootdev = st_root.st_dev;
    if (lb_getpid() != 1) {
        lb_puts_fd(ctx->fd_err, "switch_root: must be PID 1\n");
        return 1;
    }
    {
        struct stat st_init;
        if (stat("/init", &st_init) != 0 || !S_ISREG(st_init.st_mode)) {
            lb_puts_fd(ctx->fd_err, "switch_root: '/init' is not a regular file\n");
            return 1;
        }
    }
    if (statfs("/", &stfs) != 0 ||
        ((unsigned)stfs.f_type != (unsigned)RAMFS_MAGIC &&
         (unsigned)stfs.f_type != (unsigned)TMPFS_MAGIC)) {
        lb_puts_fd(ctx->fd_err, "switch_root: root filesystem is not ramfs/tmpfs\n");
        return 1;
    }

    switch_root_delete_contents("/", rootdev);

    if (lb_mount_move(".", "/") != 0) return fail_cmd(ctx, "switch_root");
    if (chroot(".") != 0) {
        lb_puts_fd(ctx->fd_err, "switch_root: chroot failed\n");
        return 1;
    }
    if (chdir("/") != 0) {
        lb_puts_fd(ctx->fd_err, "switch_root: chdir / failed\n");
        return 1;
    }
    snprintf(ctx->cwd, sizeof(ctx->cwd), "/");
    lb_drive_cwd_clear(ctx);
    lb_var_set(ctx, "PWD", ctx->cwd, 1);

    if (console && switch_root_reopen_console(console) != 0) {
        lb_puts_fd(ctx->fd_err, "switch_root: cannot open console\n");
        return 1;
    }

    /* Real exec so NEW_INIT replaces this process as PID 1. */
    execv(argv[i + 1], argv + i + 1);
    {
        char line[256];
        snprintf(line, sizeof(line), "switch_root: can't execute '%s'\n", argv[i + 1]);
        lb_puts_fd(ctx->fd_err, line);
    }
    return 1;
#endif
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

static void module_base(const char *path, char *out, size_t n) {
    const char *s = path;
    const char *p;
    size_t len;
    for (p = path; *p; p++) {
        if (*p == '/' || *p == '\\') s = p + 1;
    }
    snprintf(out, n, "%s", s);
    len = strlen(out);
    if (len > 3 && strcmp(out + len - 3, ".ko") == 0) out[len - 3] = 0;
}

static int load_module_deps(const char *modname) {
    char rel[128] = "";
    char *text = NULL;
    char dep_path[LB_PATH_MAX];
    char *line;
    char want[128];
    module_base(modname, want, sizeof(want));
    {
        char *osrel = NULL;
        if (read_file_text("/proc/sys/kernel/osrelease", &osrel) == 0 && osrel) {
            size_t len = strlen(osrel);
            if (len && osrel[len - 1] == '\n') osrel[len - 1] = 0;
            snprintf(rel, sizeof(rel), "%s", osrel);
            free(osrel);
        }
    }
    snprintf(dep_path, sizeof(dep_path), "/lib/modules/%s/modules.dep", rel);
    if (read_file_text(dep_path, &text) != 0 || !text) return 0;
    line = text;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        char *colon;
        if (nl) *nl = 0;
        colon = strchr(line, ':');
        if (colon) {
            char base[128];
            *colon = 0;
            module_base(line, base, sizeof(base));
            if (strcmp(base, want) == 0) {
                char *dep = colon + 1;
                while (*dep) {
                    char item[LB_PATH_MAX];
                    char full[LB_PATH_MAX];
                    size_t k = 0;
                    while (*dep == ' ') dep++;
                    if (!*dep) break;
                    while (*dep && *dep != ' ' && k + 1 < sizeof(item)) item[k++] = *dep++;
                    item[k] = 0;
                    if (snprintf(full, sizeof(full), "/lib/modules/%s/%s", rel, item) >= (int)sizeof(full))
                        continue;
                    lb_insmod(full, "");
                }
                break;
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    free(text);
    return 0;
}

int lb_applet_modprobe(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    char resolved[LB_PATH_MAX];
    lb_stat_t st;
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "modprobe: missing module\n");
        return 1;
    }
    if (resolve_path(ctx, argv[1], resolved, sizeof(resolved)) == 0 && lb_stat(resolved, &st) == 0) {
        if (lb_insmod(resolved, "") != 0) return fail_cmd(ctx, "modprobe");
        return 0;
    }
    if (find_module(argv[1], path, sizeof(path)) != 0) {
        lb_puts_fd(ctx->fd_err, "modprobe: module not found\n");
        return 1;
    }
    load_module_deps(argv[1]);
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

typedef struct {
    char id[32];
    char runlevels[16];
    char action[16];
    char cmd[256];
    int pid;
    int respawn;
} init_ent_t;

#define INIT_RUNLEVEL_FILE "/var/run/runlevel"
#define INIT_RUNLEVEL_REQ  "/var/run/runlevel.req"

#if !defined(_WIN32)
static volatile sig_atomic_t init_got_term;
static volatile sig_atomic_t init_got_int;
static volatile sig_atomic_t init_got_quit;
static volatile sig_atomic_t init_got_hup;
static volatile sig_atomic_t init_got_usr1;
static volatile sig_atomic_t init_got_usr2;
static volatile sig_atomic_t init_got_pwr;
static volatile sig_atomic_t init_got_winch;

static void init_on_sig(int sig) {
    if (sig == SIGTERM) init_got_term = 1;
    else if (sig == SIGINT) init_got_int = 1;
    else if (sig == SIGQUIT) init_got_quit = 1;
    else if (sig == SIGHUP) init_got_hup = 1;
#ifdef SIGWINCH
    else if (sig == SIGWINCH) init_got_winch = 1;
#endif
#ifdef SIGUSR1
    else if (sig == SIGUSR1) init_got_usr1 = 1;
#endif
#ifdef SIGUSR2
    else if (sig == SIGUSR2) init_got_usr2 = 1;
#endif
#ifdef SIGPWR
    else if (sig == SIGPWR) init_got_pwr = 1;
#endif
}

static void init_catch(int sig, void (*handler)(int)) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handler;
    /* No SA_RESTART: waitpid must return EINTR so we can honor stop signals. */
    sigemptyset(&sa.sa_mask);
    sigaction(sig, &sa, NULL);
}

static void init_install_signals(void) {
    init_catch(SIGTERM, init_on_sig);
    init_catch(SIGINT, init_on_sig);
    init_catch(SIGQUIT, init_on_sig);
    init_catch(SIGHUP, init_on_sig);
#ifdef SIGWINCH
    init_catch(SIGWINCH, init_on_sig);
#endif
#ifdef SIGUSR1
    init_catch(SIGUSR1, init_on_sig);
#endif
#ifdef SIGUSR2
    init_catch(SIGUSR2, init_on_sig);
#endif
#ifdef SIGPWR
    init_catch(SIGPWR, init_on_sig);
#endif
    init_catch(SIGPIPE, SIG_IGN);
}

/* waitpid(-1) that returns on EINTR so signal flags can be handled. */
static int init_wait_any(int *pid, int *status) {
    int st = 0;
    pid_t p = waitpid(-1, &st, 0);
    if (p < 0) {
        if (errno == EINTR) return -2;
        return -1;
    }
    if (pid) *pid = (int)p;
    if (status) {
        if (WIFEXITED(st)) *status = WEXITSTATUS(st);
        else if (WIFSIGNALED(st)) *status = 128 + WTERMSIG(st);
        else *status = 1;
    }
    return 0;
}
#else
static void init_install_signals(void) {}
static int init_wait_any(int *pid, int *status) {
    return lb_wait_any(pid, status) == 0 ? 0 : -1;
}
#endif

static int spawn_argv(char **argv, int new_group, lb_proc_t *proc) {
    lb_spawn_opts_t opt;
    memset(&opt, 0, sizeof(opt));
    opt.argv = (const char *const *)argv;
    opt.envp = NULL;
    opt.cwd = NULL;
    opt.fd_in = -1;
    opt.fd_out = -1;
    opt.fd_err = -1;
    opt.inherit_in = 0;
    opt.inherit_out = 1;
    opt.inherit_err = 2;
    opt.new_group = new_group;
    return lb_spawn(&opt, proc);
}

static int start_shell(const char *self, int *pid_out) {
    char *av[3];
    lb_proc_t proc;
    av[0] = (char *)self;
    av[1] = "sh";
    av[2] = NULL;
    if (spawn_argv(av, 1, &proc) != 0) return -1;
    if (pid_out) *pid_out = proc.id;
    return 0;
}

/* Split process field on whitespace into argv; returns argc or -1. */
static int split_proc_field(char *buf, char **argv, int max) {
    int n = 0;
    char *p = buf;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        if (n + 1 >= max) return -1;
        argv[n++] = p;
        while (*p && *p != ' ' && *p != '\t') p++;
        if (*p) *p++ = 0;
    }
    argv[n] = NULL;
    return n;
}

static int runlevels_match(const char *levels, char cur) {
    if (!levels || !levels[0]) return 1;
    return strchr(levels, cur) != NULL;
}

static int start_proc_field(const char *self, const char *cmd_in, int *pid_out) {
    char buf[256];
    char *av[32];
    char *shav[6];
    lb_proc_t proc;
    int n, login = 0;
    const char *raw = cmd_in ? cmd_in : "";
    snprintf(buf, sizeof(buf), "%s", raw);
    if (buf[0] == '-') {
        char *p = buf + 1;
        login = 1;
        while (*p == ' ' || *p == '\t') p++;
        memmove(buf, p, strlen(p) + 1);
    }
    n = split_proc_field(buf, av, (int)(sizeof(av) / sizeof(av[0])));
    if (n <= 0) return -1;
    if (login && (strcmp(av[0], "sh") == 0 || strcmp(av[0], "/bin/sh") == 0)) {
        /* Insert -l after sh. */
        int i;
        if (n + 2 >= (int)(sizeof(av) / sizeof(av[0]))) return -1;
        for (i = n; i >= 1; i--) av[i + 1] = av[i];
        av[1] = "-l";
        n++;
        av[n] = NULL;
    }
    if (spawn_argv(av, 1, &proc) == 0) {
        if (pid_out) *pid_out = proc.id;
        return 0;
    }
    shav[0] = (char *)self;
    shav[1] = "sh";
    shav[2] = "-c";
    shav[3] = (char *)raw;
    shav[4] = NULL;
    if (spawn_argv(shav, 1, &proc) != 0) return -1;
    if (pid_out) *pid_out = proc.id;
    return 0;
}

static void wait_pid_done(int want) {
    for (;;) {
        int pid = 0, status = 0;
        int rc = init_wait_any(&pid, &status);
        if (rc == -2) continue;
        if (rc != 0) return;
        if (pid == want) return;
    }
}

static void ask_enter(lb_ctx_t *ctx) {
    char c;
    lb_puts_fd(ctx->fd_out, "Please press Enter to activate this console.\n");
    while (lb_read(ctx->fd_in, &c, 1) == 1) {
        if (c == '\n') break;
    }
}

static int add_init_ent(init_ent_t **ents, int *n, int *cap, const char *id, const char *levels,
                        const char *action, const char *cmd) {
    init_ent_t *ne;
    if (*n == *cap) {
        int nc = *cap ? *cap * 2 : 8;
        ne = realloc(*ents, (size_t)nc * sizeof(*ne));
        if (!ne) return -1;
        *ents = ne;
        *cap = nc;
    }
    memset(&(*ents)[*n], 0, sizeof((*ents)[*n]));
    snprintf((*ents)[*n].id, sizeof((*ents)[*n].id), "%s", id ? id : "");
    snprintf((*ents)[*n].runlevels, sizeof((*ents)[*n].runlevels), "%s", levels ? levels : "");
    snprintf((*ents)[*n].action, sizeof((*ents)[*n].action), "%s", action ? action : "");
    snprintf((*ents)[*n].cmd, sizeof((*ents)[*n].cmd), "%s", cmd ? cmd : "");
    (*n)++;
    return 0;
}

static int load_default_inittab(init_ent_t **ents, int *n, int *cap) {
    if (add_init_ent(ents, n, cap, "", "", "sysinit", "/etc/init.d/rcS") != 0) return -1;
    if (add_init_ent(ents, n, cap, "", "", "askfirst", "-/bin/sh") != 0) return -1;
    if (add_init_ent(ents, n, cap, "", "", "ctrlaltdel", "/bin/reboot") != 0) return -1;
    if (add_init_ent(ents, n, cap, "", "", "shutdown", "/bin/umount -a -r") != 0) return -1;
    if (add_init_ent(ents, n, cap, "", "", "restart", "/bin/init") != 0) return -1;
    return 0;
}

static int parse_inittab(const char *text, init_ent_t **ents, int *n, int *cap) {
    char *copy = NULL;
    char *line;
    size_t len;
    if (!text) return -1;
    len = strlen(text);
    copy = malloc(len + 1);
    if (!copy) return -1;
    memcpy(copy, text, len + 1);
    line = copy;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        char *p = line;
        char *fields[4];
        int fi = 0;
        if (nl) *nl = 0;
        while (*p == ' ' || *p == '\t') p++;
        if (*p && *p != '#') {
            fields[0] = p;
            for (fi = 1; fi < 4; fi++) {
                char *colon = strchr(fields[fi - 1], ':');
                if (!colon) break;
                *colon = 0;
                fields[fi] = colon + 1;
            }
            /* Allow empty process (e.g. initdefault / off). */
            if (fi == 4) {
                if (add_init_ent(ents, n, cap, fields[0], fields[1], fields[2], fields[3]) != 0) break;
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    free(copy);
    return 0;
}

#if !defined(_WIN32)
static void run_action_cmds(const char *self, init_ent_t *ents, int n, const char *action) {
    int i;
    for (i = 0; i < n; i++) {
        int pid = 0;
        if (strcmp(ents[i].action, action) != 0) continue;
        if (ents[i].cmd[0] == 0) continue;
        if (start_proc_field(self, ents[i].cmd, &pid) == 0) wait_pid_done(pid);
    }
}
#endif

static void init_try_open_tty(const char *id) {
#if !defined(_WIN32)
    char path[64];
    int fd;
    if (!id || !id[0] || strcmp(id, "") == 0) return;
    if (id[0] == '/') snprintf(path, sizeof(path), "%s", id);
    else snprintf(path, sizeof(path), "/dev/%s", id);
    fd = open(path, O_RDWR | O_NOCTTY);
    if (fd < 0) return;
    lb_setsid();
    if (fd != 0) {
        dup2(fd, 0);
    }
    if (fd != 1) dup2(fd, 1);
    if (fd != 2) dup2(fd, 2);
    if (fd > 2) close(fd);
#else
    (void)id;
#endif
}

#if !defined(_WIN32)
static void init_try_reboot_or_exit(int action) {
    lb_sync();
    if (lb_reboot(action) == 0) return;
    _exit(0);
}

static int init_reap_main(int main_pid, int wait_slices, int fallback) {
    int st = 0;
    int i;
    for (i = 0; i < wait_slices; i++) {
        pid_t p = waitpid(main_pid, &st, WNOHANG);
        if (p == main_pid) {
            if (WIFEXITED(st)) return WEXITSTATUS(st);
            if (WIFSIGNALED(st)) return 128 + WTERMSIG(st);
            return 1;
        }
        lb_sleep_ms(100);
    }
    lb_kill(main_pid, SIGKILL);
    waitpid(main_pid, &st, 0);
    return fallback;
}
#endif

static int init_supervise_cmd(lb_ctx_t *ctx, const char *self, int argc, char **argv) {
    lb_proc_t proc;
    int main_pid;
    (void)self;
    (void)argc;
    /* Keep CMD in init's process group so docker -it TTY input reaches the shell.
     * A new group (setpgid) leaves the child backgrounded on the controlling tty. */
    if (spawn_argv(argv + 1, 0, &proc) != 0) {
        lb_puts_fd(ctx->fd_err, "init: failed to start command\n");
        return 127;
    }
    main_pid = proc.id;
    for (;;) {
        int pid = 0, st = 0;
        int rc;
#if !defined(_WIN32)
        /* halt/poweroff from inside the container: stop without waiting on CMD. */
        if (init_got_usr1 || init_got_usr2 || init_got_pwr) {
            init_got_usr1 = init_got_usr2 = init_got_pwr = 0;
            lb_kill(main_pid, SIGTERM);
            (void)init_reap_main(main_pid, 5, 0);
            return 0;
        }
        if (init_got_term || init_got_int) {
            int sig = init_got_int ? SIGINT : SIGTERM;
            init_got_term = init_got_int = 0;
            lb_kill(main_pid, sig);
            return init_reap_main(main_pid, 50, 128 + sig);
        }
#endif
        rc = init_wait_any(&pid, &st);
        if (rc == -2) continue;
        if (rc != 0) {
            lb_sleep_ms(50);
            continue;
        }
        if (pid == main_pid) return st & 255;
    }
}

static int init_is_runlevel_char(char c) {
    return (c >= '0' && c <= '6') || c == 'S' || c == 's';
}

static void init_write_runlevel(char prev, char cur) {
    char line[8];
    int fd;
    lb_mkdir("/var/run");
    /* runlevel(8) style: "N 5\n" */
    snprintf(line, sizeof(line), "%c %c\n", prev ? prev : 'N', cur ? cur : 'N');
    fd = lb_open(INIT_RUNLEVEL_FILE, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0644);
    if (fd < 0) return;
    lb_write(fd, line, strlen(line));
    lb_close(fd);
}

#if !defined(_WIN32)
static int init_read_runlevel_req(char *out) {
    char buf[8];
    int fd, n;
    *out = 0;
    fd = lb_open(INIT_RUNLEVEL_REQ, LB_O_RDONLY, 0);
    if (fd < 0) return -1;
    n = lb_read(fd, buf, sizeof(buf) - 1);
    lb_close(fd);
    lb_unlink(INIT_RUNLEVEL_REQ);
    if (n <= 0) return -1;
    buf[n] = 0;
    if (!init_is_runlevel_char(buf[0])) return -1;
    *out = (buf[0] == 's') ? 'S' : buf[0];
    return 0;
}
#endif

static int init_action_meta(const char *act) {
    return strcmp(act, "ctrlaltdel") == 0 || strcmp(act, "shutdown") == 0 ||
           strcmp(act, "restart") == 0 || strcmp(act, "initdefault") == 0 ||
           strcmp(act, "off") == 0;
}

#if !defined(_WIN32)
static void init_stop_pid(int pid) {
    int st = 0, i;
    if (pid <= 0) return;
    lb_kill(pid, SIGTERM);
    for (i = 0; i < 20; i++) {
        pid_t p = waitpid(pid, &st, WNOHANG);
        if (p == pid) return;
        lb_sleep_ms(50);
    }
    lb_kill(pid, SIGKILL);
    waitpid(pid, &st, 0);
}
#endif

static void init_start_ent(lb_ctx_t *ctx, const char *self, init_ent_t *e, int allow_ask) {
    int pid = 0;
    const char *act = e->action;
    if (e->cmd[0] == 0) return;
    init_try_open_tty(e->id);
    if (strcmp(act, "sysinit") == 0 || strcmp(act, "wait") == 0 || strcmp(act, "bootwait") == 0 ||
        strcmp(act, "powerwait") == 0 || strcmp(act, "powerfail") == 0 ||
        strcmp(act, "powerokwait") == 0) {
        if (strcmp(act, "sysinit") == 0 && e->cmd[0] == '/' && !strchr(e->cmd, ' ')) {
            lb_stat_t st;
            if (lb_stat(e->cmd, &st) != 0) return;
        }
        if (start_proc_field(self, e->cmd, &pid) == 0) wait_pid_done(pid);
        e->pid = 0;
        return;
    }
    if (strcmp(act, "askfirst") == 0 && allow_ask) ask_enter(ctx);
    if (start_proc_field(self, e->cmd, &pid) == 0) {
        e->pid = pid;
        if (strcmp(act, "respawn") == 0 || strcmp(act, "askfirst") == 0 ||
            strcmp(act, "ondemand") == 0)
            e->respawn = 1;
    }
}

#if !defined(_WIN32)
static void init_apply_runlevel(lb_ctx_t *ctx, const char *self, init_ent_t *ents, int n,
                               char *prev, char *cur, char neu) {
    int i;
    if (neu == 's') neu = 'S';
    if (!init_is_runlevel_char(neu)) return;
    if (neu == *cur) return;

    /* Special: 0 = halt, 6 = reboot after shutdown. */
    if (neu == '0' || neu == '6') {
        *prev = *cur;
        *cur = neu;
        init_write_runlevel(*prev, *cur);
        run_action_cmds(self, ents, n, "shutdown");
        init_try_reboot_or_exit(neu == '0' ? 2 : 0);
        return;
    }

    for (i = 0; i < n; i++) {
        const char *act = ents[i].action;
        if (!(strcmp(act, "respawn") == 0 || strcmp(act, "askfirst") == 0 ||
              strcmp(act, "ondemand") == 0))
            continue;
        if (ents[i].pid <= 0) continue;
        if (runlevels_match(ents[i].runlevels, neu) || runlevels_match(ents[i].runlevels, 'S'))
            continue;
        init_stop_pid(ents[i].pid);
        ents[i].pid = 0;
        if (strcmp(act, "ondemand") == 0) ents[i].respawn = 0;
    }

    *prev = *cur;
    *cur = neu;
    init_write_runlevel(*prev, *cur);

    for (i = 0; i < n; i++) {
        const char *act = ents[i].action;
        if (strcmp(act, "off") == 0 || init_action_meta(act)) continue;
        if (strcmp(act, "sysinit") == 0 || strcmp(act, "bootwait") == 0) continue;
        if (!runlevels_match(ents[i].runlevels, *cur) && !runlevels_match(ents[i].runlevels, 'S'))
            continue;
        if (strcmp(act, "ondemand") == 0 || strcmp(act, "respawn") == 0 ||
            strcmp(act, "askfirst") == 0 || strcmp(act, "once") == 0 || strcmp(act, "boot") == 0) {
            if (ents[i].pid > 0) continue;
            init_start_ent(ctx, self, &ents[i], strcmp(act, "askfirst") == 0);
        }
    }
    (void)ctx;
}

static int init_reload_inittab(lb_ctx_t *ctx, const char *self, init_ent_t **ents, int *n, int *cap,
                              char cur) {
    char *text = NULL;
    init_ent_t *neu = NULL;
    int nn = 0, ncap = 0, i, j;
    if (read_file_text("/etc/inittab", &text) == 0 && text) {
        parse_inittab(text, &neu, &nn, &ncap);
        free(text);
    } else {
        load_default_inittab(&neu, &nn, &ncap);
    }
    /* Stop old respawns that disappear or leave this level. */
    for (i = 0; i < *n; i++) {
        int keep = 0;
        if ((*ents)[i].pid <= 0) continue;
        for (j = 0; j < nn; j++) {
            if (strcmp((*ents)[i].cmd, neu[j].cmd) == 0 &&
                strcmp((*ents)[i].action, neu[j].action) == 0 &&
                (runlevels_match(neu[j].runlevels, cur) || runlevels_match(neu[j].runlevels, 'S'))) {
                neu[j].pid = (*ents)[i].pid;
                neu[j].respawn = (*ents)[i].respawn;
                keep = 1;
                break;
            }
        }
        if (!keep) init_stop_pid((*ents)[i].pid);
    }
    free(*ents);
    *ents = neu;
    *n = nn;
    *cap = ncap;
    for (i = 0; i < *n; i++) {
        const char *act = (*ents)[i].action;
        if (strcmp(act, "off") == 0 || init_action_meta(act)) continue;
        if (strcmp(act, "ondemand") == 0) continue; /* only via telinit */
        if (!runlevels_match((*ents)[i].runlevels, cur) && !runlevels_match((*ents)[i].runlevels, 'S'))
            continue;
        if ((*ents)[i].pid > 0) continue;
        if (strcmp(act, "respawn") == 0 || strcmp(act, "askfirst") == 0)
            init_start_ent(ctx, self, &(*ents)[i], 0);
    }
    return 0;
}
#endif /* !_WIN32 */

static int init_inittab_loop(lb_ctx_t *ctx, const char *self, init_ent_t **ents_io, int *n_io,
                            int *cap_io) {
    init_ent_t *ents = *ents_io;
    int n = *n_io;
    char prev_level = 'N';
    char cur_level = '5';
    int i;
    int shell_pid = 0;
    int shell_mode = 0;
    (void)cap_io;

    for (i = 0; i < n; i++) {
        if (strcmp(ents[i].action, "initdefault") == 0 && ents[i].runlevels[0]) {
            cur_level = ents[i].runlevels[0];
            if (cur_level == 's') cur_level = 'S';
            break;
        }
    }
    init_write_runlevel(prev_level, cur_level);

    for (i = 0; i < n; i++) {
        const char *act = ents[i].action;
        if (strcmp(act, "off") == 0 || init_action_meta(act)) continue;
        if (strcmp(act, "ondemand") == 0) continue; /* telinit only */
        if (!runlevels_match(ents[i].runlevels, cur_level) &&
            !runlevels_match(ents[i].runlevels, 'S'))
            continue;
        init_start_ent(ctx, self, &ents[i], 1);
    }

    if (n == 0) {
        shell_mode = 1;
        start_shell(self, &shell_pid);
    }

    for (;;) {
        int pid = 0, status = 0;
        int rc;
#if !defined(_WIN32)
        if (init_got_int) {
            init_got_int = 0;
            run_action_cmds(self, ents, n, "ctrlaltdel");
            init_try_reboot_or_exit(0);
        }
        if (init_got_term || init_got_usr1 || init_got_usr2) {
            int action = 0;
            if (init_got_usr1) action = 2;
            if (init_got_usr2) action = 1;
            init_got_term = init_got_usr1 = init_got_usr2 = 0;
            run_action_cmds(self, ents, n, "shutdown");
            init_try_reboot_or_exit(action);
        }
        if (init_got_pwr) {
            init_got_pwr = 0;
            run_action_cmds(self, ents, n, "powerfail");
            run_action_cmds(self, ents, n, "powerwait");
            run_action_cmds(self, ents, n, "powerokwait");
        }
        if (init_got_quit) {
            init_got_quit = 0;
            run_action_cmds(self, ents, n, "restart");
            {
                char *av[2];
                av[0] = (char *)self;
                av[1] = NULL;
                execv(self, av);
            }
            return 1;
        }
        if (init_got_winch) {
            char req = 0;
            init_got_winch = 0;
            if (init_read_runlevel_req(&req) == 0)
                init_apply_runlevel(ctx, self, ents, n, &prev_level, &cur_level, req);
        }
        if (init_got_hup) {
            init_got_hup = 0;
            init_reload_inittab(ctx, self, &ents, &n, cap_io, cur_level);
            *ents_io = ents;
            *n_io = n;
        }
#endif
        rc = init_wait_any(&pid, &status);
        if (rc == -2) continue;
        if (rc != 0) {
            lb_sleep_ms(200);
            if (shell_mode && shell_pid == 0) start_shell(self, &shell_pid);
            continue;
        }
        if (shell_mode && pid == shell_pid) {
            lb_sleep_ms(200);
            start_shell(self, &shell_pid);
            continue;
        }
        for (i = 0; i < n; i++) {
            if (ents[i].respawn && ents[i].pid == pid) {
                if (strcmp(ents[i].action, "askfirst") == 0) ask_enter(ctx);
                lb_sleep_ms(100);
                start_proc_field(self, ents[i].cmd, &ents[i].pid);
                break;
            }
        }
    }
    return 0; /* unreachable: supervise forever */
}

static int init_request_runlevel(lb_ctx_t *ctx, char level) {
    char line[4];
    int fd;
    if (level == 's') level = 'S';
    if (!init_is_runlevel_char(level)) {
        lb_puts_fd(ctx->fd_err, "telinit: invalid runlevel\n");
        return 1;
    }
    lb_mkdir("/var/run");
    snprintf(line, sizeof(line), "%c\n", level);
    fd = lb_open(INIT_RUNLEVEL_REQ, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0644);
    if (fd < 0) {
        lb_puts_fd(ctx->fd_err, "telinit: cannot write request\n");
        return 1;
    }
    lb_write(fd, line, strlen(line));
    lb_close(fd);
#if !defined(_WIN32)
#ifdef SIGWINCH
    if (lb_kill(1, SIGWINCH) != 0) {
        fail_cmd(ctx, "telinit");
        return 1;
    }
#else
    lb_puts_fd(ctx->fd_err, "telinit: SIGWINCH unavailable\n");
    return 1;
#endif
#else
    (void)ctx;
#endif
    return 0;
}

int lb_applet_telinit(lb_ctx_t *ctx, int argc, char **argv) {
    if (argc < 2 || !argv[1] || !argv[1][0]) {
        lb_puts_fd(ctx->fd_err, "telinit: need runlevel\n");
        return 1;
    }
    return init_request_runlevel(ctx, argv[1][0]);
}

int lb_applet_init(lb_ctx_t *ctx, int argc, char **argv) {
    char *text = NULL;
    char self[LB_PATH_MAX];
    init_ent_t *ents = NULL;
    int n = 0, cap = 0;
    int rc;

    if (lb_getpid() != 1) {
        if (argc >= 2 && argv[1] && init_is_runlevel_char(argv[1][0]) && argv[1][1] == 0)
            return init_request_runlevel(ctx, argv[1][0]);
        lb_puts_fd(ctx->fd_err, "init: must run as PID 1\n");
        return 1;
    }
    if (lb_self_exe(self, sizeof(self)) != 0) snprintf(self, sizeof(self), "/bin/lazybox");
    init_install_signals();

    /* Docker / tini-style: init <cmd...> supervises CMD and exits with it. */
    if (argc >= 2) return init_supervise_cmd(ctx, self, argc, argv);

    if (read_file_text("/etc/inittab", &text) == 0 && text) {
        parse_inittab(text, &ents, &n, &cap);
        free(text);
    } else {
        load_default_inittab(&ents, &n, &cap);
    }
    rc = init_inittab_loop(ctx, self, &ents, &n, &cap);
    free(ents);
    return rc;
}

int lb_applet_ps(lb_ctx_t *ctx, int argc, char **argv) {
    lb_ps_t *list = NULL;
    int n = 0, i;
    int full = 0, wide = 0;
    const char *ofmt = NULL;
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-o") == 0 && i + 1 < argc) {
            ofmt = argv[++i];
            continue;
        }
        if (strncmp(a, "-o", 2) == 0 && a[2]) {
            ofmt = a + 2;
            continue;
        }
        if (a[0] == '-') a++;
        for (; *a; a++) {
            if (*a == 'f') full = 1;
            else if (*a == 'w') wide = 1;
            else if (*a == 'e' || *a == 'A') continue;
        }
    }
    if (lb_ps_list(&list, &n) != 0) return fail_cmd(ctx, "ps");
    if (ofmt) {
        lb_puts_fd(ctx->fd_out, ofmt);
        lb_puts_fd(ctx->fd_out, "\n");
    } else if (full) lb_puts_fd(ctx->fd_out, "PID PPID COMMAND CMD\n");
    else lb_puts_fd(ctx->fd_out, "PID PPID COMMAND\n");
    for (i = 0; i < n; i++) {
        char line[256];
        const char *name = list[i].name;
        if (ofmt) {
            char out[256];
            int nout = 0;
            const char *p = ofmt;
            out[0] = 0;
            while (*p && nout < (int)sizeof(out) - 32) {
                const char *start = p;
                char key[16];
                size_t kn = 0;
                while (*p && *p != ',' && kn + 1 < sizeof(key)) key[kn++] = *p++;
                key[kn] = 0;
                if (*p == ',') p++;
                if (nout) out[nout++] = ' ';
                if (strcmp(key, "pid") == 0) nout += snprintf(out + nout, sizeof(out) - (size_t)nout, "%d", list[i].pid);
                else if (strcmp(key, "ppid") == 0) nout += snprintf(out + nout, sizeof(out) - (size_t)nout, "%d", list[i].ppid);
                else if (strcmp(key, "comm") == 0 || strcmp(key, "args") == 0)
                    nout += snprintf(out + nout, sizeof(out) - (size_t)nout, "%s", name);
                else nout += snprintf(out + nout, sizeof(out) - (size_t)nout, "%s", start);
            }
            out[nout] = 0;
            lb_puts_fd(ctx->fd_out, out);
            lb_puts_fd(ctx->fd_out, "\n");
            continue;
        }
        if (!wide && !full && strlen(name) > 40) {
            snprintf(line, sizeof(line), "%d %d %.40s\n", list[i].pid, list[i].ppid, name);
        } else if (full) {
            snprintf(line, sizeof(line), "%d %d %s %s\n", list[i].pid, list[i].ppid, name, name);
        } else {
            snprintf(line, sizeof(line), "%d %d %s\n", list[i].pid, list[i].ppid, name);
        }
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
    if (strcmp(argv[1], "-s") == 0 && argc >= 3) {
        sig = signal_of(argv[2]);
        if (sig < 0) {
            lb_puts_fd(ctx->fd_err, "kill: unknown signal\n");
            return 1;
        }
        i = 3;
    } else if (strncmp(argv[1], "-s", 2) == 0 && argv[1][2]) {
        sig = signal_of(argv[1] + 2);
        if (sig < 0) {
            lb_puts_fd(ctx->fd_err, "kill: unknown signal\n");
            return 1;
        }
        i = 2;
    } else if (argv[1][0] == '-') {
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

static int reboot_force_flag(int argc, char **argv) {
    int i;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-f") == 0 || strcmp(argv[i], "--force") == 0) return 1;
    }
    return 0;
}

/* action: 0=reboot, 1=poweroff, 2=halt — BusyBox signal map when not PID1. */
static int do_reboot(lb_ctx_t *ctx, int argc, char **argv, int action) {
    int force = reboot_force_flag(argc, argv);
    const char *name = action == 1 ? "poweroff" : (action == 2 ? "halt" : "reboot");
#if !defined(_WIN32)
    if (!force && lb_getpid() != 1) {
        int ok = 0;
        if (action == 0) {
            ok = (lb_kill(1, SIGTERM) == 0);
        } else if (action == 2) {
            ok = (lb_kill(1, SIGUSR1) == 0);
        } else {
            ok = (lb_kill(1, SIGUSR2) == 0);
#ifdef SIGPWR
            if (!ok) ok = (lb_kill(1, SIGPWR) == 0);
#endif
        }
        if (ok) {
            lb_sleep_ms(100);
            return 0;
        }
        /* kill(1) failed — fall through to reboot(2). */
    }
#else
    (void)force;
#endif
    lb_sync();
    if (lb_reboot(action) == 0) return 0;
    /* Container: PID1 often lacks CAP_SYS_BOOT; exiting stops the container. */
    if (lb_getpid() == 1) {
#if !defined(_WIN32)
        _exit(0);
#else
        exit(0);
#endif
    }
    return fail_cmd(ctx, name);
}

int lb_applet_reboot(lb_ctx_t *ctx, int argc, char **argv) {
    return do_reboot(ctx, argc, argv, 0);
}
int lb_applet_poweroff(lb_ctx_t *ctx, int argc, char **argv) {
    return do_reboot(ctx, argc, argv, 1);
}
int lb_applet_halt(lb_ctx_t *ctx, int argc, char **argv) {
    return do_reboot(ctx, argc, argv, 2);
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

static int chmod_one(lb_ctx_t *ctx, const char *path, const char *spec, int recursive) {
    unsigned mode = 0;
    lb_stat_t st;
    int rc = 0;
    if (spec[0] >= '0' && spec[0] <= '7') {
        mode = (unsigned)strtol(spec, NULL, 8);
    } else {
        if (lb_stat(path, &st) != 0) {
            fail_cmd(ctx, "chmod");
            return 1;
        }
        if (apply_symbolic(st.mode, spec, &mode) != 0) {
            lb_puts_fd(ctx->fd_err, "chmod: invalid mode\n");
            return 1;
        }
    }
    if (lb_chmod(path, mode) != 0) {
        fail_cmd(ctx, "chmod");
        rc = 1;
    }
    if (recursive && lb_lstat(path, &st) == 0 && st.is_dir && !st.is_lnk) {
        lb_dir_t *dir = lb_opendir(path);
        lb_dirent_t ent;
        if (!dir) return 1;
        while (lb_readdir(dir, &ent) == 1) {
            char child[LB_PATH_MAX];
            if (lb_path_join(path, ent.name, child, sizeof(child)) != 0) continue;
            if (chmod_one(ctx, child, spec, 1) != 0) rc = 1;
        }
        lb_closedir(dir);
    }
    return rc;
}

int lb_applet_chmod(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0;
    int recursive = 0, verbose = 0, changes = 0, quiet = 0;
    const char *spec = NULL;
    int start = 1;
    for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        const char *o;
        if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        }
        for (o = argv[i] + 1; *o; o++) {
            if (*o == 'R') recursive = 1;
            else if (*o == 'v') verbose = 1;
            else if (*o == 'c') changes = 1;
            else if (*o == 'f') quiet = 1;
            else {
                lb_puts_fd(ctx->fd_err, "chmod: invalid option\n");
                return 1;
            }
        }
    }
    start = i;
    spec = start < argc ? argv[start++] : NULL;
    if (!spec || start >= argc) {
        lb_puts_fd(ctx->fd_err, "chmod: missing operand\n");
        return 1;
    }
    for (i = start; i < argc; i++) {
        char path[LB_PATH_MAX];
        lb_stat_t before, after;
        if (resolve_path(ctx, argv[i], path, sizeof(path)) != 0) {
            if (!quiet) rc = 1;
            continue;
        }
        lb_stat(path, &before);
        if (chmod_one(ctx, path, spec, recursive) != 0) {
            if (!quiet) rc = 1;
            continue;
        }
        lb_stat(path, &after);
        if (verbose || (changes && before.mode != after.mode)) {
            char line[LB_PATH_MAX + 64];
            snprintf(line, sizeof(line), "mode of '%s' changed to %04o\n", argv[i], after.mode & 07777);
            lb_puts_fd(ctx->fd_out, line);
        }
    }
    return rc;
}

static int chown_tree(lb_ctx_t *ctx, const char *path, int uid, int gid, int recursive) {
    lb_stat_t st;
    int rc = 0;
    if (lb_chown(path, uid, gid) != 0) {
        fail_cmd(ctx, "chown");
        rc = 1;
    }
    if (recursive && lb_lstat(path, &st) == 0 && st.is_dir && !st.is_lnk) {
        lb_dir_t *dir = lb_opendir(path);
        lb_dirent_t ent;
        if (!dir) return 1;
        while (lb_readdir(dir, &ent) == 1) {
            char child[LB_PATH_MAX];
            if (lb_path_join(path, ent.name, child, sizeof(child)) != 0) continue;
            if (chown_tree(ctx, child, uid, gid, 1) != 0) rc = 1;
        }
        lb_closedir(dir);
    }
    return rc;
}

int lb_applet_chown(lb_ctx_t *ctx, int argc, char **argv) {
    int uid = -1, gid = -1;
    char spec[128];
    char *colon;
    int i, rc = 0;
    int recursive = 0, verbose = 0, changes = 0, quiet = 0;
    int spec_i = 1;
    int start = 2;
    i = 1;
    while (i < argc && argv[i][0] == '-' && argv[i][1]) {
        const char *o;
        for (o = argv[i] + 1; *o; o++) {
            if (*o == 'R') recursive = 1;
            else if (*o == 'v') verbose = 1;
            else if (*o == 'c') changes = 1;
            else if (*o == 'f') quiet = 1;
        }
        i++;
    }
    spec_i = i;
    start = i + 1;
    (void)changes;
    if (argc <= start) return 1;
    snprintf(spec, sizeof(spec), "%s", argv[spec_i]);
    colon = strchr(spec, ':');
    if (colon) {
        *colon = 0;
        if (colon[1] && lb_lookup_group(colon + 1, &gid) != 0) return fail_cmd(ctx, "chown");
    }
    if (spec[0] && lb_lookup_user(spec, &uid, colon ? NULL : NULL) != 0) return fail_cmd(ctx, "chown");
    for (i = start; i < argc; i++) {
        char path[LB_PATH_MAX];
        if (resolve_path(ctx, argv[i], path, sizeof(path)) != 0) {
            rc = 1;
            continue;
        }
        if (chown_tree(ctx, path, uid, gid, recursive) != 0) {
            if (!quiet) rc = 1;
            continue;
        }
        if (verbose) {
            char line[LB_PATH_MAX + 48];
            snprintf(line, sizeof(line), "changed ownership of '%s'\n", argv[i]);
            lb_puts_fd(ctx->fd_out, line);
        }
    }
    return rc;
}

int lb_applet_chgrp(lb_ctx_t *ctx, int argc, char **argv) {
    int gid = -1;
    int i, rc = 0, verbose = 0, quiet = 0, start = 1;
    while (start < argc && argv[start][0] == '-' && argv[start][1]) {
        const char *o;
        for (o = argv[start] + 1; *o; o++) {
            if (*o == 'v' || *o == 'c') verbose = 1;
            else if (*o == 'f') quiet = 1;
        }
        start++;
    }
    if (argc < start + 2) return 1;
    if (lb_lookup_group(argv[start], &gid) != 0) return fail_cmd(ctx, "chgrp");
    for (i = start + 1; i < argc; i++) {
        char path[LB_PATH_MAX];
        if (resolve_path(ctx, argv[i], path, sizeof(path)) != 0) {
            if (!quiet) rc = 1;
            continue;
        }
        if (lb_chown(path, -1, gid) != 0) {
            if (!quiet) {
                rc = 1;
                fail_cmd(ctx, "chgrp");
            }
            continue;
        }
        if (verbose) {
            char line[LB_PATH_MAX + 40];
            snprintf(line, sizeof(line), "changed group of '%s'\n", argv[i]);
            lb_puts_fd(ctx->fd_out, line);
        }
    }
    return rc;
}

int lb_applet_ln(lb_ctx_t *ctx, int argc, char **argv) {
    int symbolic = 0, force = 0, verbose = 0, no_deref = 0, no_target_dir = 0;
    int i = 1;
    char target[LB_PATH_MAX], name[LB_PATH_MAX];
    const char *src, *dst;
    lb_stat_t ds;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1] || strcmp(a, "--") == 0) break;
        if (strcmp(a, "-s") == 0) symbolic = 1;
        else if (strcmp(a, "-f") == 0) force = 1;
        else if (strcmp(a, "-v") == 0) verbose = 1;
        else if (strcmp(a, "-n") == 0) no_deref = 1;
        else if (strcmp(a, "-T") == 0) no_target_dir = 1;
        else if (a[1] != '-') {
            const char *p;
            for (p = a + 1; *p; p++) {
                if (*p == 's') symbolic = 1;
                else if (*p == 'f') force = 1;
                else if (*p == 'v') verbose = 1;
                else if (*p == 'n') no_deref = 1;
                else if (*p == 'T') no_target_dir = 1;
                else {
                    lb_puts_fd(ctx->fd_err, "ln: invalid option\n");
                    return 1;
                }
            }
        } else break;
    }
    if (i + 1 >= argc) {
        lb_puts_fd(ctx->fd_err, "ln: missing operand\n");
        return 1;
    }
    src = argv[i];
    dst = argv[i + 1];
    if (resolve_path(ctx, dst, name, sizeof(name)) != 0) return 1;
    if (!no_target_dir && (no_deref ? lb_lstat(name, &ds) : lb_stat(name, &ds)) == 0 && ds.is_dir &&
        !(no_deref && ds.is_lnk)) {
        char joined[LB_PATH_MAX];
        const char *base = src;
        const char *p;
        for (p = src; *p; p++) if (*p == '/' || *p == '\\') base = p + 1;
        if (lb_path_join(name, base, joined, sizeof(joined)) != 0) return 1;
        snprintf(name, sizeof(name), "%s", joined);
    }
    if (symbolic) {
        snprintf(target, sizeof(target), "%s", src);
        if (force) lb_unlink(name);
        if (lb_symlink(target, name) != 0) return fail_cmd(ctx, "ln");
    } else {
        if (resolve_path(ctx, src, target, sizeof(target)) != 0) return 1;
        if (force) lb_unlink(name);
        if (lb_link(target, name) != 0) return fail_cmd(ctx, "ln");
    }
    if (verbose) {
        char line[LB_PATH_MAX * 2 + 8];
        snprintf(line, sizeof(line), "'%s' -> '%s'\n", name, src);
        lb_puts_fd(ctx->fd_out, line);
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
    int human = 0, mega = 0, bytes = 0, giga = 0, kilo = 0, i;
    for (i = 1; i < argc; i++) {
        if (strchr(argv[i], 'h')) human = 1;
        if (strchr(argv[i], 'm')) mega = 1;
        if (strchr(argv[i], 'b')) bytes = 1;
        if (strchr(argv[i], 'g')) giga = 1;
        if (strchr(argv[i], 'k')) kilo = 1;
    }
    if (lb_meminfo(&total, &avail) != 0) return fail_cmd(ctx, "free");
    if (human) snprintf(line, sizeof(line), "Mem: %.1fM %.1fM\n", (double)total / 1024.0, (double)avail / 1024.0);
    else if (bytes) snprintf(line, sizeof(line), "Mem: %lu %lu\n", total * 1024UL, avail * 1024UL);
    else if (giga) snprintf(line, sizeof(line), "Mem: %lu %lu\n", total / (1024UL * 1024UL), avail / (1024UL * 1024UL));
    else if (mega) snprintf(line, sizeof(line), "Mem: %lu %lu\n", total / 1024, avail / 1024);
    else if (kilo) snprintf(line, sizeof(line), "Mem: %lu %lu\n", total, avail);
    else snprintf(line, sizeof(line), "Mem: %lu %lu\n", total, avail);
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
    const char *obj;
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "ip: missing operand\n");
        return 1;
    }
    obj = argv[1];
    if (strcmp(obj, "a") == 0) obj = "addr";
    else if (strcmp(obj, "l") == 0) obj = "link";
    else if (strcmp(obj, "r") == 0) obj = "route";
    else if (strcmp(obj, "n") == 0) obj = "neigh";
    if (strcmp(obj, "neigh") == 0 || strcmp(obj, "neighbor") == 0) {
        char nbuf[16384];
        if (lb_net_table("neigh", nbuf, sizeof(nbuf)) != 0) return fail_cmd(ctx, "ip");
        if (nbuf[0]) lb_puts_fd(ctx->fd_out, nbuf);
        return 0;
    }
    if (strcmp(obj, "rule") == 0) {
        lb_puts_fd(ctx->fd_out, "0: from all lookup local\n");
        lb_puts_fd(ctx->fd_out, "32766: from all lookup main\n");
        lb_puts_fd(ctx->fd_out, "32767: from all lookup default\n");
        return 0;
    }
    if (strcmp(obj, "link") == 0) {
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
    if (strcmp(obj, "addr") == 0 || strcmp(obj, "address") == 0) {
        if (argc >= 5 && (strcmp(argv[2], "add") == 0 || strcmp(argv[2], "del") == 0 || strcmp(argv[2], "delete") == 0)) {
            const char *dev = argv[argc - 1];
            int i;
            for (i = 3; i < argc - 1; i++) {
                if (strcmp(argv[i], "dev") == 0 && i + 1 < argc) {
                    dev = argv[i + 1];
                    break;
                }
            }
            if (strcmp(argv[2], "add") == 0) {
                if (lb_ip_addr_add(dev, argv[3]) != 0) return fail_cmd(ctx, "ip");
            } else if (lb_ip_addr_del(dev, argv[3]) != 0) {
                return fail_cmd(ctx, "ip");
            }
            return 0;
        }
        if (argc >= 4 && strcmp(argv[2], "flush") == 0) {
            const char *dev = argv[argc - 1];
            int i;
            for (i = 3; i < argc; i++) {
                if (strcmp(argv[i], "dev") == 0 && i + 1 < argc) {
                    dev = argv[i + 1];
                    break;
                }
            }
            if (lb_ip_addr_del(dev, NULL) != 0) return fail_cmd(ctx, "ip");
            return 0;
        }
        if (lb_ifconfig_list(buf, sizeof(buf)) != 0) return fail_cmd(ctx, "ip");
        return lb_puts_fd(ctx->fd_out, buf) == 0 ? 0 : 1;
    }
    if (strcmp(obj, "route") == 0) {
        if (argc >= 4 && (strcmp(argv[2], "add") == 0 || strcmp(argv[2], "del") == 0 || strcmp(argv[2], "delete") == 0)) {
            const char *dest = argv[3];
            const char *gw = "";
            const char *dev = "";
            int i;
            for (i = 4; i < argc; i++) {
                if ((strcmp(argv[i], "via") == 0 || strcmp(argv[i], "gw") == 0) && i + 1 < argc) gw = argv[++i];
                else if (strcmp(argv[i], "dev") == 0 && i + 1 < argc) dev = argv[++i];
            }
            if (strcmp(argv[2], "add") == 0) {
                if (lb_route_add(dest, gw, dev) != 0) return fail_cmd(ctx, "ip");
            } else if (lb_route_del(dest, gw, dev) != 0) {
                return fail_cmd(ctx, "ip");
            }
            return 0;
        }
        if (argc >= 3 && strcmp(argv[2], "flush") == 0) {
            /* Best-effort: delete default route if present. */
            lb_route_del("default", "", "");
            return 0;
        }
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
