#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int lb_applet_run(const char *name, int argc, char **argv, int fd_in, int fd_out, int fd_err) {
    lb_ctx_t ctx;
    const lb_applet_ent_t *ap;
    lb_pal_init();
    ap = lb_applet_lookup(name);
    if (!ap) return 127;
    memset(&ctx, 0, sizeof(ctx));
    if (lb_getcwd(ctx.cwd, sizeof(ctx.cwd)) != 0) return 1;
    (void)lb_drive_cwd_set(&ctx, ctx.cwd);
    ctx.vars_pending = 1;
    ctx.fd_in = fd_in;
    ctx.fd_out = fd_out;
    ctx.fd_err = fd_err;
    {
        int rc = ap->fn(&ctx, argc, argv);
        lb_vars_free(&ctx);
        lb_drive_cwd_clear(&ctx);
        return rc;
    }
}

#if !LB_WITH_SHELL

static void shell_missing(void) {
    lb_puts_fd(2, "lazybox: shell is not included in this build\n");
}

lb_shell_t *lb_shell_new(const lb_shell_opts_t *opts) {
    (void)opts;
    return calloc(1, 1);
}

void lb_shell_free(lb_shell_t *sh) {
    free(sh);
}

int lb_shell_run(lb_shell_t *sh, const char *cmd, lb_run_result_t *out, size_t max_out) {
    (void)sh;
    (void)cmd;
    (void)max_out;
    if (out) memset(out, 0, sizeof(*out));
    shell_missing();
    if (out) out->exit_code = 1;
    return -1;
}

void lb_run_result_free(lb_run_result_t *r) {
    if (!r) return;
    free(r->out);
    free(r->err);
    r->out = NULL;
    r->err = NULL;
}

int lb_shell_capture(lb_shell_t *sh, const char *cmd, const char *cwd, size_t max_out,
                     lb_capture_result_t *out) {
    (void)sh;
    (void)cmd;
    (void)cwd;
    (void)max_out;
    if (out) memset(out, 0, sizeof(*out));
    shell_missing();
    return -1;
}

void lb_capture_result_free(lb_capture_result_t *r) {
    if (!r) return;
    free(r->text);
    r->text = NULL;
    r->len = 0;
}

int lb_shell_run_fds(lb_shell_t *sh, const char *cmd, int fd_in, int fd_out, int fd_err, int *exit_code) {
    char buf[4096];
    char *argv[128];
    int argc = 0;
    char *p;
    (void)sh;
    (void)fd_in;
    if (!cmd) return -1;
    snprintf(buf, sizeof(buf), "%s", cmd);
    p = buf;
    while (*p && argc < 127) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        argv[argc++] = p;
        while (*p && *p != ' ' && *p != '\t') p++;
        if (*p) *p++ = 0;
    }
    argv[argc] = NULL;
    if (argc == 0) {
        if (exit_code) *exit_code = 0;
        return 0;
    }
    if (!lb_applet_lookup(argv[0])) {
        lb_puts_fd(fd_err, "lazybox: shell is not included in this build\n");
        if (exit_code) *exit_code = 127;
        return 0;
    }
    {
        int rc = lb_applet_run(argv[0], argc, argv, fd_in, fd_out, fd_err);
        if (exit_code) *exit_code = rc;
    }
    return 0;
}

int lb_shell_run_file(lb_shell_t *sh, const char *path, int *exit_code) {
    (void)sh;
    (void)path;
    shell_missing();
    if (exit_code) *exit_code = 1;
    return 0;
}

int lb_shell_run_argv(lb_shell_t *sh, int argc, char **argv, int *exit_code) {
    (void)sh;
    (void)argc;
    (void)argv;
    shell_missing();
    if (exit_code) *exit_code = 1;
    return 0;
}

int lb_exec_argv(lb_ctx_t *ctx, int argc, char **argv) {
    const lb_applet_ent_t *ap;
    if (!ctx || argc <= 0 || !argv || !argv[0]) return 0;
    ap = lb_applet_lookup(argv[0]);
    if (ap) return ap->fn(ctx, argc, argv);
    lb_puts_fd(ctx->fd_err, argv[0]);
    lb_puts_fd(ctx->fd_err, ": not found\n");
    return 127;
}

int lb_builtin_lookup(const char *name) {
    (void)name;
    return 0;
}

int lb_sh_exec_line(lb_ctx_t *ctx, const char *line) {
    (void)ctx;
    (void)line;
    return 1;
}

int lb_sh_exec_script(lb_ctx_t *ctx, const char *text) {
    (void)ctx;
    (void)text;
    return 1;
}

int lb_sh_run_file(lb_ctx_t *ctx, const char *path) {
    (void)ctx;
    (void)path;
    return 1;
}

int lb_sh_run_stdin(lb_ctx_t *ctx) {
    (void)ctx;
    return 1;
}

#endif
