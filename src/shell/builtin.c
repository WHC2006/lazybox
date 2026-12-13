#include "internal.h"
#include "sh.h"
#include "regex.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int name_ok(const char *s) {
    size_t i;
    if (!s || !((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z') || s[0] == '_'))
        return 0;
    for (i = 1; s[i] && s[i] != '='; i++) {
        char c = s[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
            return 0;
    }
    return 1;
}

static int bi_cd(lb_ctx_t *ctx, int argc, char **argv) {
    const char *dest = NULL;
    char resolved[LB_PATH_MAX];
    char norm[LB_PATH_MAX];
    lb_stat_t st;
    if (argc < 2) {
        if (lb_ctx_env_get(ctx, "HOME", &dest) != 0 || !dest[0]) {
            lb_puts_fd(ctx->fd_err, "cd: HOME not set\n");
            return 1;
        }
    } else if (strcmp(argv[1], "-") == 0) {
        if (lb_ctx_env_get(ctx, "OLDPWD", &dest) != 0 || !dest || !dest[0]) {
            lb_puts_fd(ctx->fd_err, "cd: OLDPWD not set\n");
            return 1;
        }
    } else {
        dest = argv[1];
    }
    if (lb_path_resolve(ctx, dest, resolved, sizeof(resolved)) != 0) return 1;
    if (lb_path_normalize(resolved, norm, sizeof(norm)) != 0) return 1;
    if (lb_stat(norm, &st) != 0 || !st.is_dir) {
        lb_puts_fd(ctx->fd_err, "cd: not a directory\n");
        return 1;
    }
    lb_var_set(ctx, "OLDPWD", ctx->cwd, 1);
    if (lb_ctx_set_cwd(ctx, norm) != 0) return 1;
    if (argc >= 2 && strcmp(argv[1], "-") == 0) {
        lb_puts_fd(ctx->fd_out, ctx->cwd);
        lb_puts_fd(ctx->fd_out, "\n");
    }
    return 0;
}

static int bi_pwd(lb_ctx_t *ctx, int argc, char **argv) {
    (void)argc;
    (void)argv;
    if (lb_puts_fd(ctx->fd_out, ctx->cwd) != 0) return 1;
    return lb_puts_fd(ctx->fd_out, "\n") == 0 ? 0 : 1;
}

static int bi_export(lb_ctx_t *ctx, int argc, char **argv) {
    int i;
    if (argc < 2) {
        for (i = 0; i < ctx->var_n; i++) {
            if (!ctx->vars[i].exported) continue;
            lb_puts_fd(ctx->fd_out, "export ");
            lb_puts_fd(ctx->fd_out, ctx->vars[i].name);
            lb_puts_fd(ctx->fd_out, "=");
            lb_puts_fd(ctx->fd_out, ctx->vars[i].value);
            lb_puts_fd(ctx->fd_out, "\n");
        }
        return 0;
    }
    for (i = 1; i < argc; i++) {
        char *eq = strchr(argv[i], '=');
        if (!name_ok(argv[i])) {
            lb_puts_fd(ctx->fd_err, "export: invalid name\n");
            return 1;
        }
        if (eq) {
            char name[128];
            size_t n = (size_t)(eq - argv[i]);
            if (n + 1 > sizeof(name)) return 1;
            memcpy(name, argv[i], n);
            name[n] = 0;
            if (lb_var_set(ctx, name, eq + 1, 1) != 0) return 1;
        } else if (lb_var_export(ctx, argv[i]) != 0) {
            return 1;
        }
    }
    return 0;
}

static int bi_unset(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0;
    for (i = 1; i < argc; i++) {
        if (lb_var_is_readonly(ctx, argv[i])) {
            lb_puts_fd(ctx->fd_err, "unset: readonly variable\n");
            rc = 1;
            continue;
        }
        lb_var_unset(ctx, argv[i]);
    }
    return rc;
}

static int bi_true(lb_ctx_t *ctx, int argc, char **argv) {
    (void)ctx;
    (void)argc;
    (void)argv;
    return 0;
}

static int bi_false(lb_ctx_t *ctx, int argc, char **argv) {
    (void)ctx;
    (void)argc;
    (void)argv;
    return 1;
}

static int bi_exit(lb_ctx_t *ctx, int argc, char **argv) {
    int code = ctx->last_status;
    if (argc >= 2) code = atoi(argv[1]);
    code &= 255;
    ctx->exit_requested = 1;
    ctx->exit_code = code;
    return code;
}

static int is_int(const char *s, long *out) {
    char *end = NULL;
    long v;
    if (!s || !*s) return 0;
    v = strtol(s, &end, 10);
    if (!end || *end) return 0;
    *out = v;
    return 1;
}

static int test_eval(lb_ctx_t *ctx, int argc, char **argv, int *status) {
    int i = 0;
    int neg = 0;
    if (argc > 0 && strcmp(argv[0], "!") == 0) {
        neg = 1;
        i = 1;
        argc--;
        argv++;
    }
    (void)i;
    if (argc == 0) {
        *status = 1;
    } else if (argc == 1) {
        *status = argv[0][0] ? 0 : 1;
    } else if (argc == 2 && argv[0][0] == '-') {
        char path[LB_PATH_MAX];
        lb_stat_t st;
        int exists;
        if (strcmp(argv[0], "-z") == 0) *status = argv[1][0] ? 1 : 0;
        else if (strcmp(argv[0], "-n") == 0) *status = argv[1][0] ? 0 : 1;
        else if (strcmp(argv[0], "-r") == 0 || strcmp(argv[0], "-w") == 0 || strcmp(argv[0], "-x") == 0 ||
                 strcmp(argv[0], "-s") == 0 || strcmp(argv[0], "-L") == 0 || strcmp(argv[0], "-h") == 0) {
            if (lb_path_resolve(ctx, argv[1], path, sizeof(path)) != 0) *status = 1;
            else if (lb_stat(path, &st) != 0) *status = 1;
            else if (strcmp(argv[0], "-s") == 0) *status = st.size > 0 ? 0 : 1;
            else *status = 0;
        } else if (strcmp(argv[0], "-e") == 0 || strcmp(argv[0], "-f") == 0 || strcmp(argv[0], "-d") == 0) {
            if (lb_path_resolve(ctx, argv[1], path, sizeof(path)) != 0) {
                *status = 1;
            } else {
                exists = lb_stat(path, &st) == 0;
                if (!exists) *status = 1;
                else if (strcmp(argv[0], "-e") == 0) *status = 0;
                else if (strcmp(argv[0], "-f") == 0) *status = st.is_reg ? 0 : 1;
                else *status = st.is_dir ? 0 : 1;
            }
        } else {
            *status = 2;
            return 2;
        }
    } else if (argc == 3) {
        if (strcmp(argv[1], "=") == 0) *status = strcmp(argv[0], argv[2]) == 0 ? 0 : 1;
        else if (strcmp(argv[1], "!=") == 0) *status = strcmp(argv[0], argv[2]) != 0 ? 0 : 1;
        else if (strcmp(argv[1], "<") == 0) *status = strcmp(argv[0], argv[2]) < 0 ? 0 : 1;
        else if (strcmp(argv[1], ">") == 0) *status = strcmp(argv[0], argv[2]) > 0 ? 0 : 1;
        else {
            long a, b;
            if (!is_int(argv[0], &a) || !is_int(argv[2], &b)) {
                *status = 2;
                return 2;
            }
            if (strcmp(argv[1], "-eq") == 0) *status = a == b ? 0 : 1;
            else if (strcmp(argv[1], "-ne") == 0) *status = a != b ? 0 : 1;
            else if (strcmp(argv[1], "-lt") == 0) *status = a < b ? 0 : 1;
            else if (strcmp(argv[1], "-gt") == 0) *status = a > b ? 0 : 1;
            else if (strcmp(argv[1], "-le") == 0) *status = a <= b ? 0 : 1;
            else if (strcmp(argv[1], "-ge") == 0) *status = a >= b ? 0 : 1;
            else if (strcmp(argv[1], "<") == 0) *status = strcmp(argv[0], argv[2]) < 0 ? 0 : 1;
            else if (strcmp(argv[1], ">") == 0) *status = strcmp(argv[0], argv[2]) > 0 ? 0 : 1;
            else {
                *status = 2;
                return 2;
            }
        }
    } else {
        *status = 2;
        return 2;
    }
    if (neg) *status = *status == 0 ? 1 : 0;
    return *status;
}

static int bi_test(lb_ctx_t *ctx, int argc, char **argv) {
    int status = 1;
    return test_eval(ctx, argc - 1, argv + 1, &status);
}

static int bi_bracket(lb_ctx_t *ctx, int argc, char **argv) {
    int status = 1;
    if (argc < 2 || strcmp(argv[argc - 1], "]") != 0) {
        lb_puts_fd(ctx->fd_err, "[: missing ]\n");
        return 2;
    }
    return test_eval(ctx, argc - 2, argv + 1, &status);
}

static char *dup_s(const char *s) {
    char *d = malloc(strlen(s) + 1);
    if (d) strcpy(d, s);
    return d;
}

static void set_arg0(lb_ctx_t *ctx, const char *s) {
    free(ctx->arg0);
    ctx->arg0 = dup_s(s ? s : "sh");
}

typedef struct lb_local_ent {
    char *name;
    char *value;
    int existed;
    int depth;
    struct lb_local_ent *next;
} lb_local_ent_t;

void lb_local_leave(lb_ctx_t *ctx, int depth) {
    lb_local_ent_t *e = ctx->locals;
    lb_local_ent_t *keep = NULL;
    while (e) {
        lb_local_ent_t *next = e->next;
        if (e->depth == depth) {
            if (e->existed) lb_var_set(ctx, e->name, e->value ? e->value : "", 0);
            else lb_var_unset(ctx, e->name);
            free(e->name);
            free(e->value);
            free(e);
        } else {
            e->next = keep;
            keep = e;
        }
        e = next;
    }
    ctx->locals = keep;
}

static int bi_local(lb_ctx_t *ctx, int argc, char **argv) {
    int i;
    if (!ctx->in_func) {
        lb_puts_fd(ctx->fd_err, "local: not in a function\n");
        return 1;
    }
    for (i = 1; i < argc; i++) {
        char name[128];
        const char *eq = strchr(argv[i], '=');
        const char *old = NULL;
        lb_local_ent_t *e = calloc(1, sizeof(*e));
        size_t n;
        int j, existed = 0;
        if (!e) return 1;
        n = eq ? (size_t)(eq - argv[i]) : strlen(argv[i]);
        if (n >= sizeof(name)) n = sizeof(name) - 1;
        memcpy(name, argv[i], n);
        name[n] = 0;
        for (j = 0; j < ctx->var_n; j++) {
            if (strcmp(ctx->vars[j].name, name) == 0) {
                existed = 1;
                old = ctx->vars[j].value;
                break;
            }
        }
        e->name = malloc(strlen(name) + 1);
        if (e->name) strcpy(e->name, name);
        e->existed = existed;
        if (existed && old) {
            e->value = malloc(strlen(old) + 1);
            if (e->value) strcpy(e->value, old);
        }
        e->depth = ctx->in_func;
        e->next = ctx->locals;
        ctx->locals = e;
        lb_var_set(ctx, name, eq ? eq + 1 : "", 0);
    }
    return 0;
}

static int bi_type(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0;
    for (i = 1; i < argc; i++) {
        char line[LB_PATH_MAX + 64];
        if (lb_builtin_lookup(argv[i])) {
            snprintf(line, sizeof(line), "%s is a builtin\n", argv[i]);
        } else if (lb_func_has(ctx, argv[i])) {
            snprintf(line, sizeof(line), "%s is a function\n", argv[i]);
        } else if (lb_applet_lookup(argv[i])) {
            snprintf(line, sizeof(line), "%s is an applet\n", argv[i]);
        } else {
            const char *path = NULL;
            const char *p;
            int found = 0;
            char cand[LB_PATH_MAX];
            lb_ctx_env_get(ctx, "PATH", &path);
            if (!path) path = "/usr/bin:/bin";
            p = path;
            while (*p) {
                const char *end = p;
                size_t len;
                lb_stat_t st;
                while (*end && *end != ':' && *end != ';') end++;
                len = (size_t)(end - p);
                if (len > 0 && len + 1 + strlen(argv[i]) + 1 < sizeof(cand)) {
                    memcpy(cand, p, len);
                    cand[len] = '/';
                    strcpy(cand + len + 1, argv[i]);
                    if (lb_stat(cand, &st) == 0) {
                        found = 1;
                        break;
                    }
                }
                if (!*end) break;
                p = end + 1;
            }
            if (!found) {
                rc = 1;
                continue;
            }
            snprintf(line, sizeof(line), "%s is %s\n", argv[i], cand);
        }
        lb_puts_fd(ctx->fd_out, line);
    }
    return rc;
}

static int bi_hash(lb_ctx_t *ctx, int argc, char **argv) {
    (void)ctx;
    (void)argc;
    (void)argv;
    return 0;
}

static void run_login_files(lb_ctx_t *ctx) {
    lb_stat_t st;
    const char *home = NULL;
    char path[LB_PATH_MAX];
    if (lb_stat("/etc/profile", &st) == 0) lb_sh_run_file(ctx, "/etc/profile");
    if (lb_ctx_env_get(ctx, "HOME", &home) == 0 && home && home[0]) {
        snprintf(path, sizeof(path), "%s/.profile", home);
        if (lb_stat(path, &st) == 0) lb_sh_run_file(ctx, path);
    }
}

static int bi_sh(lb_ctx_t *ctx, int argc, char **argv) {
    int saved_req = ctx->exit_requested;
    int saved_code = ctx->exit_code;
    char *saved0 = ctx->arg0;
    char **saved_args = ctx->args;
    int saved_nargs = ctx->nargs;
    int saved_err = ctx->errexit;
    int saved_nounset = ctx->nounset;
    int rc;
    int argi = 1;
    int login = 0;
    ctx->exit_requested = 0;
    ctx->arg0 = NULL;
    ctx->args = NULL;
    ctx->nargs = 0;
    while (argi < argc && argv[argi][0] == '-' && argv[argi][1] &&
           strcmp(argv[argi], "-c") != 0 && strcmp(argv[argi], "-s") != 0) {
        const char *p = argv[argi] + 1;
        int known = 1;
        for (; *p; p++) {
            if (*p == 'e') ctx->errexit = 1;
            else if (*p == 'u') ctx->nounset = 1;
            else if (*p == 'i') ctx->interactive = 1;
            else if (*p == 'l') login = 1;
            else known = 0;
        }
        if (!known) break;
        argi++;
    }
    if (login) run_login_files(ctx);
    if (argi < argc && strcmp(argv[argi], "-c") == 0) {
        if (argi + 1 >= argc) {
            lb_puts_fd(ctx->fd_err, "lazybox: sh -c needs a command\n");
            rc = 2;
        } else {
            set_arg0(ctx, argi + 2 < argc ? argv[argi + 2] : "sh");
            if (argi + 3 < argc) lb_pos_set(ctx, argc, argv, argi + 3);
            rc = lb_sh_exec_script(ctx, argv[argi + 1]);
            if (ctx->exit_requested) rc = ctx->exit_code;
            lb_sh_run_exit_trap(ctx);
        }
    } else if (argi < argc && strcmp(argv[argi], "-s") == 0) {
        set_arg0(ctx, "sh");
        argi++;
        if (argi < argc && strcmp(argv[argi], "--") == 0) argi++;
        if (argi < argc) lb_pos_set(ctx, argc, argv, argi);
        rc = lb_sh_run_stdin(ctx);
    } else if (argi < argc && argv[argi][0] != '-') {
        set_arg0(ctx, argv[argi]);
        if (argi + 1 < argc) lb_pos_set(ctx, argc, argv, argi + 1);
        rc = lb_sh_run_file(ctx, argv[argi]);
    } else {
        set_arg0(ctx, "sh");
        rc = lb_sh_run_stdin(ctx);
    }
    ctx->errexit = saved_err;
    ctx->nounset = saved_nounset;
    if (ctx->exit_requested) rc = ctx->exit_code;
    if (ctx->trap_exit && ctx->trap_exit[0]) {
        int req = ctx->exit_requested;
        ctx->exit_requested = 0;
        lb_sh_exec_script(ctx, ctx->trap_exit);
        ctx->exit_requested = req;
    }
    ctx->exit_requested = saved_req;
    ctx->exit_code = saved_code;
    free(ctx->arg0);
    lb_pos_clear(ctx);
    ctx->arg0 = saved0;
    ctx->args = saved_args;
    ctx->nargs = saved_nargs;
    return rc;
}

static int bi_break(lb_ctx_t *ctx, int argc, char **argv) {
    int n = 1;
    if (argc >= 2) n = atoi(argv[1]);
    if (n < 1) n = 1;
    if (ctx->loop_depth <= 0) return 0;
    ctx->break_n = n;
    return 0;
}

static int bi_continue(lb_ctx_t *ctx, int argc, char **argv) {
    int n = 1;
    if (argc >= 2) n = atoi(argv[1]);
    if (n < 1) n = 1;
    if (ctx->loop_depth <= 0) return 0;
    ctx->cont_n = n;
    return 0;
}

static int bi_return(lb_ctx_t *ctx, int argc, char **argv) {
    int n = ctx->last_status;
    if (argc >= 2) n = atoi(argv[1]);
    if (!ctx->in_func && !ctx->in_source) return 1;
    ctx->returning = 1;
    ctx->return_code = n;
    return n;
}

static int bi_shift(lb_ctx_t *ctx, int argc, char **argv) {
    int n = 1, i;
    if (argc >= 2) n = atoi(argv[1]);
    if (n < 0 || n > ctx->nargs) return 1;
    for (i = 0; i < n; i++) free(ctx->args[i]);
    for (i = n; i < ctx->nargs; i++) ctx->args[i - n] = ctx->args[i];
    ctx->nargs -= n;
    return 0;
}

static int bi_set(lb_ctx_t *ctx, int argc, char **argv) {
    int i = 1;
    for (; i < argc; i++) {
        if (strcmp(argv[i], "--") == 0) {
            lb_pos_set(ctx, argc, argv, i + 1);
            return 0;
        }
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            const char *opt = argv[++i];
            if (strcmp(opt, "pipefail") == 0) ctx->pipefail = 1;
            else if (strcmp(opt, "errexit") == 0) ctx->errexit = 1;
            else if (strcmp(opt, "nounset") == 0) ctx->nounset = 1;
            else if (strcmp(opt, "noclobber") == 0) ctx->noclobber = 1;
            continue;
        }
        if (strcmp(argv[i], "+o") == 0 && i + 1 < argc) {
            const char *opt = argv[++i];
            if (strcmp(opt, "pipefail") == 0) ctx->pipefail = 0;
            else if (strcmp(opt, "errexit") == 0) ctx->errexit = 0;
            else if (strcmp(opt, "nounset") == 0) ctx->nounset = 0;
            else if (strcmp(opt, "noclobber") == 0) ctx->noclobber = 0;
            continue;
        }
        if (argv[i][0] == '-' || argv[i][0] == '+') {
            int on = argv[i][0] == '-';
            const char *p = argv[i] + 1;
            for (; *p; p++) {
                if (*p == 'e') ctx->errexit = on;
                else if (*p == 'u') ctx->nounset = on;
                else if (*p == 'C') ctx->noclobber = on;
                else if (*p == 'o') {
                    /* bash: -euo pipefail → -e -u -o pipefail */
                    const char *opt;
                    if (p[1]) {
                        opt = p + 1;
                        p += strlen(p) - 1;
                    } else if (i + 1 < argc) {
                        opt = argv[++i];
                    } else {
                        continue;
                    }
                    if (strcmp(opt, "pipefail") == 0) ctx->pipefail = on;
                    else if (strcmp(opt, "errexit") == 0) ctx->errexit = on;
                    else if (strcmp(opt, "nounset") == 0) ctx->nounset = on;
                    else if (strcmp(opt, "noclobber") == 0) ctx->noclobber = on;
                }
            }
            continue;
        }
        lb_pos_set(ctx, argc, argv, i);
        return 0;
    }
    return 0;
}

static int bi_dot(lb_ctx_t *ctx, int argc, char **argv) {
    char **saved = ctx->args;
    int saved_n = ctx->nargs;
    int rc;
    int saved_src;
    int saved_ret;
    int saved_code;
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, ".: filename argument required\n");
        return 2;
    }
    {
        char resolved[LB_PATH_MAX];
        lb_stat_t st;
        if (lb_path_resolve(ctx, argv[1], resolved, sizeof(resolved)) != 0 || lb_stat(resolved, &st) != 0) {
            lb_puts_fd(ctx->fd_err, ".: cannot open script\n");
            if (!ctx->interactive) {
                ctx->exit_requested = 1;
                ctx->exit_code = 1;
            }
            return 1;
        }
    }
    if (argc > 2) {
        ctx->args = NULL;
        ctx->nargs = 0;
        lb_pos_set(ctx, argc, argv, 2);
    }
    saved_src = ctx->in_source;
    saved_ret = ctx->returning;
    saved_code = ctx->return_code;
    ctx->in_source = 1;
    ctx->returning = 0;
    rc = lb_sh_run_file(ctx, argv[1]);
    if (ctx->returning) {
        rc = ctx->return_code;
        ctx->returning = saved_ret;
        ctx->return_code = saved_code;
    }
    ctx->in_source = saved_src;
    if (argc > 2) {
        lb_pos_clear(ctx);
        ctx->args = saved;
        ctx->nargs = saved_n;
    }
    if (rc != 0 && !ctx->interactive && !ctx->in_source) {
        /* keep status; missing file is reported by caller status */
    }
    return rc;
}

