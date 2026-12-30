#include "internal.h"

#include "regex.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
extern char **environ;
#else
/* MinGW provides environ via dllimport; do not redeclare. */
#endif

/* A small awk: fields, arithmetic, comparisons, regex match, string
 * functions, if/while/for, print/printf, BEGIN/END rules, arrays,
 * getline, substitutions, user functions, and field assignment. */

/* ------------------------------------------------------------------ values */

typedef struct {
    double num;
    char *str; /* owned; NULL means "pure number" */
} v_t;

static v_t v_num(double d) {
    v_t v;
    v.num = d;
    v.str = NULL;
    return v;
}

static v_t v_str(const char *s) {
    v_t v;
    v.num = 0;
    v.str = malloc(strlen(s) + 1);
    if (v.str) strcpy(v.str, s);
    return v;
}

/* always a fresh copy: callers free the result and still own nothing */
static char *v_to_str(v_t v) {
    if (v.str) {
        char *copy = malloc(strlen(v.str) + 1);
        if (copy) strcpy(copy, v.str);
        return copy;
    }
    {
        char buf[64];
        char *out;
        if (v.num == (double)(long long)v.num) snprintf(buf, sizeof(buf), "%lld", (long long)v.num);
        else snprintf(buf, sizeof(buf), "%.6g", v.num);
        out = malloc(strlen(buf) + 1);
        if (out) strcpy(out, buf);
        return out;
    }
}

static double str_to_num(const char *s) {
    char *end = NULL;
    double d;
    if (!s) return 0;
    while (*s == ' ' || *s == '\t') s++;
    if (!*s) return 0;
    d = strtod(s, &end);
    if (end == s) return 0;
    while (*end == ' ' || *end == '\t') end++;
    return *end ? 0 : d;
}

static int str_is_num(const char *s) {
    char *end = NULL;
    if (!s) return 0;
    while (*s == ' ' || *s == '\t') s++;
    if (!*s) return 0;
    strtod(s, &end);
    if (end == s) return 0;
    while (*end == ' ' || *end == '\t') end++;
    return *end == 0;
}

static double v_to_num(v_t v) {
    if (!v.str) return v.num;
    return str_to_num(v.str);
}

static void v_free(v_t *v) {
    free(v->str);
    v->str = NULL;
}

/* ------------------------------------------------------------- symbol table */

typedef struct {
    char *name;
    v_t v;
} var_t;

static var_t *g_vars;
static int g_nvars, g_capvars;

typedef struct {
    char *name;
    v_t v;
} local_t;

typedef struct frame {
    local_t *v;
    int n;
    int cap;
    struct frame *prev;
} frame_t;

static frame_t *g_frame;

static var_t *var_find(const char *name, int create) {
    int i;
    if (g_frame) {
        for (i = 0; i < g_frame->n; i++) {
            if (strcmp(g_frame->v[i].name, name) == 0) return (var_t *)&g_frame->v[i];
        }
    }
    for (i = 0; i < g_nvars; i++)
        if (strcmp(g_vars[i].name, name) == 0) return &g_vars[i];
    if (!create) return NULL;
    if (g_nvars == g_capvars) {
        int nc = g_capvars ? g_capvars * 2 : 32;
        var_t *nv = realloc(g_vars, (size_t)nc * sizeof(var_t));
        if (!nv) return NULL;
        g_vars = nv;
        g_capvars = nc;
    }
    g_vars[g_nvars].name = malloc(strlen(name) + 1);
    if (!g_vars[g_nvars].name) return NULL;
    strcpy(g_vars[g_nvars].name, name);
    g_vars[g_nvars].v = v_num(0);
    return &g_vars[g_nvars++];
}

static void vars_reset(void) {
    int i;
    for (i = 0; i < g_nvars; i++) {
        free(g_vars[i].name);
        v_free(&g_vars[i].v);
    }
    free(g_vars);
    g_vars = NULL;
    g_nvars = g_capvars = 0;
}

static const char *var_str(const char *name, const char *dflt) {
    var_t *v = var_find(name, 0);
    char *s;
    if (!v) return dflt;
    s = v_to_str(v->v);
    if (!s) return dflt;
    /* values that only ever hold short settings: reuse a static buffer */
    {
        static char buf[8][64];
        static int slot;
        char *dst = buf[slot];
        slot = (slot + 1) % 8;
        snprintf(dst, 64, "%s", s);
        free(s);
        return dst;
    }
}

/* ------------------------------------------------------------------ lexer */

enum {
    T_EOF,
    T_NUM,
    T_STR,
    T_NAME,
    T_REGEX,
    T_PUNCT /* op in tk.op */
};

typedef struct {
    int kind;
    double num;
    char *str;
    char op[16];
} tok_t;

typedef struct {
    tok_t *t;
    int n;
    int i;
    int err;
} lex_t;

/* keyword codes carried in op for kind == T_NAME */
static const char *const KEYWORDS[] = {"BEGIN", "END",    "if",   "else", "while", "for",
                                       "print", "printf", "next", "exit", "delete", "in",
                                       "do",    "break",  "continue", "function", "return",
                                       "getline", NULL};

static lex_t *g_lex;

static int is_alpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
static int is_digit(int c) { return c >= '0' && c <= '9'; }

static void lex_push(lex_t *L, int kind, double num, const char *str, const char *op) {
    tok_t *nt = realloc(L->t, (size_t)(L->n + 1) * sizeof(tok_t));
    if (!nt) {
        L->err = 1;
        return;
    }
    L->t = nt;
    L->t[L->n].kind = kind;
    L->t[L->n].num = num;
    L->t[L->n].str = str ? (char *)str : NULL;
    L->t[L->n].op[0] = 0;
    if (op) snprintf(L->t[L->n].op, sizeof(L->t[L->n].op), "%s", op);
    L->n++;
}

/* can an expression start here? (to tell /regex/ from division) */
static int expr_can_start(lex_t *L) {
    if (L->n == 0) return 1;
    {
        tok_t *p = &L->t[L->n - 1];
        if (p->kind == T_NUM || p->kind == T_STR || p->kind == T_NAME) return 0;
        if (p->kind == T_REGEX) return 0;
        if (p->kind == T_PUNCT) {
            const char *o = p->op;
            if (strcmp(o, ")") == 0) return 0;
            if (strcmp(o, "$") == 0) return 1;
        }
        return 1;
    }
}

static char *dup_range(const char *s, size_t n) {
    char *out = malloc(n + 1);
    if (!out) return NULL;
    memcpy(out, s, n);
    out[n] = 0;
    return out;
}

static void lex_program(lex_t *L, const char *src) {
    const char *p = src;
    while (*p) {
        unsigned char c = (unsigned char)*p;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            p++;
            continue;
        }
        if (c == '#') {
            while (*p && *p != '\n') p++;
            continue;
        }
        if (c == '\\' && p[1] == '\n') {
            p += 2;
            continue;
        }
        if (is_digit(c) || (c == '.' && is_digit((unsigned char)p[1]))) {
            char *end = NULL;
            double d = strtod(p, &end);
            lex_push(L, T_NUM, d, NULL, NULL);
            p = end;
            continue;
        }
        if (is_alpha(c)) {
            const char *s = p;
            int k = 0;
            while (is_alpha((unsigned char)*p) || is_digit((unsigned char)*p)) p++;
            for (k = 0; KEYWORDS[k]; k++)
                if (strlen(KEYWORDS[k]) == (size_t)(p - s) && strncmp(KEYWORDS[k], s, (size_t)(p - s)) == 0)
                    break;
            if (KEYWORDS[k]) lex_push(L, T_NAME, 0, dup_range(s, (size_t)(p - s)), KEYWORDS[k]);
            else lex_push(L, T_NAME, 0, dup_range(s, (size_t)(p - s)), NULL);
            continue;
        }
        if (c == '"') {
            char *buf = malloc(strlen(p) + 1);
            size_t w = 0;
            p++;
            while (*p && *p != '"') {
                if (*p == '\\' && p[1]) {
                    p++;
                    switch (*p) {
                    case 'n': buf[w++] = '\n'; break;
                    case 't': buf[w++] = '\t'; break;
                    case 'r': buf[w++] = '\r'; break;
                    case '\\': buf[w++] = '\\'; break;
                    case '"': buf[w++] = '"'; break;
                    case '0': buf[w++] = 0; break;
                    default: buf[w++] = *p; break;
                    }
                    p++;
                } else {
                    buf[w++] = *p++;
                }
            }
            if (*p == '"') p++;
            buf[w] = 0;
            lex_push(L, T_STR, 0, buf, NULL);
            continue;
        }
        if (c == '/' && expr_can_start(L)) {
            char *buf = malloc(strlen(p) + 1);
            size_t w = 0;
            int in_class = 0;
            p++;
            while (*p) {
                if (*p == '\\' && p[1]) {
                    buf[w++] = *p++;
                    buf[w++] = *p++;
                    continue;
                }
                if (*p == '[') in_class = 1;
                else if (*p == ']') in_class = 0;
                if (*p == '/' && !in_class) break;
                buf[w++] = *p++;
            }
            if (*p == '/') p++;
            buf[w] = 0;
            lex_push(L, T_REGEX, 0, buf, NULL);
            continue;
        }
        {
            static const char *const ops3[] = {"**=", NULL};
            static const char *const ops2[] = {"==", "!=", "<=", ">=", "&&", "||", "~", "!~",
                                               "+=", "-=", "*=", "/=", "%=", "++", "--", ">>",
                                               NULL};
            int k;
            for (k = 0; ops3[k]; k++)
                if (strncmp(p, ops3[k], strlen(ops3[k])) == 0) break;
            if (ops3[k]) {
                lex_push(L, T_PUNCT, 0, NULL, ops3[k]);
                p += strlen(ops3[k]);
                continue;
            }
            for (k = 0; ops2[k]; k++)
                if (strncmp(p, ops2[k], strlen(ops2[k])) == 0) break;
            if (ops2[k]) {
                lex_push(L, T_PUNCT, 0, NULL, ops2[k]);
                p += strlen(ops2[k]);
                continue;
            }
            {
                char one[2];
                one[0] = (char)c;
                one[1] = 0;
                lex_push(L, T_PUNCT, 0, NULL, one);
                p++;
            }
        }
    }
    lex_push(L, T_EOF, 0, NULL, NULL);
}

