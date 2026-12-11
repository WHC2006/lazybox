#ifndef LB_INTERNAL_H
#define LB_INTERNAL_H

#include "lb_pal.h"
#include "lazybox.h"

#include <stddef.h>

typedef struct {
    char *name;
    char *value;
    int exported;
    int readonly;
} lb_var_t;

typedef struct {
    int id;
    int pid;
    int status;
    int done;
    int running;
    lb_proc_t proc;
    int has_proc;
    void *thread;
    char *cmd;
} lb_job_t;

typedef struct {
    char cwd[LB_PATH_MAX];
    lb_var_t *vars;
    int var_n;
    int var_cap;
    int last_status;
    int exit_requested;
    int exit_code;
    int fd_in;
    int fd_out;
    int fd_err;
    char *arg0;
    char **args;
    int nargs;
    void *funcs;
    int func_n;
    int func_cap;
    int errexit;
    int nounset;
    int loop_depth;
    int break_n;
    int cont_n;
    int returning;
    int return_code;
    int in_func;
    int expand_error;
    int last_bg;
    lb_job_t *jobs;
    int job_n;
    int job_cap;
    int job_seq;
    void *aliases;
    int alias_n;
    char *trap_exit;
    char *trap_int;
    char *trap_term;
    int getopts_optind;
    int getopts_sub;
    int interactive;
    int in_cond;
    int keep_fds;
    void *locals;
} lb_ctx_t;

void lb_local_leave(lb_ctx_t *ctx, int depth);

int lb_pos_count(const lb_ctx_t *ctx);
const char *lb_pos_get(const lb_ctx_t *ctx, int idx);
void lb_pos_set(lb_ctx_t *ctx, int argc, char **argv, int start);
void lb_pos_clear(lb_ctx_t *ctx);
void lb_jobs_free(lb_ctx_t *ctx);
void lb_alias_free(lb_ctx_t *ctx);
int lb_var_readonly(lb_ctx_t *ctx, const char *name);
int lb_var_is_readonly(lb_ctx_t *ctx, const char *name);
int lb_sh_run_stdin(lb_ctx_t *ctx);
const char *lb_alias_get(lb_ctx_t *ctx, const char *name);

void lb_funcs_free(lb_ctx_t *ctx);
int lb_func_call(lb_ctx_t *ctx, int argc, char **argv);
int lb_func_has(lb_ctx_t *ctx, const char *name);

typedef int (*lb_applet_fn)(lb_ctx_t *ctx, int argc, char **argv);

typedef struct {
    const char *name;
    lb_applet_fn fn;
} lb_applet_ent_t;

const lb_applet_ent_t *lb_applet_lookup(const char *name);
int lb_applet_count(void);
const char *lb_applet_name(int index);

int lb_path_resolve(const lb_ctx_t *ctx, const char *in, char *out, size_t n);
int lb_path_join(const char *dir, const char *name, char *out, size_t n);
int lb_path_normalize(const char *in, char *out, size_t n);
int lb_ctx_env_get(const lb_ctx_t *ctx, const char *key, const char **val);

int lb_var_set(lb_ctx_t *ctx, const char *name, const char *value, int export_mode);
int lb_var_unset(lb_ctx_t *ctx, const char *name);
int lb_var_export(lb_ctx_t *ctx, const char *name);
char **lb_env_for_child(lb_ctx_t *ctx, char **prefix, int nprefix);
void lb_env_list_free(char **env);
void lb_vars_free(lb_ctx_t *ctx);
int lb_vars_load(lb_ctx_t *ctx);

typedef struct {
    int argc;
    char **argv;
    const char *opts;
    int optind;
    int optopt;
    char *optarg;
    int optpos;
} lb_getopt_t;

void lb_getopt_init(lb_getopt_t *g, int argc, char **argv, const char *opts);
int lb_getopt_next(lb_getopt_t *g);

int lb_applet_echo(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_printf(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_seq(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_sleep(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_tee(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_cat(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_ls(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_grep(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_mkdir(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_touch(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_cp(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_mv(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_rm(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_head(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_tail(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_wc(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_sed(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_find(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_xargs(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_sort(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_uniq(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_cut(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_tr(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_env(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_which(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_dirname(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_basename(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_sha256sum(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_md5sum(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_true(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_false(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_yes(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_date(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_uname(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_rmdir(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_expr(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_time(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_diff(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_gzip(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_tar(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_awk(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_mount(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_umount(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_chroot(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_pivot_root(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_switch_root(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_mknod(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_insmod(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_modprobe(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_rmmod(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_losetup(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_sync(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_init(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_ps(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_kill(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_killall(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_pidof(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_reboot(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_poweroff(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_halt(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_dmesg(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_chmod(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_chown(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_chgrp(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_ln(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_hostname(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_free(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_uptime(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_ifconfig(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_ip(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_udhcpc(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_ping(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_dd(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_df(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_stat(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_readlink(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_realpath(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_mktemp(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_id(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_whoami(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_tty(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_stty(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_setsid(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_cttyhack(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_groups(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_nohup(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_nice(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_timeout(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_pgrep(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_pkill(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_lsmod(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_du(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_blkid(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_cpio(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_hwclock(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_logger(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_route(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_wget(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_nc(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_pwd(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_printenv(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_test(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_install(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_mkfifo(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_unlink(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_link(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_truncate(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_fsync(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_tac(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_nl(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_paste(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_fold(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_expand(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_unexpand(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_rev(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_comm(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_split(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_cmp(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_strings(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_od(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_hexdump(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_hd(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_cksum(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_sum(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_sha1sum(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_sha512sum(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_base64(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_base32(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_uuencode(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_uudecode(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_dos2unix(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_unix2dos(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_usleep(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_nproc(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_arch(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_hostid(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_logname(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_clear(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_getopt(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_tree(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_patch(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_unzip(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_bzip2(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_bunzip2(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_bzcat(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_xz(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_unxz(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_xzcat(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_lzma(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_unlzma(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_lzcat(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_lzop(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_unlzop(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_lzopcat(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_uncompress(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_ar(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_rpm2cpio(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_rpm(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_dpkg_deb(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_dpkg(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_fallocate(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_shred(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_more(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_less(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_ed(lb_ctx_t *ctx, int argc, char **argv);
int lb_applet_vi(lb_ctx_t *ctx, int argc, char **argv);
int lb_inflate_raw(const unsigned char *in, size_t n, unsigned char **out, size_t *outn);
int lb_gunzip_mem(const unsigned char *in, size_t n, unsigned char **out, size_t *outn);
long long lb_date_parse(const char *s);
int lb_exec_argv(lb_ctx_t *ctx, int argc, char **argv);

int lb_write_all(int fd, const void *buf, size_t n);
int lb_puts_fd(int fd, const char *s);

int lb_builtin_lookup(const char *name);
int lb_builtin_run(lb_ctx_t *ctx, int argc, char **argv);

/* Parse and execute one command line. Returns the shell status. */
int lb_sh_exec_line(lb_ctx_t *ctx, const char *line);
int lb_sh_exec_script(lb_ctx_t *ctx, const char *text);
int lb_sh_run_file(lb_ctx_t *ctx, const char *path);
int lb_shell_run_file(lb_shell_t *sh, const char *path, int *exit_code);
int lb_shell_run_argv(lb_shell_t *sh, int argc, char **argv, int *exit_code);

#endif
