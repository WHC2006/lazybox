#include "sh.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int name_start(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

static int name_char(char c) {
    return name_start(c) || (c >= '0' && c <= '9');
}

typedef struct {
    char *text;
    unsigned char *quoted;
    size_t len;
    size_t cap;
} ebuf_t;

static int ebuf_add(ebuf_t *b, char c, unsigned char q) {
    if (b->len + 2 > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 16;
        char *nt;
        unsigned char *nq;
        while (nc < b->len + 2) nc *= 2;
        nt = realloc(b->text, nc);
        nq = realloc(b->quoted, nc);
        if (!nt || !nq) {
            free(nt);
            free(nq);
            return -1;
        }
        b->text = nt;
        b->quoted = nq;
        b->cap = nc;
    }
    b->text[b->len] = c;
    b->quoted[b->len] = q;
    b->len++;
    b->text[b->len] = 0;
    b->quoted[b->len] = 0;
    return 0;
}

static int ebuf_adds(ebuf_t *b, const char *s, unsigned char q) {
    if (!s) return 0;
    for (; *s; s++) {
        if (ebuf_add(b, *s, q) != 0) return -1;
    }
    return 0;
}

static int append_subst(lb_ctx_t *ctx, const char *src, unsigned char mark, ebuf_t *out) {
    char *val = NULL;
    size_t n;
    if (lb_cmdsubst(ctx, src, &val) != 0) return -1;
    if (!val) val = calloc(1, 1);
    n = strlen(val);
    while (n > 0 && val[n - 1] == '\n') val[--n] = 0;
    if (ebuf_adds(out, val, mark) != 0) {
        free(val);
        return -1;
    }
    free(val);
    return 0;
}

static const char *param_value_ex(lb_ctx_t *ctx, const char *name, int *set, char *num, size_t numn, int quiet) {
    const char *val = NULL;
    *set = 0;
    if (!name || !name[0]) return "";
    if (strcmp(name, "?") == 0) {
        snprintf(num, numn, "%d", ctx->last_status);
        *set = 1;
        return num;
    }
    if (strcmp(name, "$") == 0) {
        snprintf(num, numn, "%d", lb_getpid());
        *set = 1;
        return num;
    }
    if (strcmp(name, "!") == 0) {
        snprintf(num, numn, "%d", ctx->last_bg);
        *set = 1;
        return num;
    }
    if (strcmp(name, "#") == 0) {
        snprintf(num, numn, "%d", ctx->nargs);
        *set = 1;
        return num;
    }
    if (strcmp(name, "0") == 0) {
        *set = 1;
        return ctx->arg0 ? ctx->arg0 : "lazybox";
    }
    if (strcmp(name, "-") == 0) {
        static char flags[8];
        int n = 0;
        if (ctx->errexit) flags[n++] = 'e';
        if (ctx->nounset) flags[n++] = 'u';
        if (ctx->noclobber) flags[n++] = 'C';
        flags[n] = 0;
        *set = 1;
        return flags;
    }
    if (name[0] >= '0' && name[0] <= '9') {
        int idx = atoi(name);
        const char *p = lb_pos_get(ctx, idx);
        *set = p != NULL;
        return p ? p : "";
    }
    if (strcmp(name, "@") == 0 || strcmp(name, "*") == 0) {
        *set = ctx->nargs > 0;
        return NULL;
    }
    if (lb_ctx_env_get(ctx, name, &val) == 0) {
        *set = 1;
        return val ? val : "";
    }
    if (ctx->nounset && !quiet) {
        ctx->expand_error = 1;
        return "";
    }
    return "";
}

static const char *param_value(lb_ctx_t *ctx, const char *name, int *set, char *num, size_t numn) {
    return param_value_ex(ctx, name, set, num, numn, 0);
}

static char *join_args(lb_ctx_t *ctx, char sep) {
    size_t n = 1;
    int i;
    char *out;
    size_t o = 0;
    for (i = 0; i < ctx->nargs; i++) n += strlen(ctx->args[i] ? ctx->args[i] : "") + 1;
    out = malloc(n + 1);
    if (!out) return NULL;
    out[0] = 0;
    for (i = 0; i < ctx->nargs; i++) {
        const char *s = ctx->args[i] ? ctx->args[i] : "";
        if (i) out[o++] = sep;
        memcpy(out + o, s, strlen(s));
        o += strlen(s);
    }
    out[o] = 0;
    return out;
}

static int class_match(const char **patp, char c) {
    const char *p = *patp;
    int neg = 0, hit = 0, any = 0;
    if (*p != '[') return 0;
    p++;
    if (*p == '!' || *p == '^') {
        neg = 1;
        p++;
    }
    if (*p == ']') {
        if (c == ']') hit = 1;
        p++;
        any = 1;
    }
    while (*p && *p != ']') {
        char a = *p++;
        any = 1;
        if (*p == '-' && p[1] && p[1] != ']') {
            char b = p[1];
            p += 2;
            if (c >= a && c <= b) hit = 1;
        } else if (c == a) {
            hit = 1;
        }
    }
    if (*p != ']' || !any) return -1;
    *patp = p + 1;
    return neg ? !hit : hit;
}

static int pat_match_inner(const char *pat, const char *name) {
    const char *star = NULL;
    const char *star_n = NULL;
    while (*name) {
        if (*pat == '[') {
            const char *save = pat;
            int m = class_match(&pat, *name);
            if (m < 0) {
                pat = save;
                if (*pat == *name) {
                    pat++;
                    name++;
                    continue;
                }
            } else if (m) {
                name++;
                continue;
            }
        } else if (*pat == '?') {
            pat++;
            name++;
            continue;
        } else if (*pat == '*') {
            star = pat++;
            star_n = name;
            continue;
        } else if (*pat && *pat == *name) {
            pat++;
            name++;
            continue;
        }
        if (star) {
            pat = star + 1;
            name = ++star_n;
            continue;
        }
        return 0;
    }
    while (*pat == '*') pat++;
    return *pat == 0;
}

int lb_pat_match(const char *pat, const char *name) {
    return pat_match_inner(pat, name);
}

static char *remove_prefix(const char *val, const char *pat, int longest) {
    size_t n = strlen(val);
    size_t i, best = (size_t)-1;
    for (i = 0; i <= n; i++) {
        char save;
        char *tmp = malloc(i + 1);
        int hit;
        if (!tmp) return NULL;
        memcpy(tmp, val, i);
        tmp[i] = 0;
        hit = pat_match_inner(pat, tmp);
        free(tmp);
        if (!hit) continue;
        if (!longest) {
            best = i;
            break;
        }
        best = i;
        (void)save;
    }
    if (best == (size_t)-1) best = 0;
    {
        char *out = malloc(n - best + 1);
        if (!out) return NULL;
        strcpy(out, val + best);
        return out;
    }
}