/* -------------------------------------------------------------------- AST */

enum {
    N_NUM,
    N_STR,
    N_REGEX,
    N_VAR,
    N_FIELD,
    N_ASSIGN,
    N_BIN,
    N_UN,
    N_CONCAT,
    N_CALL,
    N_PRINT,
    N_PRINTF,
    N_IF,
    N_WHILE,
    N_FOR,
    N_BLOCK,
    N_EXPRST,
    N_NEXT,
    N_EXIT,
    N_BREAK,
    N_CONT,
    N_RULE,
    N_INDEX,
    N_IN,
    N_FORIN,
    N_DELETE,
    N_RETURN,
    N_GETLINE
};

typedef struct node node_t;

struct node {
    int k;
    double num;
    char *str;
    int op;      /* operator id or assign op */
    node_t *a, *b, *c, *d;
    node_t **list;
    int nlist;
    int begin, end; /* for N_RULE */
};

/* operator ids */
enum { OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD, OP_POW, OP_LT, OP_LE, OP_GT, OP_GE,
       OP_EQ, OP_NE, OP_MATCH, OP_NMATCH, OP_AND, OP_OR, OP_NOT, OP_NEG, OP_POS,
       OP_SET, OP_ADDSET, OP_SUBSET, OP_MULSET, OP_DIVSET, OP_MODSET, OP_IN };

typedef struct {
    node_t **rules;
    int nrules;
    int cap;
    int err;
} prog_t;

static node_t *n_new(int k) {
    node_t *n = calloc(1, sizeof(node_t));
    if (n) n->k = k;
    return n;
}

static void n_list_add(node_t *n, node_t *child) {
    node_t **nl;
    if (!child) return;
    nl = realloc(n->list, (size_t)(n->nlist + 1) * sizeof(node_t *));
    if (!nl) return;
    n->list = nl;
    n->list[n->nlist++] = child;
}

/* node->str aliases lexer token strings; those are freed in lex_free. */
static void n_free(node_t *n) {
    int i;
    if (!n) return;
    n_free(n->a);
    n_free(n->b);
    n_free(n->c);
    n_free(n->d);
    for (i = 0; i < n->nlist; i++) n_free(n->list[i]);
    free(n->list);
    free(n);
}

static void prog_free(prog_t *p) {
    int i;
    if (!p) return;
    for (i = 0; i < p->nrules; i++) n_free(p->rules[i]);
    free(p->rules);
    free(p);
}

static void lex_free(lex_t *L) {
    int i;
    if (!L) return;
    for (i = 0; i < L->n; i++) free(L->t[i].str);
    free(L->t);
    L->t = NULL;
    L->n = 0;
}

/* ------------------------------------------------------------------ parser */

static tok_t *peek(void) { return &g_lex->t[g_lex->i]; }
static tok_t *next_tok(void) {
    tok_t *t = peek();
    if (t->kind != T_EOF) g_lex->i++;
    return t;
}
static int is_op(const char *o) { return peek()->kind == T_PUNCT && strcmp(peek()->op, o) == 0; }
static int is_kw(const char *k) {
    return peek()->kind == T_NAME && peek()->op[0] && strcmp(peek()->op, k) == 0;
}
static int at_end(void) { return peek()->kind == T_EOF; }

static void perr(const char *msg) {
    if (!g_lex->err) {
        lb_puts_fd(2, "awk: ");
        lb_puts_fd(2, msg);
        lb_puts_fd(2, "\n");
    }
    g_lex->err = 1;
}

static node_t *p_expr(void);
static node_t *p_stmt(void);

static node_t *p_primary(void) {
    tok_t *t = peek();
    if (t->kind == T_NUM) {
        node_t *n = n_new(N_NUM);
        n->num = next_tok()->num;
        return n;
    }
    if (t->kind == T_STR) {
        node_t *n = n_new(N_STR);
        n->str = next_tok()->str;
        return n;
    }
    if (t->kind == T_REGEX) {
        node_t *n = n_new(N_REGEX);
        n->str = next_tok()->str;
        return n;
    }
    if (is_op("(")) {
        node_t *n;
        next_tok();
        n = p_expr();
        if (!is_op(")")) perr("missing )");
        else next_tok();
        return n;
    }
    if (is_op("$")) {
        node_t *n = n_new(N_FIELD);
        next_tok();
        n->a = p_primary();
        return n;
    }
    if (is_op("++") || is_op("--")) {
        int dec = is_op("--");
        node_t *n = n_new(N_ASSIGN);
        next_tok();
        n->op = dec ? OP_SUBSET : OP_ADDSET;
        n->a = p_primary();
        n->b = n_new(N_NUM);
        n->b->num = 1;
        return n;
    }
    if (is_op("!")) {
        node_t *n = n_new(N_UN);
        next_tok();
        n->op = OP_NOT;
        n->a = p_primary();
        return n;
    }
    if (is_op("-")) {
        node_t *n = n_new(N_UN);
        next_tok();
        n->op = OP_NEG;
        n->a = p_primary();
        return n;
    }
    if (is_op("+")) {
        node_t *n = n_new(N_UN);
        next_tok();
        n->op = OP_POS;
        n->a = p_primary();
        return n;
    }
    if (is_kw("getline")) {
        node_t *n = n_new(N_GETLINE);
        next_tok();
        if (peek()->kind == T_NAME && !peek()->op[0]) {
            n->str = next_tok()->str;
        }
        if (is_op("<")) {
            next_tok();
            n->a = p_primary();
        }
        return n;
    }
    if (t->kind == T_NAME && !t->op[0]) {
        char *name = next_tok()->str;
        if (is_op("[")) {
            node_t *n = n_new(N_INDEX);
            n->str = name;
            next_tok();
            n->a = p_expr();
            while (is_op(",")) {
                node_t *cat = n_new(N_CONCAT);
                next_tok();
                cat->a = n->a;
                cat->b = p_expr();
                n->a = cat;
            }
            if (is_op("]")) next_tok();
            else perr("missing ]");
            return n;
        }
        if (is_op("(")) {
            node_t *n = n_new(N_CALL);
            next_tok();
            n->str = name;
            while (!is_op(")") && !at_end()) {
                n_list_add(n, p_expr());
                if (is_op(",")) next_tok();
                else break;
            }
            if (!is_op(")")) perr("missing ) in call");
            else next_tok();
            return n;
        }
        {
            node_t *n = n_new(N_VAR);
            n->str = name;
            return n;
        }
    }
    perr("unexpected token");
    next_tok();
    return n_new(N_NUM);
}

static node_t *p_pow(void) {
    node_t *l = p_primary();
    if (is_op("^")) {
        node_t *n = n_new(N_BIN);
        next_tok();
        n->op = OP_POW;
        n->a = l;
        n->b = p_pow();
        return n;
    }
    return l;
}

static int starts_primary(void) {
    tok_t *t = peek();
    if (t->kind == T_NUM || t->kind == T_STR || t->kind == T_REGEX) return 1;
    if (t->kind == T_NAME && !t->op[0]) return 1;
    if (t->kind == T_PUNCT && (strcmp(t->op, "(") == 0 || strcmp(t->op, "$") == 0 ||
                               strcmp(t->op, "!") == 0))
        return 1;
    return 0;
}

static node_t *p_mul(void) {
    node_t *l = p_pow();
    for (;;) {
        int op;
        node_t *n;
        if (is_op("*")) op = OP_MUL;
        else if (is_op("/")) op = OP_DIV;
        else if (is_op("%")) op = OP_MOD;
        else break;
        next_tok();
        n = n_new(N_BIN);
        n->op = op;
        n->a = l;
        n->b = p_pow();
        l = n;
    }
    return l;
}

