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
