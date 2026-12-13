#include "internal.h"
#include "cmdutil.h"
#include "fsutil.h"
#include "packio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

typedef struct {
    char **v;
    int n;
    int cap;
} plines_t;

static int pl_push(plines_t *ls, const char *s, size_t n) {
    char *d;
    if (ls->n == ls->cap) {
        int nc = ls->cap ? ls->cap * 2 : 16;
        char **nv = realloc(ls->v, (size_t)nc * sizeof(char *));
        if (!nv) return -1;
        ls->v = nv;
        ls->cap = nc;
    }
    d = malloc(n + 1);
    if (!d) return -1;
    memcpy(d, s, n);
    d[n] = 0;
    ls->v[ls->n++] = d;
    return 0;
}

static void pl_free(plines_t *ls) {
    int i;
    for (i = 0; i < ls->n; i++) free(ls->v[i]);
    free(ls->v);
}

static int split_keep(const char *data, size_t n, plines_t *ls) {
    size_t i = 0, start = 0;
    memset(ls, 0, sizeof(*ls));
    while (i < n) {
        if (data[i] == '\n') {
            size_t len = i - start;
            if (len && data[i - 1] == '\r') len--;
            if (pl_push(ls, data + start, len) != 0) return -1;
            start = i + 1;
        }
        i++;
    }
    if (start < n && pl_push(ls, data + start, n - start) != 0) return -1;
    return 0;
}

static const char *strip_path(const char *p, int nstrip) {
    int i;
    if (strncmp(p, "a/", 2) == 0 || strncmp(p, "b/", 2) == 0) {
        if (nstrip == 0) return p;
    }
    for (i = 0; i < nstrip && *p; i++) {
        while (*p && *p != '/' && *p != '\\') p++;
        if (*p) p++;
    }
    return p;
}

int lb_applet_patch(lb_ctx_t *ctx, int argc, char **argv) {
    int pstrip = 0;
    const char *patchfile = NULL;
    const char *target = NULL;
    int i;
    size_t pn = 0, fn = 0;
    char *pdata, *fdata = NULL;
    plines_t patch, file, out;
    const char *name = NULL;
    char tmp[LB_PATH_MAX];
    int li = 0;
    int rc = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) pstrip = atoi(argv[++i]);
        else if (strncmp(argv[i], "-p", 2) == 0 && argv[i][2]) pstrip = atoi(argv[i] + 2);
        else if (strcmp(argv[i], "-i") == 0 && i + 1 < argc) patchfile = argv[++i];
        else target = argv[i];
    }
    pdata = patchfile ? lb_pack_slurp_path(ctx, patchfile, &pn) : lb_pack_slurp_fd(ctx->fd_in, &pn);
    if (!pdata) return 1;
    if (split_keep(pdata, pn, &patch) != 0) {
        free(pdata);
        return 1;
    }
    free(pdata);
    memset(&file, 0, sizeof(file));
    memset(&out, 0, sizeof(out));
    tmp[0] = 0;
    for (li = 0; li < patch.n; li++) {
        if (strncmp(patch.v[li], "+++ ", 4) == 0) {
            const char *p = patch.v[li] + 4;
            size_t k = 0;
            while (*p == ' ') p++;
            while (*p && *p != '\t' && *p != ' ' && k + 1 < sizeof(tmp)) tmp[k++] = *p++;
            tmp[k] = 0;
            name = strip_path(tmp, pstrip);
            if (!target) target = name;
            break;
        }
    }
    if (!target) {
        pl_free(&patch);
        return 1;
    }
    /* Refuse path escape via +++ header or argv target (absolute / ..). */
    if (!lb_pack_safe_name(target)) {
        lb_puts_fd(ctx->fd_err, "patch: refusing unsafe target path\n");
        pl_free(&patch);
        return 1;
    }
    {
        char cwd[LB_PATH_MAX], under[LB_PATH_MAX];
        if (ctx && ctx->cwd[0])
            snprintf(cwd, sizeof(cwd), "%s", ctx->cwd);
        else if (lb_getcwd(cwd, sizeof(cwd)) != 0) {
            lb_puts_fd(ctx->fd_err, "patch: refusing unsafe target path\n");
            pl_free(&patch);
            return 1;
        }
        if (lb_pack_under_root(cwd, target, under, sizeof(under)) != 0) {
            lb_puts_fd(ctx->fd_err, "patch: refusing unsafe target path\n");
            pl_free(&patch);
            return 1;
        }
    }
    fdata = lb_pack_slurp_path(ctx, target, &fn);
    if (!fdata) {
        fdata = calloc(1, 1);
        fn = 0;
    }
    split_keep(fdata, fn, &file);
    free(fdata);
    {
        int fi = 0;
        li = 0;
        while (li < patch.n) {
            if (strncmp(patch.v[li], "@@", 2) != 0) {
                li++;
                continue;
            }
            {
                plines_t oldl, newl;
                int found = -1;
                int k;
                memset(&oldl, 0, sizeof(oldl));
                memset(&newl, 0, sizeof(newl));
                li++;
                while (li < patch.n && strncmp(patch.v[li], "@@", 2) != 0 &&
                       strncmp(patch.v[li], "--- ", 4) != 0 && strncmp(patch.v[li], "+++ ", 4) != 0) {
                    const char *s = patch.v[li];
                    if (s[0] == '\\') {
                        li++;
                        continue;
                    }
                    if (s[0] == ' ' || s[0] == '-') pl_push(&oldl, s[0] ? s + 1 : s, strlen(s[0] ? s + 1 : s));
                    if (s[0] == ' ' || s[0] == '+') pl_push(&newl, s[0] ? s + 1 : s, strlen(s[0] ? s + 1 : s));
                    if (s[0] != ' ' && s[0] != '-' && s[0] != '+' && s[0]) {
                        /* context line without prefix is not part of the hunk */
                    }
                    li++;
                }
                for (k = fi; k + oldl.n <= file.n; k++) {
                    int m, ok = 1;
                    for (m = 0; m < oldl.n; m++) {
                        if (strcmp(file.v[k + m], oldl.v[m]) != 0) {
                            ok = 0;
                            break;
                        }
                    }
                    if (ok) {
                        found = k;
                        break;
                    }
                }
                if (found < 0 && oldl.n == 0) found = fi;
                if (found < 0) {
                    rc = 1;
                    pl_free(&oldl);
                    pl_free(&newl);
                    break;
                }
                while (fi < found) {
                    pl_push(&out, file.v[fi], strlen(file.v[fi]));
                    fi++;
                }
                for (k = 0; k < newl.n; k++) pl_push(&out, newl.v[k], strlen(newl.v[k]));
                fi = found + oldl.n;
                pl_free(&oldl);
                pl_free(&newl);
            }
        }
        while (fi < file.n) {
            pl_push(&out, file.v[fi], strlen(file.v[fi]));
            fi++;
        }
    }
    if (rc == 0) {
        size_t total = 0, used = 0;
        char *buf;
        int k;
        for (k = 0; k < out.n; k++) total += strlen(out.v[k]) + 1;
        buf = malloc(total + 1);
        if (!buf) rc = 1;
        else {
            for (k = 0; k < out.n; k++) {
                size_t len = strlen(out.v[k]);
                memcpy(buf + used, out.v[k], len);
                used += len;
                buf[used++] = '\n';
            }
            if (lb_pack_write_path(ctx, target, buf, used) != 0) rc = 1;
            free(buf);
        }
    }
    pl_free(&patch);
    pl_free(&file);
    pl_free(&out);
    return rc;
}