static int bi_eval(lb_ctx_t *ctx, int argc, char **argv) {
    size_t n = 1;
    int i;
    char *s;
    size_t o = 0;
    int rc;
    for (i = 1; i < argc; i++) n += strlen(argv[i]) + 1;
    s = malloc(n + 1);
    if (!s) return 1;
    s[0] = 0;
    for (i = 1; i < argc; i++) {
        if (i > 1) s[o++] = ' ';
        memcpy(s + o, argv[i], strlen(argv[i]));
        o += strlen(argv[i]);
    }
    s[o] = 0;
    rc = lb_sh_exec_script(ctx, s);
    free(s);
    return rc;
}

static int bi_exec(lb_ctx_t *ctx, int argc, char **argv) {
    int rc;
    if (argc < 2) {
        ctx->keep_fds = 1;
        return 0;
    }
    rc = lb_exec_argv(ctx, argc - 1, argv + 1);
    ctx->exit_requested = 1;
    ctx->exit_code = rc;
    return rc;
}

static int read_line_fd(int fd, char **out) {
    char *buf = NULL;
    size_t len = 0, cap = 0;
    for (;;) {
        char c;
        int r = lb_read(fd, &c, 1);
        if (r <= 0) {
            if (len == 0) {
                free(buf);
                *out = NULL;
                return 0;
            }
            break;
        }
        if (c == '\r') continue;
        if (len + 2 > cap) {
            size_t nc = cap ? cap * 2 : 64;
            char *nb = realloc(buf, nc);
            if (!nb) {
                free(buf);
                return -1;
            }
            buf = nb;
            cap = nc;
        }
        if (c == '\n') break;
        buf[len++] = c;
    }
    if (!buf) buf = calloc(1, 1);
    else buf[len] = 0;
    *out = buf;
    return 1;
}

