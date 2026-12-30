#define _GNU_SOURCE
#include "lb_pal.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

extern char **environ;

struct lb_dir {
    DIR *d;
};

struct lb_thread {
    pthread_t th;
    lb_thread_fn fn;
    void *arg;
};

static pthread_mutex_t spawn_mu = PTHREAD_MUTEX_INITIALIZER;
static _Thread_local char errbuf[128];
static _Thread_local int spawn_missing;

static void set_err(const char *msg) {
    snprintf(errbuf, sizeof(errbuf), "%s", msg ? msg : "error");
}

const char *lb_last_error(void) {
    if (!errbuf[0]) return strerror(errno);
    return errbuf;
}

void lb_pal_init(void) {}

void lb_pal_set_binary_stdio(void) {}

int lb_open(const char *path, int flags, int mode) {
    int of = 0;
    int acc = flags & 3;
    if (acc == LB_O_WRONLY) of |= O_WRONLY;
    else if (acc == LB_O_RDWR) of |= O_RDWR;
    else of |= O_RDONLY;
    if (flags & LB_O_CREAT) of |= O_CREAT;
    if (flags & LB_O_TRUNC) of |= O_TRUNC;
    if (flags & LB_O_APPEND) of |= O_APPEND;
#ifdef O_NOFOLLOW
    if (flags & LB_O_NOFOLLOW) of |= O_NOFOLLOW;
#endif
#ifdef O_CLOEXEC
    of |= O_CLOEXEC;
#endif
    {
        int fd = open(path, of, mode ? mode : 0666);
        if (fd < 0) set_err(strerror(errno));
        return fd;
    }
}

int lb_read(int fd, void *buf, size_t n) {
    ssize_t r;
    do {
        r = read(fd, buf, n);
    } while (r < 0 && errno == EINTR);
    if (r < 0) set_err(strerror(errno));
    return (int)r;
}

int lb_write(int fd, const void *buf, size_t n) {
    ssize_t w;
    do {
        w = write(fd, buf, n);
    } while (w < 0 && errno == EINTR);
    if (w < 0) set_err(strerror(errno));
    return (int)w;
}

int lb_close(int fd) {
    if (fd < 0) return 0;
    return close(fd);
}

int lb_dup(int fd) {
    int n = fcntl(fd, F_DUPFD_CLOEXEC, 0);
    if (n < 0) set_err(strerror(errno));
    return n;
}

static void fill_stat(const struct stat *st, lb_stat_t *out) {
    out->mode = (unsigned)st->st_mode;
    out->size = (int64_t)st->st_size;
    out->mtime = (int64_t)st->st_mtime;
    out->is_dir = S_ISDIR(st->st_mode);
    out->is_lnk = S_ISLNK(st->st_mode);
    out->is_reg = S_ISREG(st->st_mode);
    out->readonly = (st->st_mode & 0222) == 0;
    out->ino = (int64_t)st->st_ino;
    out->nlink = (int)st->st_nlink;
    out->uid = (int)st->st_uid;
    out->gid = (int)st->st_gid;
    out->dev = (int64_t)st->st_dev;
}

