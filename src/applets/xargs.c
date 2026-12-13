#include "internal.h"
#include "textio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int xargs_spawn(lb_ctx_t *ctx, int argc, char **argv, lb_proc_t *proc) {
    lb_spawn_opts_t opt;
    char self[LB_PATH_MAX];
    const char **av;
    int i, n;
    int applet = lb_applet_lookup(argv[0]) != NULL || lb_builtin_lookup(argv[0]);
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

static int xargs_run(lb_ctx_t *ctx, int argc, char **argv, int parallel, int *nrun, lb_proc_t *slots,
                     int *active, int *rc) {
    int i;
    if (parallel <= 1) {
        int r = lb_exec_argv(ctx, argc, argv);
        if (r != 0) *rc = r;
        return 0;
    }
    while (*nrun >= parallel) {
        int progressed = 0;
        for (i = 0; i < parallel; i++) {
            int st = 0;
            if (!active[i]) continue;
            if (lb_wait_pid(&slots[i], &st, 1) == 1) {
                active[i] = 0;
                (*nrun)--;
                if (st != 0) *rc = st;
                progressed = 1;
                break;
            }
        }
        if (!progressed) lb_sleep_ms(5);
    }
    for (i = 0; i < parallel; i++) {
        if (active[i]) continue;
        if (xargs_spawn(ctx, argc, argv, &slots[i]) != 0) {
            int r = lb_exec_argv(ctx, argc, argv);
            if (r != 0) *rc = r;
            return 0;
        }
        active[i] = 1;
        (*nrun)++;
        return 0;
    }
    return 0;
}

static void xargs_wait_all(int parallel, int *nrun, lb_proc_t *slots, int *active, int *rc) {
    while (*nrun > 0) {
        int i, progressed = 0;
        for (i = 0; i < parallel; i++) {
            int st = 0;
            if (!active[i]) continue;
            if (lb_wait_pid(&slots[i], &st, 1) == 1) {
                active[i] = 0;
                (*nrun)--;
                if (st != 0) *rc = st;
                progressed = 1;
            }
        }
        if (!progressed) lb_sleep_ms(5);
    }
}