static int is_ifs_char(lb_ctx_t *ctx, char c) {
    const char *ifs = " \t\n";
    if (lb_ctx_env_get(ctx, "IFS", &ifs) != 0 || !ifs) ifs = " \t\n";
    return strchr(ifs, c) != NULL;
}

static int bi_read(lb_ctx_t *ctx, int argc, char **argv) {
    char *line = NULL;
    int r = read_line_fd(ctx->fd_in, &line);
    int i, p = 0;
    int first = 1;
    if (argc >= 2 && strcmp(argv[1], "-r") == 0) first = 2;
    if (r <= 0) {
        free(line);
        return 1;
    }
    if (argc <= first) {
        free(line);
        return 0;
    }
    for (i = first; i < argc; i++) {
        char *val;
        int start;
        while (line[p] && is_ifs_char(ctx, line[p])) p++;
        start = p;
        if (i + 1 == argc) {
            val = dup_s(line + start);
        } else {
            while (line[p] && !is_ifs_char(ctx, line[p])) p++;
            val = malloc((size_t)(p - start) + 1);
            if (val) {
                memcpy(val, line + start, (size_t)(p - start));
                val[p - start] = 0;
            }
        }
        if (val) {
            lb_var_set(ctx, argv[i], val, 0);
            free(val);
        }
    }
    free(line);
    return 0;
}