static char *remove_suffix(const char *val, const char *pat, int longest) {
    size_t n = strlen(val);
    size_t i, best = (size_t)-1;
    for (i = 0; i <= n; i++) {
        size_t start = longest ? i : n - i;
        if (pat_match_inner(pat, val + start)) {
            best = start;
            if (!longest) break;
            if (longest) {
                /* continue to find earliest start, which is longest suffix */
            }
        }
        if (!longest && i == n) break;
    }
    if (longest) {
        best = (size_t)-1;
        for (i = 0; i <= n; i++) {
            if (pat_match_inner(pat, val + i)) {
                best = i;
                break;
            }
        }
    }
    if (best == (size_t)-1) {
        char *out = malloc(n + 1);
        if (out) strcpy(out, val);
        return out;
    }
    {
        char *out = malloc(best + 1);
        if (!out) return NULL;
        memcpy(out, val, best);
        out[best] = 0;
        return out;
    }
}

typedef struct {
    const char *s;
    int i;
    int err;
    int noeval;
    lb_ctx_t *ctx;
} arith_t;

static void arith_skip(arith_t *a) {
    while (a->s[a->i] == ' ' || a->s[a->i] == '\t' || a->s[a->i] == '\n') a->i++;
}

static long arith_expr(arith_t *a);
static long arith_assign(arith_t *a);

static long arith_var(arith_t *a, const char *name) {
    const char *val;
    int set = 0;
    char num[32];
    val = param_value_ex(a->ctx, name, &set, num, sizeof(num), 1);
    if (!val || !val[0]) return 0;
    return strtol(val, NULL, 0);
}

static void arith_store(arith_t *a, const char *name, long v) {
    char buf[32];
    if (a->noeval) return;
    snprintf(buf, sizeof(buf), "%ld", v);
    if (lb_var_set(a->ctx, name, buf, 0) != 0) a->err = 1;
}

static long arith_primary(arith_t *a) {
    long v = 0;
    arith_skip(a);
    if (a->s[a->i] == '(') {
        a->i++;
        v = arith_expr(a);
        arith_skip(a);
        if (a->s[a->i] == ')') a->i++;
        else a->err = 1;
        return v;
    }
    if (a->s[a->i] == '+' && a->s[a->i + 1] == '+') {
        char name[128];
        size_t n = 0;
        a->i += 2;
        arith_skip(a);
        while (name_char(a->s[a->i]) && n + 1 < sizeof(name)) name[n++] = a->s[a->i++];
        name[n] = 0;
        if (!n) {
            a->err = 1;
            return 0;
        }
        v = arith_var(a, name) + 1;
        arith_store(a, name, v);
        return v;
    }
    if (a->s[a->i] == '-' && a->s[a->i + 1] == '-') {
        char name[128];
        size_t n = 0;
        a->i += 2;
        arith_skip(a);
        while (name_char(a->s[a->i]) && n + 1 < sizeof(name)) name[n++] = a->s[a->i++];
        name[n] = 0;
        if (!n) {
            a->err = 1;
            return 0;
        }
        v = arith_var(a, name) - 1;
        arith_store(a, name, v);
        return v;
    }
    if (a->s[a->i] == '-' || a->s[a->i] == '+' || a->s[a->i] == '!' || a->s[a->i] == '~') {
        int op = a->s[a->i];
        a->i++;
        v = arith_primary(a);
        if (op == '-') return (long)(0UL - (unsigned long)v);
        if (op == '!') return !v;
        if (op == '~') return (long)~(unsigned long)v;
        return v;
    }
    if (a->s[a->i] >= '0' && a->s[a->i] <= '9') {
        unsigned long uv = 0;
        if (a->s[a->i] == '0' && (a->s[a->i + 1] == 'x' || a->s[a->i + 1] == 'X')) {
            a->i += 2;
            if (!((a->s[a->i] >= '0' && a->s[a->i] <= '9') ||
                  (a->s[a->i] >= 'a' && a->s[a->i] <= 'f') ||
                  (a->s[a->i] >= 'A' && a->s[a->i] <= 'F'))) {
                a->err = 1;
                return 0;
            }
            while ((a->s[a->i] >= '0' && a->s[a->i] <= '9') ||
                   (a->s[a->i] >= 'a' && a->s[a->i] <= 'f') ||
                   (a->s[a->i] >= 'A' && a->s[a->i] <= 'F')) {
                char c = a->s[a->i++];
                unsigned d = c >= '0' && c <= '9' ? (unsigned)(c - '0')
                                                  : (c >= 'a' ? (unsigned)(c - 'a' + 10) : (unsigned)(c - 'A' + 10));
                uv = uv * 16UL + d;
            }
            return (long)uv;
        }
        if (a->s[a->i] == '0' && a->s[a->i + 1] >= '0' && a->s[a->i + 1] <= '9') {
            a->i++;
            while (a->s[a->i] >= '0' && a->s[a->i] <= '7') {
                uv = uv * 8UL + (unsigned long)(a->s[a->i] - '0');
                a->i++;
            }
            if (a->s[a->i] >= '0' && a->s[a->i] <= '9') a->err = 1;
            return (long)uv;
        }
        while (a->s[a->i] >= '0' && a->s[a->i] <= '9') {
            uv = uv * 10UL + (unsigned long)(a->s[a->i] - '0');
            a->i++;
        }
        return (long)uv;
    }
    if (name_start(a->s[a->i]) || a->s[a->i] == '$') {
        char name[128];
        size_t n = 0;
        if (a->s[a->i] == '$') a->i++;
        while (name_char(a->s[a->i]) && n + 1 < sizeof(name)) name[n++] = a->s[a->i++];
        name[n] = 0;
        v = arith_var(a, name);
        if (a->s[a->i] == '+' && a->s[a->i + 1] == '+') {
            a->i += 2;
            arith_store(a, name, v + 1);
            return v;
        }
        if (a->s[a->i] == '-' && a->s[a->i + 1] == '-') {
            a->i += 2;
            arith_store(a, name, v - 1);
            return v;
        }
        return v;
    }
    a->err = 1;
    return 0;
}

static long arith_term(arith_t *a) {
    long v = arith_primary(a);
    for (;;) {
        long r;
        arith_skip(a);
        if (a->s[a->i] == '*' && a->s[a->i + 1] != '=') {
            a->i++;
            v *= arith_primary(a);
        } else if (a->s[a->i] == '/' && a->s[a->i + 1] != '=') {
            a->i++;
            r = arith_primary(a);
            if (r == 0) {
                if (!a->noeval) a->err = 1;
                return 0;
            }
            if (v == LONG_MIN && r == -1) v = LONG_MIN;
            else v /= r;
        } else if (a->s[a->i] == '%' && a->s[a->i + 1] != '=') {
            a->i++;
            r = arith_primary(a);
            if (r == 0) {
                if (!a->noeval) a->err = 1;
                return 0;
            }
            if (v == LONG_MIN && r == -1) v = 0;
            else v %= r;
        } else {
            break;
        }
    }
    return v;
}