static node_t *p_add(void) {
    node_t *l = p_mul();
    for (;;) {
        int op;
        node_t *n;
        if (is_op("+")) op = OP_ADD;
        else if (is_op("-")) op = OP_SUB;
        else break;
        next_tok();
        n = n_new(N_BIN);
        n->op = op;
        n->a = l;
        n->b = p_mul();
        l = n;
    }
    return l;
}

static node_t *p_concat(void) {
    node_t *l = p_add();
    while (starts_primary()) {
        node_t *n = n_new(N_CONCAT);
        n->a = l;
        n->b = p_add();
        l = n;
    }
    return l;
}

static node_t *p_cmp(void) {
    node_t *l = p_concat();
    for (;;) {
        int op;
        node_t *n;
        if (is_op("<")) op = OP_LT;
        else if (is_op("<=")) op = OP_LE;
        else if (is_op(">")) op = OP_GT;
        else if (is_op(">=")) op = OP_GE;
        else if (is_op("==")) op = OP_EQ;
        else if (is_op("!=")) op = OP_NE;
        else     if (is_op("~")) op = OP_MATCH;
        else if (is_op("!~")) op = OP_NMATCH;
        else if (is_kw("in")) op = OP_IN;
        else break;
        next_tok();
        n = n_new(N_BIN);
        n->op = op;
        n->a = l;
        n->b = p_concat();
        l = n;
    }
    return l;
}

static node_t *p_and(void) {
    node_t *l = p_cmp();
    while (is_op("&&")) {
        node_t *n = n_new(N_BIN);
        next_tok();
        n->op = OP_AND;
        n->a = l;
        n->b = p_cmp();
        l = n;
    }
    return l;
}

static node_t *p_or(void) {
    node_t *l = p_and();
    while (is_op("||")) {
        node_t *n = n_new(N_BIN);
        next_tok();
        n->op = OP_OR;
        n->a = l;
        n->b = p_and();
        l = n;
    }
    return l;
}

static node_t *p_assign(void) {
    node_t *l = p_or();
    int op = -1;
    if (is_op("=")) op = OP_SET;
    else if (is_op("+=")) op = OP_ADDSET;
    else if (is_op("-=")) op = OP_SUBSET;
    else if (is_op("*=")) op = OP_MULSET;
    else if (is_op("/=")) op = OP_DIVSET;
    else if (is_op("%=")) op = OP_MODSET;
    if (op < 0) {
        if ((is_op("++") || is_op("--")) && l && l->k == N_VAR) {
            int dec = is_op("--");
            node_t *n = n_new(N_ASSIGN);
            next_tok();
            n->op = dec ? OP_SUBSET : OP_ADDSET;
            n->a = l;
            n->b = n_new(N_NUM);
            n->b->num = 1;
            return n;
        }
        return l;
    }
    next_tok();
    {
        node_t *n = n_new(N_ASSIGN);
        n->op = op;
        n->a = l;
        n->b = p_assign();
        return n;
    }
}

static node_t *p_expr(void) { return p_assign(); }

static node_t *p_block(void) {
    node_t *b = n_new(N_BLOCK);
    if (!is_op("{")) {
        perr("missing {");
        return b;
    }
    next_tok();
    while (!is_op("}") && !at_end()) {
        node_t *s = p_stmt();
        if (s) n_list_add(b, s);
    }
    if (is_op("}")) next_tok();
    else perr("missing }");
    return b;
}

static node_t *p_stmt(void) {
    if (is_op(";")) {
        next_tok();
        return NULL;
    }
    if (is_op("{")) return p_block();
    if (is_kw("print") || is_kw("printf")) {
        int is_printf = is_kw("printf");
        node_t *n = n_new(is_printf ? N_PRINTF : N_PRINT);
        next_tok();
        while (!at_end() && !is_op(";") && !is_op("}") && !is_op(")")) {
            n_list_add(n, p_expr());
            if (is_op(",")) next_tok();
            else break;
        }
        return n;
    }
    if (is_kw("next")) {
        next_tok();
        return n_new(N_NEXT);
    }
    if (is_kw("break")) {
        next_tok();
        return n_new(N_BREAK);
    }
    if (is_kw("continue")) {
        next_tok();
        return n_new(N_CONT);
    }
    if (is_kw("return")) {
        node_t *n = n_new(N_RETURN);
        next_tok();
        if (!is_op(";") && !is_op("}") && !at_end()) n->a = p_expr();
        if (is_op(";")) next_tok();
        return n;
    }
    if (is_kw("delete")) {
        node_t *n = n_new(N_DELETE);
        next_tok();
        n->a = p_primary();
        if (is_op(";")) next_tok();
        return n;
    }
    if (is_kw("exit")) {
        node_t *n = n_new(N_EXIT);
        next_tok();
        if (!is_op(";") && !is_op("}") && !at_end()) n->a = p_expr();
        return n;
    }
    if (is_kw("if")) {
        node_t *n = n_new(N_IF);
        next_tok();
        if (!is_op("(")) perr("if needs (");
        else next_tok();
        n->a = p_expr();
        if (is_op(")")) next_tok();
        else perr("if needs )");
        n->b = p_stmt();
        if (is_op(";") && g_lex->i + 1 < g_lex->n && g_lex->t[g_lex->i + 1].kind == T_NAME &&
            strcmp(g_lex->t[g_lex->i + 1].op, "else") == 0)
            next_tok();
        if (is_kw("else")) {
            next_tok();
            n->c = p_stmt();
        }
        return n;
    }
    if (is_kw("while")) {
        node_t *n = n_new(N_WHILE);
        next_tok();
        if (!is_op("(")) perr("while needs (");
        else next_tok();
        n->a = p_expr();
        if (is_op(")")) next_tok();
        else perr("while needs )");
        n->b = p_stmt();
        return n;
    }
    if (is_kw("for")) {
        node_t *n = n_new(N_FOR);
        next_tok();
        if (!is_op("(")) perr("for needs (");
        else next_tok();
        if (peek()->kind == T_NAME && !peek()->op[0] && g_lex->i + 1 < g_lex->n &&
            g_lex->t[g_lex->i + 1].kind == T_NAME && g_lex->t[g_lex->i + 1].op[0] &&
            strcmp(g_lex->t[g_lex->i + 1].op, "in") == 0) {
            n->k = N_FORIN;
            n->str = next_tok()->str;
            next_tok();
            if (peek()->kind == T_NAME) n->a = p_primary();
            if (is_op(")")) next_tok();
            n->d = p_stmt();
            return n;
        }
        n->a = p_stmt(); /* init */
        if (is_op(";")) next_tok();
        n->b = p_expr(); /* condition */
        if (is_op(";")) next_tok();
        n->c = p_expr(); /* step */
        if (is_op(")")) next_tok();
        else perr("for needs )");
        n->d = p_stmt();
        return n;
    }
    {
        node_t *n = n_new(N_EXPRST);
        n->a = p_expr();
        if (is_op(";")) next_tok();
        return n;
    }
}

static prog_t *p_program(void) {
    prog_t *p = calloc(1, sizeof(prog_t));
    if (!p) return NULL;
    while (!at_end()) {
        node_t *r = n_new(N_RULE);
        if (!r) {
            p->err = 1;
            break;
        }
        if (is_op(";")) {
            next_tok();
            n_free(r);
            continue;
        }
        if (is_kw("function")) {
            extern void awk_add_func(const char *name, char **params, int nparams, node_t *body);
            char *fname;
            char *params[16];
            int np = 0;
            node_t *body;
            next_tok();
            fname = peek()->kind == T_NAME ? next_tok()->str : NULL;
            if (is_op("(")) next_tok();
            while (!is_op(")") && !at_end() && np < 16) {
                if (peek()->kind == T_NAME) params[np++] = next_tok()->str;
                if (is_op(",")) next_tok();
                else break;
            }
            if (is_op(")")) next_tok();
            body = p_block();
            if (fname) awk_add_func(fname, params, np, body);
            else n_free(body);
            n_free(r);
            if (g_lex->err) break;
            continue;
        }
        if (is_kw("BEGIN")) {
            next_tok();
            r->begin = 1;
            r->b = p_block();
        } else if (is_kw("END")) {
            next_tok();
            r->end = 1;
            r->b = p_block();
        } else if (is_op("{")) {
            r->b = p_block();
        } else {
            r->a = p_expr();
            if (is_op("{")) r->b = p_block();
            if (is_op(";")) next_tok();
        }
        if (g_lex->err) {
            /* Partial rule not yet owned by p->rules — free it here. */
            n_free(r);
            break;
        }
        {
            node_t **nr = realloc(p->rules, (size_t)(p->nrules + 1) * sizeof(node_t *));
            if (!nr) {
                n_free(r);
                p->err = 1;
                break;
            }
            p->rules = nr;
            p->rules[p->nrules++] = r;
        }
    }
    p->err = g_lex->err || p->err;
    return p;
}