static int bi_readonly(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0;
    if (argc < 2) {
        for (i = 0; i < ctx->var_n; i++) {
            if (!ctx->vars[i].readonly) continue;
            lb_puts_fd(ctx->fd_out, "readonly ");
            lb_puts_fd(ctx->fd_out, ctx->vars[i].name);
            lb_puts_fd(ctx->fd_out, "=");
            lb_puts_fd(ctx->fd_out, ctx->vars[i].value ? ctx->vars[i].value : "");
            lb_puts_fd(ctx->fd_out, "\n");
        }
        return 0;
    }
    for (i = 1; i < argc; i++) {
        char *eq = strchr(argv[i], '=');
        char name[128];
        if (eq) {
            size_t n = (size_t)(eq - argv[i]);
            if (n + 1 > sizeof(name)) return 1;
            memcpy(name, argv[i], n);
            name[n] = 0;
            if (lb_var_is_readonly(ctx, name) || lb_var_set(ctx, name, eq + 1, 0) != 0) {
                rc = 1;
                continue;
            }
            lb_var_readonly(ctx, name);
        } else {
            lb_var_readonly(ctx, argv[i]);
        }
    }
    return rc;
}

static int wait_job(lb_job_t *job) {
    if (!job) return 127;
    if (job->thread && !job->done) {
        lb_thread_join(job->thread);
        job->thread = NULL;
        job->done = 1;
        job->running = 0;
    } else if (job->has_proc && !job->done) {
        int st = 0;
        if (lb_wait_pid(&job->proc, &st, 0) > 0) {
            job->status = st;
            job->done = 1;
            job->running = 0;
        }
    }
    return job->status;
}

static lb_job_t *find_job(lb_ctx_t *ctx, const char *spec) {
    int i;
    int id;
    if (!spec) return ctx->job_n ? &ctx->jobs[ctx->job_n - 1] : NULL;
    if (spec[0] == '%') spec++;
    id = atoi(spec);
    for (i = 0; i < ctx->job_n; i++) {
        if (ctx->jobs[i].id == id || ctx->jobs[i].pid == id) return &ctx->jobs[i];
    }
    return NULL;
}

static int bi_wait(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0;
    if (argc < 2) {
        for (i = 0; i < ctx->job_n; i++) rc = wait_job(&ctx->jobs[i]);
        return rc;
    }
    {
        lb_job_t *j = find_job(ctx, argv[1]);
        if (!j) return 127;
        return wait_job(j);
    }
}

static int bi_jobs(lb_ctx_t *ctx, int argc, char **argv) {
    int i;
    (void)argc;
    (void)argv;
    for (i = 0; i < ctx->job_n; i++) {
        char line[128];
        if (ctx->jobs[i].thread && !ctx->jobs[i].done) {
            /* leave running jobs visible */
        }
        snprintf(line, sizeof(line), "[%d] %s %d\n", ctx->jobs[i].id,
                 ctx->jobs[i].done ? "Done" : "Running", ctx->jobs[i].pid);
        lb_puts_fd(ctx->fd_out, line);
    }
    return 0;
}

static int bi_fg(lb_ctx_t *ctx, int argc, char **argv) {
    lb_job_t *j = find_job(ctx, argc >= 2 ? argv[1] : NULL);
    if (!j) {
        lb_puts_fd(ctx->fd_err, "fg: no such job\n");
        return 1;
    }
    if (j->pid > 0) {
        lb_kill(j->pid, 18);
        if (lb_isatty(ctx->fd_in)) lb_tcsetpgrp(ctx->fd_in, j->pid);
    }
    return wait_job(j);
}

static int bi_bg(lb_ctx_t *ctx, int argc, char **argv) {
    lb_job_t *j = find_job(ctx, argc >= 2 ? argv[1] : NULL);
    if (!j) {
        lb_puts_fd(ctx->fd_err, "bg: no such job\n");
        return 1;
    }
    if (j->pid > 0) lb_kill(j->pid, 18);
    j->running = 1;
    return 0;
}

static char **trap_slot(lb_ctx_t *ctx, const char *name) {
    if (strcmp(name, "EXIT") == 0 || strcmp(name, "0") == 0) return &ctx->trap_exit;
    if (strcmp(name, "INT") == 0 || strcmp(name, "2") == 0) return &ctx->trap_int;
    if (strcmp(name, "TERM") == 0 || strcmp(name, "15") == 0) return &ctx->trap_term;
    return NULL;
}