static long arith_add(arith_t *a) {
    long v = arith_term(a);
    for (;;) {
        arith_skip(a);
        if (a->s[a->i] == '+' && a->s[a->i + 1] != '=' && a->s[a->i + 1] != '+') {
            a->i++;
            v = (long)((unsigned long)v + (unsigned long)arith_term(a));
        } else if (a->s[a->i] == '-' && a->s[a->i + 1] != '=' && a->s[a->i + 1] != '-') {
            a->i++;
            v = (long)((unsigned long)v - (unsigned long)arith_term(a));
        } else {
            break;
        }
    }
    return v;
}

static long arith_shift(arith_t *a) {
    long v = arith_add(a);
    for (;;) {
        unsigned long bits = (unsigned long)(sizeof(long) * CHAR_BIT);
        long sh;
        arith_skip(a);
        if (a->s[a->i] == '<' && a->s[a->i + 1] == '<' && a->s[a->i + 2] != '=') {
            a->i += 2;
            sh = arith_add(a);
            /* bash-like: shift count modulo word width via unsigned wrap */
            v = (long)((unsigned long)v << ((unsigned long)sh % bits));
        } else if (a->s[a->i] == '>' && a->s[a->i + 1] == '>' && a->s[a->i + 2] != '=') {
            a->i += 2;
            sh = arith_add(a);
            v >>= (int)((unsigned long)sh % bits);
        } else {
            break;
        }
    }
    return v;
}

static long arith_rel(arith_t *a) {
    long v = arith_shift(a);
    for (;;) {
        long r;
        arith_skip(a);
        if (a->s[a->i] == '<' && a->s[a->i + 1] == '=') {
            a->i += 2;
            r = arith_shift(a);
            v = v <= r;
        } else if (a->s[a->i] == '>' && a->s[a->i + 1] == '=') {
            a->i += 2;
            r = arith_shift(a);
            v = v >= r;
        } else if (a->s[a->i] == '<' && a->s[a->i + 1] != '<') {
            a->i++;
            r = arith_shift(a);
            v = v < r;
        } else if (a->s[a->i] == '>' && a->s[a->i + 1] != '>') {
            a->i++;
            r = arith_shift(a);
            v = v > r;
        } else {
            break;
        }
    }
    return v;
}

static long arith_eq(arith_t *a) {
    long v = arith_rel(a);
    for (;;) {
        long r;
        arith_skip(a);
        if (a->s[a->i] == '=' && a->s[a->i + 1] == '=') {
            a->i += 2;
            r = arith_rel(a);
            v = v == r;
        } else if (a->s[a->i] == '!' && a->s[a->i + 1] == '=') {
            a->i += 2;
            r = arith_rel(a);
            v = v != r;
        } else {
            break;
        }
    }
    return v;
}

static long arith_bitand(arith_t *a) {
    long v = arith_eq(a);
    for (;;) {
        arith_skip(a);
        if (a->s[a->i] == '&' && a->s[a->i + 1] != '&' && a->s[a->i + 1] != '=') {
            a->i++;
            v &= arith_eq(a);
        } else {
            break;
        }
    }
    return v;
}

static long arith_bitxor(arith_t *a) {
    long v = arith_bitand(a);
    for (;;) {
        arith_skip(a);
        if (a->s[a->i] == '^' && a->s[a->i + 1] != '=') {
            a->i++;
            v ^= arith_bitand(a);
        } else {
            break;
        }
    }
    return v;
}

static long arith_bitor(arith_t *a) {
    long v = arith_bitxor(a);
    for (;;) {
        arith_skip(a);
        if (a->s[a->i] == '|' && a->s[a->i + 1] != '|' && a->s[a->i + 1] != '=') {
            a->i++;
            v |= arith_bitxor(a);
        } else {
            break;
        }
    }
    return v;
}

static long arith_and(arith_t *a) {
    long v = arith_bitor(a);
    for (;;) {
        long r;
        int saved;
        arith_skip(a);
        if (a->s[a->i] == '&' && a->s[a->i + 1] == '&') {
            a->i += 2;
            saved = a->noeval;
            if (v == 0) a->noeval = 1;
            r = arith_bitor(a);
            a->noeval = saved;
            v = (v && r) ? 1 : 0;
        } else {
            break;
        }
    }
    return v;
}

static long arith_or(arith_t *a) {
    long v = arith_and(a);
    for (;;) {
        long r;
        int saved;
        arith_skip(a);
        if (a->s[a->i] == '|' && a->s[a->i + 1] == '|') {
            a->i += 2;
            saved = a->noeval;
            if (v != 0) a->noeval = 1;
            r = arith_and(a);
            a->noeval = saved;
            v = (v || r) ? 1 : 0;
        } else {
            break;
        }
    }
    return v;
}

static long arith_ternary(arith_t *a) {
    long c = arith_or(a);
    arith_skip(a);
    if (a->s[a->i] == '?') {
        long t, f;
        int saved = a->noeval;
        a->i++;
        a->noeval = saved || c == 0;
        t = arith_assign(a);
        a->noeval = saved;
        arith_skip(a);
        if (a->s[a->i] == ':') a->i++;
        else a->err = 1;
        a->noeval = saved || c != 0;
        f = arith_ternary(a);
        a->noeval = saved;
        return c ? t : f;
    }
    return c;
}

static int assign_op(arith_t *a, char *op, int *oplen) {
    const char *s = a->s + a->i;
    if (s[0] == '<' && s[1] == '<' && s[2] == '=') {
        *op = 'L';
        *oplen = 3;
        return 1;
    }
    if (s[0] == '>' && s[1] == '>' && s[2] == '=') {
        *op = 'R';
        *oplen = 3;
        return 1;
    }
    if (s[1] == '=' && strchr("*/%+-&^|", s[0])) {
        *op = s[0];
        *oplen = 2;
        return 1;
    }
    if (s[0] == '=' && s[1] != '=') {
        *op = '=';
        *oplen = 1;
        return 1;
    }
    return 0;
}

static long arith_assign(arith_t *a) {
    int save;
    arith_skip(a);
    save = a->i;
    if (name_start(a->s[a->i])) {
        char name[128];
        size_t n = 0;
        char op = 0;
        int oplen = 0;
        long rhs, cur;
        while (name_char(a->s[a->i]) && n + 1 < sizeof(name)) name[n++] = a->s[a->i++];
        name[n] = 0;
        arith_skip(a);
        if (assign_op(a, &op, &oplen)) {
            a->i += oplen;
            rhs = arith_assign(a);
            cur = arith_var(a, name);
            if (op == '=') cur = rhs;
            else if (op == '*') cur *= rhs;
            else if (op == '/') {
                if (rhs == 0) {
                    if (!a->noeval) a->err = 1;
                    return 0;
                }
                cur /= rhs;
            } else if (op == '%') {
                if (rhs == 0) {
                    if (!a->noeval) a->err = 1;
                    return 0;
                }
                cur %= rhs;
            } else if (op == '+') cur += rhs;
            else if (op == '-') cur -= rhs;
            else if (op == 'L') cur <<= rhs;
            else if (op == 'R') cur >>= rhs;
            else if (op == '&') cur &= rhs;
            else if (op == '^') cur ^= rhs;
            else if (op == '|') cur |= rhs;
            arith_store(a, name, cur);
            return cur;
        }
        a->i = save;
    }
    return arith_ternary(a);
}