/* ---------------------------------------------------------------- records */

static char *g_rec;
static char **g_fields;
static int g_nf, g_capf;

static void fields_clear(void) {
    int i;
    for (i = 0; i < g_nf; i++) free(g_fields[i]);
    g_nf = 0;
    free(g_rec);
    g_rec = NULL;
}

static void field_push(const char *s, size_t n) {
    char *copy;
    if (g_nf == g_capf) {
        int nc = g_capf ? g_capf * 2 : 32;
        char **nf = realloc(g_fields, (size_t)nc * sizeof(char *));
        if (!nf) return;
        g_fields = nf;
        g_capf = nc;
    }
    copy = malloc(n + 1);
    if (!copy) return;
    memcpy(copy, s, n);
    copy[n] = 0;
    g_fields[g_nf++] = copy;
}

static void set_record(const char *line) {
    const char *fs = var_str("FS", " ");
    fields_clear();
    g_rec = malloc(strlen(line) + 1);
    if (g_rec) strcpy(g_rec, line);
    if (strcmp(fs, " ") == 0) {
        const char *p = line;
        for (;;) {
            while (*p == ' ' || *p == '\t' || *p == '\n') p++;
            if (!*p) break;
            {
                const char *s = p;
                while (*p && *p != ' ' && *p != '\t' && *p != '\n') p++;
                field_push(s, (size_t)(p - s));
            }
        }
    } else if (fs[0] && !fs[1]) {
        const char *p = line;
        for (;;) {
            const char *s = p;
            while (*p && *p != fs[0]) p++;
            field_push(s, (size_t)(p - s));
            if (!*p) break;
            p++;
        }
    } else {
        regex_t re;
        if (regcomp(&re, fs, REG_EXTENDED) != 0) {
            field_push(line, strlen(line));
        } else {
            const char *p = line;
            for (;;) {
                regmatch_t m;
                if (regexec(&re, p, 1, &m, 0) != 0 || m.rm_so < 0) {
                    field_push(p, strlen(p));
                    break;
                }
                field_push(p, (size_t)m.rm_so);
                p += m.rm_eo > 0 ? m.rm_eo : 1;
                if (!*p) break;
            }
            regfree(&re);
        }
    }
    {
        var_t *v = var_find("NF", 1);
        if (v) {
            v_free(&v->v);
            v->v = v_num((double)g_nf);
        }
    }
}

/* -------------------------------------------------------------- evaluation */

static v_t eval(node_t *n);

static int regex_match(const char *pat, const char *text) {
    regex_t re;
    int ok;
    if (regcomp(&re, pat, REG_EXTENDED) != 0) return 0;
    ok = regexec(&re, text, 0, NULL, 0) == 0;
    regfree(&re);
    return ok;
}

static void var_set_value(const char *name, v_t v) {
    var_t *var = var_find(name, 1);
    if (!var) {
        v_free(&v);
        return;
    }
    v_free(&var->v);
    var->v = v;
}

static v_t v_copy(v_t v) {
    v_t out;
    out.num = v.num;
    out.str = v.str ? malloc(strlen(v.str) + 1) : NULL;
    if (out.str && v.str) strcpy(out.str, v.str);
    return out;
}

static char *awk_sprintf(const char *fmt, node_t *call) {
    char *out = NULL;
    size_t len = 0, cap = 0;
    const char *p = fmt;
    int argi = 1;
    while (*p) {
        char chunk[1024];
        size_t n = 0;
        if (*p != '%') {
            if (len + 2 > cap) {
                size_t nc = cap ? cap * 2 : 256;
                char *no;
                while (nc < len + 2) nc *= 2;
                no = realloc(out, nc);
                if (!no) break;
                out = no;
                cap = nc;
            }
            out[len++] = *p++;
            out[len] = 0;
            continue;
        }
        {
            char spec[32];
            size_t sn = 0;
            char conv;
            v_t v;
            spec[sn++] = '%';
            p++;
            /* flags are -+ #0 — do not swallow '.' (precision) as a flag */
            while (*p && strchr("-+ #0", *p) && sn < sizeof(spec) - 2) spec[sn++] = *p++;
            while (*p && *p >= '0' && *p <= '9' && sn < sizeof(spec) - 2) spec[sn++] = *p++;
            if (*p == '.' && sn < sizeof(spec) - 2) {
                spec[sn++] = *p++;
                while (*p && *p >= '0' && *p <= '9' && sn < sizeof(spec) - 2) spec[sn++] = *p++;
            }
            conv = *p;
            if (!conv) break;
            p++;
            if (conv == '%') {
                spec[sn++] = '%';
                spec[sn] = 0;
                n = (size_t)snprintf(chunk, sizeof(chunk), "%s", "%");
            } else {
                v = argi < call->nlist ? eval(call->list[argi]) : v_num(0);
                argi++;
                if (conv == 's') {
                    char *s = v_to_str(v);
                    spec[sn++] = 's';
                    spec[sn] = 0;
                    n = (size_t)snprintf(chunk, sizeof(chunk), spec, s ? s : "");
                    free(s);
                } else if (conv == 'c') {
                    spec[sn++] = 'c';
                    spec[sn] = 0;
                    n = (size_t)snprintf(chunk, sizeof(chunk), spec, (int)v_to_num(v));
                } else if (conv == 'd' || conv == 'i') {
                    spec[sn++] = conv;
                    spec[sn] = 0;
                    n = (size_t)snprintf(chunk, sizeof(chunk), spec, (int)v_to_num(v));
                } else if (conv == 'u' || conv == 'x' || conv == 'X' || conv == 'o') {
                    spec[sn++] = conv;
                    spec[sn] = 0;
                    n = (size_t)snprintf(chunk, sizeof(chunk), spec, (unsigned)v_to_num(v));
                } else if (conv == 'e' || conv == 'E' || conv == 'f' || conv == 'F' ||
                           conv == 'g' || conv == 'G') {
                    spec[sn++] = conv;
                    spec[sn] = 0;
                    n = (size_t)snprintf(chunk, sizeof(chunk), spec, v_to_num(v));
                } else {
                    /* never pass arbitrary conversion chars (e.g. %n) to snprintf */
                    n = (size_t)snprintf(chunk, sizeof(chunk), "%%%c", conv);
                }
                v_free(&v);
            }
        }
        if (n >= sizeof(chunk)) n = sizeof(chunk) - 1;
        if (len + n + 1 > cap) {
            size_t nc = cap ? cap * 2 : 256;
            char *no;
            while (nc < len + n + 1) nc *= 2;
            no = realloc(out, nc);
            if (!no) break;
            out = no;
            cap = nc;
        }
        memcpy(out + len, chunk, n);
        len += n;
        if (out) out[len] = 0;
    }
    if (!out) {
        out = malloc(1);
        if (out) out[0] = 0;
    }
    return out;
}

typedef struct {
    char *name;
    char *key;
    v_t v;
} arr_t;

static arr_t *g_arr;
static int g_narr, g_caparr;

static void arr_reset(void) {
    int i;
    for (i = 0; i < g_narr; i++) {
        free(g_arr[i].name);
        free(g_arr[i].key);
        v_free(&g_arr[i].v);
    }
    free(g_arr);
    g_arr = NULL;
    g_narr = g_caparr = 0;
}

static arr_t *arr_find(const char *name, const char *key, int create) {
    int i;
    for (i = 0; i < g_narr; i++) {
        if (strcmp(g_arr[i].name, name) == 0 && strcmp(g_arr[i].key, key) == 0) return &g_arr[i];
    }
    if (!create) return NULL;
    if (g_narr == g_caparr) {
        int nc = g_caparr ? g_caparr * 2 : 16;
        arr_t *na = realloc(g_arr, (size_t)nc * sizeof(arr_t));
        if (!na) return NULL;
        g_arr = na;
        g_caparr = nc;
    }
    g_arr[g_narr].name = malloc(strlen(name) + 1);
    g_arr[g_narr].key = malloc(strlen(key) + 1);
    if (!g_arr[g_narr].name || !g_arr[g_narr].key) return NULL;
    strcpy(g_arr[g_narr].name, name);
    strcpy(g_arr[g_narr].key, key);
    g_arr[g_narr].v = v_str("");
    return &g_arr[g_narr++];
}

static void arr_set(const char *name, const char *key, v_t v) {
    arr_t *a = arr_find(name, key, 1);
    if (!a) {
        v_free(&v);
        return;
    }
    v_free(&a->v);
    a->v = v;
}

static void arr_delete(const char *name, const char *key) {
    int i;
    for (i = 0; i < g_narr; i++) {
        if (strcmp(g_arr[i].name, name) == 0 && (!key || strcmp(g_arr[i].key, key) == 0)) {
            free(g_arr[i].name);
            free(g_arr[i].key);
            v_free(&g_arr[i].v);
            g_arr[i] = g_arr[g_narr - 1];
            g_narr--;
            if (!key) i--;
            else break;
        }
    }
}