int lb_applet_xargs(lb_ctx_t *ctx, int argc, char **argv) {
    char *data = NULL;
    size_t len = 0, cap = 0;
    char buf[4096];
    char **args = NULL;
    int nargs = 0, capn = 0;
    int i, rc = 0;
    char *p;
    int maxn = 0;
    const char *repl = NULL;
    int zero = 0, no_run = 0;
    int parallel = 1;
    int cmd_start = 1;
    lb_proc_t *slots = NULL;
    int *active = NULL;
    int nrun = 0;
    while (cmd_start < argc && argv[cmd_start][0] == '-') {
        const char *a = argv[cmd_start];
        if (strcmp(a, "-n") == 0 && cmd_start + 1 < argc) {
            maxn = atoi(argv[cmd_start + 1]);
            cmd_start += 2;
        } else if (strncmp(a, "-n", 2) == 0 && a[2] >= '0' && a[2] <= '9') {
            maxn = atoi(a + 2);
            cmd_start++;
        } else if (strcmp(a, "-I") == 0 && cmd_start + 1 < argc) {
            repl = argv[cmd_start + 1];
            cmd_start += 2;
        } else if (strncmp(a, "-I", 2) == 0 && a[2]) {
            repl = a + 2;
            cmd_start++;
        } else if (strcmp(a, "-0") == 0) {
            zero = 1;
            cmd_start++;
        } else if (strcmp(a, "-r") == 0) {
            no_run = 1;
            cmd_start++;
        } else if (strcmp(a, "-P") == 0 && cmd_start + 1 < argc) {
            parallel = atoi(argv[cmd_start + 1]);
            if (parallel < 1) parallel = 1;
            cmd_start += 2;
        } else if (strncmp(a, "-P", 2) == 0 && a[2] >= '0' && a[2] <= '9') {
            parallel = atoi(a + 2);
            if (parallel < 1) parallel = 1;
            cmd_start++;
        } else {
            break;
        }
    }
    if (parallel > 1) {
        slots = calloc((size_t)parallel, sizeof(lb_proc_t));
        active = calloc((size_t)parallel, sizeof(int));
        if (!slots || !active) {
            free(slots);
            free(active);
            return 1;
        }
    }
    for (;;) {
        int r = lb_read(ctx->fd_in, buf, sizeof(buf));
        if (r < 0) {
            free(data);
            free(slots);
            free(active);
            return 1;
        }
        if (r == 0) break;
        if (len + (size_t)r + 1 > cap) {
            size_t nc = cap ? cap * 2 : 256;
            char *nd;
            while (nc < len + (size_t)r + 1) nc *= 2;
            nd = realloc(data, nc);
            if (!nd) {
                free(data);
                free(slots);
                free(active);
                return 1;
            }
            data = nd;
            cap = nc;
        }
        memcpy(data + len, buf, (size_t)r);
        len += (size_t)r;
    }
    if (!data) data = calloc(1, 1);
    data[len] = 0;
    p = data;
    if (repl) {
        char *line = data;
        int base = argc > cmd_start ? argc - cmd_start : 1;
        size_t rlen = strlen(repl);
        while (*line) {
            char *nl = strchr(line, '\n');
            char **run;
            char **owned;
            int k, total;
            if (nl) *nl = 0;
            if (*line) {
                total = base > 0 ? base : 1;
                run = calloc((size_t)total + 1, sizeof(char *));
                owned = calloc((size_t)total + 1, sizeof(char *));
                if (!run || !owned) {
                    free(run);
                    free(owned);
                    break;
                }
                if (argc > cmd_start) {
                    for (k = cmd_start; k < argc; k++) {
                        const char *src = argv[k];
                        const char *hit = strstr(src, repl);
                        int idx = k - cmd_start;
                        if (strcmp(src, repl) == 0) {
                            run[idx] = line;
                        } else if (hit) {
                            size_t pre = (size_t)(hit - src);
                            size_t post = strlen(hit + rlen);
                            size_t need = pre + strlen(line) + post + 1;
                            owned[idx] = malloc(need);
                            if (owned[idx]) {
                                memcpy(owned[idx], src, pre);
                                memcpy(owned[idx] + pre, line, strlen(line));
                                memcpy(owned[idx] + pre + strlen(line), hit + rlen, post + 1);
                                run[idx] = owned[idx];
                            } else {
                                run[idx] = (char *)src;
                            }
                        } else {
                            run[idx] = (char *)src;
                        }
                    }
                } else {
                    run[0] = "echo";
                    run[1] = line;
                    total = 2;
                }
                xargs_run(ctx, total, run, parallel, &nrun, slots, active, &rc);
                for (k = 0; k < total; k++) free(owned[k]);
                free(owned);
                free(run);
            }
            if (!nl) break;
            line = nl + 1;
        }
        xargs_wait_all(parallel, &nrun, slots, active, &rc);
        free(args);
        free(data);
        free(slots);
        free(active);
        return rc;
    }
    while (*p) {
        char *start;
        if (zero) {
            if (!*p) break;
            start = p;
            while (*p) p++;
            if (p < data + len) p++;
        } else {
            while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
            if (!*p) break;
            start = p;
            while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') p++;
            if (*p) *p++ = 0;
        }
        if (nargs == capn) {
            int nc = capn ? capn * 2 : 8;
            char **na = realloc(args, (size_t)nc * sizeof(char *));
            if (!na) break;
            args = na;
            capn = nc;
        }
        args[nargs++] = start;
    }
    if (nargs == 0 && no_run) {
        free(args);
        free(data);
        free(slots);
        free(active);
        return 0;
    }
    {
        int base = argc > cmd_start ? argc - cmd_start : 1;
        int pos = 0;
        rc = 0;
        if (maxn <= 0) maxn = nargs > 0 ? nargs : 1;
        if (nargs == 0) {
            char **run = calloc((size_t)base + 1, sizeof(char *));
            if (!run) {
                free(args);
                free(data);
                free(slots);
                free(active);
                return 1;
            }
            if (argc > cmd_start) {
                for (i = cmd_start; i < argc; i++) run[i - cmd_start] = argv[i];
            } else {
                run[0] = "echo";
            }
            xargs_run(ctx, base, run, parallel, &nrun, slots, active, &rc);
            free(run);
        }
        while (pos < nargs) {
            int take = nargs - pos;
            int total;
            char **run;
            if (take > maxn) take = maxn;
            total = base + take;
            run = calloc((size_t)total + 1, sizeof(char *));
            if (!run) {
                free(args);
                free(data);
                free(slots);
                free(active);
                return 1;
            }
            if (argc > cmd_start) {
                for (i = cmd_start; i < argc; i++) run[i - cmd_start] = argv[i];
            } else {
                run[0] = "echo";
            }
            for (i = 0; i < take; i++) run[base + i] = args[pos + i];
            xargs_run(ctx, total, run, parallel, &nrun, slots, active, &rc);
            free(run);
            pos += take;
        }
        xargs_wait_all(parallel, &nrun, slots, active, &rc);
    }
    free(args);
    free(data);
    free(slots);
    free(active);
    return rc;
}