static long arith_expr(arith_t *a) {
    long v = arith_assign(a);
    for (;;) {
        arith_skip(a);
        if (a->s[a->i] == ',') {
            a->i++;
            v = arith_assign(a);
        } else {
            break;
        }
    }
    return v;
}

int lb_arith_eval(lb_ctx_t *ctx, const char *expr, long *out) {
    arith_t a;
    long v;
    memset(&a, 0, sizeof(a));
    a.s = expr ? expr : "";
    a.ctx = ctx;
    arith_skip(&a);
    if (!a.s[a.i]) {
        *out = 0;
        return 0;
    }
    v = arith_expr(&a);
    arith_skip(&a);
    if (a.err || a.s[a.i]) return -1;
    *out = v;
    return 0;
}

static int expand_arith(lb_ctx_t *ctx, const char *expr, char *out, size_t n) {
    arith_t a;
    long v;
    memset(&a, 0, sizeof(a));
    a.s = expr ? expr : "";
    a.ctx = ctx;
    arith_skip(&a);
    if (!a.s[a.i]) {
        snprintf(out, n, "0");
        return 0;
    }
    v = arith_expr(&a);
    arith_skip(&a);
    if (a.err || a.s[a.i]) {
        ctx->expand_error = 1;
        return -1;
    }
    snprintf(out, n, "%ld", v);
    return 0;
}

static int expand_vars(lb_ctx_t *ctx, const char *text, const unsigned char *quoted, ebuf_t *out);

static int expand_sub(lb_ctx_t *ctx, const char *text, unsigned char mark, ebuf_t *out) {
    unsigned char *q;
    ebuf_t tmp;
    size_t n = strlen(text), i;
    int rc;
    q = malloc(n + 1);
    if (!q) return -1;
    for (i = 0; i < n; i++) q[i] = mark == 1 ? 2 : 0;
    q[n] = 0;
    rc = expand_vars(ctx, text, q, &tmp);
    free(q);
    if (rc != 0) return -1;
    rc = ebuf_adds(out, tmp.text, mark);
    free(tmp.text);
    free(tmp.quoted);
    return rc;
}

static int append_param(lb_ctx_t *ctx, const char *name, unsigned char mark, ebuf_t *out, int split_at) {
    int set = 0;
    char num[32];
    const char *val;
    if (strcmp(name, "@") == 0 && mark && split_at) {
        int i;
        for (i = 0; i < ctx->nargs; i++) {
            if (i && ebuf_add(out, ' ', 3) != 0) return -1;
            if (ebuf_adds(out, ctx->args[i] ? ctx->args[i] : "", mark) != 0) return -1;
        }
        return 0;
    }
    if (strcmp(name, "@") == 0 || strcmp(name, "*") == 0) {
        const char *ifs = " ";
        char sep = ' ';
        char *joined;
        if (lb_ctx_env_get(ctx, "IFS", &ifs) == 0 && ifs) sep = ifs[0] ? ifs[0] : ' ';
        if (strcmp(name, "@") == 0 && !mark) {
            int i;
            for (i = 0; i < ctx->nargs; i++) {
                if (i && ebuf_add(out, ' ', 0) != 0) return -1;
                if (ebuf_adds(out, ctx->args[i] ? ctx->args[i] : "", 0) != 0) return -1;
            }
            return 0;
        }
        joined = join_args(ctx, strcmp(name, "*") == 0 && mark ? sep : ' ');
        if (!joined) return -1;
        if (ebuf_adds(out, joined, mark) != 0) {
            free(joined);
            return -1;
        }
        free(joined);
        return 0;
    }
    val = param_value(ctx, name, &set, num, sizeof(num));
    return ebuf_adds(out, val ? val : "", mark);
}

