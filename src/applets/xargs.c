#include "internal.h"
#include "textio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
    int cmd_start = 1;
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
        } else {
            break;
        }
    }
    for (;;) {
        int r = lb_read(ctx->fd_in, buf, sizeof(buf));
        if (r < 0) {
            free(data);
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
                rc = lb_exec_argv(ctx, total, run);
                for (k = 0; k < total; k++) free(owned[k]);
                free(owned);
                free(run);
            }
            if (!nl) break;
            line = nl + 1;
        }
        free(args);
        free(data);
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
                return 1;
            }
            if (argc > cmd_start) {
                for (i = cmd_start; i < argc; i++) run[i - cmd_start] = argv[i];
            } else {
                run[0] = "echo";
            }
            rc = lb_exec_argv(ctx, base, run);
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
                return 1;
            }
            if (argc > cmd_start) {
                for (i = cmd_start; i < argc; i++) run[i - cmd_start] = argv[i];
            } else {
                run[0] = "echo";
            }
            for (i = 0; i < take; i++) run[base + i] = args[pos + i];
            rc = lb_exec_argv(ctx, total, run);
            free(run);
            pos += take;
        }
    }
    free(args);
    free(data);
    return rc;
}
