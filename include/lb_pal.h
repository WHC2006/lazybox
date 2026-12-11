#ifndef LB_PAL_H
#define LB_PAL_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LB_PATH_MAX 4096
#define LB_NAME_MAX 1024

/* Open flags. Paths are UTF-8; '/' and '\\' are both accepted as separators. */
#define LB_O_RDONLY 0
#define LB_O_WRONLY 1
#define LB_O_RDWR   2
#define LB_O_CREAT  4
#define LB_O_TRUNC  8
#define LB_O_APPEND 16

#define LB_S_IFDIR 0040000
#define LB_S_IFREG 0100000
#define LB_S_IFLNK 0120000

typedef struct {
    unsigned mode;
    int64_t size;
    int64_t mtime; /* seconds since Unix epoch, UTC */
    int is_dir;
    int is_lnk;
    int is_reg;
    int readonly;
} lb_stat_t;

typedef struct {
    char name[LB_NAME_MAX];
} lb_dirent_t;

typedef struct lb_dir lb_dir_t;

typedef struct {
    intptr_t handle;
    int id;
} lb_proc_t;

typedef struct {
    const char *const *argv; /* UTF-8; argv[0] is the executable or command name */
    const char *const *envp; /* NULL-terminated KEY=VALUE list; NULL inherits the process environment */
    const char *cwd;         /* child working directory; NULL inherits */
    int fd_in;               /* PAL fd, or -1 to inherit inherit_in */
    int fd_out;
    int fd_err;
    int inherit_in;          /* used when the corresponding fd is -1 */
    int inherit_out;
    int inherit_err;
    int background;
    int new_group;
} lb_spawn_opts_t;

typedef struct lb_thread lb_thread_t;
typedef void (*lb_thread_fn)(void *arg);

void lb_pal_init(void);
/* Standalone programs call this so text mode does not rewrite newlines.
 * Embedding hosts leave the process standard streams unchanged. */
void lb_pal_set_binary_stdio(void);

int lb_open(const char *path, int flags, int mode);
int lb_read(int fd, void *buf, size_t n);
int lb_write(int fd, const void *buf, size_t n);
int lb_close(int fd);
int lb_dup(int fd);

int lb_stat(const char *path, lb_stat_t *st);
int lb_lstat(const char *path, lb_stat_t *st);
int lb_unlink(const char *path);
int lb_rename(const char *from, const char *to);
int lb_mkdir(const char *path);
int lb_rmdir(const char *path);
int lb_touch(const char *path);

/* Directory iteration omits "." and "..". Returns 1 when an entry is stored,
 * 0 at end, and -1 on error. */
lb_dir_t *lb_opendir(const char *path);
int lb_readdir(lb_dir_t *dir, lb_dirent_t *ent);
int lb_closedir(lb_dir_t *dir);

int lb_pipe(int fds[2]);

int lb_spawn(const lb_spawn_opts_t *opts, lb_proc_t *out_proc);
int lb_wait(lb_proc_t *proc, int *status);
int lb_wait_pid(lb_proc_t *proc, int *status, int nohang);
int lb_spawn_not_found(void);

int lb_isatty(int fd);
int lb_getpid(void);
/* Sleep for at least ms milliseconds (used by the sleep applet). */
void lb_sleep_ms(unsigned ms);
/* Milliseconds on a monotonic clock (used by the time applet). */
long long lb_now_ms(void);
int lb_umask(int mask, int set);
int lb_setpgid(int pid, int pgid);
int lb_tcgetpgrp(int fd);
int lb_tcsetpgrp(int fd, int pgrp);
int lb_kill(int pid, int sig);
int lb_kill_group(int pid, int sig);

int lb_getcwd(char *buf, size_t n);
/* Snapshot of the process environment as KEY=VALUE strings. Caller frees with lb_env_free. */
char **lb_env_snapshot(void);
void lb_env_free(char **env);

int lb_thread_create(lb_thread_t **out, lb_thread_fn fn, void *arg);
int lb_thread_join(lb_thread_t *thread);

const char *lb_last_error(void);

#ifdef __cplusplus
}
#endif

#endif