static int expand_brace(lb_ctx_t *ctx, const char *text, size_t *ip, unsigned char mark, ebuf_t *out, int quoted_at) {
    size_t i = *ip;
    char name[128];
    size_t nl = 0;
    int length = 0;
    const char *val;
    int set = 0;
    char num[32];
    char op = 0;
    int twice = 0;
    char *word = NULL;
    size_t wn = 0, wcap = 0;
    int depth = 1;

    if (text[i] == '#') {
        length = 1;
        i++;
    }
    if (text[i] >= '0' && text[i] <= '9') {
        while (text[i] >= '0' && text[i] <= '9' && nl + 1 < sizeof(name)) name[nl++] = text[i++];
    } else if (text[i] == '?' || text[i] == '$' || text[i] == '!' || text[i] == '#' ||
               text[i] == '@' || text[i] == '*' || text[i] == '-') {
        name[nl++] = text[i++];
    } else {
        while (name_char(text[i]) && nl + 1 < sizeof(name)) name[nl++] = text[i++];
    }
    name[nl] = 0;
    /* ${name[index]} — flat keys like BASH_REMATCH[1] */
    if (text[i] == '[') {
        if (nl + 1 < sizeof(name)) name[nl++] = '[';
        i++;
        while (text[i] && text[i] != ']' && nl + 1 < sizeof(name)) name[nl++] = text[i++];
        if (text[i] == ']' && nl + 1 < sizeof(name)) {
            name[nl++] = ']';
            i++;
        }
        name[nl] = 0;
    }
    if (text[i] && text[i] != '}') {
        op = text[i];
        if ((op == ':' || op == '-' || op == '=' || op == '?' || op == '+' || op == '#' || op == '%') &&
            text[i + 1] == op && (op == '#' || op == '%')) {
            twice = 1;
            i += 2;
        } else if (op == ':' && (text[i + 1] == '-' || text[i + 1] == '=' || text[i + 1] == '?' || text[i + 1] == '+')) {
            i++;
            op = text[i++];
            twice = 2; /* colon form */
        } else {
            i++;
        }
        while (text[i] && depth) {
            if (text[i] == '{') depth++;
            if (text[i] == '}') {
                depth--;
                if (depth == 0) break;
            }
            if (wn + 2 > wcap) {
                size_t nc = wcap ? wcap * 2 : 16;
                char *nw = realloc(word, nc);
                if (!nw) {
                    free(word);
                    return -1;
                }
                word = nw;
                wcap = nc;
            }
            word[wn++] = text[i++];
        }
    }
    if (word) word[wn] = 0;
    else {
        word = calloc(1, 1);
        if (!word) return -1;
    }
    if (text[i] == '}') i++;
    *ip = i;

    if (i == 0 || text[i - 1] != '}') {
        free(word);
        ctx->expand_error = 1;
        return -1;
    }

    if (op == '-' || op == '=' || op == '?' || op == '+')
        val = param_value_ex(ctx, name, &set, num, sizeof(num), 1);
    else
        val = param_value(ctx, name, &set, num, sizeof(num));
    if (strcmp(name, "@") == 0 || strcmp(name, "*") == 0) val = "";
    if (!val) val = "";

    if (!name[0] && !length) {
        free(word);
        ctx->expand_error = 1;
        return -1;
    }

    if (length) {
        char buf[32];
        size_t len = strlen(val);
        if (strcmp(name, "@") == 0 || strcmp(name, "*") == 0) len = (size_t)ctx->nargs;
        snprintf(buf, sizeof(buf), "%zu", len);
        free(word);
        return ebuf_adds(out, buf, mark);
    }

    if (op == 0) {
        int rc;
        if (strcmp(name, "@") == 0 || strcmp(name, "*") == 0)
            rc = append_param(ctx, name, mark, out, quoted_at);
        else
            rc = ebuf_adds(out, val, mark);
        free(word);
        return rc;
    }

    if (op == '-' || op == '=' || op == '?' || op == '+') {
        int missing = !set || (twice == 2 && val[0] == 0);
        if (op == '+') {
            int rc = 0;
            if (!missing) rc = expand_sub(ctx, word, mark, out);
            free(word);
            return rc;
        }
        if (missing) {
            if (op == '?') {
                lb_puts_fd(ctx->fd_err, name);
                lb_puts_fd(ctx->fd_err, ": ");
                lb_puts_fd(ctx->fd_err, word[0] ? word : "parameter null or not set");
                lb_puts_fd(ctx->fd_err, "\n");
                ctx->expand_error = 1;
                free(word);
                return -1;
            }
            if (op == '=' && name[0] >= '0' && name[0] <= '9') {
                lb_puts_fd(ctx->fd_err, "cannot assign to positional parameter\n");
                ctx->expand_error = 1;
                free(word);
                return -1;
            }
            if (op == '=') {
                ebuf_t tmp;
                unsigned char *q;
                size_t k, wn2 = strlen(word);
                q = malloc(wn2 + 1);
                if (!q) {
                    free(word);
                    return -1;
                }
                for (k = 0; k < wn2; k++) q[k] = 0;
                q[wn2] = 0;
                if (expand_vars(ctx, word, q, &tmp) != 0) {
                    free(q);
                    free(word);
                    return -1;
                }
                free(q);
                if (name[0] && !(name[0] >= '0' && name[0] <= '9'))
                    lb_var_set(ctx, name, tmp.text, 0);
                {
                    int rc = ebuf_adds(out, tmp.text, mark);
                    free(tmp.text);
                    free(tmp.quoted);
                    free(word);
                    return rc;
                }
            }
            {
                int rc = expand_sub(ctx, word, mark, out);
                free(word);
                return rc;
            }
        }
        {
            int rc = ebuf_adds(out, val, mark);
            free(word);
            return rc;
        }
    }

    if (op == ':') {
        const char *spec = word;
        long off, lenv, slen = (long)strlen(val);
        char *end = NULL;
        while (*spec == ' ' || *spec == '\t') spec++;
        off = strtol(spec, &end, 10);
        if (end == spec) off = 0;
        if (off < 0) off = slen + off;
        if (off < 0) off = 0;
        if (off > slen) off = slen;
        lenv = slen - off;
        if (end && *end == ':') {
            const char *ls = end + 1;
            char *lend = NULL;
            while (*ls == ' ' || *ls == '\t') ls++;
            lenv = strtol(ls, &lend, 10);
            if (lenv < 0) lenv = slen + lenv - off;
            if (lenv < 0) lenv = 0;
        }
        if (off + lenv > slen) lenv = slen - off;
        {
            char *part = malloc((size_t)lenv + 1);
            int rc;
            if (!part) {
                free(word);
                return -1;
            }
            memcpy(part, val + off, (size_t)lenv);
            part[lenv] = 0;
            rc = ebuf_adds(out, part, mark);
            free(part);
            free(word);
            return rc;
        }
    }

    if (op == '/') {
        int all = 0, anchor = 0;
        const char *spec = word;
        const char *slash;
        char *pat, *repl, *res;
        size_t pn, slen, pos = 0, o = 0;
        int rc;
        if (text[*ip] ) {
            /* word already copied */
        }
        if (spec[0] == '/') {
            all = 1;
            spec++;
        } else if (spec[0] == '#' || spec[0] == '%') {
            anchor = spec[0];
            spec++;
        }
        slash = NULL;
        {
            const char *sp;
            for (sp = spec; *sp; sp++) {
                if (*sp == '\\' && sp[1]) {
                    sp++;
                    continue;
                }
                if (*sp == '/') {
                    slash = sp;
                    break;
                }
            }
        }
        pn = slash ? (size_t)(slash - spec) : strlen(spec);
        pat = malloc(pn + 1);
        if (!pat) {
            free(word);
            return -1;
        }
        {
            size_t a, b = 0;
            for (a = 0; a < pn; a++) {
                if (spec[a] == '\\' && a + 1 < pn) a++;
                pat[b++] = spec[a];
            }
            pat[b] = 0;
        }
        repl = malloc((slash ? strlen(slash + 1) : 0) + 1);
        if (!repl) {
            free(pat);
            free(word);
            return -1;
        }
        strcpy(repl, slash ? slash + 1 : "");
        slen = strlen(val);
        res = malloc(slen + strlen(repl) * (slen + 1) + 2);
        if (!res) {
            free(pat);
            free(repl);
            free(word);
            return -1;
        }
        res[0] = 0;
        if (!pat[0]) {
            strcpy(res, val);
        } else if (anchor == '#') {
            size_t mlen = 0, k, best = 0;
            int hit = 0;
            for (k = 0; k <= slen; k++) {
                char *tmp = malloc(k + 1);
                if (!tmp) break;
                memcpy(tmp, val, k);
                tmp[k] = 0;
                if (pat_match_inner(pat, tmp)) {
                    hit = 1;
                    best = k;
                }
                free(tmp);
            }
            (void)mlen;
            if (hit) {
                strcpy(res, repl);
                strcat(res, val + best);
            } else {
                strcpy(res, val);
            }
        } else if (anchor == '%') {
            size_t k, best = slen;
            int hit = 0;
            for (k = 0; k <= slen; k++) {
                if (pat_match_inner(pat, val + k)) {
                    hit = 1;
                    best = k;
                    break;
                }
            }
            if (hit) {
                memcpy(res, val, best);
                res[best] = 0;
                strcat(res, repl);
            } else {
                strcpy(res, val);
            }
        } else {
            pos = 0;
            while (pos < slen || (pos == slen && all == 0 && o == 0 && slen == 0)) {
                size_t k, best = 0;
                int hit = 0;
                if (pos >= slen) break;
                for (k = 1; pos + k <= slen; k++) {
                    char *tmp = malloc(k + 1);
                    if (!tmp) break;
                    memcpy(tmp, val + pos, k);
                    tmp[k] = 0;
                    if (pat_match_inner(pat, tmp)) {
                        hit = 1;
                        best = k;
                    }
                    free(tmp);
                }
                if (hit) {
                    size_t rl = strlen(repl);
                    memcpy(res + o, repl, rl);
                    o += rl;
                    pos += best;
                    res[o] = 0;
                    if (!all) break;
                    continue;
                }
                res[o++] = val[pos++];
                res[o] = 0;
            }
            if (pos <= slen) {
                strcpy(res + o, val + pos);
                o += strlen(val + pos);
            }
            if (pos <= slen && o < slen + strlen(repl) * (slen + 1)) {
                if (pos < slen || (pos == slen && res[o] == 0 && !all)) {
                    /* rest already copied when not all and replaced */
                }
            }
            res[o] = 0;
        }
        rc = ebuf_adds(out, res, mark);
        free(res);
        free(pat);
        free(repl);
        free(word);
        return rc;
    }

    if (op == '#' || op == '%') {
        ebuf_t tmp;
        unsigned char *q;
        size_t k, wn2 = strlen(word);
        char *res;
        int rc;
        q = malloc(wn2 + 1);
        if (!q) {
            free(word);
            return -1;
        }
        for (k = 0; k < wn2; k++) q[k] = 0;
        q[wn2] = 0;
        if (expand_vars(ctx, word, q, &tmp) != 0) {
            free(q);
            free(word);
            return -1;
        }
        free(q);
        if (op == '#') res = remove_prefix(val, tmp.text, twice);
        else res = remove_suffix(val, tmp.text, twice);
        free(tmp.text);
        free(tmp.quoted);
        free(word);
        if (!res) return -1;
        rc = ebuf_adds(out, res, mark);
        free(res);
        return rc;
    }

    {
        int rc = ebuf_adds(out, val, mark);
        free(word);
        return rc;
    }
}