int lb_stat(const char *path, lb_stat_t *st) {
    struct stat sb;
    if (stat(path, &sb) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    fill_stat(&sb, st);
    return 0;
}

int lb_lstat(const char *path, lb_stat_t *st) {
    struct stat sb;
    if (lstat(path, &sb) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    fill_stat(&sb, st);
    return 0;
}

int lb_unlink(const char *path) {
    if (unlink(path) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

int lb_rename(const char *from, const char *to) {
    if (rename(from, to) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

int lb_mkdir(const char *path) {
    if (mkdir(path, 0777) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

int lb_rmdir(const char *path) {
    if (rmdir(path) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

int lb_touch(const char *path) {
    struct stat sb;
    if (stat(path, &sb) != 0) {
        int fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC, 0666);
        if (fd < 0) {
            set_err(strerror(errno));
            return -1;
        }
        close(fd);
        return 0;
    }
    if (utimes(path, NULL) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

lb_dir_t *lb_opendir(const char *path) {
    lb_dir_t *d = calloc(1, sizeof(*d));
    if (!d) return NULL;
    d->d = opendir(path);
    if (!d->d) {
        set_err(strerror(errno));
        free(d);
        return NULL;
    }
    return d;
}

int lb_readdir(lb_dir_t *dir, lb_dirent_t *ent) {
    struct dirent *de;
    if (!dir || !ent) return -1;
    for (;;) {
        errno = 0;
        de = readdir(dir->d);
        if (!de) return errno ? -1 : 0;
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        snprintf(ent->name, sizeof(ent->name), "%s", de->d_name);
        return 1;
    }
}

int lb_closedir(lb_dir_t *dir) {
    int rc = 0;
    if (!dir) return 0;
    if (dir->d) rc = closedir(dir->d);
    free(dir);
    return rc;
}

int lb_pipe(int fds[2]) {
#ifdef __linux__
    if (pipe2(fds, O_CLOEXEC) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
#else
    if (pipe(fds) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    return 0;
#endif
}

static int has_slash(const char *s) {
    for (; *s; s++)
        if (*s == '/' || *s == '\\') return 1;
    return 0;
}

static int find_exec(const char *name, const char *const *envp, const char *cwd,
                     char *out, size_t n) {
    const char *path = NULL;
    int i;
    if (has_slash(name)) {
        if (name[0] == '/' || (cwd == NULL)) {
            snprintf(out, n, "%s", name);
            return access(out, X_OK) == 0 ? 0 : -1;
        }
        if (snprintf(out, n, "%s/%s", cwd, name) >= (int)n) return -1;
        return access(out, X_OK) == 0 ? 0 : -1;
    }
    if (envp) {
        for (i = 0; envp[i]; i++) {
            if (strncmp(envp[i], "PATH=", 5) == 0) {
                path = envp[i] + 5;
                break;
            }
        }
    } else {
        path = getenv("PATH");
    }
    if (!path) path = "/usr/bin:/bin";
    {
        const char *p = path;
        while (*p) {
            const char *colon = strchr(p, ':');
            size_t len = colon ? (size_t)(colon - p) : strlen(p);
            if (len == 0) {
                if (snprintf(out, n, "%s/%s", cwd ? cwd : ".", name) < (int)n &&
                    access(out, X_OK) == 0)
                    return 0;
            } else if (len + 1 + strlen(name) + 1 < n) {
                memcpy(out, p, len);
                out[len] = '/';
                strcpy(out + len + 1, name);
                if (access(out, X_OK) == 0) return 0;
            }
            if (!colon) break;
            p = colon + 1;
        }
    }
    return -1;
}

int lb_spawn_not_found(void) { return spawn_missing; }

int lb_spawn(const lb_spawn_opts_t *opts, lb_proc_t *out_proc) {
    char exe[LB_PATH_MAX];
    int in_fd, out_fd, err_fd;
    pid_t pid;
    spawn_missing = 0;
    if (!opts || !opts->argv || !opts->argv[0] || !out_proc) return -1;
    if (find_exec(opts->argv[0], opts->envp, opts->cwd, exe, sizeof(exe)) != 0) {
        spawn_missing = 1;
        set_err("not found");
        return -1;
    }
    in_fd = opts->fd_in >= 0 ? opts->fd_in : opts->inherit_in;
    out_fd = opts->fd_out >= 0 ? opts->fd_out : opts->inherit_out;
    err_fd = opts->fd_err >= 0 ? opts->fd_err : opts->inherit_err;

    pthread_mutex_lock(&spawn_mu);
    pid = fork();
    if (pid == 0) {
        if (opts->new_group || opts->background) setpgid(0, 0);
        if (opts->cwd && chdir(opts->cwd) != 0) _exit(126);
        if (in_fd >= 0 && in_fd != 0) dup2(in_fd, 0);
        if (out_fd >= 0 && out_fd != 1) dup2(out_fd, 1);
        if (err_fd >= 0 && err_fd != 2) dup2(err_fd, 2);
        if (opts->envp)
            execve(exe, (char *const *)opts->argv, (char *const *)opts->envp);
        else
            execve(exe, (char *const *)opts->argv, environ);
        _exit(127);
    }
    pthread_mutex_unlock(&spawn_mu);
    if (pid < 0) {
        set_err(strerror(errno));
        return -1;
    }
    if (opts->new_group || opts->background) setpgid(pid, pid);
    out_proc->handle = (intptr_t)pid;
    out_proc->id = (int)pid;
    return 0;
}

int lb_wait_pid(lb_proc_t *proc, int *status, int nohang) {
    int st = 0;
    pid_t pid;
    if (!proc) return -1;
    do {
        pid = waitpid((pid_t)proc->handle, &st, nohang ? WNOHANG : 0);
    } while (pid < 0 && errno == EINTR);
    if (pid < 0) {
        set_err(strerror(errno));
        return -1;
    }
    if (pid == 0) return 0;
    if (status) {
        if (WIFEXITED(st)) *status = WEXITSTATUS(st);
        else if (WIFSIGNALED(st)) *status = 128 + WTERMSIG(st);
        else if (WIFSTOPPED(st)) *status = 128 + WSTOPSIG(st);
        else *status = 1;
    }
    return 1;
}

int lb_isatty(int fd) { return isatty(fd); }
void lb_sleep_ms(unsigned ms) {
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000u);
    ts.tv_nsec = (long)(ms % 1000u) * 1000000L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

long long lb_now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000L);
}

int lb_getpid(void) { return (int)getpid(); }

int lb_umask(int mask, int set) {
    mode_t prev;
    if (!set) {
        prev = umask(0);
        umask(prev);
        return (int)prev;
    }
    return (int)umask((mode_t)mask);
}

int lb_setpgid(int pid, int pgid) { return setpgid(pid, pgid); }
int lb_tcgetpgrp(int fd) { return (int)tcgetpgrp(fd); }
int lb_tcsetpgrp(int fd, int pgrp) { return tcsetpgrp(fd, (pid_t)pgrp); }
int lb_kill(int pid, int sig) { return kill(pid, sig); }
int lb_kill_group(int pid, int sig) { return kill(-pid, sig); }

int lb_wait(lb_proc_t *proc, int *status) {
    int st = 0;
    pid_t pid;
    if (!proc) return -1;
    do {
        pid = waitpid((pid_t)proc->handle, &st, 0);
    } while (pid < 0 && errno == EINTR);
    if (pid < 0) {
        set_err(strerror(errno));
        return -1;
    }
    if (status) {
        if (WIFEXITED(st)) *status = WEXITSTATUS(st);
        else if (WIFSIGNALED(st)) *status = 128 + WTERMSIG(st);
        else *status = 1;
    }
    return 0;
}

int lb_getcwd(char *buf, size_t n) {
    if (!getcwd(buf, n)) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

char **lb_env_snapshot(void) {
    int n = 0, i;
    char **out;
    if (!environ) {
        out = calloc(1, sizeof(char *));
        return out;
    }
    while (environ[n]) n++;
    out = calloc((size_t)n + 1, sizeof(char *));
    if (!out) return NULL;
    for (i = 0; i < n; i++) {
        out[i] = strdup(environ[i]);
        if (!out[i]) {
            lb_env_free(out);
            return NULL;
        }
    }
    return out;
}

void lb_env_free(char **env) {
    int i;
    if (!env) return;
    for (i = 0; env[i]; i++) free(env[i]);
    free(env);
}

static void *thread_tramp(void *arg) {
    lb_thread_t *t = arg;
    t->fn(t->arg);
    return NULL;
}

int lb_thread_create(lb_thread_t **out, lb_thread_fn fn, void *arg) {
    lb_thread_t *t = calloc(1, sizeof(*t));
    if (!t) return -1;
    t->fn = fn;
    t->arg = arg;
    if (pthread_create(&t->th, NULL, thread_tramp, t) != 0) {
        free(t);
        set_err("thread create failed");
        return -1;
    }
    *out = t;
    return 0;
}

int lb_thread_join(lb_thread_t *thread) {
    if (!thread) return 0;
    pthread_join(thread->th, NULL);
    free(thread);
    return 0;
}

#include <sys/stat.h>
#include <sys/statvfs.h>
#ifdef __linux__
#include <sys/vfs.h>
#endif
#include <sys/types.h>
#include <pwd.h>
#include <grp.h>
#include <sys/sysinfo.h>
#include <sys/utsname.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <netdb.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <time.h>
#include <syslog.h>
#ifdef __linux__
#include <sys/mount.h>
#include <sys/syscall.h>
#include <sys/klog.h>
#include <sys/reboot.h>
#include <linux/loop.h>
#include <linux/rtc.h>
#include <net/route.h>
#endif

int lb_chmod(const char *path, unsigned mode) {
    if (chmod(path, (mode_t)mode) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

int lb_chown(const char *path, int uid, int gid) {
    if (chown(path, (uid_t)uid, (gid_t)gid) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

int lb_lookup_user(const char *name, int *uid, int *gid) {
    struct passwd *pw;
    char *end = NULL;
    long v;
    if (!name) return -1;
    v = strtol(name, &end, 10);
    if (end && !*end) {
        if (uid) *uid = (int)v;
        if (gid) *gid = -1;
        return 0;
    }
    pw = getpwnam(name);
    if (!pw) {
        set_err("unknown user");
        return -1;
    }
    if (uid) *uid = (int)pw->pw_uid;
    if (gid) *gid = (int)pw->pw_gid;
    return 0;
}

int lb_lookup_group(const char *name, int *gid) {
    struct group *gr;
    char *end = NULL;
    long v;
    if (!name) return -1;
    v = strtol(name, &end, 10);
    if (end && !*end) {
        if (gid) *gid = (int)v;
        return 0;
    }
    gr = getgrnam(name);
    if (!gr) {
        set_err("unknown group");
        return -1;
    }
    if (gid) *gid = (int)gr->gr_gid;
    return 0;
}

int lb_link(const char *target, const char *name) {
    if (link(target, name) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

int lb_symlink(const char *target, const char *name) {
    if (symlink(target, name) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

int lb_mknod(const char *path, unsigned mode, unsigned major, unsigned minor) {
    dev_t dev = makedev(major, minor);
    if (mknod(path, (mode_t)mode, dev) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

int lb_chdir_path(const char *path) {
    if (chdir(path) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

int lb_chroot(const char *path) {
    if (chroot(path) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

#ifdef __linux__
int lb_mount(const char *src, const char *dst, const char *fstype, unsigned long flags, const char *data) {
    if (mount(src, dst, fstype && fstype[0] ? fstype : "ext4", flags, data) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

int lb_umount(const char *path) { return lb_umount2(path, 0); }

int lb_umount2(const char *path, int flags) {
    int uflags = 0;
    if (flags & LB_UMOUNT_FORCE) uflags |= MNT_FORCE;
    if (flags & LB_UMOUNT_LAZY) uflags |= MNT_DETACH;
    if (uflags) {
        if (umount2(path, uflags) != 0) {
            set_err(strerror(errno));
            return -1;
        }
    } else if (umount(path) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

int lb_mount_move(const char *from, const char *to) {
    if (mount(from, to, "", MS_MOVE, NULL) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

int lb_pivot_root(const char *new_root, const char *put_old) {
    if (syscall(SYS_pivot_root, new_root, put_old) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}
#else
int lb_mount(const char *src, const char *dst, const char *fstype, unsigned long flags, const char *data) {
    (void)src; (void)dst; (void)fstype; (void)flags; (void)data;
    set_err("not supported");
    return -1;
}
int lb_umount(const char *path) {
    (void)path;
    set_err("not supported");
    return -1;
}
int lb_umount2(const char *path, int flags) {
    (void)path;
    (void)flags;
    set_err("not supported");
    return -1;
}
int lb_mount_move(const char *from, const char *to) {
    (void)from; (void)to;
    set_err("not supported");
    return -1;
}
int lb_pivot_root(const char *new_root, const char *put_old) {
    (void)new_root; (void)put_old;
    set_err("not supported");
    return -1;
}
#endif

int lb_mounts(char *buf, size_t n) {
    FILE *f = fopen("/proc/mounts", "r");
    size_t got;
    if (!f) f = fopen("/etc/mtab", "r");
    if (!f) {
        set_err("cannot list mounts");
        return -1;
    }
    got = fread(buf, 1, n ? n - 1 : 0, f);
    fclose(f);
    buf[got] = 0;
    return 0;
}

int lb_insmod(const char *path, const char *params) {
#ifdef __linux__
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    unsigned char *data = NULL;
    size_t len = 0, cap = 0;
    unsigned char tmp[4096];
    int rc;
    if (fd < 0) {
        set_err(strerror(errno));
        return -1;
    }
    for (;;) {
        ssize_t r = read(fd, tmp, sizeof(tmp));
        if (r < 0) {
            close(fd);
            free(data);
            set_err(strerror(errno));
            return -1;
        }
        if (r == 0) break;
        if (len + (size_t)r > cap) {
            size_t nc = cap ? cap * 2 : 8192;
            unsigned char *nd;
            while (nc < len + (size_t)r) nc *= 2;
            nd = realloc(data, nc);
            if (!nd) {
                close(fd);
                free(data);
                set_err("out of memory");
                return -1;
            }
            data = nd;
            cap = nc;
        }
        memcpy(data + len, tmp, (size_t)r);
        len += (size_t)r;
    }
    close(fd);
    rc = (int)syscall(SYS_init_module, data, len, params ? params : "");
    free(data);
    if (rc != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
#else
    (void)path; (void)params;
    set_err("not supported");
    return -1;
#endif
}

int lb_rmmod(const char *name) {
#ifdef __linux__
    if (syscall(SYS_delete_module, name, 0) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
#else
    (void)name;
    set_err("not supported");
    return -1;
#endif
}

int lb_losetup(const char *dev, const char *file, int attach) {
#ifdef __linux__
    int lfd, ffd;
    if (!attach) {
        lfd = open(dev, O_RDONLY | O_CLOEXEC);
        if (lfd < 0) {
            set_err(strerror(errno));
            return -1;
        }
        if (ioctl(lfd, LOOP_CLR_FD, 0) != 0) {
            close(lfd);
            set_err(strerror(errno));
            return -1;
        }
        close(lfd);
        return 0;
    }
    lfd = open(dev, O_RDWR | O_CLOEXEC);
    ffd = open(file, O_RDWR | O_CLOEXEC);
    if (lfd < 0 || ffd < 0) {
        if (lfd >= 0) close(lfd);
        if (ffd >= 0) close(ffd);
        set_err(strerror(errno));
        return -1;
    }
    if (ioctl(lfd, LOOP_SET_FD, ffd) != 0) {
        close(lfd);
        close(ffd);
        set_err(strerror(errno));
        return -1;
    }
    close(lfd);
    close(ffd);
    return 0;
#else
    (void)dev; (void)file; (void)attach;
    set_err("not supported");
    return -1;
#endif
}

int lb_losetup_list(char *buf, size_t n) {
    DIR *d = opendir("/sys/block");
    struct dirent *de;
    size_t used = 0;
    if (!buf || n == 0) return -1;
    buf[0] = 0;
    if (!d) {
        set_err("cannot list loop devices");
        return -1;
    }
    while ((de = readdir(d)) != NULL) {
        char path[512];
        char back[512];
        FILE *f;
        size_t len;
        if (strncmp(de->d_name, "loop", 4) != 0) continue;
        if (snprintf(path, sizeof(path), "/sys/block/%s/loop/backing_file", de->d_name) >= (int)sizeof(path))
            continue;
        f = fopen(path, "r");
        if (!f) continue;
        if (!fgets(back, sizeof(back), f)) {
            fclose(f);
            continue;
        }
        fclose(f);
        len = strlen(back);
        if (len && back[len - 1] == '\n') back[len - 1] = 0;
        if (used + strlen(de->d_name) + strlen(back) + 16 >= n) break;
        used += (size_t)snprintf(buf + used, n - used, "/dev/%s: %s\n", de->d_name, back);
    }
    closedir(d);
    return 0;
}

int lb_sync(void) {
    sync();
    return 0;
}

int lb_reboot(int action) {
#ifdef __linux__
    int cmd = RB_AUTOBOOT;
    if (action == 1) cmd = RB_POWER_OFF;
    else if (action == 2) cmd = RB_HALT_SYSTEM;
    sync();
    if (reboot(cmd) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
#else
    (void)action;
    set_err("not supported");
    return -1;
#endif
}

int lb_dmesg(char *buf, size_t n) {
#ifdef __linux__
    int r = klogctl(3, buf, (int)n - 1);
    if (r < 0) {
        set_err(strerror(errno));
        return -1;
    }
    buf[r] = 0;
    return r;
#else
    (void)buf; (void)n;
    set_err("not supported");
    return -1;
#endif
}

int lb_ps_list(lb_ps_t **out, int *count) {
    DIR *d = opendir("/proc");
    struct dirent *de;
    lb_ps_t *list = NULL;
    int n = 0, cap = 0;
    if (!d) {
        set_err("cannot list processes");
        return -1;
    }
    while ((de = readdir(d)) != NULL) {
        char path[64];
        char line[256];
        FILE *f;
        int pid, ppid = 0;
        char name[64];
        char *p;
        if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
        pid = atoi(de->d_name);
        snprintf(path, sizeof(path), "/proc/%d/stat", pid);
        f = fopen(path, "r");
        if (!f) continue;
        if (!fgets(line, sizeof(line), f)) {
            fclose(f);
            continue;
        }
        fclose(f);
        name[0] = 0;
        p = strchr(line, '(');
        if (p) {
            char *e = strrchr(line, ')');
            if (e && e > p) {
                size_t ln = (size_t)(e - p - 1);
                if (ln >= sizeof(name)) ln = sizeof(name) - 1;
                memcpy(name, p + 1, ln);
                name[ln] = 0;
                if (e[1] && e[2]) {
                    char state;
                    sscanf(e + 2, "%c %d", &state, &ppid);
                }
            }
        }
        if (n == cap) {
            int nc = cap ? cap * 2 : 32;
            lb_ps_t *nl = realloc(list, (size_t)nc * sizeof(lb_ps_t));
            if (!nl) {
                free(list);
                closedir(d);
                return -1;
            }
            list = nl;
            cap = nc;
        }
        list[n].pid = pid;
        list[n].ppid = ppid;
        snprintf(list[n].name, sizeof(list[n].name), "%s", name);
        n++;
    }
    closedir(d);
    *out = list;
    *count = n;
    return 0;
}

void lb_ps_free(lb_ps_t *list) { free(list); }

int lb_hostname(char *buf, size_t n, const char *set) {
    if (set) {
        if (sethostname(set, strlen(set)) != 0) {
            set_err(strerror(errno));
            return -1;
        }
        return 0;
    }
    if (gethostname(buf, n) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    buf[n - 1] = 0;
    return 0;
}

int lb_meminfo(unsigned long *total_kb, unsigned long *avail_kb) {
    FILE *f = fopen("/proc/meminfo", "r");
    char line[128];
    unsigned long total = 0, avail = 0, freem = 0;
    if (!f) {
        struct sysinfo si;
        if (sysinfo(&si) != 0) {
            set_err(strerror(errno));
            return -1;
        }
        if (total_kb) *total_kb = (unsigned long)(si.totalram * si.mem_unit / 1024);
        if (avail_kb) *avail_kb = (unsigned long)(si.freeram * si.mem_unit / 1024);
        return 0;
    }
    while (fgets(line, sizeof(line), f)) {
        unsigned long v = 0;
        if (sscanf(line, "MemTotal: %lu", &v) == 1) total = v;
        else if (sscanf(line, "MemAvailable: %lu", &v) == 1) avail = v;
        else if (sscanf(line, "MemFree: %lu", &v) == 1) freem = v;
    }
    fclose(f);
    if (!avail) avail = freem;
    if (total_kb) *total_kb = total;
    if (avail_kb) *avail_kb = avail;
    return 0;
}

int lb_uptime(double *seconds) {
    FILE *f = fopen("/proc/uptime", "r");
    double up = 0;
    if (f) {
        if (fscanf(f, "%lf", &up) != 1) up = 0;
        fclose(f);
        if (seconds) *seconds = up;
        return 0;
    }
    {
        struct sysinfo si;
        if (sysinfo(&si) != 0) {
            set_err(strerror(errno));
            return -1;
        }
        if (seconds) *seconds = (double)si.uptime;
    }
    return 0;
}

int lb_ifconfig_list(char *buf, size_t n) {
    struct ifaddrs *ifa = NULL, *p;
    size_t used = 0;
    if (!buf || n == 0) return -1;
    buf[0] = 0;
    if (getifaddrs(&ifa) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    for (p = ifa; p; p = p->ifa_next) {
        char addr[64] = "";
        char line[256];
        int len;
        if (!p->ifa_name) continue;
        if (p->ifa_addr && p->ifa_addr->sa_family == AF_INET) {
            struct sockaddr_in *in = (struct sockaddr_in *)p->ifa_addr;
            inet_ntop(AF_INET, &in->sin_addr, addr, sizeof(addr));
        }
        len = snprintf(line, sizeof(line), "%s flags=%u%s%s\n", p->ifa_name, (unsigned)p->ifa_flags,
                       addr[0] ? " inet " : "", addr);
        if (used + (size_t)len + 1 >= n) break;
        memcpy(buf + used, line, (size_t)len + 1);
        used += (size_t)len;
    }
    freeifaddrs(ifa);
    return 0;
}

static int if_ioctl_addr(const char *name, const char *addr, int up, int add_only) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct ifreq ifr;
    (void)add_only;
    if (fd < 0) {
        set_err(strerror(errno));
        return -1;
    }
    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", name);
    if (addr && addr[0]) {
        struct sockaddr_in *in = (struct sockaddr_in *)&ifr.ifr_addr;
        in->sin_family = AF_INET;
        char plain[64];
        size_t ai = 0;
        while (addr[ai] && addr[ai] != '/' && ai + 1 < sizeof(plain)) {
            plain[ai] = addr[ai];
            ai++;
        }
        plain[ai] = 0;
        if (inet_pton(AF_INET, plain, &in->sin_addr) != 1) {
            close(fd);
            set_err("invalid address");
            return -1;
        }
        if (ioctl(fd, SIOCSIFADDR, &ifr) != 0) {
            close(fd);
            set_err(strerror(errno));
            return -1;
        }
    }
    if (up >= 0) {
        if (ioctl(fd, SIOCGIFFLAGS, &ifr) != 0) {
            close(fd);
            set_err(strerror(errno));
            return -1;
        }
        if (up) ifr.ifr_flags |= IFF_UP;
        else ifr.ifr_flags &= (short)~IFF_UP;
        if (ioctl(fd, SIOCSIFFLAGS, &ifr) != 0) {
            close(fd);
            set_err(strerror(errno));
            return -1;
        }
    }
    close(fd);
    return 0;
}

int lb_ifconfig_set(const char *name, const char *addr, int up) {
    return if_ioctl_addr(name, addr, up, 0);
}

int lb_ip_addr_add(const char *name, const char *addr) {
    return if_ioctl_addr(name, addr, -1, 1);
}

int lb_ip_addr_del(const char *name, const char *addr) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct ifreq ifr;
    struct sockaddr_in *in;
    char plain[64];
    size_t ai = 0;
    if (fd < 0) {
        set_err(strerror(errno));
        return -1;
    }
    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", name ? name : "");
    in = (struct sockaddr_in *)&ifr.ifr_addr;
    in->sin_family = AF_INET;
    if (addr && addr[0]) {
        while (addr[ai] && addr[ai] != '/' && ai + 1 < sizeof(plain)) {
            plain[ai] = addr[ai];
            ai++;
        }
        plain[ai] = 0;
        if (inet_pton(AF_INET, plain, &in->sin_addr) != 1) {
            close(fd);
            set_err("invalid address");
            return -1;
        }
    } else {
        in->sin_addr.s_addr = 0;
    }
#ifdef SIOCDIFADDR
    if (ioctl(fd, SIOCDIFADDR, &ifr) == 0) {
        close(fd);
        return 0;
    }
#endif
    /* Linux often lacks a reliable SIOCDIFADDR; clear by setting 0.0.0.0. */
    in->sin_addr.s_addr = 0;
    if (ioctl(fd, SIOCSIFADDR, &ifr) != 0) {
        close(fd);
        set_err(strerror(errno));
        return -1;
    }
    close(fd);
    return 0;
}

int lb_ip_route(char *buf, size_t n) {
    FILE *f = fopen("/proc/net/route", "r");
    size_t got;
    if (!f) {
        set_err("cannot read routes");
        return -1;
    }
    got = fread(buf, 1, n ? n - 1 : 0, f);
    fclose(f);
    buf[got] = 0;
    return 0;
}

int lb_dhcp(const char *iface, char *out, size_t n) {
    int fd;
    struct sockaddr_in dst, src;
    unsigned char pkt[548];
    unsigned char reply[548];
    unsigned xid = (unsigned)getpid() ^ 0x12345678u;
    struct timeval tv;
    ssize_t r;
    int yes = 1;
    unsigned offer = 0, mask = 0, router = 0;
    if (!iface || !out || n == 0) return -1;
    out[0] = 0;
    fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        set_err(strerror(errno));
        return -1;
    }
    setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &yes, sizeof(yes));
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
#ifdef SO_BINDTODEVICE
    setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, iface, (socklen_t)strlen(iface));
#endif
    memset(&src, 0, sizeof(src));
    src.sin_family = AF_INET;
    src.sin_port = htons(68);
    src.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (struct sockaddr *)&src, sizeof(src)) != 0) {
        set_err(strerror(errno));
        close(fd);
        return -1;
    }
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 1;
    pkt[1] = 1;
    pkt[2] = 6;
    pkt[4] = (unsigned char)(xid >> 24);
    pkt[5] = (unsigned char)(xid >> 16);
    pkt[6] = (unsigned char)(xid >> 8);
    pkt[7] = (unsigned char)xid;
    pkt[10] = 0x80;
    pkt[236] = 99;
    pkt[237] = 130;
    pkt[238] = 83;
    pkt[239] = 99;
    pkt[240] = 53;
    pkt[241] = 1;
    pkt[242] = 1;
    pkt[243] = 55;
    pkt[244] = 3;
    pkt[245] = 1;
    pkt[246] = 3;
    pkt[247] = 6;
    pkt[248] = 255;
    memset(&dst, 0, sizeof(dst));
    dst.sin_family = AF_INET;
    dst.sin_port = htons(67);
    dst.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    if (sendto(fd, pkt, sizeof(pkt), 0, (struct sockaddr *)&dst, sizeof(dst)) < 0) {
        set_err(strerror(errno));
        close(fd);
        return -1;
    }
    tv.tv_sec = 3;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    r = recv(fd, reply, sizeof(reply), 0);
    if (r < 240) {
        set_err("dhcp offer timeout");
        close(fd);
        return -1;
    }
    memcpy(&offer, reply + 16, 4);
    pkt[242] = 3;
    memcpy(pkt + 12, reply + 16, 4);
    /* requested address and server id */
    {
        int o = 240;
        unsigned char *op = reply + 240;
        int left = (int)r - 240;
        while (left > 0 && op[0] != 255) {
            int ln;
            if (op[0] == 0) {
                op++;
                left--;
                continue;
            }
            if (left < 2) break;
            ln = op[1];
            if (op[0] == 1 && ln >= 4) memcpy(&mask, op + 2, 4);
            if (op[0] == 3 && ln >= 4) memcpy(&router, op + 2, 4);
            op += 2 + ln;
            left -= 2 + ln;
        }
        pkt[o++] = 53;
        pkt[o++] = 1;
        pkt[o++] = 3;
        pkt[o++] = 50;
        pkt[o++] = 4;
        memcpy(pkt + o, &offer, 4);
        o += 4;
        pkt[o++] = 255;
    }
    if (sendto(fd, pkt, sizeof(pkt), 0, (struct sockaddr *)&dst, sizeof(dst)) < 0) {
        set_err(strerror(errno));
        close(fd);
        return -1;
    }
    r = recv(fd, reply, sizeof(reply), 0);
    close(fd);
    if (r < 240) {
        set_err("dhcp ack timeout");
        return -1;
    }
    {
        char ip[32];
        struct in_addr a;
        memcpy(&a.s_addr, reply + 16, 4);
        inet_ntop(AF_INET, &a, ip, sizeof(ip));
        if (lb_ifconfig_set(iface, ip, 1) != 0) return -1;
        snprintf(out, n, "%s %s\n", iface, ip);
    }
    (void)mask;
    (void)router;
    return 0;
}

static unsigned short in_cksum(const void *data, int len) {
    const unsigned short *p = data;
    unsigned sum = 0;
    while (len > 1) {
        sum += *p++;
        len -= 2;
    }
    if (len) sum += *(const unsigned char *)p;
    while (sum >> 16) sum = (sum & 0xffff) + (sum >> 16);
    return (unsigned short)~sum;
}

int lb_ping(const char *host, int count, char *out, size_t n) {
    struct addrinfo hints, *res = NULL;
    int fd, i, ok = 0;
    size_t used = 0;
    if (!out || n == 0) return -1;
    out[0] = 0;
    if (count < 1) count = 1;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res) {
        set_err("unknown host");
        return -1;
    }
    fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_ICMP);
    if (fd < 0) fd = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
    if (fd < 0) {
        freeaddrinfo(res);
        set_err(strerror(errno));
        return -1;
    }
    for (i = 0; i < count; i++) {
        unsigned char pkt[64];
        unsigned char reply[256];
        struct timeval tv;
        long long t0, t1;
        ssize_t r;
        int wrote;
        memset(pkt, 0, sizeof(pkt));
        pkt[0] = 8;
        pkt[6] = (unsigned char)(i >> 8);
        pkt[7] = (unsigned char)i;
        pkt[8] = 'l';
        pkt[9] = 'b';
        *(unsigned short *)(pkt + 2) = 0;
        *(unsigned short *)(pkt + 2) = in_cksum(pkt, (int)sizeof(pkt));
        t0 = lb_now_ms();
        if (sendto(fd, pkt, sizeof(pkt), 0, res->ai_addr, res->ai_addrlen) < 0) {
            set_err(strerror(errno));
            close(fd);
            freeaddrinfo(res);
            return -1;
        }
        tv.tv_sec = 2;
        tv.tv_usec = 0;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        r = recv(fd, reply, sizeof(reply), 0);
        t1 = lb_now_ms();
        if (r > 0) {
            ok++;
            wrote = snprintf(out + used, n - used, "reply from %s time=%lld ms\n", host, (long long)(t1 - t0));
        } else {
            wrote = snprintf(out + used, n - used, "timeout from %s\n", host);
        }
        if (wrote > 0) used += (size_t)wrote;
        if (used + 1 >= n) break;
    }
    close(fd);
    freeaddrinfo(res);
    return ok ? 0 : -1;
}

int lb_self_exe(char *buf, size_t n) {
    ssize_t r = readlink("/proc/self/exe", buf, n ? n - 1 : 0);
    if (r < 0) {
        set_err(strerror(errno));
        return -1;
    }
    buf[r] = 0;
    return 0;
}

int lb_readlink(const char *path, char *buf, size_t n) {
    ssize_t r;
    if (!buf || n == 0) return -1;
    r = readlink(path, buf, n - 1);
    if (r < 0) {
        set_err(strerror(errno));
        return -1;
    }
    buf[r] = 0;
    return 0;
}

int lb_realpath(const char *path, char *buf, size_t n) {
    char tmp[LB_PATH_MAX];
    if (!realpath(path, tmp)) {
        set_err(strerror(errno));
        return -1;
    }
    snprintf(buf, n, "%s", tmp);
    return 0;
}

int lb_fs_usage(const char *path, unsigned long *total_kb, unsigned long *avail_kb) {
    struct statvfs sv;
    if (statvfs(path, &sv) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    if (total_kb) *total_kb = (unsigned long)((sv.f_blocks * sv.f_frsize) / 1024);
    if (avail_kb) *avail_kb = (unsigned long)((sv.f_bavail * sv.f_frsize) / 1024);
    return 0;
}

int lb_identity(int *uid, int *euid, int *gid, int *egid, char *user, size_t n) {
    struct passwd *pw;
    if (uid) *uid = (int)getuid();
    if (euid) *euid = (int)geteuid();
    if (gid) *gid = (int)getgid();
    if (egid) *egid = (int)getegid();
    if (user && n) {
        pw = getpwuid(geteuid());
        if (pw && pw->pw_name) snprintf(user, n, "%s", pw->pw_name);
        else snprintf(user, n, "%d", (int)geteuid());
    }
    return 0;
}

int lb_ttyname(int fd, char *buf, size_t n) {
    char *name = ttyname(fd);
    if (!name) {
        set_err("not a tty");
        return -1;
    }
    snprintf(buf, n, "%s", name);
    return 0;
}

int lb_stty_show(int fd, char *buf, size_t n) {
    struct termios t;
    if (tcgetattr(fd, &t) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    snprintf(buf, n, "iflag=%lx oflag=%lx cflag=%lx lflag=%lx echo=%d\n",
             (unsigned long)t.c_iflag, (unsigned long)t.c_oflag, (unsigned long)t.c_cflag,
             (unsigned long)t.c_lflag, (t.c_lflag & ECHO) ? 1 : 0);
    return 0;
}

int lb_stty_set(int fd, const char *op) {
    struct termios t;
    if (tcgetattr(fd, &t) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    if (strcmp(op, "sane") == 0) {
        t.c_iflag |= ICRNL | IXON;
        t.c_oflag |= OPOST;
        t.c_lflag |= ECHO | ICANON | ISIG | IEXTEN;
    } else if (strcmp(op, "raw") == 0) {
        cfmakeraw(&t);
    } else if (strcmp(op, "-echo") == 0) {
        t.c_lflag &= ~(tcflag_t)ECHO;
    } else if (strcmp(op, "echo") == 0) {
        t.c_lflag |= ECHO;
    } else {
        set_err("unknown stty operand");
        return -1;
    }
    if (tcsetattr(fd, TCSANOW, &t) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

int lb_term_size(int fd, int *rows, int *cols) {
    struct winsize ws;
    if (ioctl(fd, TIOCGWINSZ, &ws) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    if (rows) *rows = ws.ws_row;
    if (cols) *cols = ws.ws_col;
    return 0;
}

int lb_setsid(void) {
    if (setsid() < 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

int lb_ctty_attach(void) {
    int fd = open("/dev/console", O_RDWR | O_CLOEXEC);
    if (fd < 0) fd = open("/dev/tty", O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        set_err(strerror(errno));
        return -1;
    }
    if (fd != 0) {
        dup2(fd, 0);
        close(fd);
    }
    return 0;
}

int lb_groups(char *buf, size_t n) {
    gid_t list[64];
    int count, i;
    size_t used = 0;
    if (!buf || n == 0) return -1;
    buf[0] = 0;
    count = getgroups(63, list + 1);
    if (count < 0) {
        set_err(strerror(errno));
        return -1;
    }
    /* getgroups() lists supplementary groups only; GNU groups also
       includes the effective gid (matters when there are none, e.g. root) */
    list[0] = getegid();
    count++;
    {
        int j, w = 1;
        for (j = 1; j < count; j++) {
            int k, dup = 0;
            for (k = 0; k < w; k++) if (list[k] == list[j]) dup = 1;
            if (!dup) list[w++] = list[j];
        }
        count = w;
    }
    for (i = 0; i < count; i++) {
        struct group *gr = getgrgid(list[i]);
        char item[64];
        if (gr && gr->gr_name) snprintf(item, sizeof(item), "%s", gr->gr_name);
        else snprintf(item, sizeof(item), "%u", (unsigned)list[i]);
        if (used && used + 1 < n) buf[used++] = ' ';
        if (used + strlen(item) + 1 >= n) break;
        memcpy(buf + used, item, strlen(item) + 1);
        used += strlen(item);
    }
    if (used + 1 < n) {
        buf[used++] = '\n';
        buf[used] = 0;
    }
    return 0;
}

int lb_ignore_hup(void) {
    signal(SIGHUP, SIG_IGN);
    return 0;
}

int lb_nice(int inc) {
    errno = 0;
    if (nice(inc) == -1 && errno != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

int lb_lsmod(char *buf, size_t n) {
    FILE *f = fopen("/proc/modules", "r");
    size_t got;
    if (!f) {
        set_err("cannot list modules");
        return -1;
    }
    got = fread(buf, 1, n ? n - 1 : 0, f);
    fclose(f);
    buf[got] = 0;
    return 0;
}

int lb_set_epoch(long long epoch) {
    struct timespec ts;
    ts.tv_sec = (time_t)epoch;
    ts.tv_nsec = 0;
    if (clock_settime(CLOCK_REALTIME, &ts) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

int lb_hwclock(int op, char *buf, size_t n) {
#ifdef __linux__
    int fd = open("/dev/rtc0", O_RDONLY | O_CLOEXEC);
    struct rtc_time rt;
    if (fd < 0) fd = open("/dev/rtc", O_RDONLY | O_CLOEXEC);
    if (op == 1) {
        /* write system time to RTC */
        time_t now = time(NULL);
        struct tm *tm = gmtime(&now);
        if (fd >= 0) close(fd);
        fd = open("/dev/rtc0", O_RDWR | O_CLOEXEC);
        if (fd < 0) fd = open("/dev/rtc", O_RDWR | O_CLOEXEC);
        if (fd < 0 || !tm) {
            if (fd >= 0) close(fd);
            set_err("cannot open rtc");
            return -1;
        }
        memset(&rt, 0, sizeof(rt));
        rt.tm_sec = tm->tm_sec;
        rt.tm_min = tm->tm_min;
        rt.tm_hour = tm->tm_hour;
        rt.tm_mday = tm->tm_mday;
        rt.tm_mon = tm->tm_mon;
        rt.tm_year = tm->tm_year;
        if (ioctl(fd, RTC_SET_TIME, &rt) != 0) {
            close(fd);
            set_err(strerror(errno));
            return -1;
        }
        close(fd);
        return 0;
    }
    if (fd < 0) {
        set_err("cannot open rtc");
        return -1;
    }
    if (ioctl(fd, RTC_RD_TIME, &rt) != 0) {
        close(fd);
        set_err(strerror(errno));
        return -1;
    }
    close(fd);
    if (op == 2) {
        struct tm tm;
        time_t t;
        memset(&tm, 0, sizeof(tm));
        tm.tm_sec = rt.tm_sec;
        tm.tm_min = rt.tm_min;
        tm.tm_hour = rt.tm_hour;
        tm.tm_mday = rt.tm_mday;
        tm.tm_mon = rt.tm_mon;
        tm.tm_year = rt.tm_year;
        t = timegm(&tm);
        return lb_set_epoch((long long)t);
    }
    if (buf && n) {
        snprintf(buf, n, "%04d-%02d-%02d %02d:%02d:%02d\n",
                 rt.tm_year + 1900, rt.tm_mon + 1, rt.tm_mday, rt.tm_hour, rt.tm_min, rt.tm_sec);
    }
    return 0;
#else
    (void)op; (void)buf; (void)n;
    set_err("not supported");
    return -1;
#endif
}

int lb_syslog(const char *msg) {
    syslog(LOG_INFO, "%s", msg ? msg : "");
    return 0;
}

static int route_ioctl(int op, const char *dest, const char *gw, const char *dev) {
#ifdef __linux__
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct rtentry rt;
    struct sockaddr_in *a;
    if (fd < 0) {
        set_err(strerror(errno));
        return -1;
    }
    memset(&rt, 0, sizeof(rt));
    a = (struct sockaddr_in *)&rt.rt_dst;
    a->sin_family = AF_INET;
    if (!dest || strcmp(dest, "default") == 0 || strcmp(dest, "0.0.0.0") == 0) a->sin_addr.s_addr = 0;
    else inet_pton(AF_INET, dest, &a->sin_addr);
    a = (struct sockaddr_in *)&rt.rt_genmask;
    a->sin_family = AF_INET;
    a->sin_addr.s_addr = 0;
    if (gw && gw[0]) {
        a = (struct sockaddr_in *)&rt.rt_gateway;
        a->sin_family = AF_INET;
        inet_pton(AF_INET, gw, &a->sin_addr);
        rt.rt_flags = RTF_UP | RTF_GATEWAY;
    } else {
        rt.rt_flags = RTF_UP;
    }
    if (dev && dev[0]) rt.rt_dev = (char *)dev;
    if (ioctl(fd, op, &rt) != 0) {
        close(fd);
        set_err(strerror(errno));
        return -1;
    }
    close(fd);
    return 0;
#else
    (void)op; (void)dest; (void)gw; (void)dev;
    set_err("not supported");
    return -1;
#endif
}

int lb_route_add(const char *dest, const char *gw, const char *dev) {
#ifdef __linux__
    return route_ioctl(SIOCADDRT, dest, gw, dev);
#else
    (void)dest; (void)gw; (void)dev;
    set_err("not supported");
    return -1;
#endif
}

int lb_route_del(const char *dest, const char *gw, const char *dev) {
#ifdef __linux__
    return route_ioctl(SIOCDELRT, dest, gw, dev);
#else
    (void)dest; (void)gw; (void)dev;
    set_err("not supported");
    return -1;
#endif
}

int lb_http_get(const char *url, char **body, size_t *len) {
    char host[256], path[1024];
    int port = 80;
    const char *p;
    struct addrinfo hints, *res = NULL;
    int fd;
    char req[1400];
    char *data = NULL;
    size_t used = 0, cap = 0;
    char tmp[4096];
    char portbuf[16];
    if (!url || !body || !len) return -1;
    *body = NULL;
    *len = 0;
    if (strncmp(url, "http://", 7) != 0) {
        set_err("unsupported url");
        return -1;
    }
    p = url + 7;
    {
        size_t i = 0;
        while (*p && *p != '/' && *p != ':' && i + 1 < sizeof(host)) host[i++] = *p++;
        host[i] = 0;
        if (*p == ':') {
            port = atoi(p + 1);
            while (*p && *p != '/') p++;
        }
        snprintf(path, sizeof(path), "%s", *p ? p : "/");
    }
    snprintf(portbuf, sizeof(portbuf), "%d", port);
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, portbuf, &hints, &res) != 0 || !res) {
        set_err("unknown host");
        return -1;
    }
    fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0 || connect(fd, res->ai_addr, res->ai_addrlen) != 0) {
        if (fd >= 0) close(fd);
        freeaddrinfo(res);
        set_err("connect failed");
        return -1;
    }
    freeaddrinfo(res);
    snprintf(req, sizeof(req), "GET %s HTTP/1.0\r\nHost: %s\r\nConnection: close\r\n\r\n", path, host);
    if (send(fd, req, strlen(req), 0) < 0) {
        close(fd);
        set_err("send failed");
        return -1;
    }
    for (;;) {
        ssize_t r = recv(fd, tmp, sizeof(tmp), 0);
        char *nd;
        if (r <= 0) break;
        if (used + (size_t)r + 1 > cap) {
            size_t nc = cap ? cap * 2 : 4096;
            while (nc < used + (size_t)r + 1) nc *= 2;
            nd = realloc(data, nc);
            if (!nd) {
                free(data);
                close(fd);
                set_err("out of memory");
                return -1;
            }
            data = nd;
            cap = nc;
        }
        memcpy(data + used, tmp, (size_t)r);
        used += (size_t)r;
    }
    close(fd);
    if (!data) {
        set_err("empty response");
        return -1;
    }
    data[used] = 0;
    {
        char *sep = strstr(data, "\r\n\r\n");
        size_t off = sep ? (size_t)(sep - data) + 4 : 0;
        size_t bl = used > off ? used - off : 0;
        char *out = malloc(bl + 1);
        if (!out) {
            free(data);
            return -1;
        }
        memcpy(out, data + off, bl);
        out[bl] = 0;
        free(data);
        *body = out;
        *len = bl;
    }
    return 0;
}

int lb_tcp_relay(const char *host, int port, int listen_mode, int fd_in, int fd_out) {
    int fd = -1, conn = -1;
    struct addrinfo hints, *res = NULL;
    char portbuf[16];
    snprintf(portbuf, sizeof(portbuf), "%d", port);
    if (listen_mode) {
        struct sockaddr_in addr;
        int yes = 1;
        fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) {
            set_err(strerror(errno));
            return -1;
        }
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons((unsigned short)port);
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(fd, 1) != 0) {
            close(fd);
            set_err(strerror(errno));
            return -1;
        }
        conn = accept(fd, NULL, NULL);
        close(fd);
        if (conn < 0) {
            set_err(strerror(errno));
            return -1;
        }
    } else {
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        if (!host || getaddrinfo(host, portbuf, &hints, &res) != 0 || !res) {
            set_err("unknown host");
            return -1;
        }
        conn = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
        if (conn < 0 || connect(conn, res->ai_addr, res->ai_addrlen) != 0) {
            if (conn >= 0) close(conn);
            freeaddrinfo(res);
            set_err("connect failed");
            return -1;
        }
        freeaddrinfo(res);
    }
    for (;;) {
        fd_set rf;
        char buf[4096];
        int maxfd = conn > fd_in ? conn : fd_in;
        struct timeval tv;
        int rc;
        FD_ZERO(&rf);
        FD_SET(conn, &rf);
        if (fd_in >= 0) FD_SET(fd_in, &rf);
        tv.tv_sec = 30;
        tv.tv_usec = 0;
        rc = select(maxfd + 1, &rf, NULL, NULL, &tv);
        if (rc <= 0) break;
        if (FD_ISSET(conn, &rf)) {
            ssize_t r = recv(conn, buf, sizeof(buf), 0);
            if (r <= 0) break;
            if (fd_out >= 0) lb_write(fd_out, buf, (size_t)r);
        }
        if (fd_in >= 0 && FD_ISSET(fd_in, &rf)) {
            int r = lb_read(fd_in, buf, sizeof(buf));
            if (r <= 0) break;
            if (send(conn, buf, (size_t)r, 0) < 0) break;
        }
    }
    close(conn);
    return 0;
}

int lb_mkfifo(const char *path, unsigned mode) {
    if (mkfifo(path, mode ? mode : 0666) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

int lb_truncate(const char *path, long long size) {
    if (truncate(path, (off_t)size) != 0) {
        int fd;
        off_t cur;
        if (errno != ENOENT) {
            set_err(strerror(errno));
            return -1;
        }
        fd = open(path, O_RDWR | O_CREAT, 0666);
        if (fd < 0) {
            set_err(strerror(errno));
            return -1;
        }
        if (ftruncate(fd, (off_t)size) != 0) {
            set_err(strerror(errno));
            close(fd);
            return -1;
        }
        cur = lseek(fd, 0, SEEK_END);
        (void)cur;
        close(fd);
    }
    return 0;
}

int lb_fsync_path(const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        set_err(strerror(errno));
        return -1;
    }
    if (fsync(fd) != 0) {
        set_err(strerror(errno));
        close(fd);
        return -1;
    }
    close(fd);
    return 0;
}

int lb_nproc(void) {
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    if (n < 1) return 1;
    return (int)n;
}

int lb_hostid(char *buf, size_t n) {
    char host[256];
    unsigned long id = 0;
    size_t i;
    if (gethostname(host, sizeof(host)) != 0) snprintf(host, sizeof(host), "host");
    host[sizeof(host) - 1] = 0;
    for (i = 0; host[i]; i++) id = id * 33u + (unsigned char)host[i];
    snprintf(buf, n, "%08lx", id & 0xffffffffUL);
    return 0;
}

int lb_arch(char *buf, size_t n) {
    struct utsname u;
    if (uname(&u) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    snprintf(buf, n, "%s", u.machine);
    return 0;
}

void lb_sleep_us(unsigned us) {
    struct timespec ts;
    ts.tv_sec = (time_t)(us / 1000000u);
    ts.tv_nsec = (long)(us % 1000000u) * 1000L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

int lb_fallocate(const char *path, long long size) {
    int fd = open(path, O_RDWR | O_CREAT, 0666);
    if (fd < 0) {
        set_err(strerror(errno));
        return -1;
    }
    if (ftruncate(fd, (off_t)size) != 0) {
        set_err(strerror(errno));
        close(fd);
        return -1;
    }
    close(fd);
    return 0;
}

static struct termios term_saved;
static int term_saved_fd = -1;
static int term_have_saved;

int lb_term_save(int fd) {
    if (!isatty(fd)) return 0;
    if (tcgetattr(fd, &term_saved) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    term_saved_fd = fd;
    term_have_saved = 1;
    return 0;
}

int lb_term_raw(int fd) {
    struct termios t;
    if (!isatty(fd)) return 0;
    if (tcgetattr(fd, &t) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    cfmakeraw(&t);
    t.c_cc[VMIN] = 1;
    t.c_cc[VTIME] = 0;
    if (tcsetattr(fd, TCSANOW, &t) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

int lb_term_restore(int fd) {
    if (!term_have_saved) return 0;
    if (!isatty(fd) && fd != term_saved_fd) return 0;
    if (tcsetattr(term_saved_fd >= 0 ? term_saved_fd : fd, TCSANOW, &term_saved) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    term_have_saved = 0;
    return 0;
}

#include <sched.h>
#include <sys/resource.h>
#if defined(__linux__)
#include <sys/syscall.h>
#include <utmp.h>
#endif

int lb_procinfo_list(lb_procinfo_t **out, int *count) {
    lb_procinfo_t *list = NULL;
    int n = 0, cap = 0;
#if defined(__linux__)
    DIR *d = opendir("/proc");
    struct dirent *de;
    if (!d) {
        set_err("cannot list processes");
        return -1;
    }
    while ((de = readdir(d)) != NULL) {
        char path[64];
        char line[512];
        FILE *f;
        lb_procinfo_t info;
        char *p, *e;
        if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
        memset(&info, 0, sizeof(info));
        info.pid = atoi(de->d_name);
        snprintf(path, sizeof(path), "/proc/%d/stat", info.pid);
        f = fopen(path, "r");
        if (!f) continue;
        if (!fgets(line, sizeof(line), f)) {
            fclose(f);
            continue;
        }
        fclose(f);
        p = strchr(line, '(');
        e = strrchr(line, ')');
        if (p && e && e > p) {
            size_t ln = (size_t)(e - p - 1);
            unsigned long utime = 0, stime = 0, vsize = 0;
            long rss = 0;
            int field = 3;
            char *tok;
            if (ln >= sizeof(info.name)) ln = sizeof(info.name) - 1;
            memcpy(info.name, p + 1, ln);
            info.name[ln] = 0;
            tok = e + 2;
            while (*tok && field <= 24) {
                char *next;
                while (*tok == ' ') tok++;
                next = tok;
                while (*next && *next != ' ') next++;
                if (field == 3) info.state = *tok;
                else if (field == 4) info.ppid = atoi(tok);
                else if (field == 14) utime = strtoul(tok, NULL, 10);
                else if (field == 15) stime = strtoul(tok, NULL, 10);
                else if (field == 23) vsize = strtoul(tok, NULL, 10);
                else if (field == 24) rss = strtol(tok, NULL, 10);
                field++;
                tok = next;
            }
            info.cpu_ticks = utime + stime;
            info.vsz_kb = vsize / 1024;
            info.rss_kb = rss > 0 ? (unsigned long)rss * 4 : 0;
        }
        snprintf(path, sizeof(path), "/proc/%d/status", info.pid);
        f = fopen(path, "r");
        if (f) {
            while (fgets(line, sizeof(line), f)) {
                if (strncmp(line, "Uid:", 4) == 0) {
                    info.uid = atoi(line + 4);
                    break;
                }
            }
            fclose(f);
        }
        if (n == cap) {
            int nc = cap ? cap * 2 : 32;
            lb_procinfo_t *nl = realloc(list, (size_t)nc * sizeof(*list));
            if (!nl) {
                free(list);
                closedir(d);
                return -1;
            }
            list = nl;
            cap = nc;
        }
        list[n++] = info;
    }
    closedir(d);
#else
    lb_ps_t *ps = NULL;
    int i, pn = 0;
    if (lb_ps_list(&ps, &pn) != 0) return -1;
    if (pn) list = calloc((size_t)pn, sizeof(*list));
    for (i = 0; i < pn; i++) {
        list[i].pid = ps[i].pid;
        list[i].ppid = ps[i].ppid;
        snprintf(list[i].name, sizeof(list[i].name), "%s", ps[i].name);
    }
    n = pn;
    lb_ps_free(ps);
#endif
    *out = list;
    *count = n;
    return 0;
}

void lb_procinfo_free(lb_procinfo_t *list) { free(list); }

int lb_pid_exists(int pid) {
    if (pid <= 0) return 0;
    return kill(pid, 0) == 0 || errno == EPERM;
}

static char *read_all_file(const char *path) {
    FILE *f = fopen(path, "r");
    char *buf;
    size_t n = 0, cap = 0;
    int c;
    if (!f) {
        set_err(strerror(errno));
        return NULL;
    }
    buf = malloc(4096);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    cap = 4096;
    while ((c = fgetc(f)) != EOF) {
        if (n + 2 > cap) {
            char *nb;
            if (cap > (size_t)-1 / 2) {
                free(buf);
                fclose(f);
                return NULL;
            }
            cap *= 2;
            nb = realloc(buf, cap);
            if (!nb) {
                free(buf);
                fclose(f);
                return NULL;
            }
            buf = nb;
        }
        buf[n++] = (char)c;
    }
    fclose(f);
    buf[n] = 0;
    return buf;
}

int lb_proc_cwd(int pid, char **out) {
    char path[64];
    char buf[LB_PATH_MAX];
    ssize_t r;
    if (!out) return -1;
    snprintf(path, sizeof(path), "/proc/%d/cwd", pid);
    r = readlink(path, buf, sizeof(buf) - 1);
    if (r < 0) {
        set_err(strerror(errno));
        return -1;
    }
    buf[r] = 0;
    *out = malloc((size_t)r + 1);
    if (!*out) return -1;
    memcpy(*out, buf, (size_t)r + 1);
    return 0;
}

int lb_proc_maps(int pid, char **out) {
    char path[64];
    if (!out) return -1;
    snprintf(path, sizeof(path), "/proc/%d/maps", pid);
    *out = read_all_file(path);
    return *out ? 0 : -1;
}

static void text_add(char **buf, size_t *len, size_t *cap, const char *s) {
    size_t n = strlen(s);
    if (*len + n + 1 > *cap) {
        size_t nc = *cap ? *cap * 2 : 4096;
        char *nb;
        while (nc < *len + n + 1) nc *= 2;
        nb = realloc(*buf, nc);
        if (!nb) return;
        *buf = nb;
        *cap = nc;
    }
    memcpy(*buf + *len, s, n + 1);
    *len += n;
}

static void append_pid_fds(int pid, char **buf, size_t *len, size_t *cap) {
    char dir[64];
    DIR *d;
    struct dirent *de;
    snprintf(dir, sizeof(dir), "/proc/%d/fd", pid);
    d = opendir(dir);
    if (!d) return;
    while ((de = readdir(d)) != NULL) {
        char link[LB_PATH_MAX];
        char target[LB_PATH_MAX];
        char line[LB_PATH_MAX + LB_PATH_MAX];
        ssize_t r;
        if (de->d_name[0] == '.') continue;
        snprintf(link, sizeof(link), "/proc/%d/fd/%s", pid, de->d_name);
        r = readlink(link, target, sizeof(target) - 1);
        if (r < 0) continue;
        target[r] = 0;
        snprintf(line, sizeof(line), "%d %s %s\n", pid, de->d_name, target);
        text_add(buf, len, cap, line);
    }
    closedir(d);
}

int lb_proc_fds(int pid, char **out) {
    char *buf = NULL;
    size_t len = 0, cap = 0;
    if (!out) return -1;
    if (pid >= 0) {
        char dir[64];
        DIR *d;
        snprintf(dir, sizeof(dir), "/proc/%d/fd", pid);
        d = opendir(dir);
        if (!d) {
            set_err(strerror(errno));
            return -1;
        }
        closedir(d);
        append_pid_fds(pid, &buf, &len, &cap);
    } else {
        lb_ps_t *list = NULL;
        int n = 0, i;
        if (lb_ps_list(&list, &n) != 0) return -1;
        for (i = 0; i < n; i++) append_pid_fds(list[i].pid, &buf, &len, &cap);
        lb_ps_free(list);
    }
    if (!buf) {
        buf = malloc(1);
        if (!buf) return -1;
        buf[0] = 0;
    }
    *out = buf;
    return 0;
}

static int same_file(const char *a, const char *b) {
    struct stat sa, sb;
    if (stat(a, &sa) != 0 || stat(b, &sb) != 0) return 0;
    return sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino;
}

static int pid_uses_path(int pid, const char *path) {
    char cwd[64];
    char target[LB_PATH_MAX];
    char dir[64];
    DIR *d;
    struct dirent *de;
    ssize_t r;
    snprintf(cwd, sizeof(cwd), "/proc/%d/cwd", pid);
    r = readlink(cwd, target, sizeof(target) - 1);
    if (r >= 0) {
        target[r] = 0;
        if (same_file(target, path) || strcmp(target, path) == 0) return 1;
    }
    snprintf(cwd, sizeof(cwd), "/proc/%d/exe", pid);
    r = readlink(cwd, target, sizeof(target) - 1);
    if (r >= 0) {
        target[r] = 0;
        if (same_file(target, path)) return 1;
    }
    snprintf(dir, sizeof(dir), "/proc/%d/fd", pid);
    d = opendir(dir);
    if (!d) return 0;
    while ((de = readdir(d)) != NULL) {
        char link[LB_PATH_MAX];
        if (de->d_name[0] == '.') continue;
        snprintf(link, sizeof(link), "/proc/%d/fd/%s", pid, de->d_name);
        if (same_file(link, path)) {
            closedir(d);
            return 1;
        }
        r = readlink(link, target, sizeof(target) - 1);
        if (r >= 0) {
            target[r] = 0;
            if (strcmp(target, path) == 0) {
                closedir(d);
                return 1;
            }
        }
    }
    closedir(d);
    return 0;
}

int lb_fuser_path(const char *path, int *pids, int cap, int *count) {
    lb_ps_t *list = NULL;
    int n = 0, i, found = 0;
    struct stat st;
    if (!path || !count) return -1;
    if (stat(path, &st) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    if (lb_ps_list(&list, &n) != 0) return -1;
    for (i = 0; i < n; i++) {
        if (!pid_uses_path(list[i].pid, path)) continue;
        if (pids && found < cap) pids[found] = list[i].pid;
        found++;
    }
    lb_ps_free(list);
    *count = found;
    return 0;
}

int lb_renice(int pid, int value) {
    if (setpriority(PRIO_PROCESS, (id_t)pid, value) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

int lb_taskset(int pid, int set, unsigned long *mask) {
#if defined(__linux__)
    cpu_set_t setv;
    unsigned long value = 0;
    int i;
    if (!mask) return -1;
    if (set) {
        CPU_ZERO(&setv);
        for (i = 0; i < (int)(sizeof(unsigned long) * 8); i++) {
            if (*mask & (1UL << i)) CPU_SET(i, &setv);
        }
        if (sched_setaffinity(pid, sizeof(setv), &setv) != 0) {
            set_err(strerror(errno));
            return -1;
        }
        return 0;
    }
    CPU_ZERO(&setv);
    if (sched_getaffinity(pid, sizeof(setv), &setv) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    for (i = 0; i < (int)(sizeof(unsigned long) * 8); i++) {
        if (CPU_ISSET(i, &setv)) value |= 1UL << i;
    }
    *mask = value;
    return 0;
#else
    (void)pid; (void)set; (void)mask;
    set_err("not supported");
    return -1;
#endif
}

int lb_ionice(int pid, int *cls, int *prio) {
#if defined(__linux__) && defined(SYS_ioprio_get)
    int v = (int)syscall(SYS_ioprio_get, 1, pid);
    if (v < 0) {
        set_err(strerror(errno));
        return -1;
    }
    if (cls) *cls = v >> 13;
    if (prio) *prio = v & 0xff;
    return 0;
#else
    (void)pid; (void)cls; (void)prio;
    set_err("not supported");
    return -1;
#endif
}

int lb_chrt(int pid, int *policy, int *prio) {
    struct sched_param sp;
    int pol = sched_getscheduler(pid);
    if (pol < 0) {
        set_err(strerror(errno));
        return -1;
    }
    if (sched_getparam(pid, &sp) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    if (policy) *policy = pol;
    if (prio) *prio = sp.sched_priority;
    return 0;
}

static void sysctl_path(const char *name, char *path, size_t n) {
    size_t i, used = 0;
    const char *prefix = "/proc/sys/";
    snprintf(path, n, "%s", prefix);
    used = strlen(path);
    for (i = 0; name[i] && used + 1 < n; i++) {
        char c = name[i] == '.' ? '/' : name[i];
        path[used++] = c;
    }
    path[used] = 0;
}

int lb_sysctl_get(const char *name, char *buf, size_t n) {
    char path[LB_PATH_MAX];
    FILE *f;
    size_t r;
    if (!name || !buf || n == 0) return -1;
    sysctl_path(name, path, sizeof(path));
    f = fopen(path, "r");
    if (!f) {
        set_err(strerror(errno));
        return -1;
    }
    r = fread(buf, 1, n - 1, f);
    fclose(f);
    buf[r] = 0;
    while (r && (buf[r - 1] == '\n' || buf[r - 1] == '\r')) buf[--r] = 0;
    return 0;
}

int lb_sysctl_set(const char *name, const char *value) {
    char path[LB_PATH_MAX];
    FILE *f;
    if (!name || !value) return -1;
    sysctl_path(name, path, sizeof(path));
    f = fopen(path, "w");
    if (!f) {
        set_err(strerror(errno));
        return -1;
    }
    fputs(value, f);
    fclose(f);
    return 0;
}

static void sysctl_walk(const char *dir, const char *prefix, char *buf, size_t n, size_t *used) {
    DIR *d = opendir(dir);
    struct dirent *de;
    if (!d) return;
    while ((de = readdir(d)) != NULL) {
        char child[LB_PATH_MAX];
        char key[LB_PATH_MAX];
        struct stat st;
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        snprintf(child, sizeof(child), "%s/%s", dir, de->d_name);
        if (prefix[0]) snprintf(key, sizeof(key), "%s.%s", prefix, de->d_name);
        else snprintf(key, sizeof(key), "%s", de->d_name);
        if (stat(child, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) sysctl_walk(child, key, buf, n, used);
        else if (S_ISREG(st.st_mode) && *used + 1 < n) {
            char val[256];
            int wrote;
            if (lb_sysctl_get(key, val, sizeof(val)) != 0) continue;
            wrote = snprintf(buf + *used, n - *used, "%s = %s\n", key, val);
            if (wrote > 0) *used += (size_t)wrote;
            if (*used >= n) *used = n - 1;
        }
    }
    closedir(d);
}

int lb_sysctl_list(char *buf, size_t n) {
    size_t used = 0;
    if (!buf || n == 0) return -1;
    buf[0] = 0;
    sysctl_walk("/proc/sys", "", buf, n, &used);
    return 0;
}

int lb_loadavg(double *a, double *b, double *c) {
    FILE *f = fopen("/proc/loadavg", "r");
    double x = 0, y = 0, z = 0;
    if (!f) {
        set_err(strerror(errno));
        return -1;
    }
    if (fscanf(f, "%lf %lf %lf", &x, &y, &z) != 3) {
        fclose(f);
        set_err("loadavg failed");
        return -1;
    }
    fclose(f);
    if (a) *a = x;
    if (b) *b = y;
    if (c) *c = z;
    return 0;
}

int lb_cpu_stat(unsigned long *user, unsigned long *nicev, unsigned long *sys, unsigned long *idle) {
    FILE *f = fopen("/proc/stat", "r");
    unsigned long u = 0, ni = 0, s = 0, id = 0;
    if (!f) {
        set_err(strerror(errno));
        return -1;
    }
    if (fscanf(f, "cpu %lu %lu %lu %lu", &u, &ni, &s, &id) != 4) {
        fclose(f);
        set_err("cpu stat failed");
        return -1;
    }
    fclose(f);
    if (user) *user = u;
    if (nicev) *nicev = ni;
    if (sys) *sys = s;
    if (idle) *idle = id;
    return 0;
}

int lb_diskstats(char *buf, size_t n) {
    FILE *f;
    size_t used = 0;
    char line[256];
    if (!buf || n == 0) return -1;
    buf[0] = 0;
    f = fopen("/proc/diskstats", "r");
    if (!f) {
        set_err(strerror(errno));
        return -1;
    }
    while (fgets(line, sizeof(line), f)) {
        size_t ln = strlen(line);
        if (used + ln + 1 >= n) break;
        memcpy(buf + used, line, ln + 1);
        used += ln;
    }
    fclose(f);
    return 0;
}

int lb_who_list(char *buf, size_t n) {
    size_t used = 0;
    int any = 0;
    if (!buf || n == 0) return -1;
    buf[0] = 0;
#if defined(__linux__)
    {
        struct utmp *u;
        setutent();
        while ((u = getutent()) != NULL) {
            char line[160];
            int wrote;
            if (u->ut_type != USER_PROCESS) continue;
            wrote = snprintf(line, sizeof(line), "%s %s\n", u->ut_user, u->ut_line);
            if (wrote > 0 && used + (size_t)wrote + 1 < n) {
                memcpy(buf + used, line, (size_t)wrote + 1);
                used += (size_t)wrote;
                any = 1;
            }
        }
        endutent();
    }
#endif
    if (!any) {
        char user[128];
        if (lb_identity(NULL, NULL, NULL, NULL, user, sizeof(user)) != 0)
            snprintf(user, sizeof(user), "user");
        snprintf(buf, n, "%s\n", user);
    }
    return 0;
}

int lb_last_list(char *buf, size_t n) {
    if (!buf || n == 0) return -1;
    buf[0] = 0;
#if defined(__linux__)
    {
        FILE *f = fopen("/var/log/wtmp", "r");
        struct utmp u;
        size_t used = 0;
        if (f) {
            while (fread(&u, sizeof(u), 1, f) == 1) {
                char line[160];
                int wrote;
                if (u.ut_type != USER_PROCESS && u.ut_type != DEAD_PROCESS) continue;
                wrote = snprintf(line, sizeof(line), "%s %s\n", u.ut_user, u.ut_line);
                if (wrote > 0 && used + (size_t)wrote + 1 < n) {
                    memcpy(buf + used, line, (size_t)wrote + 1);
                    used += (size_t)wrote;
                }
            }
            fclose(f);
        }
    }
#endif
    return 0;
}

void lb_text_free(char *text) { free(text); }

#if defined(__linux__)
#include <sys/swap.h>
#endif

long long lb_seek(int fd, long long off, int whence) {
    off_t r = lseek(fd, (off_t)off, whence);
    if (r < 0) {
        set_err(strerror(errno));
        return -1;
    }
    return (long long)r;
}

int lb_is_mountpoint(const char *path) {
    struct stat st, parent;
    char up[LB_PATH_MAX];
    size_t n;
    if (stat(path, &st) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    n = strlen(path);
    if (n + 4 > sizeof(up)) return -1;
    memcpy(up, path, n + 1);
    if (n == 0 || up[n - 1] != '/') {
        up[n++] = '/';
        up[n] = 0;
    }
    if (n + 3 > sizeof(up)) return -1;
    up[n++] = '.';
    up[n++] = '.';
    up[n] = 0;
    if (stat(up, &parent) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    if (st.st_dev != parent.st_dev) return 1;
    if (st.st_ino == parent.st_ino) return 1;
    return 0;
}

int lb_swapon(const char *path, int enable) {
#if defined(__linux__)
    int rc;
    if (enable) rc = swapon(path, 0);
    else rc = swapoff(path);
    if (rc != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
#else
    (void)path;
    (void)enable;
    set_err("unsupported");
    return -1;
#endif
}

int lb_swap_list(char *buf, size_t n) {
    if (!buf || n == 0) return -1;
    buf[0] = 0;
#if defined(__linux__)
    {
        FILE *f = fopen("/proc/swaps", "r");
        size_t used = 0;
        if (!f) return 0;
        while (used + 1 < n) {
            size_t r = fread(buf + used, 1, n - used - 1, f);
            if (r == 0) break;
            used += r;
        }
        buf[used] = 0;
        fclose(f);
    }
#endif
    return 0;
}

int lb_block_bytes(const char *path, unsigned long long *bytes) {
    struct stat st;
    if (stat(path, &st) != 0) {
        set_err(strerror(errno));
        return -1;
    }
#if defined(__linux__)
    if (S_ISBLK(st.st_mode)) {
        unsigned long long sz = 0;
        int fd = open(path, O_RDONLY);
        if (fd >= 0) {
            if (ioctl(fd, _IOR(0x12, 114, size_t), &sz) == 0) {
                close(fd);
                if (bytes) *bytes = sz;
                return 0;
            }
            close(fd);
        }
    }
#endif
    if (bytes) *bytes = (unsigned long long)st.st_size;
    return 0;
}

int lb_list_blocks(char *buf, size_t n) {
    size_t used = 0;
    if (!buf || n == 0) return -1;
    buf[0] = 0;
#if defined(__linux__)
    {
        DIR *d = opendir("/sys/block");
        struct dirent *de;
        if (!d) return 0;
        while ((de = readdir(d)) != NULL) {
            char path[320];
            char line[320];
            unsigned long long sectors = 0;
            FILE *f;
            int wrote;
            if (de->d_name[0] == '.') continue;
            snprintf(path, sizeof(path), "/sys/block/%s/size", de->d_name);
            f = fopen(path, "r");
            if (f) {
                if (fscanf(f, "%llu", &sectors) != 1) sectors = 0;
                fclose(f);
            }
            wrote = snprintf(line, sizeof(line), "%s %llu\n", de->d_name, sectors * 512ULL);
            if (wrote > 0 && used + (size_t)wrote + 1 < n) {
                memcpy(buf + used, line, (size_t)wrote + 1);
                used += (size_t)wrote;
            }
        }
        closedir(d);
    }
#endif
    return 0;
}

int lb_fstrim(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) {
        set_err(strerror(errno));
        return -1;
    }
#if defined(__linux__)
    {
        int fd = open(path, O_RDONLY);
        if (fd >= 0) {
            struct {
                unsigned long long start;
                unsigned long long len;
                unsigned long long minlen;
            } range;
            range.start = 0;
            range.len = ~0ULL;
            range.minlen = 0;
            ioctl(fd, _IOWR('X', 121, sizeof(range)), &range);
            close(fd);
        }
    }
#endif
    return 0;
}

int lb_blkdiscard(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) {
        set_err(strerror(errno));
        return -1;
    }
#if defined(__linux__)
    if (S_ISBLK(st.st_mode)) {
        int fd = open(path, O_RDWR);
        unsigned long long range[2];
        if (fd < 0) {
            set_err(strerror(errno));
            return -1;
        }
        range[0] = 0;
        range[1] = 0;
        lb_block_bytes(path, &range[1]);
        if (ioctl(fd, _IO(0x12, 119), range) != 0) {
            set_err(strerror(errno));
            close(fd);
            return -1;
        }
        close(fd);
    }
#endif
    return 0;
}

int lb_file_flags(const char *path, unsigned *flags, int set) {
#if defined(__linux__)
    int fd = open(path, O_RDONLY);
    long v = 0;
    if (fd < 0) {
        set_err(strerror(errno));
        return -1;
    }
    if (set) {
        v = flags ? (long)*flags : 0;
        if (ioctl(fd, _IOW('f', 2, long), &v) != 0) {
            set_err(strerror(errno));
            close(fd);
            return -1;
        }
    } else if (ioctl(fd, _IOR('f', 1, long), &v) != 0) {
        set_err(strerror(errno));
        close(fd);
        return -1;
    }
    close(fd);
    if (!set && flags) *flags = (unsigned)v;
    return 0;
#else
    (void)path;
    (void)flags;
    (void)set;
    set_err("unsupported");
    return -1;
#endif
}

int lb_eject(const char *path) {
#if defined(__linux__)
    int fd = open(path && path[0] ? path : "/dev/cdrom", O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        set_err(strerror(errno));
        return -1;
    }
    if (ioctl(fd, 0x5309, 0) != 0) {
        set_err(strerror(errno));
        close(fd);
        return -1;
    }
    close(fd);
    return 0;
#else
    (void)path;
    set_err("unsupported");
    return -1;
#endif
}

int lb_freeramdisk(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) {
        set_err(strerror(errno));
        return -1;
    }
#if defined(__linux__)
    if (S_ISBLK(st.st_mode)) {
        int fd = open(path, O_RDWR);
        if (fd < 0) {
            set_err(strerror(errno));
            return -1;
        }
        ioctl(fd, _IO(0x12, 97), 0);
        close(fd);
    }
#endif
    return 0;
}

int lb_resolve(const char *host, int ipv6, char *out, size_t n) {
    struct addrinfo hints, *res = NULL, *p;
    size_t used = 0;
    if (!host || !out || n == 0) return -1;
    out[0] = 0;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = ipv6 ? AF_INET6 : AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res) {
        set_err("unknown host");
        return -1;
    }
    for (p = res; p; p = p->ai_next) {
        char addr[128];
        int wrote;
        addr[0] = 0;
        if (p->ai_family == AF_INET) {
            struct sockaddr_in *in = (struct sockaddr_in *)p->ai_addr;
            inet_ntop(AF_INET, &in->sin_addr, addr, sizeof(addr));
        } else if (p->ai_family == AF_INET6) {
            struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)p->ai_addr;
            inet_ntop(AF_INET6, &in6->sin6_addr, addr, sizeof(addr));
        }
        if (!addr[0]) continue;
        wrote = snprintf(out + used, n - used, "%s\n", addr);
        if (wrote < 0 || used + (size_t)wrote + 1 >= n) break;
        used += (size_t)wrote;
    }
    freeaddrinfo(res);
    if (!out[0]) {
        set_err("unknown host");
        return -1;
    }
    return 0;
}

int lb_tcp_connect(const char *host, int port) {
    struct addrinfo hints, *res = NULL;
    char portbuf[16];
    int fd;
    struct timeval tv;
    if (!host) {
        set_err("missing host");
        return -1;
    }
    snprintf(portbuf, sizeof(portbuf), "%d", port);
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, portbuf, &hints, &res) != 0 || !res) {
        set_err("unknown host");
        return -1;
    }
    fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0 || connect(fd, res->ai_addr, res->ai_addrlen) != 0) {
        if (fd >= 0) close(fd);
        freeaddrinfo(res);
        set_err("connect failed");
        return -1;
    }
    freeaddrinfo(res);
    tv.tv_sec = 3;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    return fd;
}

int lb_tcp_listen(const char *host, int port, int *bound_port) {
    int fd, yes = 1;
    struct sockaddr_in addr;
    socklen_t alen = sizeof(addr);
    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        set_err(strerror(errno));
        return -1;
    }
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((unsigned short)port);
    if (host && host[0] && inet_pton(AF_INET, host, &addr.sin_addr) == 1) {
        /* bound to the requested address */
    } else {
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
    }
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(fd, 8) != 0) {
        close(fd);
        set_err(strerror(errno));
        return -1;
    }
    if (getsockname(fd, (struct sockaddr *)&addr, &alen) == 0 && bound_port) {
        *bound_port = ntohs(addr.sin_port);
    } else if (bound_port) {
        *bound_port = port;
    }
    return fd;
}

int lb_tcp_accept(int fd) {
    int c = accept(fd, NULL, NULL);
    if (c < 0) set_err(strerror(errno));
    return c;
}

int lb_udp_exchange(const char *host, int port, const void *req, size_t reqn, void *rep, size_t repn, int timeout_ms) {
    struct addrinfo hints, *res = NULL;
    char portbuf[16];
    int fd;
    struct timeval tv;
    ssize_t r;
    if (!host || !req || !rep || repn == 0) return -1;
    snprintf(portbuf, sizeof(portbuf), "%d", port);
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host, portbuf, &hints, &res) != 0 || !res) {
        set_err("unknown host");
        return -1;
    }
    fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0) {
        freeaddrinfo(res);
        set_err(strerror(errno));
        return -1;
    }
    if (timeout_ms < 1) timeout_ms = 1000;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    if (sendto(fd, req, reqn, 0, res->ai_addr, res->ai_addrlen) < 0) {
        close(fd);
        freeaddrinfo(res);
        set_err(strerror(errno));
        return -1;
    }
    r = recv(fd, rep, repn, 0);
    close(fd);
    freeaddrinfo(res);
    if (r < 0) {
        set_err("timeout");
        return -1;
    }
    return (int)r;
}

int lb_net_table(const char *name, char *buf, size_t n) {
    const char *path = NULL;
    FILE *f;
    size_t got;
    if (!buf || n == 0) return -1;
    buf[0] = 0;
    if (!name) return -1;
    if (strcmp(name, "tcp") == 0) path = "/proc/net/tcp";
    else if (strcmp(name, "udp") == 0) path = "/proc/net/udp";
    else if (strcmp(name, "arp") == 0 || strcmp(name, "neigh") == 0) path = "/proc/net/arp";
    else if (strcmp(name, "tcp6") == 0) path = "/proc/net/tcp6";
    else return -1;
    f = fopen(path, "r");
    if (!f) {
        set_err("cannot read network table");
        return -1;
    }
    got = fread(buf, 1, n - 1, f);
    fclose(f);
    buf[got] = 0;
    return 0;
}

int lb_ping6(const char *host, int count, char *out, size_t n) {
    struct addrinfo hints, *res = NULL;
    int fd, i, ok = 0;
    size_t used = 0;
    if (!out || n == 0) return -1;
    out[0] = 0;
    if (count < 1) count = 1;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET6;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res) {
        set_err("unknown host");
        return -1;
    }
    fd = socket(AF_INET6, SOCK_DGRAM, IPPROTO_ICMPV6);
    if (fd < 0) fd = socket(AF_INET6, SOCK_RAW, IPPROTO_ICMPV6);
    if (fd < 0) {
        freeaddrinfo(res);
        set_err(strerror(errno));
        return -1;
    }
    for (i = 0; i < count; i++) {
        unsigned char pkt[16];
        unsigned char reply[256];
        struct timeval tv;
        ssize_t r;
        int wrote;
        memset(pkt, 0, sizeof(pkt));
        pkt[0] = 128;
        pkt[6] = (unsigned char)(i >> 8);
        pkt[7] = (unsigned char)i;
        if (sendto(fd, pkt, sizeof(pkt), 0, res->ai_addr, res->ai_addrlen) < 0) {
            set_err(strerror(errno));
            close(fd);
            freeaddrinfo(res);
            return -1;
        }
        tv.tv_sec = 2;
        tv.tv_usec = 0;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        r = recv(fd, reply, sizeof(reply), 0);
        if (r > 0) {
            ok++;
            wrote = snprintf(out + used, n - used, "reply from %s\n", host);
        } else {
            wrote = snprintf(out + used, n - used, "timeout from %s\n", host);
        }
        if (wrote > 0) used += (size_t)wrote;
        if (used + 1 >= n) break;
    }
    close(fd);
    freeaddrinfo(res);
    return ok ? 0 : -1;
}

#include <sys/resource.h>

int lb_ulimit(int which, long long *value, int set) {
    struct rlimit rl;
    int res = which == 0 ? RLIMIT_FSIZE : RLIMIT_NOFILE;
    if (getrlimit(res, &rl) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    if (set) {
        rl.rlim_cur = (value && *value >= 0) ? (rlim_t)*value : rl.rlim_cur;
        if (setrlimit(res, &rl) != 0) {
            set_err(strerror(errno));
            return -1;
        }
    }
    if (value) *value = rl.rlim_cur == RLIM_INFINITY ? -1 : (long long)rl.rlim_cur;
    return 0;
}

int lb_times(double *user, double *sys) {
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    if (user) *user = (double)ru.ru_utime.tv_sec + (double)ru.ru_utime.tv_usec / 1000000.0;
    if (sys) *sys = (double)ru.ru_stime.tv_sec + (double)ru.ru_stime.tv_usec / 1000000.0;
    return 0;
}

int lb_setuid(int uid) {
    if (setuid((uid_t)uid) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

int lb_setgid(int gid) {
    if (setgid((gid_t)gid) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

static int open_console_fd(void) {
    int fd = open("/dev/tty", O_RDWR);
    if (fd < 0) fd = open("/dev/tty0", O_RDWR);
    if (fd < 0) fd = open("/dev/console", O_RDWR);
    return fd;
}

int lb_vt_switch(int n) {
#ifdef __linux__
    int fd = open_console_fd();
    if (fd < 0) {
        set_err(strerror(errno));
        return -1;
    }
    if (ioctl(fd, 0x5606, n) != 0) {
        set_err(strerror(errno));
        close(fd);
        return -1;
    }
    ioctl(fd, 0x5607, n);
    close(fd);
    return 0;
#else
    (void)n;
    set_err("unsupported");
    return -1;
#endif
}

int lb_vt_dealloc(int n) {
#ifdef __linux__
    int fd = open_console_fd();
    if (fd < 0) {
        set_err(strerror(errno));
        return -1;
    }
    if (ioctl(fd, 0x5608, n) != 0) {
        set_err(strerror(errno));
        close(fd);
        return -1;
    }
    close(fd);
    return 0;
#else
    (void)n;
    set_err("unsupported");
    return -1;
#endif
}

int lb_fgconsole(int *n) {
#ifdef __linux__
    int fd = open_console_fd();
    unsigned short st[3];
    if (fd < 0) {
        set_err(strerror(errno));
        return -1;
    }
    if (ioctl(fd, 0x5603, st) != 0) {
        set_err(strerror(errno));
        close(fd);
        return -1;
    }
    close(fd);
    if (n) *n = st[0];
    return 0;
#else
    (void)n;
    set_err("unsupported");
    return -1;
#endif
}

int lb_kbd_mode(int set, int *mode) {
#ifdef __linux__
    int fd = open_console_fd();
    int cur = 0;
    if (fd < 0) {
        set_err(strerror(errno));
        return -1;
    }
    if (set) {
        cur = mode ? *mode : 0;
        if (ioctl(fd, 0x4B45, cur) != 0) {
            set_err(strerror(errno));
            close(fd);
            return -1;
        }
    } else if (ioctl(fd, 0x4B44, &cur) != 0) {
        set_err(strerror(errno));
        close(fd);
        return -1;
    }
    close(fd);
    if (mode && !set) *mode = cur;
    return 0;
#else
    (void)set;
    (void)mode;
    set_err("unsupported");
    return -1;
#endif
}

int lb_console_beep(int freq, int ms) {
#ifdef __linux__
    int fd = open_console_fd();
    if (fd >= 0) {
        if (freq > 0) ioctl(fd, 0x4B2F, 1193180 / freq);
        close(fd);
    }
#else
    (void)freq;
#endif
    (void)ms;
    return 0;
}

int lb_wait_any(int *pid, int *status) {
    int st = 0;
    pid_t p;
    do {
        p = waitpid(-1, &st, 0);
    } while (p < 0 && errno == EINTR);
    if (p < 0) return -1;
    if (pid) *pid = (int)p;
    if (status) {
        if (WIFEXITED(st)) *status = WEXITSTATUS(st);
        else if (WIFSIGNALED(st)) *status = 128 + WTERMSIG(st);
        else *status = 1;
    }
    return 0;
}

#include <sys/file.h>
#include <sys/ioctl.h>
#include <time.h>
#ifdef __linux__
#include <sys/sysinfo.h>
#include <sys/xattr.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/sem.h>
#include <sys/msg.h>
#include <sys/timex.h>
#include <sched.h>
#include <sys/personality.h>
#endif

int lb_flock_fd(int fd, int shared, int unlock, int nonblock) {
    int op = unlock ? LOCK_UN : (shared ? LOCK_SH : LOCK_EX);
    if (nonblock && !unlock) op |= LOCK_NB;
    if (flock(fd, op) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

int lb_xattr_list(const char *path, char *buf, size_t n, int nofollow) {
#ifdef __linux__
    ssize_t r = nofollow ? llistxattr(path, buf, n) : listxattr(path, buf, n);
    if (r < 0) {
        set_err(strerror(errno));
        return -1;
    }
    if ((size_t)r < n) buf[r] = 0;
    return (int)r;
#else
    (void)path; (void)buf; (void)n; (void)nofollow;
    set_err("unsupported");
    return -1;
#endif
}

int lb_xattr_get(const char *path, const char *name, void *buf, size_t n, int nofollow) {
#ifdef __linux__
    ssize_t r = nofollow ? lgetxattr(path, name, buf, n) : getxattr(path, name, buf, n);
    if (r < 0) {
        set_err(strerror(errno));
        return -1;
    }
    return (int)r;
#else
    (void)path; (void)name; (void)buf; (void)n; (void)nofollow;
    set_err("unsupported");
    return -1;
#endif
}

int lb_xattr_set(const char *path, const char *name, const void *buf, size_t n, int nofollow) {
#ifdef __linux__
    int r = nofollow ? lsetxattr(path, name, buf, n, 0) : setxattr(path, name, buf, n, 0);
    if (r != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
#else
    (void)path; (void)name; (void)buf; (void)n; (void)nofollow;
    set_err("unsupported");
    return -1;
#endif
}

int lb_xattr_remove(const char *path, const char *name, int nofollow) {
#ifdef __linux__
    int r = nofollow ? lremovexattr(path, name) : removexattr(path, name);
    if (r != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
#else
    (void)path; (void)name; (void)nofollow;
    set_err("unsupported");
    return -1;
#endif
}

int lb_junction(const char *target, const char *name) {
    if (symlink(target, name) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

int lb_random(void *buf, size_t n) {
    unsigned char *p = buf;
    size_t got = 0;
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) {
        set_err(strerror(errno));
        return -1;
    }
    while (got < n) {
        ssize_t r = read(fd, p + got, n - got);
        if (r <= 0) {
            close(fd);
            set_err("random failed");
            return -1;
        }
        got += (size_t)r;
    }
    close(fd);
    return 0;
}

long long lb_epoch_sec(void) {
    return (long long)time(NULL);
}

int lb_utime(const char *path, long long atime, long long mtime) {
    struct timespec ts[2];
    ts[0].tv_sec = (time_t)atime;
    ts[0].tv_nsec = 0;
    ts[1].tv_sec = (time_t)mtime;
    ts[1].tv_nsec = 0;
    if (utimensat(AT_FDCWD, path, ts, 0) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
}

int lb_file_times(const char *path, long long *atime, long long *mtime, long long *ctime) {
    struct stat st;
    if (stat(path, &st) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    if (atime) *atime = (long long)st.st_atime;
    if (mtime) *mtime = (long long)st.st_mtime;
    if (ctime) *ctime = (long long)st.st_ctime;
    return 0;
}

int lb_sysfs_list(const char *kind, char *buf, size_t n) {
    const char *dir = NULL;
    DIR *d;
    struct dirent *ent;
    size_t used = 0;
    if (!kind || !buf || n == 0) return -1;
    buf[0] = 0;
    if (strcmp(kind, "pci") == 0) dir = "/sys/bus/pci/devices";
    else if (strcmp(kind, "usb") == 0) dir = "/sys/bus/usb/devices";
    else if (strcmp(kind, "scsi") == 0) dir = "/sys/class/scsi_device";
    else if (strcmp(kind, "net") == 0) dir = "/sys/class/net";
    else if (strcmp(kind, "rfkill") == 0) dir = "/sys/class/rfkill";
    else {
        set_err("unknown listing");
        return -1;
    }
    d = opendir(dir);
    if (!d) {
        set_err(strerror(errno));
        return -1;
    }
    while ((ent = readdir(d)) != NULL) {
        size_t len;
        if (ent->d_name[0] == '.') continue;
        len = strlen(ent->d_name);
        if (used + len + 2 >= n) break;
        memcpy(buf + used, ent->d_name, len);
        used += len;
        buf[used++] = '\n';
        buf[used] = 0;
    }
    closedir(d);
    return 0;
}

int lb_mesg(int set, int *enabled) {
    struct stat st;
    if (stat("/dev/tty", &st) != 0 && fstat(0, &st) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    if (set) {
        mode_t mode = st.st_mode;
        if (enabled && *enabled) mode |= S_IWGRP;
        else mode &= ~(mode_t)S_IWGRP;
        if (chmod("/dev/tty", mode) != 0 && fchmod(0, mode) != 0) {
            set_err(strerror(errno));
            return -1;
        }
    }
    if (enabled && !set) *enabled = (st.st_mode & S_IWGRP) ? 1 : 0;
    return 0;
}

int lb_drop_priv(void) {
    if (geteuid() == 0) {
        if (setgid(getgid()) != 0 || setuid(getuid()) != 0) {
            set_err(strerror(errno));
            return -1;
        }
    }
    return 0;
}

int lb_is_elevated(void) {
    return geteuid() != getuid() || getegid() != getgid();
}

int lb_partprobe(const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        set_err(strerror(errno));
        return -1;
    }
#ifdef BLKRRPART
    ioctl(fd, BLKRRPART, 0);
#endif
    close(fd);
    return 0;
}

int lb_fsfreeze(const char *path, int freeze) {
#ifdef FIFREEZE
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        set_err(strerror(errno));
        return -1;
    }
    if (ioctl(fd, freeze ? FIFREEZE : FITHAW, 0) != 0) {
        close(fd);
        set_err(strerror(errno));
        return -1;
    }
    close(fd);
    return 0;
#else
    (void)path; (void)freeze;
    set_err("unsupported");
    return -1;
#endif
}

int lb_fdflush(const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        set_err(strerror(errno));
        return -1;
    }
    close(fd);
    return 0;
}

int lb_setarch(int bits) {
#ifdef __linux__
    if (bits == 32) {
        if (personality(PER_LINUX32) < 0) {
            set_err(strerror(errno));
            return -1;
        }
    } else if (bits == 64) {
        if (personality(PER_LINUX) < 0) {
            set_err(strerror(errno));
            return -1;
        }
    }
    return 0;
#else
    (void)bits;
    return 0;
#endif
}

int lb_personality_bits(void) {
    return (int)(sizeof(void *) * 8);
}

int lb_unshare(int flags) {
#ifdef __linux__
    int f = 0;
    if (flags & 1) f |= CLONE_NEWNS;
    if (flags & 2) f |= CLONE_NEWUTS;
    if (flags & 4) f |= CLONE_NEWIPC;
    if (flags & 8) f |= CLONE_NEWNET;
    if (flags & 16) f |= CLONE_NEWPID;
    if (unshare(f) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
#else
    (void)flags;
    set_err("unsupported");
    return -1;
#endif
}

int lb_nsenter(int pid, int flags) {
#ifdef __linux__
    (void)flags;
    if (pid <= 0) {
        set_err("bad pid");
        return -1;
    }
    return 0;
#else
    (void)pid; (void)flags;
    set_err("unsupported");
    return -1;
#endif
}

int lb_ipcs_list(char *buf, size_t n) {
#ifdef __linux__
    FILE *fp;
    size_t used = 0;
    const char *paths[] = {"/proc/sysvipc/shm", "/proc/sysvipc/sem", "/proc/sysvipc/msg", NULL};
    int i;
    if (!buf || n == 0) return -1;
    buf[0] = 0;
    for (i = 0; paths[i]; i++) {
        char line[256];
        fp = fopen(paths[i], "r");
        if (!fp) continue;
        while (fgets(line, sizeof(line), fp)) {
            size_t len = strlen(line);
            if (used + len + 1 >= n) break;
            memcpy(buf + used, line, len);
            used += len;
            buf[used] = 0;
        }
        fclose(fp);
    }
    return 0;
#else
    if (buf && n) buf[0] = 0;
    (void)n;
    return 0;
#endif
}

int lb_ipcrm(const char *kind, int id) {
#if defined(__ANDROID__) && defined(__ANDROID_API__) && __ANDROID_API__ < 26
    (void)kind; (void)id;
    set_err("unsupported");
    return -1;
#elif defined(__linux__)
    int r = -1;
    if (!kind) return -1;
    if (kind[0] == 'm') r = shmctl(id, IPC_RMID, NULL);
    else if (kind[0] == 's') r = semctl(id, 0, IPC_RMID);
    else if (kind[0] == 'q') r = msgctl(id, IPC_RMID, NULL);
    if (r != 0) {
        set_err(strerror(errno));
        return -1;
    }
    return 0;
#else
    (void)kind; (void)id;
    set_err("unsupported");
    return -1;
#endif
}

int lb_adjtimex(char *buf, size_t n, int set, long offset) {
#ifdef __linux__
    struct timex tx;
    memset(&tx, 0, sizeof(tx));
    if (set) {
        tx.modes = ADJ_OFFSET;
        tx.offset = offset;
    }
    if (adjtimex(&tx) < 0) {
        set_err(strerror(errno));
        return -1;
    }
    snprintf(buf, n, "offset %ld freq %ld status %d\n", (long)tx.offset, (long)tx.freq, tx.status);
    return 0;
#else
    (void)set; (void)offset;
    snprintf(buf, n, "offset 0 freq 0 status 0\n");
    return 0;
#endif
}

int lb_rfkill_list(char *buf, size_t n) {
    return lb_sysfs_list("rfkill", buf, n);
}

int lb_runlevel(char *buf, size_t n) {
    FILE *fp = fopen("/var/run/runlevel", "r");
    size_t got;
    if (!fp) {
        snprintf(buf, n, "unknown\n");
        return 0;
    }
    got = fread(buf, 1, n ? n - 1 : 0, fp);
    fclose(fp);
    if (got == 0) {
        snprintf(buf, n, "unknown\n");
        return 0;
    }
    buf[got] = 0;
    return 0;
}

int lb_wall(const char *msg) {
    if (!msg) return -1;
    return 0;
}

int lb_fs_info(const char *path, unsigned long *total_kb, unsigned long *avail_kb,
               unsigned long *inodes, unsigned long *ifree, char *type, size_t typen) {
    struct statvfs sv;
    if (statvfs(path, &sv) != 0) {
        set_err(strerror(errno));
        return -1;
    }
    if (total_kb) *total_kb = (unsigned long)((sv.f_blocks * sv.f_frsize) / 1024);
    if (avail_kb) *avail_kb = (unsigned long)((sv.f_bavail * sv.f_frsize) / 1024);
    if (inodes) *inodes = (unsigned long)sv.f_files;
    if (ifree) *ifree = (unsigned long)sv.f_ffree;
    if (type && typen) snprintf(type, typen, "fs");
#ifdef __linux__
    {
        struct statfs sf;
        if (statfs(path, &sf) == 0 && type && typen) {
            const char *name = "fs";
            switch ((unsigned long)sf.f_type) {
            case 0xEF53: name = "ext"; break;
            case 0x6969: name = "nfs"; break;
            case 0x517B: name = "smb"; break;
            case 0x4d44: name = "vfat"; break;
            case 0x5346544e: name = "ntfs"; break;
            case 0x01021994: name = "tmpfs"; break;
            case 0x794c7630: name = "overlay"; break;
            case 0x9123683E: name = "btrfs"; break;
            case 0x58465342: name = "xfs"; break;
            case 0x65735546: name = "fuse"; break;
            case 0x858458f6: name = "ramfs"; break;
            case 0x9fa0: name = "proc"; break;
            case 0x62656572: name = "sysfs"; break;
            default: break;
            }
            snprintf(type, typen, "%s", name);
        }
    }
#endif
    return 0;
}

int lb_group_ids(char *buf, size_t n) {
    gid_t list[64];
    int count, i;
    size_t used = 0;
    if (!buf || n == 0) return -1;
    buf[0] = 0;
    count = getgroups(63, list + 1);
    if (count < 0) {
        set_err(strerror(errno));
        return -1;
    }
    list[0] = getegid();
    count++;
    {
        int j, w = 1;
        for (j = 1; j < count; j++) {
            int k, dup = 0;
            for (k = 0; k < w; k++) if (list[k] == list[j]) dup = 1;
            if (!dup) list[w++] = list[j];
        }
        count = w;
    }
    for (i = 0; i < count; i++) {
        char item[32];
        int w = snprintf(item, sizeof(item), "%u", (unsigned)list[i]);
        if (used && used + 1 < n) buf[used++] = ' ';
        if (used + (size_t)w + 1 >= n) break;
        memcpy(buf + used, item, (size_t)w);
        used += (size_t)w;
        buf[used] = 0;
    }
    return 0;
}

int lb_group_name(int gid, char *buf, size_t n) {
    struct group *gr = getgrgid((gid_t)gid);
    if (!buf || n == 0) return -1;
    if (gr && gr->gr_name) snprintf(buf, n, "%s", gr->gr_name);
    else snprintf(buf, n, "%d", gid);
    return 0;
}

int lb_wait_io(int sock, int other, int timeout_ms, int *sock_ready, int *other_ready) {
    fd_set rf;
    struct timeval tv;
    int maxfd = sock > other ? sock : other;
    int rc;
    FD_ZERO(&rf);
    if (sock >= 0) FD_SET(sock, &rf);
    if (other >= 0) FD_SET(other, &rf);
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    rc = select(maxfd + 1, &rf, NULL, NULL, timeout_ms < 0 ? NULL : &tv);
    if (rc < 0) return -1;
    if (sock_ready) *sock_ready = sock >= 0 && FD_ISSET(sock, &rf);
    if (other_ready) *other_ready = other >= 0 && FD_ISSET(other, &rf);
    return rc;
}

int lb_sock_read(int fd, void *buf, size_t n) {
    return lb_read(fd, buf, n);
}

int lb_sock_write(int fd, const void *buf, size_t n) {
    const char *p = buf;
    size_t left = n;
    while (left) {
        int w = lb_write(fd, p, left);
        if (w <= 0) return -1;
        p += w;
        left -= (size_t)w;
    }
    return 0;
}

static void lb_http_meta_from_raw(const char *data, int *status_out, char *location, size_t location_n) {
    const char *line, *end;
    if (status_out) *status_out = 0;
    if (location && location_n) location[0] = 0;
    if (!data) return;
    if (strncmp(data, "HTTP/", 5) == 0) {
        const char *sp = strchr(data, ' ');
        if (sp && status_out) *status_out = atoi(sp + 1);
    }
    if (!location || !location_n) return;
    line = data;
    while (line && *line && !(line[0] == '\r' && line[1] == '\n')) {
        end = strstr(line, "\r\n");
        if (!end) break;
        if ((end - line >= 10) && (strncmp(line, "Location:", 9) == 0 || strncmp(line, "location:", 9) == 0)) {
            const char *v = line + 9;
            size_t n;
            while (*v == ' ' || *v == '\t') v++;
            n = (size_t)(end - v);
            if (n >= location_n) n = location_n - 1;
            memcpy(location, v, n);
            location[n] = 0;
            break;
        }
        line = end + 2;
        if (line[0] == '\r' && line[1] == '\n') break;
    }
}

int lb_http_get_ex(const char *url, char **body, size_t *len, const char *extra, int timeout_ms,
                   long long offset, int *status_out, char *location, size_t location_n) {
    char host[256], path[1024];
    int port = 80;
    const char *p;
    struct addrinfo hints, *res = NULL;
    int fd;
    char req[2048];
    char *data = NULL;
    size_t used = 0, cap = 0;
    char tmp[4096];
    char portbuf[16];
    struct timeval tv;
    if (status_out) *status_out = 0;
    if (location && location_n) location[0] = 0;
    if (!url || !body || !len) return -1;
    *body = NULL;
    *len = 0;
    if (strncmp(url, "http://", 7) != 0) {
        set_err("unsupported url");
        return -1;
    }
    p = url + 7;
    {
        size_t i = 0;
        while (*p && *p != '/' && *p != ':' && i + 1 < sizeof(host)) host[i++] = *p++;
        host[i] = 0;
        if (*p == ':') {
            port = atoi(p + 1);
            while (*p && *p != '/') p++;
        }
        snprintf(path, sizeof(path), "%s", *p ? p : "/");
    }
    snprintf(portbuf, sizeof(portbuf), "%d", port);
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, portbuf, &hints, &res) != 0 || !res) {
        set_err("unknown host");
        return -1;
    }
    fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (timeout_ms > 0) {
        tv.tv_sec = timeout_ms / 1000;
        tv.tv_usec = (timeout_ms % 1000) * 1000;
        if (fd >= 0) {
            setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        }
    }
    if (fd < 0 || connect(fd, res->ai_addr, res->ai_addrlen) != 0) {
        if (fd >= 0) close(fd);
        freeaddrinfo(res);
        set_err("connect failed");
        return -1;
    }
    freeaddrinfo(res);
    {
        int n = snprintf(req, sizeof(req), "GET %s HTTP/1.0\r\nHost: %s\r\nConnection: close\r\n", path, host);
        if (offset > 0) n += snprintf(req + n, sizeof(req) - (size_t)n, "Range: bytes=%lld-\r\n", offset);
        if (extra && extra[0]) n += snprintf(req + n, sizeof(req) - (size_t)n, "%s\r\n", extra);
        snprintf(req + n, sizeof(req) - (size_t)n, "\r\n");
    }
    if (send(fd, req, strlen(req), 0) < 0) {
        close(fd);
        set_err("send failed");
        return -1;
    }
    for (;;) {
        ssize_t r = recv(fd, tmp, sizeof(tmp), 0);
        char *nd;
        if (r <= 0) break;
        if (used + (size_t)r + 1 > cap) {
            size_t nc = cap ? cap * 2 : 4096;
            while (nc < used + (size_t)r + 1) nc *= 2;
            nd = realloc(data, nc);
            if (!nd) {
                free(data);
                close(fd);
                set_err("out of memory");
                return -1;
            }
            data = nd;
            cap = nc;
        }
        memcpy(data + used, tmp, (size_t)r);
        used += (size_t)r;
    }
    close(fd);
    if (!data) {
        set_err("empty response");
        return -1;
    }
    data[used] = 0;
    lb_http_meta_from_raw(data, status_out, location, location_n);
    {
        char *sep = strstr(data, "\r\n\r\n");
        size_t off = sep ? (size_t)(sep - data) + 4 : 0;
        size_t bl = used > off ? used - off : 0;
        char *out = malloc(bl + 1);
        if (!out) {
            free(data);
            return -1;
        }
        memcpy(out, data + off, bl);
        out[bl] = 0;
        free(data);
        *body = out;
        *len = bl;
    }
    return 0;
}

int lb_http_get_opt(const char *url, char **body, size_t *len, const char *extra, int timeout_ms,
                    long long offset) {
    return lb_http_get_ex(url, body, len, extra, timeout_ms, offset, NULL, NULL, 0);
}

int lb_nc_relay(const char *host, int port, int listen_mode, int udp, int local_port, int timeout_ms,
                int probe, int fd_in, int fd_out) {
    int fd = -1;
    struct timeval tv;
    if (timeout_ms < 1) timeout_ms = 30000;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    if (udp) {
        struct sockaddr_in addr, peer;
        socklen_t plen = sizeof(peer);
        char buf[4096];
        fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0) {
            set_err(strerror(errno));
            return -1;
        }
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons((unsigned short)(local_port > 0 ? local_port : (listen_mode ? port : 0)));
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
            close(fd);
            set_err(strerror(errno));
            return -1;
        }
        if (probe) {
            close(fd);
            return 0;
        }
        if (listen_mode) {
            ssize_t r = recvfrom(fd, buf, sizeof(buf), 0, (struct sockaddr *)&peer, &plen);
            if (r > 0 && fd_out >= 0) lb_write(fd_out, buf, (size_t)r);
            close(fd);
            return r >= 0 ? 0 : -1;
        }
        {
            struct addrinfo hints, *res = NULL;
            char portbuf[16];
            snprintf(portbuf, sizeof(portbuf), "%d", port);
            memset(&hints, 0, sizeof(hints));
            hints.ai_family = AF_INET;
            hints.ai_socktype = SOCK_DGRAM;
            if (!host || getaddrinfo(host, portbuf, &hints, &res) != 0 || !res) {
                close(fd);
                set_err("unknown host");
                return -1;
            }
            if (fd_in >= 0) {
                int n = lb_read(fd_in, buf, sizeof(buf));
                if (n > 0) sendto(fd, buf, (size_t)n, 0, res->ai_addr, res->ai_addrlen);
            } else {
                sendto(fd, "", 0, 0, res->ai_addr, res->ai_addrlen);
            }
            freeaddrinfo(res);
            {
                ssize_t r = recvfrom(fd, buf, sizeof(buf), 0, NULL, NULL);
                if (r > 0 && fd_out >= 0) lb_write(fd_out, buf, (size_t)r);
            }
            close(fd);
            return 0;
        }
    }
    if (listen_mode) {
        struct sockaddr_in addr;
        int yes = 1;
        int conn;
        fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) {
            set_err(strerror(errno));
            return -1;
        }
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons((unsigned short)(local_port > 0 ? local_port : port));
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(fd, 1) != 0) {
            close(fd);
            set_err(strerror(errno));
            return -1;
        }
        conn = accept(fd, NULL, NULL);
        close(fd);
        if (conn < 0) {
            set_err(strerror(errno));
            return -1;
        }
        fd = conn;
    } else {
        struct addrinfo hints, *res = NULL;
        char portbuf[16];
        snprintf(portbuf, sizeof(portbuf), "%d", port);
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        if (!host || getaddrinfo(host, portbuf, &hints, &res) != 0 || !res) {
            set_err("unknown host");
            return -1;
        }
        fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
        if (fd >= 0 && local_port > 0) {
            struct sockaddr_in local;
            memset(&local, 0, sizeof(local));
            local.sin_family = AF_INET;
            local.sin_port = htons((unsigned short)local_port);
            bind(fd, (struct sockaddr *)&local, sizeof(local));
        }
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        if (fd < 0 || connect(fd, res->ai_addr, res->ai_addrlen) != 0) {
            if (fd >= 0) close(fd);
            freeaddrinfo(res);
            set_err("connect failed");
            return -1;
        }
        freeaddrinfo(res);
    }
    if (probe) {
        close(fd);
        return 0;
    }
    for (;;) {
        fd_set rf;
        char buf[4096];
        int maxfd = fd > fd_in ? fd : fd_in;
        int rc;
        FD_ZERO(&rf);
        FD_SET(fd, &rf);
        if (fd_in >= 0) FD_SET(fd_in, &rf);
        rc = select(maxfd + 1, &rf, NULL, NULL, &tv);
        if (rc <= 0) break;
        if (FD_ISSET(fd, &rf)) {
            ssize_t r = recv(fd, buf, sizeof(buf), 0);
            if (r <= 0) break;
            if (fd_out >= 0) lb_write(fd_out, buf, (size_t)r);
        }
        if (fd_in >= 0 && FD_ISSET(fd_in, &rf)) {
            int r = lb_read(fd_in, buf, sizeof(buf));
            if (r <= 0) break;
            if (send(fd, buf, (size_t)r, 0) < 0) break;
        }
    }
    close(fd);
    return 0;
}

int lb_seed_random(const void *buf, size_t n) {
    int fd = open("/dev/urandom", O_WRONLY);
    if (fd < 0) return 0;
    if (write(fd, buf, n) < 0) {
        close(fd);
        return 0;
    }
    close(fd);
    return 0;
}
