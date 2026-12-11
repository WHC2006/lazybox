#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int find_var(const lb_ctx_t *ctx, const char *name) {
    int i;
    for (i = 0; i < ctx->var_n; i++) {
        if (strcmp(ctx->vars[i].name, name) == 0) return i;
    }
    return -1;
}

int lb_var_set(lb_ctx_t *ctx, const char *name, const char *value, int export_mode) {
    int i = find_var(ctx, name);
    char *nv;
    if (i >= 0 && ctx->vars[i].readonly) return -1;
    if (i < 0) {
        lb_var_t *nvv;
        if (ctx->var_n == ctx->var_cap) {
            int nc = ctx->var_cap ? ctx->var_cap * 2 : 16;
            nvv = realloc(ctx->vars, (size_t)nc * sizeof(lb_var_t));
            if (!nvv) return -1;
            ctx->vars = nvv;
            ctx->var_cap = nc;
        }
        ctx->vars[ctx->var_n].name = malloc(strlen(name) + 1);
        if (!ctx->vars[ctx->var_n].name) return -1;
        strcpy(ctx->vars[ctx->var_n].name, name);
        ctx->vars[ctx->var_n].value = NULL;
        ctx->vars[ctx->var_n].exported = 0;
        ctx->vars[ctx->var_n].readonly = 0;
        i = ctx->var_n++;
    }
    nv = malloc(strlen(value) + 1);
    if (!nv) return -1;
    strcpy(nv, value);
    free(ctx->vars[i].value);
    ctx->vars[i].value = nv;
    if (export_mode > 0) ctx->vars[i].exported = 1;
    return 0;
}

int lb_var_unset(lb_ctx_t *ctx, const char *name) {
    int i = find_var(ctx, name);
    if (i < 0) return 0;
    if (ctx->vars[i].readonly) return -1;
    free(ctx->vars[i].name);
    free(ctx->vars[i].value);
    ctx->vars[i] = ctx->vars[ctx->var_n - 1];
    ctx->var_n--;
    return 0;
}

int lb_var_readonly(lb_ctx_t *ctx, const char *name) {
    int i = find_var(ctx, name);
    if (i < 0) {
        if (lb_var_set(ctx, name, "", 0) != 0) return -1;
        i = find_var(ctx, name);
    }
    if (i < 0) return -1;
    ctx->vars[i].readonly = 1;
    return 0;
}

int lb_var_is_readonly(lb_ctx_t *ctx, const char *name) {
    int i = find_var(ctx, name);
    return i >= 0 && ctx->vars[i].readonly;
}

int lb_pos_count(const lb_ctx_t *ctx) { return ctx ? ctx->nargs : 0; }

const char *lb_pos_get(const lb_ctx_t *ctx, int idx) {
    if (!ctx) return NULL;
    if (idx == 0) return ctx->arg0 ? ctx->arg0 : "";
    if (idx < 1 || idx > ctx->nargs || !ctx->args) return NULL;
    return ctx->args[idx - 1];
}

void lb_pos_clear(lb_ctx_t *ctx) {
    int i;
    if (!ctx) return;
    for (i = 0; i < ctx->nargs; i++) free(ctx->args[i]);
    free(ctx->args);
    ctx->args = NULL;
    ctx->nargs = 0;
}

void lb_pos_set(lb_ctx_t *ctx, int argc, char **argv, int start) {
    int i, n;
    lb_pos_clear(ctx);
    n = argc > start ? argc - start : 0;
    if (n <= 0) return;
    ctx->args = calloc((size_t)n, sizeof(char *));
    if (!ctx->args) return;
    ctx->nargs = n;
    for (i = 0; i < n; i++) {
        const char *s = argv[start + i] ? argv[start + i] : "";
        ctx->args[i] = malloc(strlen(s) + 1);
        if (ctx->args[i]) strcpy(ctx->args[i], s);
    }
}

typedef struct {
    char *name;
    char *value;
} lb_alias_t;

const char *lb_alias_get(lb_ctx_t *ctx, const char *name) {
    lb_alias_t *a = ctx->aliases;
    int i;
    for (i = 0; i < ctx->alias_n; i++) {
        if (strcmp(a[i].name, name) == 0) return a[i].value;
    }
    return NULL;
}