static int expand_vars(lb_ctx_t *ctx, const char *text, const unsigned char *quoted, ebuf_t *out) {
    size_t i = 0;
    memset(out, 0, sizeof(*out));
    if (ebuf_add(out, 0, 0) != 0) return -1;
    out->len = 0;
    out->text[0] = 0;
    while (text[i]) {
        unsigned char q = quoted ? quoted[i] : 0;
        if (text[i] == '`' && q != 1) {
            size_t j = i + 1;
            char *src;
            size_t n;
            unsigned char mark = q == 0 ? 0 : 1;
            while (text[j]) {
                if (text[j] == '\\' && text[j + 1]) {
                    j += 2;
                    continue;
                }
                if (text[j] == '`') break;
                j++;
            }
            n = j - (i + 1);
            src = malloc(n + 1);
            if (!src) return -1;
            {
                size_t a, b = 0;
                for (a = 0; a < n; a++) {
                    if (text[i + 1 + a] == '\\' && a + 1 < n &&
                        (text[i + 2 + a] == '`' || text[i + 2 + a] == '\\' || text[i + 2 + a] == '$')) {
                        src[b++] = text[i + 2 + a];
                        a++;
                    } else {
                        src[b++] = text[i + 1 + a];
                    }
                }
                src[b] = 0;
            }
            if (append_subst(ctx, src, mark, out) != 0) {
                free(src);
                return -1;
            }
            free(src);
            i = text[j] == '`' ? j + 1 : j;
            continue;
        }
        if (text[i] == '$' && text[i + 1] == '(' && text[i + 2] == '(' && q != 1) {
            size_t j = i + 3;
            int depth = 2;
            char *src;
            char num[64];
            unsigned char mark = q == 0 ? 0 : 1;
            while (text[j] && depth > 0) {
                if (text[j] == '(') depth++;
                else if (text[j] == ')') depth--;
                if (depth > 0) j++;
            }
            {
                size_t end = j;
                size_t n;
                if (end > 0 && text[end] == ')' && depth == 0) {
                    /* j points at the closing paren of the pair */
                }
                n = end > i + 3 ? end - (i + 3) : 0;
                if (n > 0 && text[i + 3 + n - 1] == ')') n--;
                src = malloc(n + 1);
                if (!src) return -1;
                memcpy(src, text + i + 3, n);
                src[n] = 0;
            }
            {
                ebuf_t ae;
                unsigned char *aq = calloc(strlen(src) + 1, 1);
                int arc;
                if (!aq) {
                    free(src);
                    return -1;
                }
                arc = expand_vars(ctx, src, aq, &ae);
                free(aq);
                free(src);
                if (arc != 0) return -1;
                arc = expand_arith(ctx, ae.text ? ae.text : "", num, sizeof(num));
                free(ae.text);
                free(ae.quoted);
                if (arc != 0) return -1;
            }
            if (ebuf_adds(out, num, mark) != 0) return -1;
            i = text[j] == ')' ? j + 1 : j;
            if (text[i] == ')') i++;
            continue;
        }
        if (text[i] == '$' && text[i + 1] == '(' && q != 1) {
            int depth = 1;
            size_t j = i + 2;
            char *src;
            size_t n;
            unsigned char mark = q == 0 ? 0 : 1;
            while (text[j] && depth) {
                if (text[j] == '(') depth++;
                else if (text[j] == ')') depth--;
                if (depth) j++;
                else break;
            }
            n = j - (i + 2);
            src = malloc(n + 1);
            if (!src) return -1;
            memcpy(src, text + i + 2, n);
            src[n] = 0;
            if (append_subst(ctx, src, mark, out) != 0) {
                free(src);
                return -1;
            }
            free(src);
            i = text[j] == ')' ? j + 1 : j;
            continue;
        }
        if (text[i] != '$' || q == 1) {
            if (ebuf_add(out, text[i], q == 0 ? 0 : 1) != 0) return -1;
            i++;
            continue;
        }
        {
            unsigned char mark = q == 0 ? 0 : 1;
            char name[128];
            size_t nl = 0;
            if (text[i + 1] == '?' || text[i + 1] == '$' || text[i + 1] == '!' ||
                text[i + 1] == '#' || text[i + 1] == '@' || text[i + 1] == '*') {
                name[0] = text[i + 1];
                name[1] = 0;
                if (append_param(ctx, name, mark, out, q != 0) != 0) return -1;
                i += 2;
                continue;
            }
            if (text[i + 1] >= '0' && text[i + 1] <= '9') {
                name[0] = text[i + 1];
                name[1] = 0;
                if (append_param(ctx, name, mark, out, q != 0) != 0) return -1;
                i += 2;
                continue;
            }
            if (text[i + 1] == '{') {
                size_t j = i + 2;
                if (expand_brace(ctx, text, &j, mark, out, q != 0) != 0) return -1;
                i = j;
                continue;
            }
            if (name_start(text[i + 1])) {
                size_t j = i + 1;
                while (name_char(text[j]) && nl + 1 < sizeof(name)) name[nl++] = text[j++];
                name[nl] = 0;
                if (append_param(ctx, name, mark, out, q != 0) != 0) return -1;
                i = j;
                continue;
            }
            if (ebuf_add(out, '$', mark) != 0) return -1;
            i++;
        }
    }
    if (ctx->expand_error) return -1;
    return 0;
}