typedef struct {
    char *name;
    char *params[16];
    int nparams;
    node_t *body;
} ufunc_t;

static ufunc_t g_funcs[32];
static int g_nfuncs;

void awk_add_func(const char *name, char **params, int nparams, node_t *body) {
    int i;
    if (g_nfuncs >= 32 || !name) return;
    g_funcs[g_nfuncs].name = malloc(strlen(name) + 1);
    if (!g_funcs[g_nfuncs].name) return;
    strcpy(g_funcs[g_nfuncs].name, name);
    g_funcs[g_nfuncs].nparams = nparams;
    for (i = 0; i < nparams; i++) g_funcs[g_nfuncs].params[i] = params[i];
    g_funcs[g_nfuncs].body = body;
    g_nfuncs++;
}

static void funcs_free(void) {
    int i;
    for (i = 0; i < g_nfuncs; i++) {
        free(g_funcs[i].name);
        n_free(g_funcs[i].body);
        /* params[] alias lexer token strings */
        memset(&g_funcs[i], 0, sizeof(g_funcs[i]));
    }
    g_nfuncs = 0;
}

static ufunc_t *func_find(const char *name) {
    int i;
    for (i = 0; i < g_nfuncs; i++)
        if (strcmp(g_funcs[i].name, name) == 0) return &g_funcs[i];
    return NULL;
}

static v_t g_retval;
static int g_has_ret;

static void rebuild_record(void) {
    const char *ofs = var_str("OFS", " ");
    size_t len = 0, i;
    char *out;
    for (i = 0; i < (size_t)g_nf; i++) len += strlen(g_fields[i]) + strlen(ofs);
    out = malloc(len + 1);
    if (!out) return;
    out[0] = 0;
    for (i = 0; i < (size_t)g_nf; i++) {
        if (i) strcat(out, ofs);
        strcat(out, g_fields[i]);
    }
    free(g_rec);
    g_rec = out;
}

static void set_field(long idx, const char *val) {
    if (idx <= 0) {
        set_record(val ? val : "");
        return;
    }
    while (g_nf < idx) field_push("", 0);
    if (idx >= 1 && idx <= g_nf) {
        free(g_fields[idx - 1]);
        g_fields[idx - 1] = malloc(strlen(val ? val : "") + 1);
        if (g_fields[idx - 1]) strcpy(g_fields[idx - 1], val ? val : "");
    }
    rebuild_record();
}

static char *awk_sub(const char *src, const char *pat, const char *repl, int global, int *count) {
    regex_t re;
    char *out = malloc(1);
    size_t len = 0;
    const char *p = src ? src : "";
    int n = 0;
    if (!out) return NULL;
    out[0] = 0;
    if (regcomp(&re, pat ? pat : "", REG_EXTENDED) != 0) {
        free(out);
        return NULL;
    }
    while (*p) {
        regmatch_t m;
        char *nr;
        if (regexec(&re, p, 1, &m, p == src ? 0 : REG_NOTBOL) != 0) break;
        nr = realloc(out, len + (size_t)m.rm_so + strlen(repl ? repl : "") + strlen(src ? src : "") + 8);
        if (!nr) break;
        out = nr;
        memcpy(out + len, p, (size_t)m.rm_so);
        len += (size_t)m.rm_so;
        if (repl) {
            size_t i;
            for (i = 0; repl[i]; i++) {
                if (repl[i] == '&') {
                    size_t ml = (size_t)(m.rm_eo - m.rm_so);
                    memcpy(out + len, p + m.rm_so, ml);
                    len += ml;
                } else {
                    out[len++] = repl[i];
                }
            }
        }
        n++;
        if (m.rm_eo == m.rm_so) {
            if (!p[m.rm_eo]) {
                p += m.rm_eo;
                break;
            }
            out[len++] = p[m.rm_eo];
            p += m.rm_eo + 1;
        } else {
            p += m.rm_eo;
        }
        if (!global) break;
    }
    {
        size_t rest = strlen(p);
        char *nr = realloc(out, len + rest + 1);
        if (nr) {
            out = nr;
            memcpy(out + len, p, rest + 1);
        }
    }
    regfree(&re);
    if (count) *count = n;
    return out;
}

static void *g_reader;
static int (*g_read_line)(void *, char **);
static lb_ctx_t *g_ctx;

static v_t call_builtin(node_t *n); /* forward after helpers */

static v_t eval(node_t *n);
static int exec_node(node_t *n);

static v_t call_user(node_t *n, ufunc_t *fn) {
    frame_t fr;
    int i;
    v_t result;
    memset(&fr, 0, sizeof(fr));
    fr.prev = g_frame;
    fr.cap = fn->nparams;
    fr.n = fn->nparams;
    fr.v = calloc((size_t)(fn->nparams ? fn->nparams : 1), sizeof(local_t));
    if (!fr.v) return v_num(0);
    for (i = 0; i < fn->nparams; i++) {
        fr.v[i].name = fn->params[i];
        if (i < n->nlist) fr.v[i].v = eval(n->list[i]);
        else fr.v[i].v = v_str("");
    }
    g_frame = &fr;
    g_has_ret = 0;
    exec_node(fn->body);
    if (g_has_ret) result = g_retval;
    else result = v_num(0);
    g_has_ret = 0;
    for (i = 0; i < fr.n; i++) v_free(&fr.v[i].v);
    free(fr.v);
    g_frame = fr.prev;
    return result;
}