void lb_alias_free(lb_ctx_t *ctx) {
    lb_alias_t *a = ctx->aliases;
    int i;
    if (!ctx) return;
    for (i = 0; i < ctx->alias_n; i++) {
        free(a[i].name);
        free(a[i].value);
    }
    free(a);
    ctx->aliases = NULL;
    ctx->alias_n = 0;
}

void lb_jobs_free(lb_ctx_t *ctx) {
    int i;
    if (!ctx) return;
    for (i = 0; i < ctx->job_n; i++) {
        free(ctx->jobs[i].cmd);
        if (ctx->jobs[i].thread && !ctx->jobs[i].done) {
            lb_thread_join(ctx->jobs[i].thread);
            ctx->jobs[i].thread = NULL;
        }
    }
    free(ctx->jobs);
    ctx->jobs = NULL;
    ctx->job_n = 0;
    ctx->job_cap = 0;
}

int lb_var_export(lb_ctx_t *ctx, const char *name) {
    int i = find_var(ctx, name);
    if (i < 0) return lb_var_set(ctx, name, "", 1);
    ctx->vars[i].exported = 1;
    return 0;
}

void lb_vars_free(lb_ctx_t *ctx) {
    int i;
    if (!ctx) return;
    for (i = 0; i < ctx->var_n; i++) {
        free(ctx->vars[i].name);
        free(ctx->vars[i].value);
    }
    free(ctx->vars);
    ctx->vars = NULL;
    ctx->var_n = 0;
    ctx->var_cap = 0;
}

int lb_vars_ensure(lb_ctx_t *ctx) {
    if (!ctx || !ctx->vars_pending) return 0;
    ctx->vars_pending = 0;
    return lb_vars_load(ctx);
}

int lb_vars_load(lb_ctx_t *ctx) {
    char **snap = lb_env_snapshot();
    int i;
    if (!snap) return -1;
    for (i = 0; snap[i]; i++) {
        char *eq = strchr(snap[i], '=');
        if (!eq || eq == snap[i]) continue;
        *eq = 0;
        if (lb_var_set(ctx, snap[i], eq + 1, 1) != 0) {
            lb_env_free(snap);
            return -1;
        }
    }
    lb_env_free(snap);
    return 0;
}

static int prefix_name(const char *kv, char *name, size_t n) {
    const char *eq = strchr(kv, '=');
    size_t len;
    if (!eq) return -1;
    len = (size_t)(eq - kv);
    if (len + 1 > n) return -1;
    memcpy(name, kv, len);
    name[len] = 0;
    return 0;
}

char **lb_env_for_child(lb_ctx_t *ctx, char **prefix, int nprefix) {
    char **out;
    int n = 0, i, p;
    int cap = ctx->var_n + nprefix + 1;
    out = calloc((size_t)cap, sizeof(char *));
    if (!out) return NULL;
    for (i = 0; i < ctx->var_n; i++) {
        int replaced = 0;
        char *line;
        size_t need;
        if (!ctx->vars[i].exported) {
            for (p = 0; p < nprefix; p++) {
                char nm[128];
                if (prefix_name(prefix[p], nm, sizeof(nm)) == 0 && strcmp(nm, ctx->vars[i].name) == 0)
                    replaced = 1;
            }
            if (!replaced) continue;
        } else {
            for (p = 0; p < nprefix; p++) {
                char nm[128];
                if (prefix_name(prefix[p], nm, sizeof(nm)) == 0 && strcmp(nm, ctx->vars[i].name) == 0)
                    replaced = 1;
            }
            if (replaced) continue;
        }
        need = strlen(ctx->vars[i].name) + 1 + strlen(ctx->vars[i].value) + 1;
        line = malloc(need);
        if (!line) {
            lb_env_list_free(out);
            return NULL;
        }
        snprintf(line, need, "%s=%s", ctx->vars[i].name, ctx->vars[i].value);
        out[n++] = line;
    }
    for (p = 0; p < nprefix; p++) {
        char *line = malloc(strlen(prefix[p]) + 1);
        if (!line) {
            lb_env_list_free(out);
            return NULL;
        }
        strcpy(line, prefix[p]);
        out[n++] = line;
    }
    out[n] = NULL;
    return out;
}

void lb_env_list_free(char **env) {
    int i;
    if (!env) return;
    for (i = 0; env[i]; i++) free(env[i]);
    free(env);
}
