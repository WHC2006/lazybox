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
#define LB_O_NOFOLLOW 32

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
    int64_t ino;
    int nlink;
    int uid;
    int gid;
    int64_t dev;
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

typedef struct {
    int pid;
    int ppid;
    char name[64];
} lb_ps_t;

int lb_chmod(const char *path, unsigned mode);
int lb_chown(const char *path, int uid, int gid);
int lb_lookup_user(const char *name, int *uid, int *gid);
int lb_lookup_group(const char *name, int *gid);
int lb_link(const char *target, const char *name);
int lb_symlink(const char *target, const char *name);
int lb_mknod(const char *path, unsigned mode, unsigned major, unsigned minor);
int lb_mount(const char *src, const char *dst, const char *fstype, unsigned long flags, const char *data);
int lb_umount(const char *path);
/* flags: LB_UMOUNT_FORCE, LB_UMOUNT_LAZY (may be combined). */
#define LB_UMOUNT_FORCE 1
#define LB_UMOUNT_LAZY  2
int lb_umount2(const char *path, int flags);
int lb_mount_move(const char *from, const char *to);
int lb_mounts(char *buf, size_t n);
int lb_chroot(const char *path);
int lb_pivot_root(const char *new_root, const char *put_old);
int lb_chdir_path(const char *path);
int lb_insmod(const char *path, const char *params);
int lb_rmmod(const char *name);
int lb_losetup(const char *dev, const char *file, int attach);
int lb_losetup_list(char *buf, size_t n);
int lb_sync(void);
int lb_reboot(int action);
int lb_dmesg(char *buf, size_t n);
int lb_ps_list(lb_ps_t **out, int *count);
void lb_ps_free(lb_ps_t *list);
int lb_hostname(char *buf, size_t n, const char *set);
int lb_meminfo(unsigned long *total_kb, unsigned long *avail_kb);
int lb_uptime(double *seconds);
int lb_ifconfig_list(char *buf, size_t n);
int lb_ifconfig_set(const char *name, const char *addr, int up);
int lb_ip_addr_add(const char *name, const char *addr);
int lb_ip_addr_del(const char *name, const char *addr);
int lb_ip_route(char *buf, size_t n);
int lb_dhcp(const char *iface, char *out, size_t n);
int lb_ping(const char *host, int count, char *out, size_t n);
int lb_wait_any(int *pid, int *status);
int lb_self_exe(char *buf, size_t n);
int lb_readlink(const char *path, char *buf, size_t n);
int lb_realpath(const char *path, char *buf, size_t n);
int lb_fs_usage(const char *path, unsigned long *total_kb, unsigned long *avail_kb);
int lb_identity(int *uid, int *euid, int *gid, int *egid, char *user, size_t n);
int lb_ttyname(int fd, char *buf, size_t n);
int lb_stty_show(int fd, char *buf, size_t n);
int lb_stty_set(int fd, const char *op);
int lb_term_size(int fd, int *rows, int *cols);
int lb_setsid(void);
int lb_ctty_attach(void);
int lb_groups(char *buf, size_t n);
int lb_ignore_hup(void);
int lb_nice(int inc);
int lb_lsmod(char *buf, size_t n);
int lb_set_epoch(long long epoch);
int lb_hwclock(int op, char *buf, size_t n);
int lb_syslog(const char *msg);
int lb_route_add(const char *dest, const char *gw, const char *dev);
int lb_route_del(const char *dest, const char *gw, const char *dev);
int lb_http_get(const char *url, char **body, size_t *len);
int lb_tcp_relay(const char *host, int port, int listen_mode, int fd_in, int fd_out);
int lb_mkfifo(const char *path, unsigned mode);
int lb_truncate(const char *path, long long size);
int lb_fsync_path(const char *path);
int lb_nproc(void);
int lb_hostid(char *buf, size_t n);
int lb_arch(char *buf, size_t n);
void lb_sleep_us(unsigned us);
int lb_fallocate(const char *path, long long size);
int lb_term_save(int fd);
int lb_term_raw(int fd);
int lb_term_restore(int fd);

typedef struct {
    int pid;
    int ppid;
    int uid;
    char state;
    char name[64];
    unsigned long vsz_kb;
    unsigned long rss_kb;
    unsigned long cpu_ticks;
} lb_procinfo_t;