static int has_glob(const char *text, const unsigned char *quoted) {
    size_t i;
    if (!text || !quoted) return 0;
    for (i = 0; text[i]; i++) {
        if (!quoted[i] && (text[i] == '*' || text[i] == '?' || text[i] == '[')) return 1;
    }
    return 0;
}

int lb_glob_match(const char *pat, const unsigned char *quoted, const char *name) {
    const char *star_p = NULL;
    const unsigned char *star_q = NULL;
    const char *star_n = NULL;
    if (name[0] == '.' && pat[0] != '.') return 0;
    while (*name) {
        if (*pat == '[' && (!quoted || !*quoted)) {
            const char *save = pat;
            const unsigned char *qsave = quoted;
            int matched = 0, neg = 0, any = 0, closed = 0;
            pat++;
            if (quoted) quoted++;
            if (*pat == '!' || *pat == '^') {
                neg = 1;
                pat++;
                if (quoted) quoted++;
            }
            if (*pat == ']') {
                any = 1;
                if (*name == ']') matched = 1;
                pat++;
                if (quoted) quoted++;
            }
            while (*pat && *pat != ']') {
                char a = *pat++;
                if (quoted) quoted++;
                any = 1;
                if (*pat == '-' && pat[1] && pat[1] != ']') {
                    char b;
                    pat++;
                    if (quoted) quoted++;
                    b = *pat++;
                    if (quoted) quoted++;
                    if (*name >= a && *name <= b) matched = 1;
                } else if (*name == a) {
                    matched = 1;
                }
            }
            if (*pat == ']' && any) {
                closed = 1;
                pat++;
                if (quoted) quoted++;
            }
            if (!closed) {
                pat = save;
                quoted = qsave;
                if (*pat == *name) {
                    pat++;
                    if (quoted) quoted++;
                    name++;
                    continue;
                }
            } else if (neg ? !matched : matched) {
                name++;
                continue;
            }
            if (star_p) {
                pat = star_p + 1;
                quoted = star_q ? star_q + 1 : NULL;
                name = ++star_n;
                continue;
            }
            return 0;
        }
        if (*pat == '?' && (!quoted || !*quoted)) {
            pat++;
            if (quoted) quoted++;
            name++;
            continue;
        }
        if (*pat == '*' && (!quoted || !*quoted)) {
            star_p = pat++;
            if (quoted) star_q = quoted++;
            star_n = name;
            continue;
        }
        if (*pat && *pat == *name) {
            pat++;
            if (quoted) quoted++;
            name++;
            continue;
        }
        if (star_p) {
            pat = star_p + 1;
            quoted = star_q ? star_q + 1 : NULL;
            name = ++star_n;
            continue;
        }
        return 0;
    }
    while (*pat == '*' && (!quoted || !*quoted)) {
        pat++;
        if (quoted) quoted++;
    }
    return *pat == 0;
}

static int push_str(char ***outv, int *outn, int *outcap, const char *s) {
    char *copy;
    if (*outn + 1 >= *outcap) {
        int nc = *outcap ? *outcap * 2 : 8;
        char **nv = realloc(*outv, (size_t)nc * sizeof(char *));
        if (!nv) return -1;
        *outv = nv;
        *outcap = nc;
    }
    copy = malloc(strlen(s) + 1);
    if (!copy) return -1;
    strcpy(copy, s);
    (*outv)[(*outn)++] = copy;
    (*outv)[*outn] = NULL;
    return 0;
}

static int cmp_str(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}

static int glob_dir(lb_ctx_t *ctx, const char *dirpat, const unsigned char *quoted,
                    char ***outv, int *outn, int *outcap, int *hits) {
    const char *slash = NULL;
    size_t i;
    char dir[LB_PATH_MAX];
    char resolved[LB_PATH_MAX];
    lb_dir_t *d;
    lb_dirent_t ent;
    char **found = NULL;
    int nf = 0, cf = 0;
    for (i = 0; dirpat[i]; i++) {
        if (dirpat[i] == '/' && quoted && !quoted[i]) slash = dirpat + i;
    }
    if (slash) {
        size_t dl = (size_t)(slash - dirpat);
        if (dl + 1 > sizeof(dir)) return -1;
        memcpy(dir, dirpat, dl);
        dir[dl] = 0;
        if (lb_path_resolve(ctx, dir[0] ? dir : "/", resolved, sizeof(resolved)) != 0) return 0;
        dirpat = slash + 1;
        quoted = quoted + dl + 1;
    } else {
        if (lb_path_resolve(ctx, ".", resolved, sizeof(resolved)) != 0) return -1;
    }
    d = lb_opendir(resolved);
    if (!d) return 0;
    while (lb_readdir(d, &ent) == 1) {
        if (!lb_glob_match(dirpat, quoted, ent.name)) continue;
        if (nf == cf) {
            int nc = cf ? cf * 2 : 8;
            char **nn = realloc(found, (size_t)nc * sizeof(char *));
            if (!nn) {
                lb_closedir(d);
                return -1;
            }
            found = nn;
            cf = nc;
        }
        if (slash) {
            size_t need = strlen(dir) + 1 + strlen(ent.name) + 1;
            char *s = malloc(need);
            if (!s) {
                lb_closedir(d);
                return -1;
            }
            snprintf(s, need, "%s/%s", dir, ent.name);
            found[nf++] = s;
        } else {
            char *s = malloc(strlen(ent.name) + 1);
            if (!s) {
                lb_closedir(d);
                return -1;
            }
            strcpy(s, ent.name);
            found[nf++] = s;
        }
    }
    lb_closedir(d);
    if (nf) qsort(found, (size_t)nf, sizeof(char *), cmp_str);
    for (i = 0; i < (size_t)nf; i++) {
        if (push_str(outv, outn, outcap, found[i]) != 0) {
            int k;
            for (k = 0; k < nf; k++) free(found[k]);
            free(found);
            return -1;
        }
        (*hits)++;
        free(found[i]);
    }
    free(found);
    return 0;
}

static int is_ifs_ws(char c) {
    return c == ' ' || c == '\t' || c == '\n';
}