static int bi_trap(lb_ctx_t *ctx, int argc, char **argv) {
    int i;
    if (argc < 2) {
        if (ctx->trap_exit) {
            lb_puts_fd(ctx->fd_out, "trap -- '");
            lb_puts_fd(ctx->fd_out, ctx->trap_exit);
            lb_puts_fd(ctx->fd_out, "' EXIT\n");
        }
        return 0;
    }
    if (argc == 2) {
        char **slot = trap_slot(ctx, argv[1]);
        if (slot) {
            free(*slot);
            *slot = NULL;
        }
        return 0;
    }
    for (i = 2; i < argc; i++) {
        char **slot = trap_slot(ctx, argv[i]);
        if (!slot) continue;
        free(*slot);
        if (strcmp(argv[1], "-") == 0) *slot = NULL;
        else *slot = dup_s(argv[1]);
    }
    return 0;
}

static int bi_umask(lb_ctx_t *ctx, int argc, char **argv) {
    if (argc < 2) {
        char buf[16];
        int m = lb_umask(0, 0);
        snprintf(buf, sizeof(buf), "%04o\n", m);
        return lb_puts_fd(ctx->fd_out, buf) == 0 ? 0 : 1;
    }
    lb_umask((int)strtol(argv[1], NULL, 8), 1);
    return 0;
}

static int bi_getopts(lb_ctx_t *ctx, int argc, char **argv) {
    const char *opts;
    const char *arg;
    int optind = ctx->getopts_optind > 0 ? ctx->getopts_optind : 1;
    const char *ov = NULL;
    if (argc < 3) return 2;
    opts = argv[1];
    if (lb_ctx_env_get(ctx, "OPTIND", &ov) == 0 && ov) optind = atoi(ov);
    if (optind < 1) optind = 1;
    if (optind > ctx->nargs) {
        lb_var_set(ctx, argv[2], "?", 0);
        return 1;
    }
    arg = lb_pos_get(ctx, optind);
    if (!arg || arg[0] != '-' || !arg[1] || strcmp(arg, "--") == 0) {
        lb_var_set(ctx, argv[2], "?", 0);
        return 1;
    }
    {
        int sub = ctx->getopts_sub;
        char c = arg[1 + sub];
        const char *hit = strchr(opts, c);
        char name[2];
        name[0] = c;
        name[1] = 0;
        if (!c) {
            ctx->getopts_sub = 0;
            optind++;
            ctx->getopts_optind = optind;
            return bi_getopts(ctx, argc, argv);
        }
        if (hit && hit[1] == ':') {
            const char *val = arg[2 + sub] ? arg + 2 + sub : lb_pos_get(ctx, optind + 1);
            lb_var_set(ctx, "OPTARG", val ? val : "", 0);
            ctx->getopts_sub = 0;
            optind += arg[2 + sub] ? 1 : 2;
        } else {
            ctx->getopts_sub = sub + 1;
            if (!arg[1 + ctx->getopts_sub]) {
                ctx->getopts_sub = 0;
                optind++;
            }
        }
        if (!hit) {
            lb_var_set(ctx, argv[2], "?", 0);
        } else {
            lb_var_set(ctx, argv[2], name, 0);
        }
        ctx->getopts_optind = optind;
        {
            char buf[16];
            snprintf(buf, sizeof(buf), "%d", optind);
            lb_var_set(ctx, "OPTIND", buf, 0);
        }
        return hit ? 0 : 0;
    }
}

static int command_find_path(lb_ctx_t *ctx, const char *name, char *out, size_t outn) {
    const char *path = NULL;
    const char *p;
    lb_ctx_env_get(ctx, "PATH", &path);
    if (!path || !path[0]) path = "/usr/bin:/bin:/sbin";
    if (strchr(name, '/') || strchr(name, '\\')) {
        lb_stat_t st;
        char resolved[LB_PATH_MAX];
        if (lb_path_resolve(ctx, name, resolved, sizeof(resolved)) != 0) return -1;
        if (lb_stat(resolved, &st) != 0) return -1;
        snprintf(out, outn, "%s", resolved);
        return 0;
    }
    p = path;
    while (*p) {
        const char *end = p;
        size_t len;
        char cand[LB_PATH_MAX];
        lb_stat_t st;
        while (*end && *end != ':' && *end != ';') end++;
        len = (size_t)(end - p);
        if (len > 0 && len + 1 + strlen(name) + 1 < sizeof(cand)) {
            memcpy(cand, p, len);
            cand[len] = '/';
            strcpy(cand + len + 1, name);
            if (lb_stat(cand, &st) == 0) {
                snprintf(out, outn, "%s", cand);
                return 0;
            }
        }
        if (!*end) break;
        p = end + 1;
    }
    return -1;
}

static int bi_command(lb_ctx_t *ctx, int argc, char **argv) {
    int i = 1;
    int verbose = 0;
    if (argc >= 2 && (strcmp(argv[1], "-v") == 0 || strcmp(argv[1], "-V") == 0)) {
        verbose = 1;
        i = 2;
    }
    if (i >= argc) return 1;
    if (verbose) {
        char path[LB_PATH_MAX];
        if (lb_builtin_lookup(argv[i]) || lb_func_has(ctx, argv[i]) || lb_applet_lookup(argv[i])) {
            lb_puts_fd(ctx->fd_out, argv[i]);
            lb_puts_fd(ctx->fd_out, "\n");
            return 0;
        }
        if (command_find_path(ctx, argv[i], path, sizeof(path)) == 0) {
            lb_puts_fd(ctx->fd_out, path);
            lb_puts_fd(ctx->fd_out, "\n");
            return 0;
        }
        return 1;
    }
    return lb_exec_argv(ctx, argc - i, argv + i);
}

typedef struct {
    char *name;
    char *value;
} alias_ent_t;

static int bi_alias(lb_ctx_t *ctx, int argc, char **argv) {
    alias_ent_t *a = ctx->aliases;
    int i;
    if (argc < 2) {
        for (i = 0; i < ctx->alias_n; i++) {
            lb_puts_fd(ctx->fd_out, a[i].name);
            lb_puts_fd(ctx->fd_out, "='");
            lb_puts_fd(ctx->fd_out, a[i].value);
            lb_puts_fd(ctx->fd_out, "'\n");
        }
        return 0;
    }
    for (i = 1; i < argc; i++) {
        char *eq = strchr(argv[i], '=');
        if (!eq) {
            const char *v = lb_alias_get(ctx, argv[i]);
            if (!v) return 1;
            lb_puts_fd(ctx->fd_out, argv[i]);
            lb_puts_fd(ctx->fd_out, "='");
            lb_puts_fd(ctx->fd_out, v);
            lb_puts_fd(ctx->fd_out, "'\n");
            continue;
        }
        {
            size_t n = (size_t)(eq - argv[i]);
            int j, found = -1;
            char *name = malloc(n + 1);
            if (!name) return 1;
            memcpy(name, argv[i], n);
            name[n] = 0;
            a = ctx->aliases;
            for (j = 0; j < ctx->alias_n; j++) {
                if (strcmp(a[j].name, name) == 0) found = j;
            }
            if (found >= 0) {
                free(a[found].value);
                a[found].value = dup_s(eq + 1);
                free(name);
            } else {
                alias_ent_t *na = realloc(ctx->aliases, (size_t)(ctx->alias_n + 1) * sizeof(alias_ent_t));
                if (!na) {
                    free(name);
                    return 1;
                }
                ctx->aliases = na;
                na[ctx->alias_n].name = name;
                na[ctx->alias_n].value = dup_s(eq + 1);
                ctx->alias_n++;
            }
        }
    }
    return 0;
}

