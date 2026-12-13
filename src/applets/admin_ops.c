#include "internal.h"
#include "cmdutil.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static int run_rest(lb_ctx_t *ctx, int argc, char **argv, int start) {
    if (start >= argc) return 1;
    return lb_exec_argv(ctx, argc - start, argv + start);
}

int lb_applet_stty(lb_ctx_t *ctx, int argc, char **argv) {
    char buf[256];
    int i;
    if (argc < 2) {
        if (lb_stty_show(ctx->fd_in, buf, sizeof(buf)) != 0) return lb_fail_cmd(ctx, "stty");
        return lb_puts_fd(ctx->fd_out, buf) == 0 ? 0 : 1;
    }
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "rows") == 0 || strcmp(argv[i], "cols") == 0) {
            int rows = 0, cols = 0;
            char line[32];
            if (lb_term_size(ctx->fd_in, &rows, &cols) != 0) return lb_fail_cmd(ctx, "stty");
            snprintf(line, sizeof(line), "%d\n", strcmp(argv[i], "rows") == 0 ? rows : cols);
            lb_puts_fd(ctx->fd_out, line);
        } else if (lb_stty_set(ctx->fd_in, argv[i]) != 0) {
            return lb_fail_cmd(ctx, "stty");
        }
    }
    return 0;
}

int lb_applet_setsid(lb_ctx_t *ctx, int argc, char **argv) {
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "setsid: missing command\n");
        return 1;
    }
    if (lb_setsid() != 0) return lb_fail_cmd(ctx, "setsid");
    return run_rest(ctx, argc, argv, 1);
}

int lb_applet_cttyhack(lb_ctx_t *ctx, int argc, char **argv) {
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "cttyhack: missing command\n");
        return 1;
    }
    lb_ctty_attach();
    return run_rest(ctx, argc, argv, 1);
}

int lb_applet_groups(lb_ctx_t *ctx, int argc, char **argv) {
    char buf[1024];
    (void)argc;
    (void)argv;
    if (lb_groups(buf, sizeof(buf)) != 0) return lb_fail_cmd(ctx, "groups");
    return lb_puts_fd(ctx->fd_out, buf) == 0 ? 0 : 1;
}

int lb_applet_nohup(lb_ctx_t *ctx, int argc, char **argv) {
    int saved_out = ctx->fd_out;
    int saved_err = ctx->fd_err;
    int file = -1;
    int rc;
    char path[LB_PATH_MAX];
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "nohup: missing command\n");
        return 1;
    }
    lb_ignore_hup();
    if (lb_isatty(ctx->fd_out)) {
        if (lb_path_resolve(ctx, "nohup.out", path, sizeof(path)) == 0) {
            file = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_APPEND, 0600);
            if (file >= 0) {
                ctx->fd_out = file;
                if (lb_isatty(saved_err)) ctx->fd_err = file;
            }
        }
    }
    rc = run_rest(ctx, argc, argv, 1);
    ctx->fd_out = saved_out;
    ctx->fd_err = saved_err;
    if (file >= 0) lb_close(file);
    return rc;
}

int lb_applet_nice(lb_ctx_t *ctx, int argc, char **argv) {
    int inc = 10;
    int start = 1;
    if (argc >= 3 && strcmp(argv[1], "-n") == 0) {
        inc = atoi(argv[2]);
        start = 3;
    }
    if (start >= argc) {
        lb_puts_fd(ctx->fd_err, "nice: missing command\n");
        return 1;
    }
    lb_nice(inc);
    return run_rest(ctx, argc, argv, start);
}

static int spawn_command(lb_ctx_t *ctx, int argc, char **argv, lb_proc_t *proc) {
    lb_spawn_opts_t opt;
    char self[LB_PATH_MAX];
    const char **av;
    int i, n;
    int applet = lb_applet_lookup(argv[0]) != NULL;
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
    i = lb_spawn(&opt, proc);
    free(av);
    return i;
}

int lb_applet_timeout(lb_ctx_t *ctx, int argc, char **argv) {
    int seconds;
    lb_proc_t proc;
    long long start;
    int status = 1;
    if (argc < 3) {
        lb_puts_fd(ctx->fd_err, "timeout: missing operand\n");
        return 1;
    }
    seconds = atoi(argv[1]);
    if (seconds < 0) seconds = 0;
    if (spawn_command(ctx, argc - 2, argv + 2, &proc) != 0) {
        return run_rest(ctx, argc, argv, 2);
    }
    start = lb_now_ms();
    for (;;) {
        int wr = lb_wait_pid(&proc, &status, 1);
        if (wr < 0) return 1;
        if (wr > 0) return status;
        if (lb_now_ms() - start >= (long long)seconds * 1000) {
            lb_kill(proc.id, 15);
            lb_wait(&proc, &status);
            return 124;
        }
        lb_sleep_ms(20);
    }
}

