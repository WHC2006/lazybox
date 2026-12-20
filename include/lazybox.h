#ifndef LAZYBOX_H
#define LAZYBOX_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct lb_shell lb_shell_t;

typedef struct {
    const char *cwd; /* NULL uses the process working directory */
} lb_shell_opts_t;

typedef struct {
    char *out;
    size_t out_len;
    char *err;
    size_t err_len;
    int exit_code;
} lb_run_result_t;

lb_shell_t *lb_shell_new(const lb_shell_opts_t *opts);
void lb_shell_free(lb_shell_t *sh);

/* Capture stdout and stderr separately. max_out 0 means 512 KiB per stream.
 * Non-interactive: one command string, not a REPL. */
int lb_shell_run(lb_shell_t *sh, const char *cmd, lb_run_result_t *out, size_t max_out);
void lb_run_result_free(lb_run_result_t *r);

typedef struct {
    char *text;
    size_t len;
    int exit_code;
    int truncated;
} lb_capture_result_t;

/* Capture stdout and stderr together, in write order.
 * cwd NULL or empty keeps the shell's current virtual directory.
 * max_out 0 means 512 KiB. Excess output is discarded and truncated is set.
 * Non-interactive single command (same class as lb_shell_run / run_fds). */
int lb_shell_capture(lb_shell_t *sh, const char *cmd, const char *cwd, size_t max_out,
                     lb_capture_result_t *out);
void lb_capture_result_free(lb_capture_result_t *r);

/* Run with explicit PAL file descriptors. Non-interactive single command. */
int lb_shell_run_fds(lb_shell_t *sh, const char *cmd, int fd_in, int fd_out, int fd_err, int *exit_code);

/* Run argv as a shell invocation (sh [-c cmd] [args...] / script / -s).
 * Covers interactive login shells when stdin is a tty. */
int lb_shell_run_argv(lb_shell_t *sh, int argc, char **argv, int *exit_code);

/* Run a shell script file. */
int lb_shell_run_file(lb_shell_t *sh, const char *path, int *exit_code);

/* Run a registered applet in the current process. Returns the applet status. */
int lb_applet_run(const char *name, int argc, char **argv, int fd_in, int fd_out, int fd_err);

int lb_applet_known(const char *name);

/* Multicall entry used by the standalone binary and by hosts that exec
 * themselves as a PTY slave (e.g. hermit --lazybox-sh → lb_dispatch_main).
 * Initializes PAL and binary stdio the same way main() does. */
int lb_dispatch_main(int argc, char **argv);

#ifdef __cplusplus
}
#endif

#endif