int lb_procinfo_list(lb_procinfo_t **out, int *count);
void lb_procinfo_free(lb_procinfo_t *list);
int lb_pid_exists(int pid);
int lb_proc_cwd(int pid, char **out);
int lb_proc_maps(int pid, char **out);
int lb_proc_fds(int pid, char **out);
int lb_fuser_path(const char *path, int *pids, int cap, int *count);
int lb_renice(int pid, int value);
int lb_taskset(int pid, int set, unsigned long *mask);
int lb_ionice(int pid, int *cls, int *prio);
int lb_chrt(int pid, int *policy, int *prio);
int lb_sysctl_get(const char *name, char *buf, size_t n);
int lb_sysctl_set(const char *name, const char *value);
int lb_sysctl_list(char *buf, size_t n);
int lb_loadavg(double *a, double *b, double *c);
int lb_cpu_stat(unsigned long *user, unsigned long *nicev, unsigned long *sys, unsigned long *idle);
int lb_diskstats(char *buf, size_t n);
int lb_who_list(char *buf, size_t n);
int lb_last_list(char *buf, size_t n);
void lb_text_free(char *text);
int lb_setuid(int uid);
int lb_setgid(int gid);
long long lb_seek(int fd, long long off, int whence);
int lb_is_mountpoint(const char *path);
int lb_swapon(const char *path, int enable);
int lb_swap_list(char *buf, size_t n);
int lb_block_bytes(const char *path, unsigned long long *bytes);
int lb_list_blocks(char *buf, size_t n);
int lb_fstrim(const char *path);
int lb_blkdiscard(const char *path);
int lb_file_flags(const char *path, unsigned *flags, int set);
int lb_eject(const char *path);
int lb_freeramdisk(const char *path);
int lb_resolve(const char *host, int ipv6, char *out, size_t n);
int lb_tcp_connect(const char *host, int port);
int lb_tcp_listen(const char *host, int port, int *bound_port);
int lb_tcp_accept(int fd);
int lb_udp_exchange(const char *host, int port, const void *req, size_t reqn, void *rep, size_t repn, int timeout_ms);
int lb_net_table(const char *name, char *buf, size_t n);
int lb_ping6(const char *host, int count, char *out, size_t n);
int lb_ulimit(int which, long long *value, int set);
int lb_times(double *user, double *sys);
int lb_vt_switch(int n);
int lb_vt_dealloc(int n);
int lb_fgconsole(int *n);
int lb_kbd_mode(int set, int *mode);
int lb_console_beep(int freq, int ms);

int lb_flock_fd(int fd, int shared, int unlock, int nonblock);
int lb_xattr_list(const char *path, char *buf, size_t n, int nofollow);
int lb_xattr_get(const char *path, const char *name, void *buf, size_t n, int nofollow);
int lb_xattr_set(const char *path, const char *name, const void *buf, size_t n, int nofollow);
int lb_xattr_remove(const char *path, const char *name, int nofollow);
int lb_junction(const char *target, const char *name);
int lb_random(void *buf, size_t n);
long long lb_epoch_sec(void);
int lb_utime(const char *path, long long atime, long long mtime);
int lb_file_times(const char *path, long long *atime, long long *mtime, long long *ctime);
int lb_sysfs_list(const char *kind, char *buf, size_t n);
int lb_mesg(int set, int *enabled);
int lb_drop_priv(void);
int lb_is_elevated(void);
int lb_partprobe(const char *path);
int lb_fsfreeze(const char *path, int freeze);
int lb_fdflush(const char *path);
int lb_setarch(int bits);
int lb_unshare(int flags);
int lb_nsenter(int pid, int flags);
int lb_ipcs_list(char *buf, size_t n);
int lb_ipcrm(const char *kind, int id);
int lb_adjtimex(char *buf, size_t n, int set, long offset);
int lb_rfkill_list(char *buf, size_t n);
int lb_runlevel(char *buf, size_t n);
int lb_wall(const char *msg);
int lb_seed_random(const void *buf, size_t n);
int lb_personality_bits(void);
int lb_fs_info(const char *path, unsigned long *total_kb, unsigned long *avail_kb,
               unsigned long *inodes, unsigned long *ifree, char *type, size_t typen);
int lb_group_ids(char *buf, size_t n);
int lb_group_name(int gid, char *buf, size_t n);
int lb_http_get_opt(const char *url, char **body, size_t *len, const char *extra, int timeout_ms,
                    long long offset);
int lb_http_get_ex(const char *url, char **body, size_t *len, const char *extra, int timeout_ms,
                   long long offset, int *status_out, char *location, size_t location_n);
int lb_nc_relay(const char *host, int port, int listen_mode, int udp, int local_port, int timeout_ms,
                int probe, int fd_in, int fd_out);
int lb_sock_read(int fd, void *buf, size_t n);
int lb_sock_write(int fd, const void *buf, size_t n);
int lb_wait_io(int sock, int other, int timeout_ms, int *sock_ready, int *other_ready);

#ifdef __cplusplus
}
#endif

#endif