static int name_hit(const char *proc, const char *want) {
    return strstr(proc, want) != NULL || strcmp(proc, want) == 0;
}

int lb_applet_pgrep(lb_ctx_t *ctx, int argc, char **argv) {
    lb_ps_t *list = NULL;
    int n = 0, i, found = 0;
    if (argc < 2) return 1;
    if (lb_ps_list(&list, &n) != 0) return lb_fail_cmd(ctx, "pgrep");
    for (i = 0; i < n; i++) {
        char line[32];
        if (!name_hit(list[i].name, argv[1])) continue;
        snprintf(line, sizeof(line), "%d\n", list[i].pid);
        lb_puts_fd(ctx->fd_out, line);
        found = 1;
    }
    lb_ps_free(list);
    return found ? 0 : 1;
}

int lb_applet_pkill(lb_ctx_t *ctx, int argc, char **argv) {
    lb_ps_t *list = NULL;
    int n = 0, i, found = 0;
    if (argc < 2) return 1;
    if (lb_ps_list(&list, &n) != 0) return lb_fail_cmd(ctx, "pkill");
    for (i = 0; i < n; i++) {
        if (!name_hit(list[i].name, argv[1])) continue;
        if (list[i].pid == lb_getpid()) continue;
        lb_kill(list[i].pid, 15);
        found = 1;
    }
    lb_ps_free(list);
    return found ? 0 : 1;
}

int lb_applet_lsmod(lb_ctx_t *ctx, int argc, char **argv) {
    char *buf = malloc(64 * 1024);
    (void)argc;
    (void)argv;
    if (!buf) return 1;
    if (lb_lsmod(buf, 64 * 1024) != 0) {
        free(buf);
        return lb_fail_cmd(ctx, "lsmod");
    }
    lb_puts_fd(ctx->fd_out, buf);
    free(buf);
    return 0;
}

static long long days_from_civil(int y, int m, int d) {
    int era;
    unsigned yoe, doy, doe;
    y -= m <= 2;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = (unsigned)(y - era * 400);
    doy = (unsigned)((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1);
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (long long)era * 146097 + (long long)doe - 719468;
}

int lb_applet_hwclock(lb_ctx_t *ctx, int argc, char **argv) {
    int op = 0;
    char buf[64];
    if (argc >= 2 && strcmp(argv[1], "-w") == 0) op = 1;
    else if (argc >= 2 && strcmp(argv[1], "-s") == 0) op = 2;
    if (lb_hwclock(op, buf, sizeof(buf)) != 0) return lb_fail_cmd(ctx, "hwclock");
    if (op == 0) lb_puts_fd(ctx->fd_out, buf);
    return 0;
}

int lb_applet_logger(lb_ctx_t *ctx, int argc, char **argv) {
    char msg[1024];
    int i;
    msg[0] = 0;
    for (i = 1; i < argc; i++) {
        if (msg[0]) strncat(msg, " ", sizeof(msg) - strlen(msg) - 1);
        strncat(msg, argv[i], sizeof(msg) - strlen(msg) - 1);
    }
    if (lb_syslog(msg) != 0) return lb_fail_cmd(ctx, "logger");
    return 0;
}

int lb_applet_route(lb_ctx_t *ctx, int argc, char **argv) {
    char buf[8192];
    if (argc >= 2 && strcmp(argv[1], "add") == 0) {
        const char *dest = "default";
        const char *gw = "";
        const char *dev = "";
        int i;
        if (argc >= 3) dest = argv[2];
        for (i = 3; i < argc; i++) {
            if (strcmp(argv[i], "gw") == 0 && i + 1 < argc) gw = argv[++i];
            else if (strcmp(argv[i], "dev") == 0 && i + 1 < argc) dev = argv[++i];
        }
        if (lb_route_add(dest, gw, dev) != 0) return lb_fail_cmd(ctx, "route");
        return 0;
    }
    if (lb_ip_route(buf, sizeof(buf)) != 0) return lb_fail_cmd(ctx, "route");
    return lb_puts_fd(ctx->fd_out, buf) == 0 ? 0 : 1;
}

long long lb_date_parse(const char *s);

long long lb_date_parse(const char *s) {
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, se = 0;
    if (!s) return -1;
    if (s[0] == '@') return atoll(s + 1);
    if (sscanf(s, "%d-%d-%d %d:%d:%d", &y, &mo, &d, &h, &mi, &se) >= 3 ||
        sscanf(s, "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &se) >= 3) {
        return days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + se;
    }
    return -1;
}
