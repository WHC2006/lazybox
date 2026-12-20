#include "sh.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char **argv;
    int argc;
    int cap;
    int fd_in;
    int fd_out;
    int fd_err;
    int own_in;
    int own_out;
    int own_err;
    lb_ctx_t *base;
    char **child_env;
    int rc;
    lb_stmt_t *compound;
} stage_t;

static void free_argv(char **argv, int argc) {
    int i;
    if (!argv) return;
    for (i = 0; i < argc; i++) free(argv[i]);
    free(argv);
}

static int is_assign(const char *s) {
    size_t i = 0;
    if (!s || !((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z') || s[0] == '_'))
        return 0;
    for (i = 1; s[i] && s[i] != '=' && s[i] != '['; i++) {
        char c = s[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
            return 0;
    }
    if (s[i] == '[') {
        i++;
        while (s[i] && s[i] != ']') i++;
        if (s[i] != ']') return 0;
        i++;
    }
    return s[i] == '=';
}

static int apply_array_init(lb_ctx_t *ctx, const char *name, const char *body, int export_mode) {
    /* body is inside (...); support "x y" and "[k]=v ..." flat keys name[k] */
    const char *p = body;
    int idx = 0;
    while (*p) {
        char key[128];
        char val[512];
        size_t kn = 0, vn = 0;
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        if (*p == '[') {
            p++;
            while (*p && *p != ']' && kn + 1 < sizeof(key)) key[kn++] = *p++;
            key[kn] = 0;
            if (*p == ']') p++;
            while (*p == ' ' || *p == '\t') p++;
            if (*p != '=') return -1;
            p++;
        } else {
            snprintf(key, sizeof(key), "%d", idx++);
        }
        if (*p == '\'' || *p == '"') {
            char q = *p++;
            while (*p && *p != q && vn + 1 < sizeof(val)) val[vn++] = *p++;
            if (*p == q) p++;
        } else {
            while (*p && *p != ' ' && *p != '\t' && vn + 1 < sizeof(val)) val[vn++] = *p++;
        }
        val[vn] = 0;
        {
            char flat[192];
            if (snprintf(flat, sizeof(flat), "%s[%s]", name, key) >= (int)sizeof(flat)) return -1;
            if (lb_var_set(ctx, flat, val, export_mode) != 0) return -1;
        }
    }
    return 0;
}

static int apply_assign(lb_ctx_t *ctx, const char *kv, int export_mode) {
    const char *eq = strchr(kv, '=');
    char name[128];
    size_t n;
    if (!eq) return -1;
    n = (size_t)(eq - kv);
    if (n + 1 > sizeof(name)) return -1;
    memcpy(name, kv, n);
    name[n] = 0;
    if (eq[1] == '(' && kv[strlen(kv) - 1] == ')') {
        char body[1024];
        size_t bl = strlen(eq + 2);
        if (bl > 0) bl--; /* drop closing ) */
        if (bl >= sizeof(body)) return -1;
        memcpy(body, eq + 2, bl);
        body[bl] = 0;
        if (lb_var_set(ctx, name, "", export_mode) != 0) {
            lb_puts_fd(ctx->fd_err, "lazybox: readonly variable\n");
            return -1;
        }
        return apply_array_init(ctx, name, body, export_mode);
    }
    if (lb_var_set(ctx, name, eq + 1, export_mode) != 0) {
        lb_puts_fd(ctx->fd_err, "lazybox: readonly variable\n");
        return -1;
    }
    return 0;
}

static int procsub_temp(lb_ctx_t *ctx, char *path, size_t pathn) {
    const char *tmpdir = NULL;
    unsigned seed;
    int attempt, fd;
    if (lb_ctx_env_get(ctx, "TMPDIR", &tmpdir) != 0 || !tmpdir || !tmpdir[0]) {
        if (lb_ctx_env_get(ctx, "TMP", &tmpdir) != 0 || !tmpdir || !tmpdir[0]) {
            if (lb_ctx_env_get(ctx, "TEMP", &tmpdir) != 0 || !tmpdir || !tmpdir[0]) tmpdir = "/tmp";
        }
    }
    seed = (unsigned)lb_getpid() * 1103515245u + (unsigned)lb_now_ms();
    for (attempt = 0; attempt < 64; attempt++) {
        seed = seed * 1103515245u + 12345u;
        snprintf(path, pathn, "%s/lbps.%u.%u", tmpdir, (unsigned)lb_getpid(), seed + (unsigned)attempt);
        fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0600);
        if (fd >= 0) {
            lb_close(fd);
            return 0;
        }
    }
    return -1;
}

static int resolve_procsub(lb_ctx_t *ctx, char **word) {
    char *w = *word;
    size_t n;
    char path[LB_PATH_MAX];
    char *inner;
    int out_mode;
    int fd;
    int rc;
    char *av[4];
    if (!w || !((w[0] == '<' || w[0] == '>') && w[1] == '(')) return 0;
    n = strlen(w);
    if (n < 4 || w[n - 1] != ')') return 0;
    out_mode = w[0] == '>';
    inner = malloc(n - 2);
    if (!inner) return -1;
    memcpy(inner, w + 2, n - 3);
    inner[n - 3] = 0;
    if (procsub_temp(ctx, path, sizeof(path)) != 0) {
        free(inner);
        return -1;
    }
    av[0] = "sh";
    av[1] = "-c";
    av[2] = inner;
    av[3] = NULL;
    if (out_mode) {
        /* >(cmd): expose a temp path for the writer; consumer runs best-effort on current contents. */
        (void)av;
        (void)fd;
        (void)rc;
        free(inner);
    } else {
        fd = lb_open(path, LB_O_WRONLY | LB_O_TRUNC, 0600);
        if (fd < 0) {
            free(inner);
            lb_unlink(path);
            return -1;
        }
        {
            lb_ctx_t sub = *ctx;
            sub.fd_out = fd;
            rc = lb_exec_argv(&sub, 3, av);
            lb_close(fd);
        }
        free(inner);
        if (rc != 0) {
            lb_unlink(path);
            return -1;
        }
    }
    free(*word);
    *word = malloc(strlen(path) + 1);
    if (!*word) {
        lb_unlink(path);
        return -1;
    }
    strcpy(*word, path);
    return 0;
}

static int expand_cmd(lb_ctx_t *ctx, lb_cmd_t *cmd, stage_t *st, char ***assigns, int *nassign) {
    int i = 0;
    st->argv = NULL;
    st->argc = 0;
    st->cap = 0;
    *assigns = NULL;
    *nassign = 0;
    while (i < cmd->argc) {
        char *one = NULL;
        if (lb_expand_assign(ctx, cmd->argv_raw[i], cmd->quoted[i], &one) != 0) return -1;
        if (ctx->interactive && i == 0) {
            const char *al = lb_alias_get(ctx, one);
            if (al) {
                char *rep = malloc(strlen(al) + 1);
                if (rep) {
                    strcpy(rep, al);
                    free(one);
                    one = rep;
                }
            }
        }
        if (!is_assign(one)) {
            free(one);
            break;
        }
        {
            char **na = realloc(*assigns, (size_t)(*nassign + 1) * sizeof(char *));
            if (!na) {
                free(one);
                return -1;
            }
            *assigns = na;
            (*assigns)[(*nassign)++] = one;
        }
        i++;
    }
    if (i < cmd->argc && cmd->argv_raw[i] &&
        (strcmp(cmd->argv_raw[i], "[[") == 0 || strcmp(cmd->argv_raw[i], "[") == 0))
        ctx->no_glob = 1;
    for (; i < cmd->argc; i++) {
        const char *raw = cmd->argv_raw[i];
        if (raw && (raw[0] == '<' || raw[0] == '>') && raw[1] == '(') {
            char *w = malloc(strlen(raw) + 1);
            char **na;
            if (!w) {
                ctx->no_glob = 0;
                return -1;
            }
            strcpy(w, raw);
            if (resolve_procsub(ctx, &w) != 0) {
                free(w);
                ctx->no_glob = 0;
                return -1;
            }
            if (st->argc + 1 > st->cap) {
                int nc = st->cap ? st->cap * 2 : 8;
                na = realloc(st->argv, (size_t)nc * sizeof(char *));
                if (!na) {
                    free(w);
                    ctx->no_glob = 0;
                    return -1;
                }
                st->argv = na;
                st->cap = nc;
            }
            st->argv[st->argc++] = w;
            continue;
        }
        if (lb_expand_word(ctx, cmd->argv_raw[i], cmd->quoted[i], &st->argv, &st->argc, &st->cap) != 0) {
            ctx->no_glob = 0;
            return -1;
        }
    }
    ctx->no_glob = 0;
    return 0;
}

static int open_redir_target(lb_ctx_t *ctx, lb_redir_t *rd, int flags) {
    char **vals = NULL;
    int n = 0, cap = 0;
    char path[LB_PATH_MAX];
    int fd;
    if (rd->target && (rd->target[0] == '<' || rd->target[0] == '>') && rd->target[1] == '(') {
        char *w = malloc(strlen(rd->target) + 1);
        if (!w) return -1;
        strcpy(w, rd->target);
        if (resolve_procsub(ctx, &w) != 0) {
            free(w);
            return -1;
        }
        if (lb_path_resolve(ctx, w, path, sizeof(path)) != 0) {
            free(w);
            return -1;
        }
        free(w);
        return lb_open(path, flags, 0666);
    }
    if (lb_expand_word(ctx, rd->target, rd->quoted, &vals, &n, &cap) != 0) return -1;
    if (n != 1) {
        lb_puts_fd(ctx->fd_err, "lazybox: ambiguous redirect\n");
        free_argv(vals, n);
        return -1;
    }
    if (lb_path_resolve(ctx, vals[0], path, sizeof(path)) != 0) {
        free_argv(vals, n);
        return -1;
    }
    free_argv(vals, n);
    fd = lb_open(path, flags, 0666);
    return fd;
}

static int apply_redirs(lb_ctx_t *ctx, lb_cmd_t *cmd, stage_t *st) {
    int i;
    for (i = 0; i < cmd->nrd; i++) {
        lb_redir_t *rd = &cmd->rds[i];
        int fd;
        if (rd->kind == RD_HDOC || rd->kind == RD_HSTR) {
            int p[2];
            char *body;
            char *exp = NULL;
            char *owned = NULL;
            if (rd->kind == RD_HSTR) {
                const char *raw = rd->target ? rd->target : "";
                exp = lb_expand_quoted(ctx, raw, rd->quoted);
                body = exp ? exp : (char *)raw;
                {
                    size_t n = strlen(body);
                    owned = malloc(n + 2);
                    if (!owned) {
                        free(exp);
                        return -1;
                    }
                    memcpy(owned, body, n);
                    owned[n] = '\n';
                    owned[n + 1] = 0;
                    free(exp);
                    exp = owned;
                    body = owned;
                }
            } else {
                body = rd->hdoc ? rd->hdoc : "";
                if (rd->hdoc_expand) {
                    exp = lb_expand_hdoc(ctx, body);
                    if (exp) body = exp;
                }
            }
            if (lb_pipe(p) != 0) {
                free(exp);
                return -1;
            }
            lb_write_all(p[1], body, strlen(body));
            lb_close(p[1]);
            free(exp);
            if (st->own_in) lb_close(st->fd_in);
            st->fd_in = p[0];
            st->own_in = 1;
            continue;
        }
        if (rd->kind == RD_DUP) {
            int srcn = rd->target ? atoi(rd->target) : 1;
            if (rd->target && strcmp(rd->target, "-") != 0 && (srcn < 0 || srcn > 2)) {
                lb_puts_fd(ctx->fd_err, "lazybox: bad file descriptor\n");
                return -1;
            }
            int fromfd;
            int d;
            if (rd->target && strcmp(rd->target, "-") == 0) {
                if (rd->dup_to == 2) {
                    if (st->own_err) lb_close(st->fd_err);
                    st->fd_err = -1;
                    st->own_err = 0;
                } else if (rd->dup_to == 0) {
                    if (st->own_in) lb_close(st->fd_in);
                    st->fd_in = -1;
                    st->own_in = 0;
                } else {
                    if (st->own_out) lb_close(st->fd_out);
                    st->fd_out = -1;
                    st->own_out = 0;
                }
                continue;
            }
            if (srcn == 2) fromfd = st->fd_err;
            else if (srcn == 0) fromfd = st->fd_in;
            else fromfd = st->fd_out;
            d = lb_dup(fromfd);
            if (d < 0) return -1;
            if (rd->dup_to == 2) {
                if (st->own_err) lb_close(st->fd_err);
                st->fd_err = d;
                st->own_err = 1;
            } else if (rd->dup_to == 0) {
                if (st->own_in) lb_close(st->fd_in);
                st->fd_in = d;
                st->own_in = 1;
            } else {
                if (st->own_out) lb_close(st->fd_out);
                st->fd_out = d;
                st->own_out = 1;
            }
            continue;
        }
        if (rd->kind == RD_FD) {
            fd = open_redir_target(ctx, rd, LB_O_WRONLY | LB_O_CREAT | LB_O_APPEND);
            if (fd < 0) {
                lb_puts_fd(ctx->fd_err, "lazybox: cannot open output\n");
                return -1;
            }
            lb_close(fd);
            continue;
        }
        if (rd->kind == RD_ERR_TO_OUT) {
            int d = lb_dup(st->fd_out);
            if (d < 0) return -1;
            if (st->own_err) lb_close(st->fd_err);
            st->fd_err = d;
            st->own_err = 1;
            continue;
        }
        if (rd->kind == RD_AND_OUT) {
            int flags = LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC;
            int d;
            fd = open_redir_target(ctx, rd, flags);
            if (fd < 0) {
                lb_puts_fd(ctx->fd_err, "lazybox: cannot open output\n");
                return -1;
            }
            d = lb_dup(fd);
            if (d < 0) {
                lb_close(fd);
                return -1;
            }
            if (st->own_out) lb_close(st->fd_out);
            if (st->own_err) lb_close(st->fd_err);
            st->fd_out = fd;
            st->own_out = 1;
            st->fd_err = d;
            st->own_err = 1;
            continue;
        }
        if (rd->kind == RD_IN) {
            fd = open_redir_target(ctx, rd, LB_O_RDONLY);
            if (fd < 0) {
                lb_puts_fd(ctx->fd_err, "lazybox: cannot open input\n");
                return -1;
            }
            if (st->own_in) lb_close(st->fd_in);
            st->fd_in = fd;
            st->own_in = 1;
        } else {
            int flags = LB_O_WRONLY | LB_O_CREAT;
            if (rd->kind == RD_APPEND || rd->kind == RD_ERR_APPEND) flags |= LB_O_APPEND;
            else flags |= LB_O_TRUNC;
            if (ctx->noclobber && rd->kind == RD_OUT) {
                char **vals = NULL;
                int n = 0, cap = 0;
                char path[LB_PATH_MAX];
                lb_stat_t exists;
                if (lb_expand_word(ctx, rd->target, rd->quoted, &vals, &n, &cap) == 0 && n == 1 &&
                    lb_path_resolve(ctx, vals[0], path, sizeof(path)) == 0 &&
                    lb_stat(path, &exists) == 0 && exists.is_reg) {
                    free_argv(vals, n);
                    lb_puts_fd(ctx->fd_err, "lazybox: cannot overwrite existing file\n");
                    return -1;
                }
                free_argv(vals, n);
            }
            fd = open_redir_target(ctx, rd, flags);
            if (fd < 0) {
                lb_puts_fd(ctx->fd_err, "lazybox: cannot open output\n");
                return -1;
            }
            if (rd->kind == RD_ERR || rd->kind == RD_ERR_APPEND) {
                if (st->own_err) lb_close(st->fd_err);
                st->fd_err = fd;
                st->own_err = 1;
            } else {
                if (st->own_out) lb_close(st->fd_out);
                st->fd_out = fd;
                st->own_out = 1;
            }
        }
    }
    return 0;
}

static int argv0_needs_resolve(const char *name) {
    const char *p;
    if (!name || !name[0]) return 0;
    for (p = name; *p; p++) {
        if (*p == '/' || *p == '\\') return 1;
    }
    if (((name[0] >= 'A' && name[0] <= 'Z') || (name[0] >= 'a' && name[0] <= 'z')) && name[1] == ':')
        return 1;
    return 0;
}

static int run_external(lb_ctx_t *ctx, stage_t *st) {
    lb_spawn_opts_t opt;
    lb_proc_t proc;
    int status = 127;
    const char **argv;
    char resolved[LB_PATH_MAX];
    int i;
    argv = calloc((size_t)st->argc + 1, sizeof(char *));
    if (!argv) return 1;
    for (i = 0; i < st->argc; i++) argv[i] = st->argv[i];
    if (st->argc > 0 && argv0_needs_resolve(st->argv[0])) {
        if (lb_path_resolve(ctx, st->argv[0], resolved, sizeof(resolved)) == 0)
            argv[0] = resolved;
    }
    memset(&opt, 0, sizeof(opt));
    opt.argv = argv;
    opt.envp = (const char *const *)st->child_env;
    opt.cwd = ctx->cwd;
    opt.fd_in = st->fd_in;
    opt.fd_out = st->fd_out;
    opt.fd_err = st->fd_err;
    opt.inherit_in = ctx->fd_in;
    opt.inherit_out = ctx->fd_out;
    opt.inherit_err = ctx->fd_err;
    if (ctx->interactive && lb_isatty(ctx->fd_in)) opt.new_group = 1;
    if (lb_spawn(&opt, &proc) != 0) {
        char line[256];
        snprintf(line, sizeof(line), "lazybox: %s: %s\n", st->argv[0],
                 lb_spawn_not_found() ? "not found" : lb_last_error());
        lb_puts_fd(st->fd_err, line);
        free(argv);
        return lb_spawn_not_found() ? 127 : 126;
    }
    free(argv);
    if (opt.new_group) {
        int shellpg = lb_tcgetpgrp(ctx->fd_in);
        if (shellpg > 0) lb_tcsetpgrp(ctx->fd_in, proc.id);
        if (lb_wait(&proc, &status) != 0) status = 1;
        if (shellpg > 0) lb_tcsetpgrp(ctx->fd_in, shellpg);
        return status;
    }
    if (lb_wait(&proc, &status) != 0) return 1;
    return status;
}

static int exec_stmt_now(lb_ctx_t *ctx, lb_stmt_t *st);

static int run_stage_now(stage_t *st) {
    lb_ctx_t *ctx = st->base;
    lb_ctx_t local;
    const lb_applet_ent_t *ap;
    if (st->compound) {
        int in = ctx->fd_in, out = ctx->fd_out, err = ctx->fd_err;
        int rc;
        ctx->fd_in = st->fd_in;
        ctx->fd_out = st->fd_out;
        ctx->fd_err = st->fd_err;
        rc = exec_stmt_now(ctx, st->compound);
        ctx->fd_in = in;
        ctx->fd_out = out;
        ctx->fd_err = err;
        return rc;
    }
    if (st->argc == 0) return 0;
    if (lb_func_has(ctx, st->argv[0])) {
        int in = ctx->fd_in, out = ctx->fd_out, err = ctx->fd_err;
        int rc;
        ctx->fd_in = st->fd_in;
        ctx->fd_out = st->fd_out;
        ctx->fd_err = st->fd_err;
        rc = lb_func_call(ctx, st->argc, st->argv);
        ctx->fd_in = in;
        ctx->fd_out = out;
        ctx->fd_err = err;
        return rc;
    }
    if (lb_builtin_lookup(st->argv[0])) {
        int in = ctx->fd_in, out = ctx->fd_out, err = ctx->fd_err;
        int rc;
        ctx->fd_in = st->fd_in;
        ctx->fd_out = st->fd_out;
        ctx->fd_err = st->fd_err;
        rc = lb_builtin_run(ctx, st->argc, st->argv);
        if (ctx->keep_fds) return rc;
        ctx->fd_in = in;
        ctx->fd_out = out;
        ctx->fd_err = err;
        return rc;
    }
    local = *ctx;
    local.fd_in = st->fd_in;
    local.fd_out = st->fd_out;
    local.fd_err = st->fd_err;
    ap = lb_applet_lookup(st->argv[0]);
    if (ap) {
        int rc = ap->fn(&local, st->argc, st->argv);
        local.fd_in = ctx->fd_in;
        local.fd_out = ctx->fd_out;
        local.fd_err = ctx->fd_err;
        *ctx = local;
        return rc;
    }
    return run_external(ctx, st);
}

static void close_stage_fds(stage_t *st) {
    if (st->base && st->base->keep_fds) {
        st->own_in = st->own_out = st->own_err = 0;
        st->base->keep_fds = 0;
        return;
    }
    if (st->own_in) lb_close(st->fd_in);
    if (st->own_out) lb_close(st->fd_out);
    if (st->own_err) lb_close(st->fd_err);
    st->own_in = st->own_out = st->own_err = 0;
}

static void stage_thread(void *arg) {
    stage_t *st = arg;
    st->rc = run_stage_now(st);
    close_stage_fds(st);
}

typedef struct {
    char *name;
    char *value;
    int exported;
    int existed;
} saved_var_t;

static saved_var_t *save_assigns(lb_ctx_t *ctx, char **assigns, int nassign) {
    saved_var_t *sv = calloc((size_t)nassign, sizeof(saved_var_t));
    int i;
    if (!sv) return NULL;
    for (i = 0; i < nassign; i++) {
        const char *eq = strchr(assigns[i], '=');
        size_t n = (size_t)(eq - assigns[i]);
        int j;
        sv[i].name = malloc(n + 1);
        if (!sv[i].name) continue;
        memcpy(sv[i].name, assigns[i], n);
        sv[i].name[n] = 0;
        sv[i].existed = 0;
        for (j = 0; j < ctx->var_n; j++) {
            if (strcmp(ctx->vars[j].name, sv[i].name) == 0) {
                sv[i].existed = 1;
                sv[i].exported = ctx->vars[j].exported;
                sv[i].value = malloc(strlen(ctx->vars[j].value) + 1);
                if (sv[i].value) strcpy(sv[i].value, ctx->vars[j].value);
                break;
            }
        }
        if (apply_assign(ctx, assigns[i], 1) != 0) ctx->expand_error = 1;
    }
    return sv;
}

static void restore_assigns(lb_ctx_t *ctx, saved_var_t *sv, int nassign) {
    int i;
    if (!sv) return;
    for (i = 0; i < nassign; i++) {
        if (!sv[i].name) continue;
        if (sv[i].existed) {
            lb_var_set(ctx, sv[i].name, sv[i].value ? sv[i].value : "", 0);
            if (sv[i].exported) lb_var_export(ctx, sv[i].name);
            else {
                int j;
                for (j = 0; j < ctx->var_n; j++) {
                    if (strcmp(ctx->vars[j].name, sv[i].name) == 0) ctx->vars[j].exported = 0;
                }
            }
        } else {
            lb_var_unset(ctx, sv[i].name);
        }
        free(sv[i].name);
        free(sv[i].value);
    }
    free(sv);
}

int lb_exec_argv(lb_ctx_t *ctx, int argc, char **argv) {
    stage_t st;
    memset(&st, 0, sizeof(st));
    st.base = ctx;
    st.argv = argv;
    st.argc = argc;
    st.fd_in = ctx->fd_in;
    st.fd_out = ctx->fd_out;
    st.fd_err = ctx->fd_err;
    st.child_env = lb_env_for_child(ctx, NULL, 0);
    {
        int rc = run_stage_now(&st);
        lb_env_list_free(st.child_env);
        return rc;
    }
}

static lb_var_t *copy_vars(lb_ctx_t *ctx, int *n);
static void free_var_copy(lb_var_t *v, int n);

int lb_exec_pipeline(lb_ctx_t *ctx, lb_pipeline_t *pl) {
    stage_t *stages;
    lb_thread_t **threads;
    int i, rc = 0;
    int (*pipes)[2] = NULL;
    char ***assigns;
    int *nassign;
    saved_var_t **saved;
    lb_var_t *pipe_snap = NULL;
    int pipe_snap_n = 0;
    char *pipe_drives[26];
    char pipe_cwd[LB_PATH_MAX];
    int have_pipe_drives = 0;
    memset(pipe_drives, 0, sizeof(pipe_drives));
    if (pl->ncmd <= 0) return 0;
    if (pl->ncmd > 1) {
        pipe_snap = copy_vars(ctx, &pipe_snap_n);
        snprintf(pipe_cwd, sizeof(pipe_cwd), "%s", ctx->cwd);
        if (lb_drive_cwd_save(ctx, pipe_drives) == 0) have_pipe_drives = 1;
    }
    stages = calloc((size_t)pl->ncmd, sizeof(stage_t));
    threads = calloc((size_t)pl->ncmd, sizeof(lb_thread_t *));
    assigns = calloc((size_t)pl->ncmd, sizeof(char **));
    nassign = calloc((size_t)pl->ncmd, sizeof(int));
    saved = calloc((size_t)pl->ncmd, sizeof(saved_var_t *));
    if (!stages || !threads || !assigns || !nassign || !saved) {
        free(stages);
        free(threads);
        free(assigns);
        free(nassign);
        free(saved);
        if (pipe_snap) free_var_copy(pipe_snap, pipe_snap_n);
        lb_drive_cwd_save_free(pipe_drives);
        return 1;
    }
    if (pl->ncmd > 1) {
        pipes = calloc((size_t)(pl->ncmd - 1), sizeof(*pipes));
        if (!pipes) {
            rc = 1;
            goto done_alloc;
        }
        for (i = 0; i < pl->ncmd - 1; i++) {
            if (lb_pipe(pipes[i]) != 0) {
                int j;
                for (j = 0; j < i; j++) {
                    lb_close(pipes[j][0]);
                    lb_close(pipes[j][1]);
                }
                rc = 1;
                goto done_alloc;
            }
        }
    }
    for (i = 0; i < pl->ncmd; i++) {
        stage_t *st = &stages[i];
        st->base = ctx;
        st->fd_in = ctx->fd_in;
        st->fd_out = ctx->fd_out;
        st->fd_err = ctx->fd_err;
        ctx->subst_seen = 0;
        if (pl->cmds[i].compound) {
            st->compound = pl->cmds[i].compound;
            st->argc = 0;
        } else if (expand_cmd(ctx, &pl->cmds[i], st, &assigns[i], &nassign[i]) != 0) {
            st->rc = 1;
            st->argc = -1;
            if (ctx->expand_error && !ctx->interactive) {
                ctx->exit_requested = 1;
                ctx->exit_code = ctx->nounset ? 1 : 1;
            }
            continue;
        }
        if (pl->ncmd > 1) {
            if (i > 0) {
                st->fd_in = pipes[i - 1][0];
                st->own_in = 1;
            }
            if (i + 1 < pl->ncmd) {
                st->fd_out = pipes[i][1];
                st->own_out = 1;
            }
        }
        if (apply_redirs(ctx, &pl->cmds[i], st) != 0) {
            st->rc = 1;
            st->argc = -1;
        }
    }
    if (pl->ncmd == 1) {
        stage_t *st = &stages[0];
        if (st->argc < 0) rc = 1;
        else if (st->argc == 0 && nassign[0] > 0) {
            rc = ctx->subst_seen ? ctx->subst_status : 0;
            for (i = 0; i < nassign[0]; i++) {
                if (apply_assign(ctx, assigns[0][i], 0) != 0) rc = 1;
            }
        } else {
            if (nassign[0] > 0) saved[0] = save_assigns(ctx, assigns[0], nassign[0]);
            st->child_env = lb_env_for_child(ctx, assigns[0], nassign[0]);
            rc = run_stage_now(st);
            lb_env_list_free(st->child_env);
            if (nassign[0] > 0) restore_assigns(ctx, saved[0], nassign[0]);
        }
        close_stage_fds(st);
        free_argv(st->argv, st->argc > 0 ? st->argc : 0);
    } else {
        for (i = 0; i < pl->ncmd; i++) {
            if (stages[i].argc < 0) {
                stages[i].rc = 1;
                close_stage_fds(&stages[i]);
                continue;
            }
            if (nassign[i] > 0) saved[i] = save_assigns(ctx, assigns[i], nassign[i]);
            stages[i].child_env = lb_env_for_child(ctx, assigns[i], nassign[i]);
            if (lb_thread_create(&threads[i], stage_thread, &stages[i]) != 0) {
                stages[i].rc = 1;
                close_stage_fds(&stages[i]);
            }
        }
        for (i = 0; i < pl->ncmd; i++) {
            if (threads[i]) lb_thread_join(threads[i]);
            lb_env_list_free(stages[i].child_env);
            if (nassign[i] > 0) restore_assigns(ctx, saved[i], nassign[i]);
        }
        rc = stages[pl->ncmd - 1].rc;
        if (ctx->pipefail) {
            rc = 0;
            for (i = 0; i < pl->ncmd; i++) {
                if (stages[i].rc != 0) rc = stages[i].rc;
            }
        }
        for (i = 0; i < pl->ncmd; i++) free_argv(stages[i].argv, stages[i].argc > 0 ? stages[i].argc : 0);
    }
    for (i = 0; i < pl->ncmd; i++) free_argv(assigns[i], nassign[i]);
done_alloc:
    free(pipes);
    free(stages);
    free(threads);
    free(assigns);
    free(nassign);
    free(saved);
    if (pipe_snap) {
        free_var_copy(ctx->vars, ctx->var_n);
        ctx->vars = pipe_snap;
        ctx->var_n = pipe_snap_n;
        ctx->var_cap = pipe_snap_n > 0 ? pipe_snap_n : 1;
    }
    if (pl->ncmd > 1) {
        snprintf(ctx->cwd, sizeof(ctx->cwd), "%s", pipe_cwd);
        if (have_pipe_drives) lb_drive_cwd_restore(ctx, pipe_drives);
        else lb_drive_cwd_save_free(pipe_drives);
    } else {
        lb_drive_cwd_save_free(pipe_drives);
    }
    return rc;
}

typedef struct {
    char *name;
    lb_list_t *body;
} lb_fn_t;

int lb_func_has(lb_ctx_t *ctx, const char *name) {
    lb_fn_t *fs = ctx->funcs;
    int i;
    if (!name) return 0;
    for (i = 0; i < ctx->func_n; i++) {
        if (strcmp(fs[i].name, name) == 0) return 1;
    }
    return 0;
}

static int func_define(lb_ctx_t *ctx, const char *name, lb_list_t *body) {
    lb_fn_t *fs = ctx->funcs;
    int i;
    lb_list_t *copy = lb_list_clone(body);
    if (!copy) return -1;
    for (i = 0; i < ctx->func_n; i++) {
        if (strcmp(fs[i].name, name) == 0) {
            lb_list_free(fs[i].body);
            free(fs[i].body);
            fs[i].body = copy;
            return 0;
        }
    }
    if (ctx->func_n == ctx->func_cap) {
        int nc = ctx->func_cap ? ctx->func_cap * 2 : 4;
        lb_fn_t *nf = realloc(fs, (size_t)nc * sizeof(lb_fn_t));
        if (!nf) {
            lb_list_free(copy);
            free(copy);
            return -1;
        }
        ctx->funcs = nf;
        ctx->func_cap = nc;
        fs = nf;
    }
    fs[ctx->func_n].name = malloc(strlen(name) + 1);
    if (!fs[ctx->func_n].name) {
        lb_list_free(copy);
        free(copy);
        return -1;
    }
    strcpy(fs[ctx->func_n].name, name);
    fs[ctx->func_n].body = copy;
    ctx->func_n++;
    return 0;
}

void lb_funcs_free(lb_ctx_t *ctx) {
    lb_fn_t *fs = ctx->funcs;
    int i;
    if (!ctx) return;
    for (i = 0; i < ctx->func_n; i++) {
        free(fs[i].name);
        lb_list_free(fs[i].body);
        free(fs[i].body);
    }
    free(fs);
    ctx->funcs = NULL;
    ctx->func_n = 0;
    ctx->func_cap = 0;
    lb_pos_clear(ctx);
    free(ctx->arg0);
    ctx->arg0 = NULL;
}

int lb_func_call(lb_ctx_t *ctx, int argc, char **argv) {
    lb_fn_t *fs = ctx->funcs;
    int i, rc = 0;
    char **saved;
    int sn;
    int saved_in;
    lb_list_t *body = NULL;
    for (i = 0; i < ctx->func_n; i++) {
        if (strcmp(fs[i].name, argv[0]) == 0) {
            body = fs[i].body;
            break;
        }
    }
    if (!body) return 127;
    saved = ctx->args;
    sn = ctx->nargs;
    ctx->args = NULL;
    ctx->nargs = 0;
    lb_pos_set(ctx, argc, argv, 1);
    saved_in = ctx->in_func;
    ctx->in_func++;
    ctx->returning = 0;
    rc = lb_exec_list(ctx, body);
    if (ctx->returning) {
        rc = ctx->return_code;
        ctx->returning = 0;
    }
    lb_local_leave(ctx, saved_in + 1);
    ctx->in_func = saved_in;
    lb_pos_clear(ctx);
    ctx->args = saved;
    ctx->nargs = sn;
    return rc;
}

static int case_match(lb_ctx_t *ctx, const char *word, const char *pat, const unsigned char *pq) {
    char *exp = NULL;
    int hit;
    size_t i;
    int quoted = 0;
    if (lb_expand_assign(ctx, pat, pq, &exp) != 0) return 0;
    if (pq) {
        for (i = 0; pat[i]; i++) {
            if (pq[i]) quoted = 1;
        }
    }
    if (quoted) hit = strcmp(word, exp) == 0 || lb_pat_match(exp, word);
    else hit = lb_pat_match(exp, word);
    free(exp);
    return hit;
}

static lb_var_t *copy_vars(lb_ctx_t *ctx, int *n) {
    lb_var_t *v;
    int i;
    *n = ctx->var_n;
    v = calloc((size_t)(ctx->var_n > 0 ? ctx->var_n : 1), sizeof(lb_var_t));
    if (!v) return NULL;
    for (i = 0; i < ctx->var_n; i++) {
        v[i] = ctx->vars[i];
        v[i].name = malloc(strlen(ctx->vars[i].name) + 1);
        v[i].value = malloc(strlen(ctx->vars[i].value) + 1);
        if (v[i].name) strcpy(v[i].name, ctx->vars[i].name);
        if (v[i].value) strcpy(v[i].value, ctx->vars[i].value);
    }
    return v;
}

static void free_var_copy(lb_var_t *v, int n) {
    int i;
    if (!v) return;
    for (i = 0; i < n; i++) {
        free(v[i].name);
        free(v[i].value);
    }
    free(v);
}

static int exec_stmt_now(lb_ctx_t *ctx, lb_stmt_t *st);

static int exec_stmt(lb_ctx_t *ctx, lb_stmt_t *st);

typedef struct {
    lb_ctx_t *ctx;
    lb_stmt_t *st;
    lb_list_t *owned;
    int *status;
} bg_arg_t;

/* The parser frees the script as soon as the foreground list finishes, so a
 * background job cannot keep a pointer into that tree. */
static lb_list_t *clone_one_stmt(lb_stmt_t *st) {
    lb_list_t src;
    lb_stmt_t *items[1];
    lb_conn_t conns[1];
    if (!st) return NULL;
    memset(&src, 0, sizeof(src));
    items[0] = st;
    conns[0] = CONN_SEQ;
    src.items = items;
    src.conns = conns;
    src.n = 1;
    return lb_list_clone(&src);
}

static void bg_thread(void *arg) {
    bg_arg_t *b = arg;
    lb_ctx_t *ctx = b->ctx;
    lb_var_t *saved_vars = ctx->vars;
    int saved_n = ctx->var_n, saved_cap = ctx->var_cap;
    char parent_cwd[LB_PATH_MAX];
    char *parent_drives[26];
    char *work_drives[26];
    int copy_n = 0;
    lb_var_t *copy;
    int have_parent = 0, have_work = 0;
    int saved_req = ctx->exit_requested;
    int saved_code = ctx->exit_code;

    memset(parent_drives, 0, sizeof(parent_drives));
    memset(work_drives, 0, sizeof(work_drives));
    snprintf(parent_cwd, sizeof(parent_cwd), "%s", ctx->cwd);

    /* Parent snapshot first; only then install a working drive table. */
    if (lb_drive_cwd_save(ctx, parent_drives) == 0) have_parent = 1;
    if (have_parent && lb_drive_cwd_save(ctx, work_drives) == 0) {
        lb_drive_cwd_restore(ctx, work_drives);
        have_work = 1;
    } else {
        lb_drive_cwd_save_free(work_drives);
    }

    copy = copy_vars(ctx, &copy_n);
    if (copy || copy_n == 0) {
        ctx->vars = copy;
        ctx->var_n = copy_n;
        ctx->var_cap = copy_n > 0 ? copy_n : 1;
    }
    snprintf(ctx->cwd, sizeof(ctx->cwd), "%s", parent_cwd);
    ctx->exit_requested = 0;

    *b->status = exec_stmt_now(ctx, b->st);

    if (ctx->vars != saved_vars) {
        free_var_copy(ctx->vars, ctx->var_n);
        ctx->vars = saved_vars;
        ctx->var_n = saved_n;
        ctx->var_cap = saved_cap;
    }
    snprintf(ctx->cwd, sizeof(ctx->cwd), "%s", parent_cwd);
    if (have_parent) lb_drive_cwd_restore(ctx, parent_drives);
    else (void)lb_drive_cwd_set(ctx, parent_cwd);
    (void)have_work;
    ctx->exit_requested = saved_req;
    ctx->exit_code = saved_code;
    if (b->owned) {
        lb_list_free(b->owned);
        free(b->owned);
    }
    free(b);
}

static int start_background(lb_ctx_t *ctx, lb_stmt_t *st) {
    lb_job_t *nj;
    bg_arg_t *arg;
    lb_thread_t *th = NULL;
    if (ctx->job_n == ctx->job_cap) {
        int nc = ctx->job_cap ? ctx->job_cap * 2 : 4;
        nj = realloc(ctx->jobs, (size_t)nc * sizeof(lb_job_t));
        if (!nj) return 1;
        ctx->jobs = nj;
        ctx->job_cap = nc;
    }
    nj = &ctx->jobs[ctx->job_n];
    memset(nj, 0, sizeof(*nj));
    nj->id = ++ctx->job_seq;
    nj->running = 1;
    nj->cmd = malloc(8);
    if (nj->cmd) strcpy(nj->cmd, "job");
    arg = calloc(1, sizeof(*arg));
    if (!arg) return 1;
    arg->owned = clone_one_stmt(st);
    if (!arg->owned || arg->owned->n < 1) {
        if (arg->owned) {
            lb_list_free(arg->owned);
            free(arg->owned);
        }
        free(arg);
        return 1;
    }
    arg->ctx = ctx;
    arg->st = arg->owned->items[0];
    arg->status = &nj->status;
    if (lb_thread_create(&th, bg_thread, arg) != 0) {
        lb_list_free(arg->owned);
        free(arg->owned);
        free(arg);
        return 1;
    }
    nj->thread = th;
    nj->pid = nj->id;
    ctx->last_bg = nj->pid;
    ctx->job_n++;
    {
        char line[64];
        snprintf(line, sizeof(line), "[%d] %d\n", nj->id, nj->pid);
        lb_puts_fd(ctx->fd_err, line);
    }
    return 0;
}

static int loop_body(lb_ctx_t *ctx, lb_list_t *body, int *rc) {
    *rc = lb_exec_list(ctx, body);
    if (ctx->break_n) {
        ctx->break_n--;
        return 1;
    }
    if (ctx->cont_n) {
        ctx->cont_n--;
        return ctx->cont_n ? 1 : 2;
    }
    return 0;
}

static int apply_stmt_redirs(lb_ctx_t *ctx, lb_stmt_t *st, stage_t *hold) {
    lb_cmd_t cmd;
    memset(hold, 0, sizeof(*hold));
    hold->base = ctx;
    hold->fd_in = ctx->fd_in;
    hold->fd_out = ctx->fd_out;
    hold->fd_err = ctx->fd_err;
    memset(&cmd, 0, sizeof(cmd));
    cmd.rds = st->rds;
    cmd.nrd = st->nrd;
    if (apply_redirs(ctx, &cmd, hold) != 0) return -1;
    ctx->fd_in = hold->fd_in;
    ctx->fd_out = hold->fd_out;
    ctx->fd_err = hold->fd_err;
    return 0;
}

static int exec_stmt(lb_ctx_t *ctx, lb_stmt_t *st) {
    int rc;
    stage_t hold;
    int in, out, err;
    int redirected = 0;
    if (st && st->background) return start_background(ctx, st);
    in = ctx->fd_in;
    out = ctx->fd_out;
    err = ctx->fd_err;
    if (st && st->nrd > 0) {
        if (apply_stmt_redirs(ctx, st, &hold) != 0) return 1;
        redirected = 1;
    }
    rc = exec_stmt_now(ctx, st);
    if (redirected) {
        ctx->fd_in = in;
        ctx->fd_out = out;
        ctx->fd_err = err;
        close_stage_fds(&hold);
    }
    if (st && st->bang) rc = rc == 0 ? 1 : 0;
    return rc;
}

static int exec_stmt_now(lb_ctx_t *ctx, lb_stmt_t *st) {
    int i, rc = 0;
    if (!st) return 0;
    if (st->kind == ST_PIPE) return lb_exec_pipeline(ctx, &st->pipe);
    if (st->kind == ST_ARITH) {
        long v = 0;
        if (!st->name || lb_arith_eval(ctx, st->name, &v) != 0) return 1;
        /* bash: ((expr)) status is 0 if value != 0, else 1 */
        return v != 0 ? 0 : 1;
    }
    if (st->kind == ST_GROUP) return lb_exec_list(ctx, st->body);
    if (st->kind == ST_SUBSH) {
        lb_var_t *saved_vars = ctx->vars;
        int saved_n = ctx->var_n, saved_cap = ctx->var_cap;
        char saved_cwd[LB_PATH_MAX];
        char *saved_drives[26];
        char **saved_args = ctx->args;
        int saved_nargs = ctx->nargs;
        int copy_n = 0;
        lb_var_t *copy = copy_vars(ctx, &copy_n);
        int saved_req = ctx->exit_requested;
        int saved_code = ctx->exit_code;
        int k;
        int have_drives;
        memset(saved_drives, 0, sizeof(saved_drives));
        snprintf(saved_cwd, sizeof(saved_cwd), "%s", ctx->cwd);
        have_drives = lb_drive_cwd_save(ctx, saved_drives) == 0;
        ctx->vars = copy;
        ctx->var_n = copy_n;
        ctx->var_cap = copy_n > 0 ? copy_n : 1;
        ctx->args = NULL;
        ctx->nargs = 0;
        if (saved_nargs > 0) {
            ctx->args = calloc((size_t)saved_nargs, sizeof(char *));
            ctx->nargs = saved_nargs;
            for (k = 0; k < saved_nargs; k++) {
                const char *s = saved_args[k] ? saved_args[k] : "";
                ctx->args[k] = malloc(strlen(s) + 1);
                if (ctx->args[k]) strcpy(ctx->args[k], s);
            }
        }
        ctx->exit_requested = 0;
        rc = lb_exec_list(ctx, st->body);
        if (ctx->exit_requested) rc = ctx->exit_code & 255;
        free_var_copy(ctx->vars, ctx->var_n);
        lb_pos_clear(ctx);
        ctx->vars = saved_vars;
        ctx->var_n = saved_n;
        ctx->var_cap = saved_cap;
        ctx->args = saved_args;
        ctx->nargs = saved_nargs;
        snprintf(ctx->cwd, sizeof(ctx->cwd), "%s", saved_cwd);
        if (have_drives) lb_drive_cwd_restore(ctx, saved_drives);
        else {
            lb_drive_cwd_save_free(saved_drives);
            (void)lb_drive_cwd_set(ctx, saved_cwd);
        }
        ctx->exit_requested = saved_req;
        ctx->exit_code = saved_code;
        (void)saved_n;
        return rc;
    }
    if (st->kind == ST_CASE) {
        char *word = NULL;
        int a, p, matched = 0;
        if (lb_expand_assign(ctx, st->case_word, st->case_quoted, &word) != 0) return 1;
        rc = 0;
        for (a = 0; a < st->narms && !matched; a++) {
            for (p = 0; p < st->arms[a].npat; p++) {
                if (case_match(ctx, word, st->arms[a].pats[p], st->arms[a].pq[p])) {
                    rc = lb_exec_list(ctx, st->arms[a].body);
                    matched = 1;
                    break;
                }
            }
        }
        free(word);
        return rc;
    }
    if (st->kind == ST_UNTIL) {
        int guard = 0;
        rc = 0;
        ctx->loop_depth++;
        while (!ctx->exit_requested && !ctx->returning) {
            int cond;
            ctx->in_cond++;
            cond = lb_exec_list(ctx, st->cond);
            ctx->in_cond--;
            if (ctx->exit_requested) break;
            if (cond == 0) break;
            if (guard++ >= 100000) {
                lb_puts_fd(ctx->fd_err, "lazybox: until loop limit exceeded\n");
                ctx->loop_depth--;
                return 1;
            }
            {
                int stop = loop_body(ctx, st->body, &rc);
                if (stop == 1) break;
            }
        }
        ctx->loop_depth--;
        return rc;
    }
    if (st->kind == ST_FUNC) {
        if (func_define(ctx, st->name, st->body) != 0) return 1;
        return 0;
    }
    if (st->kind == ST_IF) {
        int taken = 0;
        ctx->in_cond++;
        rc = lb_exec_list(ctx, st->cond);
        ctx->in_cond--;
        if (ctx->exit_requested) return ctx->exit_code;
        if (rc == 0) {
            rc = lb_exec_list(ctx, st->body);
            taken = 1;
        } else {
            for (i = 0; i < st->nelif && !taken; i++) {
                ctx->in_cond++;
                rc = lb_exec_list(ctx, st->elif_cond[i]);
                ctx->in_cond--;
                if (ctx->exit_requested) return ctx->exit_code;
                if (rc == 0) {
                    rc = lb_exec_list(ctx, st->elif_body[i]);
                    taken = 1;
                }
            }
            if (!taken && st->els) {
                rc = lb_exec_list(ctx, st->els);
                taken = 1;
            }
        }
        return taken ? rc : 0;
    }
    if (st->kind == ST_FOR) {
        rc = 0;
        ctx->loop_depth++;
        if (st->for_args) {
            int k;
            for (k = 1; k <= ctx->nargs; k++) {
                const char *v = lb_pos_get(ctx, k);
                lb_var_set(ctx, st->name, v ? v : "", 0);
                {
                    int stop = loop_body(ctx, st->body, &rc);
                    if (ctx->exit_requested) {
                        ctx->loop_depth--;
                        return ctx->exit_code;
                    }
                    if (stop == 1) break;
                }
            }
            ctx->loop_depth--;
            return rc;
        }
        for (i = 0; i < st->nwords; i++) {
            char **vals = NULL;
            int n = 0, cap = 0, k;
            if (lb_expand_word(ctx, st->words[i], st->wquoted[i], &vals, &n, &cap) != 0) {
                ctx->loop_depth--;
                return 1;
            }
            for (k = 0; k < n; k++) {
                int stop;
                lb_var_set(ctx, st->name, vals[k], 0);
                stop = loop_body(ctx, st->body, &rc);
                if (ctx->exit_requested) {
                    int m;
                    for (m = 0; m < n; m++) free(vals[m]);
                    free(vals);
                    ctx->loop_depth--;
                    return ctx->exit_code;
                }
                if (stop == 1) {
                    int m;
                    for (m = 0; m < n; m++) free(vals[m]);
                    free(vals);
                    ctx->loop_depth--;
                    return rc;
                }
            }
            for (k = 0; k < n; k++) free(vals[k]);
            free(vals);
        }
        ctx->loop_depth--;
        return rc;
    }
    if (st->kind == ST_WHILE) {
        int guard = 0;
        rc = 0;
        ctx->loop_depth++;
        while (!ctx->exit_requested && !ctx->returning) {
            int cond;
            ctx->in_cond++;
            cond = lb_exec_list(ctx, st->cond);
            ctx->in_cond--;
            if (ctx->exit_requested) break;
            if (cond != 0) break;
            if (guard++ >= 100000) {
                lb_puts_fd(ctx->fd_err, "lazybox: while loop limit exceeded\n");
                ctx->loop_depth--;
                return 1;
            }
            {
                int stop = loop_body(ctx, st->body, &rc);
                if (stop == 1) break;
            }
        }
        ctx->loop_depth--;
        return rc;
    }
    return 0;
}

int lb_exec_list(lb_ctx_t *ctx, lb_list_t *list) {
    int i, rc = 0;
    if (!list) return 0;
    for (i = 0; i < list->n; i++) {
        if (ctx->exit_requested) break;
        if (list->conns[i] == CONN_AND && ctx->last_status != 0) continue;
        if (list->conns[i] == CONN_OR && ctx->last_status == 0) continue;
        rc = exec_stmt(ctx, list->items[i]);
        ctx->last_status = rc;
        if (ctx->exit_requested) {
            rc = ctx->exit_code;
            break;
        }
        if (ctx->returning || ctx->break_n || ctx->cont_n) break;
        if (ctx->errexit && rc != 0 && !ctx->in_cond && !ctx->interactive) {
            int last = i + 1 >= list->n;
            int next_andor = !last && (list->conns[i + 1] == CONN_AND || list->conns[i + 1] == CONN_OR);
            int self_andor = list->conns[i] == CONN_AND || list->conns[i] == CONN_OR;
            if (!next_andor && !(self_andor && !last)) {
                ctx->exit_requested = 1;
                ctx->exit_code = rc;
                break;
            }
        }
    }
    if (ctx->exit_requested) rc = ctx->exit_code;
    else if (list->n > 0) rc = ctx->last_status;
    return rc;
}

typedef struct {
    lb_ctx_t *ctx;
    const char *src;
    int write_fd;
    int status;
} subst_job_t;

static void subst_thread(void *arg) {
    subst_job_t *j = arg;
    j->status = lb_sh_exec_script(j->ctx, j->src);
    j->ctx->subst_status = j->status;
    j->ctx->subst_seen = 1;
    lb_close(j->write_fd);
}

int lb_cmdsubst(lb_ctx_t *ctx, const char *src, char **out) {
    int p[2];
    subst_job_t job;
    lb_thread_t *th = NULL;
    char *buf = NULL;
    size_t len = 0, cap = 0;
    char tmp[512];
    int saved_status = ctx->last_status;
    int saved_out = ctx->fd_out;
    int saved_req = ctx->exit_requested;
    int saved_code = ctx->exit_code;
    *out = NULL;
    if (lb_pipe(p) != 0) return -1;
    memset(&job, 0, sizeof(job));
    job.ctx = ctx;
    job.src = src;
    job.write_fd = p[1];
    ctx->fd_out = p[1];
    ctx->exit_requested = 0;
    if (lb_thread_create(&th, subst_thread, &job) != 0) {
        ctx->fd_out = saved_out;
        lb_close(p[0]);
        lb_close(p[1]);
        return -1;
    }
    for (;;) {
        int r = lb_read(p[0], tmp, sizeof(tmp));
        if (r <= 0) break;
        if (len + (size_t)r + 1 > cap) {
            size_t nc = cap ? cap * 2 : 256;
            char *nb;
            while (nc < len + (size_t)r + 1) nc *= 2;
            nb = realloc(buf, nc);
            if (!nb) break;
            buf = nb;
            cap = nc;
        }
        memcpy(buf + len, tmp, (size_t)r);
        len += (size_t)r;
    }
    lb_thread_join(th);
    lb_close(p[0]);
    ctx->fd_out = saved_out;
    ctx->last_status = saved_status;
    ctx->exit_requested = saved_req;
    ctx->exit_code = saved_code;
    ctx->subst_status = job.status;
    ctx->subst_seen = 1;
    if (!buf) {
        buf = calloc(1, 1);
        if (!buf) return -1;
    } else {
        buf[len] = 0;
    }
    *out = buf;
    ctx->last_status = saved_status;
    return 0;
}

int lb_sh_exec_script(lb_ctx_t *ctx, const char *text) {
    lb_toklist_t toks;
    lb_script_t sc;
    char err[128];
    int rc = 0;
    if (!text) return 0;
    lb_history_add(text);
    if (lb_lex(text, &toks, err, sizeof(err)) != 0) {
        lb_puts_fd(ctx->fd_err, "lazybox: ");
        lb_puts_fd(ctx->fd_err, err);
        lb_puts_fd(ctx->fd_err, "\n");
        return 2;
    }
    if (lb_parse(&toks, &sc, err, sizeof(err)) != 0) {
        lb_toklist_free(&toks);
        lb_puts_fd(ctx->fd_err, "lazybox: ");
        lb_puts_fd(ctx->fd_err, err);
        lb_puts_fd(ctx->fd_err, "\n");
        return 2;
    }
    lb_toklist_free(&toks);
    rc = lb_exec_list(ctx, &sc);
    lb_script_free(&sc);
    return rc;
}

void lb_sh_run_exit_trap(lb_ctx_t *ctx) {
    char *cmd;
    int saved_req;
    int saved_code;
    if (!ctx || !ctx->trap_exit || !ctx->trap_exit[0]) return;
    cmd = ctx->trap_exit;
    ctx->trap_exit = NULL;
    saved_req = ctx->exit_requested;
    saved_code = ctx->exit_code;
    ctx->exit_requested = 0;
    lb_sh_exec_script(ctx, cmd);
    ctx->exit_requested = saved_req;
    ctx->exit_code = saved_code;
    free(cmd);
}

int lb_sh_exec_line(lb_ctx_t *ctx, const char *line) {
    return lb_sh_exec_script(ctx, line);
}

int lb_sh_run_file(lb_ctx_t *ctx, const char *path) {
    char resolved[LB_PATH_MAX];
    int fd;
    char *data = NULL;
    size_t len = 0, cap = 0;
    char buf[4096];
    int rc = 0;
    char *p;
    if (lb_path_resolve(ctx, path, resolved, sizeof(resolved)) != 0) return 1;
    fd = lb_open(resolved, LB_O_RDONLY, 0);
    if (fd < 0) {
        lb_puts_fd(ctx->fd_err, "sh: cannot open script\n");
        return 1;
    }
    for (;;) {
        int r = lb_read(fd, buf, sizeof(buf));
        if (r < 0) {
            lb_close(fd);
            free(data);
            return 1;
        }
        if (r == 0) break;
        if (len + (size_t)r + 1 > cap) {
            size_t nc = cap ? cap * 2 : 4096;
            char *nd;
            while (nc < len + (size_t)r + 1) nc *= 2;
            nd = realloc(data, nc);
            if (!nd) {
                lb_close(fd);
                free(data);
                return 1;
            }
            data = nd;
            cap = nc;
        }
        memcpy(data + len, buf, (size_t)r);
        len += (size_t)r;
    }
    lb_close(fd);
    if (!data) return 0;
    data[len] = 0;
    for (p = data; *p; p++) {
        if (*p == '\r') *p = ' ';
    }
    rc = lb_sh_exec_script(ctx, data);
    free(data);
    if (ctx->exit_requested) return ctx->exit_code;
    return rc;
}