static int apply_tilde(lb_ctx_t *ctx, const char *text, const unsigned char *quoted,
                       char **out, unsigned char **oq) {
    const char *home = NULL;
    size_t n, i, hn;
    if (!text || text[0] != '~' || (quoted && quoted[0])) {
        *out = malloc(strlen(text) + 1);
        *oq = malloc(strlen(text) + 1);
        if (!*out || !*oq) return -1;
        strcpy(*out, text);
        memcpy(*oq, quoted, strlen(text) + 1);
        return 0;
    }
    if (text[1] && text[1] != '/') {
        *out = malloc(strlen(text) + 1);
        *oq = malloc(strlen(text) + 1);
        if (!*out || !*oq) return -1;
        strcpy(*out, text);
        memcpy(*oq, quoted, strlen(text) + 1);
        return 0;
    }
    if (lb_ctx_env_get(ctx, "HOME", &home) != 0 || !home) home = "";
    hn = strlen(home);
    n = strlen(text);
    *out = malloc(hn + n + 1);
    *oq = malloc(hn + n + 1);
    if (!*out || !*oq) return -1;
    memcpy(*out, home, hn);
    for (i = 0; i < hn; i++) (*oq)[i] = 1;
    memcpy(*out + hn, text + 1, n);
    memcpy(*oq + hn, quoted + 1, n);
    return 0;
}

typedef struct {
    char *text;
    unsigned char *quoted;
} field_t;

static int split_fields(lb_ctx_t *ctx, ebuf_t *eb, field_t **out, int *nout, int quoted_word) {
    const char *ifs = " \t\n";
    field_t *fs = NULL;
    int nf = 0, cf = 0;
    char *cur = NULL;
    unsigned char *cq = NULL;
    size_t cl = 0, cc = 0;
    size_t i;
    int started = 0;
    int saw_quote = quoted_word;
    if (lb_ctx_env_get(ctx, "IFS", &ifs) != 0 || !ifs) ifs = " \t\n";
    for (i = 0; i <= eb->len; i++) {
        char c = i < eb->len ? eb->text[i] : 0;
        unsigned char m = i < eb->len ? eb->quoted[i] : 0;
        int end = i == eb->len;
        int delim = 0;
        if (!end && m == 3) {
            delim = 2;
        } else if (!end && m == 0 && ifs[0] && strchr(ifs, c)) {
            delim = is_ifs_ws(c) ? 1 : 2;
        }
        if (!end && !delim) {
            if (m) saw_quote = 1;
            if (cl + 2 > cc) {
                size_t nc = cc ? cc * 2 : 16;
                char *nt = realloc(cur, nc);
                unsigned char *nq = realloc(cq, nc);
                if (!nt || !nq) {
                    free(nt);
                    free(nq);
                    return -1;
                }
                cur = nt;
                cq = nq;
                cc = nc;
            }
            cur[cl] = c;
            cq[cl] = m;
            cl++;
            started = 1;
            continue;
        }
        if (started || delim == 2) {
            if (nf == cf) {
                int nc = cf ? cf * 2 : 4;
                field_t *nn = realloc(fs, (size_t)nc * sizeof(field_t));
                if (!nn) return -1;
                fs = nn;
                cf = nc;
            }
            fs[nf].text = malloc(cl + 1);
            fs[nf].quoted = malloc(cl + 1);
            if (!fs[nf].text || !fs[nf].quoted) return -1;
            if (cl) {
                memcpy(fs[nf].text, cur, cl);
                memcpy(fs[nf].quoted, cq, cl);
            }
            fs[nf].text[cl] = 0;
            fs[nf].quoted[cl] = 0;
            nf++;
            cl = 0;
            started = 0;
        }
        if (delim == 1) {
            while (i + 1 < eb->len && eb->quoted[i + 1] == 0 && is_ifs_ws(eb->text[i + 1]) &&
                   strchr(ifs, eb->text[i + 1]))
                i++;
        }
        if (end) break;
    }
    if (nf == 0 && saw_quote) {
        fs = calloc(1, sizeof(field_t));
        if (!fs) return -1;
        fs[0].text = calloc(1, 1);
        fs[0].quoted = calloc(1, 1);
        nf = 1;
    }
    free(cur);
    free(cq);
    *out = fs;
    *nout = nf;
    return 0;
}

static int word_quoted(const unsigned char *quoted, const char *text) {
    size_t i;
    if (!quoted) return 0;
    for (i = 0; text[i]; i++) {
        if (quoted[i]) return 1;
    }
    return 0;
}

int lb_expand_word(lb_ctx_t *ctx, const char *text, const unsigned char *quoted,
                   char ***outv, int *outn, int *outcap) {
    ebuf_t eb;
    field_t *fs = NULL;
    int nf = 0, fi, rc = 0;
    char *til = NULL;
    unsigned char *tq = NULL;
    ctx->expand_error = 0;
    if (apply_tilde(ctx, text, quoted, &til, &tq) != 0) return -1;
    if (expand_vars(ctx, til, tq, &eb) != 0) {
        free(til);
        free(tq);
        return -1;
    }
    if (split_fields(ctx, &eb, &fs, &nf, word_quoted(tq, til)) != 0) {
        free(til);
        free(tq);
        free(eb.text);
        free(eb.quoted);
        return -1;
    }
    for (fi = 0; fi < nf; fi++) {
        int hits = 0;
        if (ctx->no_glob || !has_glob(fs[fi].text, fs[fi].quoted)) {
            if (push_str(outv, outn, outcap, fs[fi].text) != 0) rc = -1;
        } else if (glob_dir(ctx, fs[fi].text, fs[fi].quoted, outv, outn, outcap, &hits) != 0) {
            rc = -1;
        } else if (hits == 0) {
            if (push_str(outv, outn, outcap, fs[fi].text) != 0) rc = -1;
        }
        free(fs[fi].text);
        free(fs[fi].quoted);
        if (rc != 0) break;
    }
    free(fs);
    free(til);
    free(tq);
    free(eb.text);
    free(eb.quoted);
    return rc;
}

int lb_expand_assign(lb_ctx_t *ctx, const char *text, const unsigned char *quoted, char **out) {
    ebuf_t eb;
    char *til = NULL;
    unsigned char *tq = NULL;
    ctx->expand_error = 0;
    if (apply_tilde(ctx, text, quoted, &til, &tq) != 0) return -1;
    if (expand_vars(ctx, til, tq, &eb) != 0) {
        free(til);
        free(tq);
        return -1;
    }
    free(til);
    free(tq);
    free(eb.quoted);
    *out = eb.text;
    return 0;
}

char *lb_expand_hdoc(lb_ctx_t *ctx, const char *text) {
    ebuf_t eb;
    size_t n = strlen(text);
    unsigned char *q = calloc(n + 1, 1);
    if (!q) return NULL;
    ctx->expand_error = 0;
    if (expand_vars(ctx, text, q, &eb) != 0) {
        free(q);
        return NULL;
    }
    free(q);
    free(eb.quoted);
    return eb.text;
}

char *lb_expand_quoted(lb_ctx_t *ctx, const char *text, const unsigned char *quoted) {
    ebuf_t eb;
    unsigned char *q = NULL;
    size_t n;
    if (!text) text = "";
    n = strlen(text);
    if (!quoted) {
        q = calloc(n + 1, 1);
        if (!q) return NULL;
        quoted = q;
    }
    ctx->expand_error = 0;
    if (expand_vars(ctx, text, quoted, &eb) != 0) {
        free(q);
        return NULL;
    }
    free(q);
    free(eb.quoted);
    return eb.text;
}