static v_t call_builtin(node_t *n) {
    const char *name = n->str;
    int argc = n->nlist;
    ufunc_t *uf = func_find(name);
    if (uf) return call_user(n, uf);
    if (strcmp(name, "length") == 0) {
        if (argc == 0) return v_num(g_rec ? (double)strlen(g_rec) : 0);
        {
            v_t a = eval(n->list[0]);
            char *s = v_to_str(a);
            v_t r = v_num(s ? (double)strlen(s) : 0);
            free(s);
            v_free(&a);
            return r;
        }
    }
    if (strcmp(name, "substr") == 0 && argc >= 2) {
        v_t s = eval(n->list[0]);
        v_t m = eval(n->list[1]);
        char *str = v_to_str(s);
        long start = (long)v_to_num(m);
        long count;
        v_t r;
        if (argc >= 3) {
            v_t c = eval(n->list[2]);
            count = (long)v_to_num(c);
            v_free(&c);
        } else {
            count = (long)strlen(str ? str : "");
        }
        if (start < 1) start = 1;
        if (start > (long)strlen(str ? str : "")) count = 0;
        else if (count > (long)strlen(str ? str : "") - start + 1)
            count = (long)strlen(str ? str : "") - start + 1;
        {
            char *piece = malloc((size_t)(count > 0 ? count : 0) + 1);
            if (piece) {
                if (count > 0) memcpy(piece, str + start - 1, (size_t)count);
                piece[count > 0 ? count : 0] = 0;
            }
            r = v_str(piece ? piece : "");
            free(piece);
        }
        free(str);
        v_free(&s);
        v_free(&m);
        return r;
    }
    if (strcmp(name, "index") == 0 && argc == 2) {
        v_t a = eval(n->list[0]);
        v_t b = eval(n->list[1]);
        char *s = v_to_str(a), *t = v_to_str(b);
        char *hit = strstr(s ? s : "", t ? t : "");
        v_t r = v_num(hit ? (double)(hit - s + 1) : 0);
        free(s);
        free(t);
        v_free(&a);
        v_free(&b);
        return r;
    }
    if (strcmp(name, "split") == 0 && argc >= 1) {
        v_t a = eval(n->list[0]);
        char *s = v_to_str(a);
        int count = 0;
        const char *p = s ? s : "";
        char sep = ' ';
        const char *arrname = NULL;
        if (argc >= 3) {
            v_t sp = eval(n->list[2]);
            char *ss = v_to_str(sp);
            if (ss && ss[0]) sep = ss[0];
            free(ss);
            v_free(&sp);
        }
        if (argc >= 2 && n->list[1] && n->list[1]->k == N_VAR) arrname = n->list[1]->str;
        if (arrname) arr_delete(arrname, NULL);
        if (sep == ' ') {
            while (*p) {
                char key[16];
                const char *st;
                while (*p == ' ' || *p == '\t') p++;
                if (!*p) break;
                st = p;
                while (*p && *p != ' ' && *p != '\t') p++;
                count++;
                if (arrname) {
                    char *piece = malloc((size_t)(p - st) + 1);
                    snprintf(key, sizeof(key), "%d", count);
                    if (piece) {
                        memcpy(piece, st, (size_t)(p - st));
                        piece[p - st] = 0;
                        arr_set(arrname, key, v_str(piece));
                        free(piece);
                    }
                }
            }
        } else {
            const char *st = p;
            for (;;) {
                char key[16];
                if (*p == sep || *p == 0) {
                    char *piece = malloc((size_t)(p - st) + 1);
                    count++;
                    snprintf(key, sizeof(key), "%d", count);
                    if (piece) {
                        memcpy(piece, st, (size_t)(p - st));
                        piece[p - st] = 0;
                        if (arrname) arr_set(arrname, key, v_str(piece));
                        free(piece);
                    }
                    if (!*p) break;
                    st = p + 1;
                }
                if (*p) p++;
                else break;
            }
        }
        free(s);
        v_free(&a);
        return v_num(count);
    }
    if ((strcmp(name, "sub") == 0 || strcmp(name, "gsub") == 0) && argc >= 2) {
        v_t pat = eval(n->list[0]);
        v_t repl = eval(n->list[1]);
        char *ps = v_to_str(pat);
        char *rs = v_to_str(repl);
        char *src;
        char *out;
        int count = 0;
        int field = 0;
        if (argc >= 3 && n->list[2] && n->list[2]->k == N_VAR) {
            v_t cur = eval(n->list[2]);
            src = v_to_str(cur);
            v_free(&cur);
        } else if (argc >= 3 && n->list[2] && n->list[2]->k == N_FIELD) {
            v_t cur = eval(n->list[2]);
            src = v_to_str(cur);
            field = 1;
            v_free(&cur);
        } else {
            src = malloc(strlen(g_rec ? g_rec : "") + 1);
            if (src) strcpy(src, g_rec ? g_rec : "");
            field = 2;
        }
        out = awk_sub(src ? src : "", ps ? ps : "", rs ? rs : "", name[0] == 'g', &count);
        if (out && count) {
            if (field == 2) set_record(out);
            else if (argc >= 3 && n->list[2] && n->list[2]->k == N_VAR) var_set_value(n->list[2]->str, v_str(out));
            else if (field == 1) {
                v_t idx = eval(n->list[2]->a);
                set_field((long)v_to_num(idx), out);
                v_free(&idx);
            }
        }
        free(src);
        free(out);
        free(ps);
        free(rs);
        v_free(&pat);
        v_free(&repl);
        return v_num(count);
    }
    if (strcmp(name, "match") == 0 && argc >= 2) {
        v_t a = eval(n->list[0]);
        v_t b = eval(n->list[1]);
        char *s = v_to_str(a);
        char *pat = v_to_str(b);
        regex_t re;
        int start = 0;
        if (regcomp(&re, pat ? pat : "", REG_EXTENDED) == 0) {
            regmatch_t m;
            if (regexec(&re, s ? s : "", 1, &m, 0) == 0) {
                start = (int)m.rm_so + 1;
                var_set_value("RSTART", v_num(start));
                var_set_value("RLENGTH", v_num((double)(m.rm_eo - m.rm_so)));
            } else {
                var_set_value("RSTART", v_num(0));
                var_set_value("RLENGTH", v_num(-1));
            }
            regfree(&re);
        }
        free(s);
        free(pat);
        v_free(&a);
        v_free(&b);
        return v_num(start);
    }
    if (strcmp(name, "sprintf") == 0 && argc >= 1) {
        v_t f = eval(n->list[0]);
        char *fs = v_to_str(f);
        char *out = awk_sprintf(fs ? fs : "", n);
        v_t r = v_str(out ? out : "");
        free(fs);
        free(out);
        v_free(&f);
        return r;
    }
    if ((strcmp(name, "tolower") == 0 || strcmp(name, "toupper") == 0) && argc == 1) {
        v_t a = eval(n->list[0]);
        char *s = v_to_str(a);
        char *p;
        v_t r;
        for (p = s; p && *p; p++) {
            if (name[2] == 'l') {
                if (*p >= 'A' && *p <= 'Z') *p = (char)(*p - 'A' + 'a');
            } else if (*p >= 'a' && *p <= 'z') {
                *p = (char)(*p - 'a' + 'A');
            }
        }
        r = v_str(s ? s : "");
        free(s);
        v_free(&a);
        return r;
    }
    if (argc == 1) {
        v_t a = eval(n->list[0]);
        double x = v_to_num(a);
        v_free(&a);
        if (strcmp(name, "int") == 0) return v_num((double)(long long)x);
        if (strcmp(name, "sqrt") == 0) return v_num(sqrt(x));
        if (strcmp(name, "exp") == 0) return v_num(exp(x));
        if (strcmp(name, "log") == 0) return v_num(x > 0 ? log(x) : 0);
        if (strcmp(name, "sin") == 0) return v_num(sin(x));
        if (strcmp(name, "cos") == 0) return v_num(cos(x));
    }
    if (strcmp(name, "atan2") == 0 && argc == 2) {
        v_t a = eval(n->list[0]);
        v_t b = eval(n->list[1]);
        v_t r = v_num(atan2(v_to_num(a), v_to_num(b)));
        v_free(&a);
        v_free(&b);
        return r;
    }
    return v_num(0);
}

static int v_true(v_t v) {
    if (v.str) {
        if (str_is_num(v.str)) return v_to_num(v) != 0;
        return v.str[0] != 0;
    }
    return v.num != 0;
}