static int bi_unalias(lb_ctx_t *ctx, int argc, char **argv) {
    alias_ent_t *a = ctx->aliases;
    int i, j;
    if (argc < 2) return 1;
    for (i = 1; i < argc; i++) {
        for (j = 0; j < ctx->alias_n; j++) {
            if (strcmp(a[j].name, argv[i]) == 0) {
                free(a[j].name);
                free(a[j].value);
                a[j] = a[ctx->alias_n - 1];
                ctx->alias_n--;
                break;
            }
        }
    }
    return 0;
}

static char **hist;
static int hist_n;
static int hist_cap;

void lb_history_add(const char *line) {
    char *copy;
    if (!line || !line[0]) return;
    if (hist_n == hist_cap) {
        int nc = hist_cap ? hist_cap * 2 : 16;
        char **nh = realloc(hist, (size_t)nc * sizeof(char *));
        if (!nh) return;
        hist = nh;
        hist_cap = nc;
    }
    copy = malloc(strlen(line) + 1);
    if (!copy) return;
    strcpy(copy, line);
    hist[hist_n++] = copy;
}

int lb_history_count(void) { return hist_n; }

const char *lb_history_get(int i) {
    if (i < 0 || i >= hist_n) return NULL;
    return hist[i];
}

void lb_history_clear(void) {
    int i;
    for (i = 0; i < hist_n; i++) free(hist[i]);
    hist_n = 0;
}

static int bi_colon(lb_ctx_t *ctx, int argc, char **argv) {
    (void)ctx;
    (void)argc;
    (void)argv;
    return 0;
}

static int dbracket_eval(lb_ctx_t *ctx, int argc, char **argv, int *status) {
    int i;
    if (argc >= 3) {
        for (i = 1; i + 1 < argc; i++) {
            if (strcmp(argv[i], "&&") == 0 || strcmp(argv[i], "||") == 0) {
                int left = 1, right = 1;
                char *save = argv[i];
                argv[i] = NULL;
                dbracket_eval(ctx, i, argv, &left);
                argv[i] = save;
                dbracket_eval(ctx, argc - i - 1, argv + i + 1, &right);
                if (strcmp(save, "&&") == 0) *status = (left == 0 && right == 0) ? 0 : 1;
                else *status = (left == 0 || right == 0) ? 0 : 1;
                return *status;
            }
        }
    }
    if (argc > 0 && strcmp(argv[0], "!") == 0) {
        int inner = 1;
        dbracket_eval(ctx, argc - 1, argv + 1, &inner);
        *status = inner == 0 ? 1 : 0;
        return *status;
    }
    if (argc == 3 && (strcmp(argv[1], "==") == 0 || strcmp(argv[1], "=") == 0)) {
        *status = lb_pat_match(argv[2], argv[0]) ? 0 : 1;
        return *status;
    }
    if (argc == 3 && strcmp(argv[1], "!=") == 0) {
        *status = lb_pat_match(argv[2], argv[0]) ? 1 : 0;
        return *status;
    }
    if (argc == 3 && strcmp(argv[1], "=~") == 0) {
        regex_t re;
        regmatch_t pm[10];
        int ok, k;
        if (regcomp(&re, argv[2], REG_EXTENDED) != 0) {
            *status = 2;
            return *status;
        }
        ok = regexec(&re, argv[0], 10, pm, 0) == 0;
        for (k = 0; k < 10; k++) {
            char key[32];
            snprintf(key, sizeof(key), "BASH_REMATCH[%d]", k);
            if (ok && pm[k].rm_so >= 0 && pm[k].rm_eo >= pm[k].rm_so) {
                size_t n = (size_t)(pm[k].rm_eo - pm[k].rm_so);
                char *cap = malloc(n + 1);
                if (!cap) {
                    regfree(&re);
                    *status = 2;
                    return *status;
                }
                memcpy(cap, argv[0] + pm[k].rm_so, n);
                cap[n] = 0;
                lb_var_set(ctx, key, cap, 0);
                if (k == 0) lb_var_set(ctx, "BASH_REMATCH", cap, 0);
                free(cap);
            } else {
                lb_var_set(ctx, key, "", 0);
                if (k == 0) lb_var_set(ctx, "BASH_REMATCH", "", 0);
            }
        }
        regfree(&re);
        *status = ok ? 0 : 1;
        return *status;
    }
    return test_eval(ctx, argc, argv, status);
}

static int bi_dbracket(lb_ctx_t *ctx, int argc, char **argv) {
    int status = 1;
    if (argc < 2 || strcmp(argv[argc - 1], "]]") != 0) {
        lb_puts_fd(ctx->fd_err, "[[: missing ]]\n");
        return 2;
    }
    dbracket_eval(ctx, argc - 2, argv + 1, &status);
    return status;
}

static int bi_history(lb_ctx_t *ctx, int argc, char **argv) {
    int i;
    if (argc >= 2 && strcmp(argv[1], "-c") == 0) {
        lb_history_clear();
        return 0;
    }
    for (i = 0; i < hist_n; i++) {
        char line[32];
        snprintf(line, sizeof(line), "%d ", i + 1);
        lb_puts_fd(ctx->fd_out, line);
        lb_puts_fd(ctx->fd_out, hist[i]);
        lb_puts_fd(ctx->fd_out, "\n");
    }
    return 0;
}