static v_t eval(node_t *n) {
    if (!n) return v_num(0);
    switch (n->k) {
    case N_NUM: return v_num(n->num);
    case N_STR: return v_str(n->str ? n->str : "");
    case N_REGEX: return v_str(n->str ? n->str : "");
    case N_VAR: {
        var_t *v = var_find(n->str, 1);
        if (!v) return v_num(0);
        return v_copy(v->v);
    }
    case N_FIELD: {
        v_t idx = eval(n->a);
        long i = (long)v_to_num(idx);
        v_free(&idx);
        if (i == 0) return v_str(g_rec ? g_rec : "");
        if (i < 0 || i > g_nf) return v_str("");
        return v_str(g_fields[i - 1]);
    }
    case N_INDEX: {
        v_t keyv = eval(n->a);
        char *key = v_to_str(keyv);
        arr_t *a = arr_find(n->str, key ? key : "", 1);
        v_t r = a ? v_copy(a->v) : v_str("");
        free(key);
        v_free(&keyv);
        return r;
    }
    case N_IN: {
        v_t keyv = eval(n->a);
        char *key = v_to_str(keyv);
        const char *an = n->b && n->b->str ? n->b->str : "";
        int hit = arr_find(an, key ? key : "", 0) != NULL;
        free(key);
        v_free(&keyv);
        return v_num(hit);
    }
    case N_GETLINE: {
        char *line = NULL;
        int got = 0;
        if (n->a) {
            v_t fv = eval(n->a);
            char *fn = v_to_str(fv);
            char path[LB_PATH_MAX];
            int fd = -1;
            if (fn && g_ctx) {
                /* resolved below */
            }
            if (fn && lb_path_resolve(g_ctx, fn, path, sizeof(path)) == 0) fd = lb_open(path, LB_O_RDONLY, 0);
            if (fd >= 0) {
                size_t cap = 128, ln = 0;
                line = malloc(cap);
                got = 0;
                if (line) {
                    for (;;) {
                        char c;
                        int r = lb_read(fd, &c, 1);
                        if (r <= 0) break;
                        got = 1;
                        if (c == '\n') break;
                        if (ln + 2 > cap) {
                            char *nl;
                            cap *= 2;
                            nl = realloc(line, cap);
                            if (!nl) break;
                            line = nl;
                        }
                        line[ln++] = c;
                    }
                    line[ln] = 0;
                    if (!got) {
                        free(line);
                        line = NULL;
                    }
                }
                lb_close(fd);
            }
            free(fn);
            v_free(&fv);
        } else if (g_reader && g_read_line) {
            got = g_read_line(g_reader, &line);
        }
        if (got == 1 && line) {
            if (n->str) var_set_value(n->str, v_str(line));
            else set_record(line);
            free(line);
            return v_num(1);
        }
        free(line);
        return v_num(got < 0 ? -1 : 0);
    }
    case N_ASSIGN: {
        v_t rhs = eval(n->b);
        if (n->a && n->a->k == N_INDEX) {
            v_t keyv = eval(n->a->a);
            char *key = v_to_str(keyv);
            if (n->op != OP_SET) {
                arr_t *cur = arr_find(n->a->str, key ? key : "", 1);
                double a = cur ? v_to_num(cur->v) : 0;
                double b = v_to_num(rhs);
                double r = n->op == OP_ADDSET ? a + b
                           : n->op == OP_SUBSET ? a - b
                           : n->op == OP_MULSET ? a * b
                           : n->op == OP_DIVSET ? (b != 0 ? a / b : 0)
                                                : (b != 0 ? fmod(a, b) : 0);
                v_free(&rhs);
                rhs = v_num(r);
            }
            arr_set(n->a->str, key ? key : "", v_copy(rhs));
            free(key);
            v_free(&keyv);
            return rhs;
        }
        if (n->a && n->a->k == N_FIELD) {
            v_t idx = eval(n->a->a);
            char *s = v_to_str(rhs);
            set_field((long)v_to_num(idx), s ? s : "");
            free(s);
            v_free(&idx);
            return rhs;
        }
        if (n->a && n->a->k == N_VAR) {
            if (n->op != OP_SET) {
                v_t cur = eval(n->a);
                double a = v_to_num(cur), b = v_to_num(rhs);
                double r = n->op == OP_ADDSET ? a + b
                           : n->op == OP_SUBSET ? a - b
                           : n->op == OP_MULSET ? a * b
                           : n->op == OP_DIVSET ? (b != 0 ? a / b : 0)
                                                : (b != 0 ? fmod(a, b) : 0);
                v_free(&cur);
                v_free(&rhs);
                rhs = v_num(r);
            }
            var_set_value(n->a->str, v_copy(rhs));
        }
        return rhs;
    }
    case N_UN: {
        v_t a = eval(n->a);
        v_t r;
        if (n->op == OP_NOT) r = v_num(v_true(a) ? 0 : 1);
        else if (n->op == OP_NEG) r = v_num(-v_to_num(a));
        else r = v_num(v_to_num(a));
        v_free(&a);
        return r;
    }
    case N_CONCAT: {
        v_t a = eval(n->a), b = eval(n->b);
        char *sa = v_to_str(a), *sb = v_to_str(b);
        size_t la = sa ? strlen(sa) : 0, lb = sb ? strlen(sb) : 0;
        char *buf = malloc(la + lb + 1);
        v_t r;
        if (buf) {
            if (sa) memcpy(buf, sa, la);
            if (sb) memcpy(buf + la, sb, lb);
            buf[la + lb] = 0;
        }
        r = v_str(buf ? buf : "");
        free(buf);
        free(sa);
        free(sb);
        v_free(&a);
        v_free(&b);
        return r;
    }
    case N_CALL: return call_builtin(n);
    case N_BIN: {
        if (n->op == OP_AND) {
            v_t a = eval(n->a);
            int t = v_true(a);
            v_free(&a);
            if (!t) return v_num(0);
            {
                v_t b = eval(n->b);
                int r = v_true(b);
                v_free(&b);
                return v_num(r ? 1 : 0);
            }
        }
        if (n->op == OP_OR) {
            v_t a = eval(n->a);
            int t = v_true(a);
            v_free(&a);
            if (t) return v_num(1);
            {
                v_t b = eval(n->b);
                int r = v_true(b);
                v_free(&b);
                return v_num(r ? 1 : 0);
            }
        }
        if (n->op == OP_MATCH || n->op == OP_NMATCH) {
            v_t a = eval(n->a);
            v_t b = eval(n->b);
            char *sa = v_to_str(a), *sb = v_to_str(b);
            int ok = regex_match(sb ? sb : "", sa ? sa : "");
            if (n->op == OP_NMATCH) ok = !ok;
            free(sa);
            free(sb);
            v_free(&a);
            v_free(&b);
            return v_num(ok ? 1 : 0);
        }
        {
            v_t a = eval(n->a), b = eval(n->b);
            v_t r;
            double x = v_to_num(a), y = v_to_num(b);
            if (n->op == OP_ADD) r = v_num(x + y);
            else if (n->op == OP_SUB) r = v_num(x - y);
            else if (n->op == OP_MUL) r = v_num(x * y);
            else if (n->op == OP_DIV) r = v_num(y != 0 ? x / y : 0);
            else if (n->op == OP_MOD) r = v_num(y != 0 ? fmod(x, y) : 0);
            else if (n->op == OP_POW) r = v_num(pow(x, y));
            else {
                int cmp;
                int numeric = (!a.str || str_is_num(a.str)) && (!b.str || str_is_num(b.str));
                if (numeric) cmp = x < y ? -1 : (x > y ? 1 : 0);
                else {
                    char *sa = v_to_str(a), *sb = v_to_str(b);
                    cmp = strcmp(sa ? sa : "", sb ? sb : "");
                    cmp = cmp < 0 ? -1 : (cmp > 0 ? 1 : 0);
                    free(sa);
                    free(sb);
                }
                if (n->op == OP_LT) r = v_num(cmp < 0);
                else if (n->op == OP_LE) r = v_num(cmp <= 0);
                else if (n->op == OP_GT) r = v_num(cmp > 0);
                else if (n->op == OP_GE) r = v_num(cmp >= 0);
                else if (n->op == OP_EQ) r = v_num(cmp == 0);
                else r = v_num(cmp != 0);
            }
            v_free(&a);
            v_free(&b);
            return r;
        }
    }
    default: return v_num(0);
    }
}

/* --------------------------------------------------------------- execution */

static int g_exit_code;
static int g_do_exit;

static long g_nr;

static void sync_nr(void) {
    var_t *v = var_find("NR", 1);
    if (v) {
        v_free(&v->v);
        v->v = v_num((double)g_nr);
    }
}

static int exec_node(node_t *n);

static void output_str(lb_ctx_t *ctx, const char *s) { lb_puts_fd(ctx->fd_out, s ? s : ""); }

static int exec_print(lb_ctx_t *ctx, node_t *n) {
    const char *ofs = var_str("OFS", " "), *ors = var_str("ORS", "\n");
    int i;
    if (n->nlist == 0) {
        output_str(ctx, g_rec);
        output_str(ctx, ors);
        return 0;
    }
    for (i = 0; i < n->nlist; i++) {
        v_t v = eval(n->list[i]);
        char *s = v_to_str(v);
        if (i) output_str(ctx, ofs);
        output_str(ctx, s);
        free(s);
        v_free(&v);
    }
    output_str(ctx, ors);
    return 0;
}

static int exec_printf(lb_ctx_t *ctx, node_t *n) {
    v_t f;
    char *fmt, *out;
    if (n->nlist == 0) return 0;
    f = eval(n->list[0]);
    fmt = v_to_str(f);
    out = awk_sprintf(fmt ? fmt : "", n);
    if (out) lb_puts_fd(ctx->fd_out, out);
    free(out);
    free(fmt);
    v_free(&f);
    return 0;
}

/* 0 continue; 1 next; 2 exit; 3 break; 4 continue loop */
static int exec_node(node_t *n) {
    if (!n) return 0;
    switch (n->k) {
    case N_BLOCK: {
        int i;
        for (i = 0; i < n->nlist; i++) {
            int r = exec_node(n->list[i]);
            if (r) return r;
        }
        return 0;
    }
    case N_EXPRST: {
        v_t v = eval(n->a);
        v_free(&v);
        return 0;
    }
    case N_IF: {
        v_t c = eval(n->a);
        int t = v_true(c);
        v_free(&c);
        if (t) return exec_node(n->b);
        if (n->c) return exec_node(n->c);
        return 0;
    }
    case N_WHILE: {
        for (;;) {
            v_t c = eval(n->a);
            int t = v_true(c);
            int r;
            v_free(&c);
            if (!t) break;
            r = exec_node(n->b);
            if (r == 3) break;
            if (r == 2 || r == 1 || r == 5) return r;
        }
        return 0;
    }
    case N_FOR: {
        int r;
        r = exec_node(n->a);
        if (r && r != 4) return r;
        for (;;) {
            v_t c;
            int t;
            if (n->b) {
                c = eval(n->b);
                t = v_true(c);
                v_free(&c);
                if (!t) break;
            }
            r = exec_node(n->d);
            if (r == 3) break;
            if (r == 2 || r == 1 || r == 5) return r;
            if (n->c) {
                v_t step = eval(n->c);
                v_free(&step);
            }
        }
        return 0;
    }
    case N_PRINT: return g_ctx ? exec_print(g_ctx, n) : 0;
    case N_PRINTF: return g_ctx ? exec_printf(g_ctx, n) : 0;
    case N_NEXT: return 1;
    case N_EXIT: {
        if (n->a) {
            v_t v = eval(n->a);
            g_exit_code = (int)v_to_num(v);
            v_free(&v);
        }
        return 2;
    }
    case N_BREAK: return 3;
    case N_CONT: return 4;
    case N_RETURN: {
        v_free(&g_retval);
        g_retval = n->a ? eval(n->a) : v_num(0);
        g_has_ret = 1;
        return 5;
    }
    case N_DELETE: {
        if (n->a && n->a->k == N_INDEX) {
            v_t keyv = eval(n->a->a);
            char *key = v_to_str(keyv);
            arr_delete(n->a->str, key);
            free(key);
            v_free(&keyv);
        } else if (n->a && n->a->k == N_VAR) {
            arr_delete(n->a->str, NULL);
        }
        return 0;
    }
    case N_FORIN: {
        int i;
        char *keys[256];
        int nk = 0;
        const char *an = n->a && n->a->str ? n->a->str : "";
        for (i = 0; i < g_narr && nk < 256; i++) {
            if (strcmp(g_arr[i].name, an) == 0) keys[nk++] = g_arr[i].key;
        }
        for (i = 0; i < nk; i++) {
            int r;
            var_set_value(n->str, v_str(keys[i]));
            r = exec_node(n->d);
            if (r == 3) break;
            if (r == 2 || r == 1 || r == 5) return r;
        }
        return 0;
    }
    default: {
        v_t v = eval(n);
        v_free(&v);
        return 0;
    }
    }
}

/* ------------------------------------------------------------------ input */

typedef struct {
    int fd;
    char buf[16384];
    size_t pos;
    size_t len;
    int eof;
} reader_t;

static int reader_line(reader_t *r, char **out) {
    size_t cap = 256, n = 0;
    char *line = malloc(cap);
    if (!line) return -1;
    for (;;) {
        if (r->pos >= r->len) {
            int got;
            if (r->eof) {
                if (n == 0) {
                    free(line);
                    return 0;
                }
                break;
            }
            got = lb_read(r->fd, r->buf, sizeof(r->buf));
            if (got < 0) {
                free(line);
                return -1;
            }
            if (got == 0) {
                r->eof = 1;
                if (n == 0) {
                    free(line);
                    return 0;
                }
                break;
            }
            r->pos = 0;
            r->len = (size_t)got;
        }
        {
            char c = r->buf[r->pos++];
            if (c == '\n') break;
            if (n + 2 > cap) {
                char *nl;
                cap *= 2;
                nl = realloc(line, cap);
                if (!nl) {
                    free(line);
                    return -1;
                }
                line = nl;
            }
            line[n++] = c;
        }
    }
    line[n] = 0;
    *out = line;
    return 1;
}

/* ------------------------------------------------------------------ applet */

int lb_applet_awk(lb_ctx_t *ctx, int argc, char **argv) {
    const char *prog_text = NULL;
    const char *files[256];
    int nf = 0, i, rc = 0;
    lex_t lex;
    prog_t *prog;
    int saw_input = 0;

    memset(&lex, 0, sizeof(lex));
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--") == 0) {
            i++;
            break;
        }
        if (strcmp(a, "-F") == 0 && i + 1 < argc) {
            var_set_value("FS", v_str(argv[++i]));
            continue;
        }
        if (strncmp(a, "-F", 2) == 0 && a[2]) {
            var_set_value("FS", v_str(a + 2));
            continue;
        }
        if (strcmp(a, "-v") == 0 && i + 1 < argc) {
            const char *as = argv[++i];
            const char *eq = strchr(as, '=');
            if (eq) {
                char name[128];
                size_t ln = (size_t)(eq - as);
                if (ln < sizeof(name)) {
                    memcpy(name, as, ln);
                    name[ln] = 0;
                    var_set_value(name, v_str(eq + 1));
                }
            }
            continue;
        }
        if (strcmp(a, "-e") == 0 && i + 1 < argc) {
            prog_text = argv[++i];
            continue;
        }
        if (strcmp(a, "-f") == 0 && i + 1 < argc) {
            /* program from a file */
            char path[LB_PATH_MAX];
            int fd;
            reader_t rd;
            char *line = NULL;
            i++;
            if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) return 2;
            fd = lb_open(path, LB_O_RDONLY, 0);
            if (fd < 0) {
                lb_puts_fd(ctx->fd_err, "awk: cannot read program file\n");
                return 2;
            }
            memset(&rd, 0, sizeof(rd));
            rd.fd = fd;
            {
                char *buf = NULL;
                size_t len = 0, cap = 0;
                while (reader_line(&rd, &line) == 1) {
                    size_t ll = strlen(line);
                    if (len + ll + 2 > cap) {
                        size_t nc = cap ? cap * 2 : 1024;
                        char *nb;
                        while (nc < len + ll + 2) nc *= 2;
                        nb = realloc(buf, nc);
                        if (!nb) break;
                        buf = nb;
                        cap = nc;
                    }
                    memcpy(buf + len, line, ll);
                    len += ll;
                    buf[len++] = '\n';
                    free(line);
                    line = NULL;
                }
                if (buf) buf[len] = 0;
                prog_text = buf;
            }
            lb_close(fd);
            continue;
        }
        if (a[0] == '-' && a[1]) {
            lb_puts_fd(ctx->fd_err, "awk: usage: awk [-F fs] [-v var=val] 'program' [FILE...]\n");
            return 2;
        }
        if (!prog_text) {
            prog_text = a;
            continue;
        }
        if (nf < (int)(sizeof(files) / sizeof(files[0]))) files[nf++] = a;
    }
    if (!prog_text) {
        lb_puts_fd(ctx->fd_err, "awk: usage: awk [-F fs] [-v var=val] 'program' [FILE...]\n");
        return 2;
    }
    if (var_find("FS", 0) == NULL) var_set_value("FS", v_str(" "));
    if (var_find("OFS", 0) == NULL) var_set_value("OFS", v_str(" "));
    if (var_find("ORS", 0) == NULL) var_set_value("ORS", v_str("\n"));
    if (environ) {
        int ei;
        for (ei = 0; environ[ei]; ei++) {
            const char *eq = strchr(environ[ei], '=');
            char key[256];
            size_t kn;
            if (!eq) continue;
            kn = (size_t)(eq - environ[ei]);
            if (kn == 0 || kn >= sizeof(key)) continue;
            memcpy(key, environ[ei], kn);
            key[kn] = 0;
            arr_set("ENVIRON", key, v_str(eq + 1));
        }
    }
    lex_program(&lex, prog_text);
    g_lex = &lex;
    prog = p_program();
    if (!prog || prog->err) {
        lb_puts_fd(ctx->fd_err, "awk: syntax error in program\n");
        funcs_free();
        prog_free(prog);
        lex_free(&lex);
        fields_clear();
        vars_reset();
        arr_reset();
        return 2;
    }
    g_ctx = ctx;
    g_nr = 0;
    g_exit_code = 0;

    for (i = 0; i < prog->nrules && !g_do_exit; i++) {
        node_t *r = prog->rules[i];
        if (r->begin) {
            int x = exec_node(r->b);
            if (x == 2) g_do_exit = 1;
        }
    }
    {
        int has_main = 0, ri2;
        for (ri2 = 0; ri2 < prog->nrules; ri2++) {
            if (!prog->rules[ri2]->begin && !prog->rules[ri2]->end) has_main = 1;
        }
        /* awk 'BEGIN{...}' with no main rule and no files must not read stdin */
        if (!g_do_exit && (has_main || nf > 0)) {
        int fi;
        for (fi = 0; fi <= nf && !g_do_exit; fi++) {
            reader_t rd;
            int fd;
            char *line = NULL;
            memset(&rd, 0, sizeof(rd));
            if (nf == 0) {
                fd = ctx->fd_in;
            } else {
                char path[LB_PATH_MAX];
                if (fi == nf) break;
                if (lb_path_resolve(ctx, files[fi], path, sizeof(path)) != 0) {
                    rc = 2;
                    continue;
                }
                fd = lb_open(path, LB_O_RDONLY, 0);
                if (fd < 0) {
                    char msg[LB_PATH_MAX + 64];
                    snprintf(msg, sizeof(msg), "awk: %s: %s\n", files[fi], lb_last_error());
                    lb_puts_fd(ctx->fd_err, msg);
                    rc = 2;
                    continue;
                }
            }
            rd.fd = fd;
            g_reader = &rd;
            g_read_line = (int (*)(void *, char **))reader_line;
            saw_input = 1;
            for (;;) {
                int got = reader_line(&rd, &line);
                int ri;
                if (got <= 0) break;
                g_nr++;
                sync_nr();
                set_record(line);
                free(line);
                line = NULL;
                for (ri = 0; ri < prog->nrules; ri++) {
                    node_t *r = prog->rules[ri];
                    int run = 0;
                    if (r->begin || r->end) continue;
                    if (!r->a) run = 1;
                    else if (r->a->k == N_REGEX) run = regex_match(r->a->str, g_rec ? g_rec : "");
                    else {
                        v_t v = eval(r->a);
                        run = v_true(v);
                        v_free(&v);
                    }
                    if (!run) continue;
                    if (r->b) {
                        int x = exec_node(r->b);
                        if (x == 2) {
                            g_do_exit = 1;
                            break;
                        }
                        if (x == 1) break;
                    } else {
                        node_t pr;
                        memset(&pr, 0, sizeof(pr));
                        pr.k = N_PRINT;
                        exec_print(ctx, &pr);
                    }
                }
                if (g_do_exit) break;
            }
            if (nf > 0) lb_close(fd);
        }
        }
    }
    {
        /* END rules run even after exit in BEGIN or a main rule */
        for (i = 0; i < prog->nrules; i++) {
            node_t *r = prog->rules[i];
            if (r->end) exec_node(r->b);
        }
    }
    (void)saw_input;
    fields_clear();
    vars_reset();
    arr_reset();
    funcs_free();
    prog_free(prog);
    lex_free(&lex);
    return g_exit_code ? g_exit_code : rc;
}