static int bi_declare(lb_ctx_t *ctx, int argc, char **argv) {
    int i = 1;
    int do_export = 0, do_readonly = 0;
    while (i < argc && argv[i][0] == '-') {
        const char *a = argv[i];
        int j;
        if (strcmp(a, "--") == 0) {
            i++;
            break;
        }
        if (strcmp(a, "-") == 0) break;
        for (j = 1; a[j]; j++) {
            if (a[j] == 'x') do_export = 1;
            else if (a[j] == 'r') do_readonly = 1;
            else if (a[j] == 'a' || a[j] == 'A' || a[j] == 'i' || a[j] == 'p' || a[j] == 'g') {
                /* accept common flags; arrays are stored as plain scalars for now */
            } else {
                lb_puts_fd(ctx->fd_err, "declare: invalid option\n");
                return 1;
            }
        }
        i++;
    }
    if (i >= argc) {
        for (i = 0; i < ctx->var_n; i++) {
            lb_puts_fd(ctx->fd_out, "declare ");
            if (ctx->vars[i].exported) lb_puts_fd(ctx->fd_out, "-x ");
            if (ctx->vars[i].readonly) lb_puts_fd(ctx->fd_out, "-r ");
            lb_puts_fd(ctx->fd_out, ctx->vars[i].name);
            lb_puts_fd(ctx->fd_out, "=");
            lb_puts_fd(ctx->fd_out, ctx->vars[i].value ? ctx->vars[i].value : "");
            lb_puts_fd(ctx->fd_out, "\n");
        }
        return 0;
    }
    for (; i < argc; i++) {
        char *eq = strchr(argv[i], '=');
        char name[128];
        size_t n = 0;
        const char *p = argv[i];
        if (!p[0] || !((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z') || p[0] == '_')) {
            lb_puts_fd(ctx->fd_err, "declare: invalid name\n");
            return 1;
        }
        while (p[n] && p[n] != '=' && p[n] != '[') {
            char c = p[n];
            if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) {
                lb_puts_fd(ctx->fd_err, "declare: invalid name\n");
                return 1;
            }
            n++;
        }
        if (n + 1 > sizeof(name)) return 1;
        memcpy(name, p, n);
        name[n] = 0;
        if (eq && eq[1] == '(' && argv[i][strlen(argv[i]) - 1] == ')') {
            char body[1024];
            size_t bl = strlen(eq + 2);
            int idx = 0;
            const char *bp;
            if (bl > 0) bl--;
            if (bl >= sizeof(body)) return 1;
            memcpy(body, eq + 2, bl);
            body[bl] = 0;
            if (lb_var_set(ctx, name, "", do_export ? 1 : 0) != 0) return 1;
            bp = body;
            while (*bp) {
                char key[128];
                char val[512];
                size_t kn = 0, vn = 0;
                while (*bp == ' ' || *bp == '\t') bp++;
                if (!*bp) break;
                if (*bp == '[') {
                    bp++;
                    while (*bp && *bp != ']' && kn + 1 < sizeof(key)) key[kn++] = *bp++;
                    key[kn] = 0;
                    if (*bp == ']') bp++;
                    while (*bp == ' ' || *bp == '\t') bp++;
                    if (*bp != '=') return 1;
                    bp++;
                } else {
                    snprintf(key, sizeof(key), "%d", idx++);
                }
                if (*bp == '\'' || *bp == '"') {
                    char q = *bp++;
                    while (*bp && *bp != q && vn + 1 < sizeof(val)) val[vn++] = *bp++;
                    if (*bp == q) bp++;
                } else {
                    while (*bp && *bp != ' ' && *bp != '\t' && vn + 1 < sizeof(val)) val[vn++] = *bp++;
                }
                val[vn] = 0;
                {
                    char flat[192];
                    if (snprintf(flat, sizeof(flat), "%s[%s]", name, key) >= (int)sizeof(flat)) return 1;
                    if (lb_var_set(ctx, flat, val, do_export ? 1 : 0) != 0) return 1;
                }
            }
        } else if (eq) {
            /* m[k]=v or name=value */
            char flat[192];
            size_t fn = (size_t)(eq - argv[i]);
            if (fn + 1 > sizeof(flat)) return 1;
            memcpy(flat, argv[i], fn);
            flat[fn] = 0;
            if (lb_var_set(ctx, flat, eq + 1, do_export ? 1 : 0) != 0) return 1;
            if (do_readonly && lb_var_readonly(ctx, flat) != 0) return 1;
            continue;
        } else if (do_export) {
            if (lb_var_export(ctx, name) != 0) return 1;
        } else {
            const char *cur = NULL;
            if (lb_ctx_env_get(ctx, name, &cur) != 0) {
                if (lb_var_set(ctx, name, "", 0) != 0) return 1;
            }
        }
        if (do_readonly && lb_var_readonly(ctx, name) != 0) return 1;
    }
    return 0;
}

static int bi_help(lb_ctx_t *ctx, int argc, char **argv) {
    static const char *names[] = {
        "cd", "pwd", "export", "unset", "true", "false", "test", "[", "sh", "exit",
        "break", "continue", "return", "shift", "set", ".", "eval", "exec", "read",
        "readonly", "wait", "trap", "umask", "getopts", "command", "alias", "unalias",
        "jobs", "fg", "bg", "local", "source", "type", "hash", "declare", "typeset",
        ":", "[[", "history", "help", "let", "times", "ulimit", "chdir", NULL
    };
    int i;
    (void)argc;
    (void)argv;
    for (i = 0; names[i]; i++) {
        lb_puts_fd(ctx->fd_out, names[i]);
        lb_puts_fd(ctx->fd_out, "\n");
    }
    return 0;
}

static long let_eval(const char *s, int *ok) {
    long stack[32];
    int n = 0;
    const char *p = s;
    *ok = 1;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        if ((*p >= '0' && *p <= '9') || ((*p == '-' || *p == '+') && p[1] >= '0' && p[1] <= '9' && (p == s || strchr("+-*/%(", p[-1])))) {
            char *end = NULL;
            long v = strtol(p, &end, 10);
            if (n < 32) stack[n++] = v;
            p = end;
            continue;
        }
        if (*p == '+' || *p == '-' || *p == '*' || *p == '/' || *p == '%') {
            char op = *p++;
            long b, a, r = 0;
            if (n < 2) {
                *ok = 0;
                return 0;
            }
            b = stack[--n];
            a = stack[--n];
            if (op == '+') r = a + b;
            else if (op == '-') r = a - b;
            else if (op == '*') r = a * b;
            else if (op == '/') r = b ? a / b : 0;
            else r = b ? a % b : 0;
            stack[n++] = r;
            continue;
        }
        *ok = 0;
        return 0;
    }
    if (n < 1) {
        *ok = 0;
        return 0;
    }
    return stack[n - 1];
}

static int bi_let(lb_ctx_t *ctx, int argc, char **argv) {
    char expr[512];
    int i;
    long v = 0;
    size_t used = 0;
    if (argc < 2) return 1;
    expr[0] = 0;
    for (i = 1; i < argc; i++) {
        size_t n = strlen(argv[i]);
        if (used && used + 1 < sizeof(expr)) expr[used++] = ' ';
        if (used + n >= sizeof(expr)) n = sizeof(expr) - used - 1;
        memcpy(expr + used, argv[i], n);
        used += n;
        expr[used] = 0;
    }
    if (lb_arith_eval(ctx, expr, &v) != 0) return 1;
    return v != 0 ? 0 : 1;
}

static int bi_let_old(lb_ctx_t *ctx, int argc, char **argv) {
    char expr[256];
    int i, ok = 1;
    long v;
    (void)ctx;
    if (argc < 2) return 1;
    expr[0] = 0;
    for (i = 1; i < argc; i++) {
        if (expr[0]) strncat(expr, " ", sizeof(expr) - strlen(expr) - 1);
        strncat(expr, argv[i], sizeof(expr) - strlen(expr) - 1);
    }
    /* Accept infix by rewriting simple a+b forms into left-to-right evaluation. */
    {
        char norm[256];
        size_t k = 0;
        const char *p = expr;
        while (*p && k + 2 < sizeof(norm)) {
            if (*p == '+' || *p == '-' || *p == '*' || *p == '/' || *p == '%') {
                if (k && norm[k - 1] != ' ') norm[k++] = ' ';
                norm[k++] = *p++;
                if (k + 1 < sizeof(norm)) norm[k++] = ' ';
                continue;
            }
            norm[k++] = *p++;
        }
        norm[k] = 0;
        /* Evaluate infix directly. */
        {
            const char *q = norm;
            long acc = 0;
            int have = 0;
            char op = '+';
            while (*q) {
                while (*q == ' ') q++;
                if (!*q) break;
                if (*q == '+' || *q == '-' || *q == '*' || *q == '/' || *q == '%') {
                    op = *q++;
                    continue;
                }
                {
                    char *end = NULL;
                    long v2 = strtol(q, &end, 10);
                    if (end == q) {
                        ok = 0;
                        break;
                    }
                    if (!have) {
                        acc = v2;
                        have = 1;
                    } else if (op == '+') acc += v2;
                    else if (op == '-') acc -= v2;
                    else if (op == '*') acc *= v2;
                    else if (op == '/') acc = v2 ? acc / v2 : 0;
                    else acc = v2 ? acc % v2 : 0;
                    q = end;
                }
            }
            v = acc;
            if (!have) ok = 0;
        }
        (void)let_eval;
    }
    if (!ok) return 1;
    return v != 0 ? 0 : 1;
}

static int bi_times(lb_ctx_t *ctx, int argc, char **argv) {
    double user = 0, sys = 0;
    char line[96];
    (void)argc;
    (void)argv;
    if (lb_times(&user, &sys) != 0) return 1;
    snprintf(line, sizeof(line), "%.3fs %.3fs\n", user, sys);
    lb_puts_fd(ctx->fd_out, line);
    snprintf(line, sizeof(line), "%.3fs %.3fs\n", user, sys);
    lb_puts_fd(ctx->fd_out, line);
    return 0;
}

static int bi_ulimit(lb_ctx_t *ctx, int argc, char **argv) {
    int which = 1;
    int set = 0;
    long long value = 0;
    char line[64];
    int i;
    int all = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-a") == 0) all = 1;
        else if (strcmp(argv[i], "-n") == 0) which = 1;
        else if (strcmp(argv[i], "-f") == 0) which = 0;
        else if (argv[i][0] != '-') {
            set = 1;
            value = atoll(argv[i]);
        }
    }
    if (all) {
        if (lb_ulimit(0, &value, 0) != 0) return 1;
        if (value < 0) lb_puts_fd(ctx->fd_out, "file size unlimited\n");
        else {
            snprintf(line, sizeof(line), "file size %lld\n", value);
            lb_puts_fd(ctx->fd_out, line);
        }
        if (lb_ulimit(1, &value, 0) != 0) return 1;
        snprintf(line, sizeof(line), "open files %lld\n", value);
        lb_puts_fd(ctx->fd_out, line);
        return 0;
    }
    if (lb_ulimit(which, &value, set) != 0) return 1;
    if (!set) {
        if (value < 0) snprintf(line, sizeof(line), "unlimited\n");
        else snprintf(line, sizeof(line), "%lld\n", value);
        lb_puts_fd(ctx->fd_out, line);
    }
    return 0;
}

int lb_builtin_lookup(const char *name) {
    static const char *names[] = {
        "cd", "pwd", "export", "unset", "true", "false", "test", "[", "sh", "exit",
        "break", "continue", "return", "shift", "set", ".", "eval", "exec", "read",
        "readonly", "wait", "trap", "umask", "getopts", "command", "alias", "unalias",
        "jobs", "fg", "bg", "local", "source", "type", "hash", "declare", "typeset",
        ":", "[[", "history", "help", "let", "times", "ulimit", "chdir",
        "ash", "bash", "hush", NULL
    };
    int i;
    if (!name) return 0;
    for (i = 0; names[i]; i++) {
        if (strcmp(name, names[i]) == 0) return 1;
    }
    return 0;
}

int lb_builtin_run(lb_ctx_t *ctx, int argc, char **argv) {
    const char *n = argv[0];
    if (strcmp(n, "cd") == 0) return bi_cd(ctx, argc, argv);
    if (strcmp(n, "pwd") == 0) return bi_pwd(ctx, argc, argv);
    if (strcmp(n, "export") == 0) return bi_export(ctx, argc, argv);
    if (strcmp(n, "declare") == 0 || strcmp(n, "typeset") == 0) return bi_declare(ctx, argc, argv);
    if (strcmp(n, "unset") == 0) return bi_unset(ctx, argc, argv);
    if (strcmp(n, "true") == 0) return bi_true(ctx, argc, argv);
    if (strcmp(n, "false") == 0) return bi_false(ctx, argc, argv);
    if (strcmp(n, "test") == 0) return bi_test(ctx, argc, argv);
    if (strcmp(n, "[") == 0) return bi_bracket(ctx, argc, argv);
    if (strcmp(n, "sh") == 0 || strcmp(n, "ash") == 0 || strcmp(n, "bash") == 0 || strcmp(n, "hush") == 0)
        return bi_sh(ctx, argc, argv);
    if (strcmp(n, ":") == 0) return bi_colon(ctx, argc, argv);
    if (strcmp(n, "[[") == 0) return bi_dbracket(ctx, argc, argv);
    if (strcmp(n, "history") == 0) return bi_history(ctx, argc, argv);
    if (strcmp(n, "help") == 0) return bi_help(ctx, argc, argv);
    if (strcmp(n, "let") == 0) return bi_let(ctx, argc, argv);
    if (strcmp(n, "times") == 0) return bi_times(ctx, argc, argv);
    if (strcmp(n, "ulimit") == 0) return bi_ulimit(ctx, argc, argv);
    if (strcmp(n, "chdir") == 0) return bi_cd(ctx, argc, argv);
    if (strcmp(n, "exit") == 0) return bi_exit(ctx, argc, argv);
    if (strcmp(n, "break") == 0) return bi_break(ctx, argc, argv);
    if (strcmp(n, "continue") == 0) return bi_continue(ctx, argc, argv);
    if (strcmp(n, "return") == 0) return bi_return(ctx, argc, argv);
    if (strcmp(n, "shift") == 0) return bi_shift(ctx, argc, argv);
    if (strcmp(n, "set") == 0) return bi_set(ctx, argc, argv);
    if (strcmp(n, ".") == 0 || strcmp(n, "source") == 0) return bi_dot(ctx, argc, argv);
    if (strcmp(n, "local") == 0) return bi_local(ctx, argc, argv);
    if (strcmp(n, "type") == 0) return bi_type(ctx, argc, argv);
    if (strcmp(n, "hash") == 0) return bi_hash(ctx, argc, argv);
    if (strcmp(n, "eval") == 0) return bi_eval(ctx, argc, argv);
    if (strcmp(n, "exec") == 0) return bi_exec(ctx, argc, argv);
    if (strcmp(n, "read") == 0) return bi_read(ctx, argc, argv);
    if (strcmp(n, "readonly") == 0) return bi_readonly(ctx, argc, argv);
    if (strcmp(n, "wait") == 0) return bi_wait(ctx, argc, argv);
    if (strcmp(n, "trap") == 0) return bi_trap(ctx, argc, argv);
    if (strcmp(n, "umask") == 0) return bi_umask(ctx, argc, argv);
    if (strcmp(n, "getopts") == 0) return bi_getopts(ctx, argc, argv);
    if (strcmp(n, "command") == 0) return bi_command(ctx, argc, argv);
    if (strcmp(n, "alias") == 0) return bi_alias(ctx, argc, argv);
    if (strcmp(n, "unalias") == 0) return bi_unalias(ctx, argc, argv);
    if (strcmp(n, "jobs") == 0) return bi_jobs(ctx, argc, argv);
    if (strcmp(n, "fg") == 0) return bi_fg(ctx, argc, argv);
    if (strcmp(n, "bg") == 0) return bi_bg(ctx, argc, argv);
    return 127;
}
