#include "sh.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int cmd_add_word(lb_cmd_t *c, char *text, unsigned char *quoted) {
    char **na = realloc(c->argv_raw, (size_t)(c->argc + 2) * sizeof(char *));
    unsigned char **nq = realloc(c->quoted, (size_t)(c->argc + 2) * sizeof(unsigned char *));
    if (!na || !nq) {
        free(na);
        free(nq);
        return -1;
    }
    c->argv_raw = na;
    c->quoted = nq;
    c->argv_raw[c->argc] = text;
    c->quoted[c->argc] = quoted;
    c->argc++;
    c->argv_raw[c->argc] = NULL;
    c->quoted[c->argc] = NULL;
    return 0;
}

static int cmd_add_redir(lb_cmd_t *c, lb_rd_kind kind, char *target, unsigned char *quoted) {
    lb_redir_t *nr = realloc(c->rds, (size_t)(c->nrd + 1) * sizeof(lb_redir_t));
    if (!nr) return -1;
    c->rds = nr;
    memset(&c->rds[c->nrd], 0, sizeof(lb_redir_t));
    c->rds[c->nrd].kind = kind;
    c->rds[c->nrd].target = target;
    c->rds[c->nrd].quoted = quoted;
    c->nrd++;
    return 0;
}

static char *dup_bytes(const char *s) {
    size_t n = strlen(s);
    char *d = malloc(n + 1);
    if (d) memcpy(d, s, n + 1);
    return d;
}

static unsigned char *dup_q(const unsigned char *q, const char *s) {
    size_t n = strlen(s);
    unsigned char *d = malloc(n + 1);
    if (d) memcpy(d, q, n + 1);
    return d;
}

static int pipeline_add(lb_pipeline_t *p) {
    lb_cmd_t *nc = realloc(p->cmds, (size_t)(p->ncmd + 1) * sizeof(lb_cmd_t));
    if (!nc) return -1;
    p->cmds = nc;
    memset(&p->cmds[p->ncmd], 0, sizeof(lb_cmd_t));
    p->ncmd++;
    return 0;
}

static void free_one_stmt(lb_stmt_t *st);

void lb_pipeline_free(lb_pipeline_t *p) {
    int i, j;
    if (!p) return;
    for (i = 0; i < p->ncmd; i++) {
        lb_cmd_t *c = &p->cmds[i];
        for (j = 0; j < c->argc; j++) {
            free(c->argv_raw[j]);
            free(c->quoted[j]);
        }
        free(c->argv_raw);
        free(c->quoted);
        for (j = 0; j < c->nrd; j++) {
            free(c->rds[j].target);
            free(c->rds[j].quoted);
            free(c->rds[j].hdoc);
        }
        free(c->rds);
        if (c->compound) free_one_stmt(c->compound);
    }
    free(p->cmds);
    p->cmds = NULL;
    p->ncmd = 0;
}

static void free_stmt_redirs(lb_stmt_t *st) {
    int j;
    if (!st) return;
    for (j = 0; j < st->nrd; j++) {
        free(st->rds[j].target);
        free(st->rds[j].quoted);
        free(st->rds[j].hdoc);
    }
    free(st->rds);
    st->rds = NULL;
    st->nrd = 0;
}

void lb_list_free(lb_list_t *s) {
    int i, j;
    if (!s) return;
    for (i = 0; i < s->n; i++) {
        lb_stmt_t *st = s->items[i];
        if (!st) continue;
        lb_pipeline_free(&st->pipe);
        lb_list_free(st->cond);
        lb_list_free(st->body);
        lb_list_free(st->els);
        free(st->cond);
        free(st->body);
        free(st->els);
        for (j = 0; j < st->nelif; j++) {
            lb_list_free(st->elif_cond[j]);
            lb_list_free(st->elif_body[j]);
            free(st->elif_cond[j]);
            free(st->elif_body[j]);
        }
        free(st->elif_cond);
        free(st->elif_body);
        free(st->name);
        for (j = 0; j < st->nwords; j++) {
            free(st->words[j]);
            free(st->wquoted[j]);
        }
        free(st->words);
        free(st->wquoted);
        free(st->case_word);
        free(st->case_quoted);
        for (j = 0; j < st->narms; j++) {
            int k;
            for (k = 0; k < st->arms[j].npat; k++) {
                free(st->arms[j].pats[k]);
                free(st->arms[j].pq[k]);
            }
            free(st->arms[j].pats);
            free(st->arms[j].pq);
            lb_list_free(st->arms[j].body);
            free(st->arms[j].body);
        }
        free(st->arms);
        free_stmt_redirs(st);
        free(st);
    }
    free(s->items);
    free(s->conns);
    s->items = NULL;
    s->conns = NULL;
    s->n = 0;
}

void lb_script_free(lb_script_t *s) {
    lb_list_free(s);
}

static lb_list_t *new_list(void) {
    return calloc(1, sizeof(lb_list_t));
}

static int list_add(lb_list_t *s, lb_stmt_t *st, lb_conn_t conn) {
    lb_stmt_t **ni = realloc(s->items, (size_t)(s->n + 1) * sizeof(lb_stmt_t *));
    lb_conn_t *nc = realloc(s->conns, (size_t)(s->n + 1) * sizeof(lb_conn_t));
    if (!ni || !nc) {
        free(ni);
        free(nc);
        return -1;
    }
    s->items = ni;
    s->conns = nc;
    s->items[s->n] = st;
    s->conns[s->n] = conn;
    s->n++;
    return 0;
}

typedef struct {
    const lb_toklist_t *toks;
    int i;
    char *err;
    size_t errn;
    int failed;
} parse_t;

static lb_tok_t *cur(parse_t *ps) {
    return &ps->toks->toks[ps->i];
}

static int word_is(const lb_tok_t *t, const char *s) {
    size_t i;
    if (!t || t->kind != TOK_WORD || !t->text) return 0;
    if (strcmp(t->text, s) != 0) return 0;
    if (!t->quoted) return 1;
    for (i = 0; t->text[i]; i++) {
        if (t->quoted[i]) return 0;
    }
    return 1;
}

static int is_term(parse_t *ps, const char *const *stops, int nstops) {
    int i;
    lb_tok_t *t = cur(ps);
    if (t->kind == TOK_END || word_is(t, "}")) return 1;
    if (t->kind != TOK_WORD) return 0;
    for (i = 0; i < nstops; i++) {
        if (word_is(t, stops[i])) return 1;
    }
    return 0;
}

static void fail(parse_t *ps, const char *msg) {
    if (!ps->failed) snprintf(ps->err, ps->errn, "%s", msg);
    ps->failed = 1;
}

static void skip_nl(parse_t *ps) {
    while (cur(ps)->kind == TOK_NL) ps->i++;
}

static lb_list_t *parse_list(parse_t *ps, const char *const *stops, int nstops);
static lb_stmt_t *parse_stmt(parse_t *ps, int cmdstart);

static int at_stop(parse_t *ps, const char *const *stops, int nstops) {
    int i;
    lb_tok_t *t = cur(ps);
    if (t->kind == TOK_END || word_is(t, "}") || t->kind == TOK_RPAREN || t->kind == TOK_DSEMI) return 1;
    for (i = 0; i < nstops; i++) {
        if (word_is(t, stops[i])) return 1;
    }
    return 0;
}

static int parse_redir(parse_t *ps, lb_cmd_t *c) {
    lb_tok_kind k = cur(ps)->kind;
    lb_rd_kind rk = RD_IN;
    char *t;
    unsigned char *q;
    if (k == TOK_FD) {
        char *t;
        unsigned char *q;
        if (ps->i + 1 >= ps->toks->n || ps->toks->toks[ps->i + 1].kind != TOK_WORD) {
            fail(ps, "syntax error near redirection");
            return -1;
        }
        t = dup_bytes(ps->toks->toks[ps->i + 1].text);
        q = dup_q(ps->toks->toks[ps->i + 1].quoted, ps->toks->toks[ps->i + 1].text);
        if (!t || !q || cmd_add_redir(c, RD_FD, t, q) != 0) {
            free(t);
            free(q);
            return -1;
        }
        ps->i += 2;
        return 1;
    }
    if (k == TOK_DUP) {
        char *t;
        unsigned char *q;
        if (ps->i + 1 >= ps->toks->n || ps->toks->toks[ps->i + 1].kind != TOK_WORD) {
            fail(ps, "syntax error near redirection");
            return -1;
        }
        t = dup_bytes(ps->toks->toks[ps->i + 1].text);
        q = dup_q(ps->toks->toks[ps->i + 1].quoted, ps->toks->toks[ps->i + 1].text);
        if (!t || !q || cmd_add_redir(c, RD_DUP, t, q) != 0) {
            free(t);
            free(q);
            return -1;
        }
        c->rds[c->nrd - 1].dup_to = cur(ps)->text && cur(ps)->text[0] ? cur(ps)->text[0] - '0' : 1;
        ps->i += 2;
        return 1;
    }
    if (k == TOK_ERR_TO_OUT) {
        if (cmd_add_redir(c, RD_ERR_TO_OUT, NULL, NULL) != 0) return -1;
        ps->i++;
        return 1;
    }
    if (k == TOK_AND_OUT) {
        char *t;
        unsigned char *q;
        if (ps->i + 1 >= ps->toks->n || ps->toks->toks[ps->i + 1].kind != TOK_WORD) {
            fail(ps, "syntax error near redirection");
            return -1;
        }
        t = dup_bytes(ps->toks->toks[ps->i + 1].text);
        q = dup_q(ps->toks->toks[ps->i + 1].quoted, ps->toks->toks[ps->i + 1].text);
        if (!t || !q || cmd_add_redir(c, RD_AND_OUT, t, q) != 0) {
            free(t);
            free(q);
            return -1;
        }
        ps->i += 2;
        return 1;
    }
    if (k == TOK_HSTR) {
        char *t;
        unsigned char *q;
        if (ps->i + 1 >= ps->toks->n || ps->toks->toks[ps->i + 1].kind != TOK_WORD) {
            fail(ps, "syntax error near redirection");
            return -1;
        }
        /* Keep text+quote mask; expand at apply time (double/unquoted expand, single does not). */
        t = dup_bytes(ps->toks->toks[ps->i + 1].text);
        q = dup_q(ps->toks->toks[ps->i + 1].quoted, ps->toks->toks[ps->i + 1].text);
        if (!t || !q || cmd_add_redir(c, RD_HSTR, t, q) != 0) {
            free(t);
            free(q);
            return -1;
        }
        ps->i += 2;
        return 1;
    }
    if (k == TOK_HDOC || k == TOK_HDOC_STRIP) {
        lb_redir_t *rd;
        if (ps->i + 1 >= ps->toks->n || ps->toks->toks[ps->i + 1].kind != TOK_WORD) {
            fail(ps, "syntax error near redirection");
            return -1;
        }
        if (cmd_add_redir(c, RD_HDOC, NULL, NULL) != 0) return -1;
        rd = &c->rds[c->nrd - 1];
        rd->hdoc = dup_bytes(ps->toks->toks[ps->i + 1].extra ? ps->toks->toks[ps->i + 1].extra : "");
        rd->hdoc_strip = k == TOK_HDOC_STRIP;
        rd->hdoc_expand = 1;
        if (ps->toks->toks[ps->i + 1].quoted) {
            size_t qi;
            for (qi = 0; ps->toks->toks[ps->i + 1].text[qi]; qi++) {
                if (ps->toks->toks[ps->i + 1].quoted[qi]) rd->hdoc_expand = 0;
            }
        }
        if (!rd->hdoc) return -1;
        ps->i += 2;
        return 1;
    }
    if (k != TOK_IN && k != TOK_OUT && k != TOK_APPEND && k != TOK_ERR && k != TOK_ERR_APPEND) return 0;
    if (ps->i + 1 >= ps->toks->n || ps->toks->toks[ps->i + 1].kind != TOK_WORD) {
        fail(ps, "syntax error near redirection");
        return -1;
    }
    if (k == TOK_OUT) rk = RD_OUT;
    else if (k == TOK_APPEND) rk = RD_APPEND;
    else if (k == TOK_ERR) rk = RD_ERR;
    else if (k == TOK_ERR_APPEND) rk = RD_ERR_APPEND;
    t = dup_bytes(ps->toks->toks[ps->i + 1].text);
    q = dup_q(ps->toks->toks[ps->i + 1].quoted, ps->toks->toks[ps->i + 1].text);
    if (!t || !q || cmd_add_redir(c, rk, t, q) != 0) {
        free(t);
        free(q);
        return -1;
    }
    ps->i += 2;
    return 1;
}

static int starts_compound(parse_t *ps) {
    if (cur(ps)->kind == TOK_LPAREN) return 1;
    if (word_is(cur(ps), "{") || word_is(cur(ps), "if") || word_is(cur(ps), "for") ||
        word_is(cur(ps), "while") || word_is(cur(ps), "until") || word_is(cur(ps), "case") ||
        word_is(cur(ps), "!"))
        return 1;
    return 0;
}

static int parse_pipeline(parse_t *ps, lb_pipeline_t *pipe) {
    if (pipeline_add(pipe) != 0) return -1;
    for (;;) {
        lb_cmd_t *c = &pipe->cmds[pipe->ncmd - 1];
        lb_tok_kind k = cur(ps)->kind;
        int rr;
        if (k == TOK_NL) {
            /* newlines inside a pipeline are not expected; treat as end */
            break;
        }
        if (!c->compound && c->argc == 0 && c->nrd == 0 && starts_compound(ps)) {
            c->compound = parse_stmt(ps, 1);
            if (!c->compound || ps->failed) return -1;
            continue;
        }
        if (c->compound) {
            rr = parse_redir(ps, c);
            if (rr < 0) return -1;
            if (rr > 0) continue;
            if (k == TOK_PIPE) {
                ps->i++;
                skip_nl(ps);
                if (pipeline_add(pipe) != 0) return -1;
                continue;
            }
            break;
        }
        rr = parse_redir(ps, c);
        if (rr < 0) return -1;
        if (rr > 0) continue;
        if (k == TOK_WORD) {
            char *t = dup_bytes(cur(ps)->text);
            unsigned char *q = dup_q(cur(ps)->quoted, cur(ps)->text);
            int bracket = 0;
            if (!t || !q || cmd_add_word(c, t, q) != 0) {
                free(t);
                free(q);
                return -1;
            }
            if (c->argc == 1 && t[0] == '[' && (t[1] == 0 || (t[1] == '[' && t[2] == 0)))
                bracket = t[1] == '[' ? 2 : 1;
            ps->i++;
            if (bracket) {
                const char *end = bracket == 2 ? "]]" : "]";
                while (cur(ps)->kind != TOK_END && cur(ps)->kind != TOK_NL && !word_is(cur(ps), end)) {
                    const char *lit = NULL;
                    char *wt;
                    unsigned char *wq;
                    if (cur(ps)->kind == TOK_WORD) {
                        wt = dup_bytes(cur(ps)->text);
                        wq = dup_q(cur(ps)->quoted, cur(ps)->text);
                    } else {
                        if (cur(ps)->kind == TOK_AND) lit = "&&";
                        else if (cur(ps)->kind == TOK_OR) lit = "||";
                        else if (cur(ps)->kind == TOK_IN) lit = "<";
                        else if (cur(ps)->kind == TOK_OUT) lit = ">";
                        else if (cur(ps)->kind == TOK_PIPE) lit = "|";
                        else if (cur(ps)->kind == TOK_LPAREN) lit = "(";
                        else if (cur(ps)->kind == TOK_RPAREN) lit = ")";
                        else if (cur(ps)->kind == TOK_AMP) lit = "&";
                        else break;
                        wt = dup_bytes(lit);
                        wq = calloc(strlen(lit) + 1, 1);
                    }
                    if (!wt || !wq || cmd_add_word(c, wt, wq) != 0) {
                        free(wt);
                        free(wq);
                        return -1;
                    }
                    ps->i++;
                }
                if (word_is(cur(ps), end)) {
                    char *wt = dup_bytes(cur(ps)->text);
                    unsigned char *wq = dup_q(cur(ps)->quoted, cur(ps)->text);
                    if (!wt || !wq || cmd_add_word(c, wt, wq) != 0) {
                        free(wt);
                        free(wq);
                        return -1;
                    }
                    ps->i++;
                }
            }
            continue;
        }
        if (k == TOK_PIPE) {
            if (c->argc == 0 && c->nrd == 0) {
                fail(ps, "syntax error near unexpected token '|'");
                return -1;
            }
            ps->i++;
            skip_nl(ps);
            if (pipeline_add(pipe) != 0) return -1;
            continue;
        }
        break;
    }
    {
        lb_cmd_t *c = &pipe->cmds[pipe->ncmd - 1];
        if (c->argc == 0 && c->nrd == 0 && !c->compound) {
            fail(ps, "syntax error near unexpected token");
            return -1;
        }
    }
    return 0;
}

static int add_word_raw(lb_stmt_t *st, const char *text, const unsigned char *quoted) {
    char **nw = realloc(st->words, (size_t)(st->nwords + 1) * sizeof(char *));
    unsigned char **nq = realloc(st->wquoted, (size_t)(st->nwords + 1) * sizeof(unsigned char *));
    char *t;
    unsigned char *q;
    if (!nw || !nq) return -1;
    st->words = nw;
    st->wquoted = nq;
    t = dup_bytes(text);
    q = dup_q(quoted, text);
    if (!t || !q) {
        free(t);
        free(q);
        return -1;
    }
    st->words[st->nwords] = t;
    st->wquoted[st->nwords] = q;
    st->nwords++;
    return 0;
}

static lb_stmt_t *parse_stmt(parse_t *ps, int cmdstart) {
    lb_stmt_t *st;
    (void)cmdstart;
    skip_nl(ps);
    st = calloc(1, sizeof(*st));
    if (!st) return NULL;
    if (word_is(cur(ps), "!")) {
        lb_stmt_t *inner;
        ps->i++;
        inner = parse_stmt(ps, 1);
        free(st);
        if (inner) inner->bang = !inner->bang;
        return inner;
    }
    if (word_is(cur(ps), "{")) {
        static const char *none[] = {NULL};
        st->kind = ST_GROUP;
        ps->i++;
        st->body = parse_list(ps, none, 0);
        if (!word_is(cur(ps), "}")) {
            fail(ps, "syntax error near brace");
            return st;
        }
        ps->i++;
        return st;
    }
    if (cur(ps)->kind == TOK_LPAREN && ps->i + 1 < ps->toks->n &&
        ps->toks->toks[ps->i + 1].kind == TOK_LPAREN) {
        /* bash arithmetic command: (( expr )) */
        size_t cap = 64, len = 0;
        char *expr = malloc(cap);
        if (!expr) {
            fail(ps, "out of memory");
            return st;
        }
        expr[0] = 0;
        ps->i += 2;
        while (!(cur(ps)->kind == TOK_RPAREN && ps->i + 1 < ps->toks->n &&
                 ps->toks->toks[ps->i + 1].kind == TOK_RPAREN) &&
               cur(ps)->kind != TOK_END) {
            const char *piece = NULL;
            size_t n;
            if (cur(ps)->kind == TOK_WORD) piece = cur(ps)->text;
            else if (cur(ps)->kind == TOK_SEMI) piece = ";";
            else if (cur(ps)->kind == TOK_AMP) piece = "&";
            else if (cur(ps)->kind == TOK_PIPE) piece = "|";
            else if (cur(ps)->kind == TOK_AND) piece = "&&";
            else if (cur(ps)->kind == TOK_OR) piece = "||";
            else if (cur(ps)->kind == TOK_LPAREN) piece = "(";
            else if (cur(ps)->kind == TOK_RPAREN) piece = ")";
            else if (cur(ps)->kind == TOK_IN) piece = "<";
            else if (cur(ps)->kind == TOK_OUT) piece = ">";
            else if (cur(ps)->kind == TOK_APPEND) piece = ">>";
            else if (cur(ps)->kind == TOK_HDOC) piece = "<<";
            else if (cur(ps)->kind == TOK_ERR) piece = ">";
            else if (cur(ps)->kind == TOK_AND_OUT) piece = "&";
            else if (cur(ps)->kind == TOK_NL) piece = " ";
            else piece = " ";
            if (!piece) piece = " ";
            n = strlen(piece);
            if (len + n + 2 > cap) {
                char *nx;
                cap = (len + n + 2) * 2;
                nx = realloc(expr, cap);
                if (!nx) {
                    free(expr);
                    fail(ps, "out of memory");
                    return st;
                }
                expr = nx;
            }
            /* keep >= and <= glued: lexer splits them into > and =N */
            if (len && !(piece[0] == '=' && len > 0 &&
                         (expr[len - 1] == '>' || expr[len - 1] == '<')))
                expr[len++] = ' ';
            memcpy(expr + len, piece, n);
            len += n;
            expr[len] = 0;
            ps->i++;
        }
        if (cur(ps)->kind != TOK_RPAREN) {
            free(expr);
            fail(ps, "syntax error near ((");
            return st;
        }
        ps->i += 2;
        st->kind = ST_ARITH;
        st->name = expr;
        return st;
    }
    if (cur(ps)->kind == TOK_LPAREN) {
        static const char *none[] = {NULL};
        st->kind = ST_SUBSH;
        ps->i++;
        st->body = parse_list(ps, none, 0);
        if (cur(ps)->kind != TOK_RPAREN) {
            fail(ps, "syntax error near subshell");
            return st;
        }
        ps->i++;
        return st;
    }
    if (word_is(cur(ps), "case")) {
        static const char *case_stop[] = {"esac"};
        st->kind = ST_CASE;
        ps->i++;
        if (cur(ps)->kind != TOK_WORD) {
            fail(ps, "syntax error near case");
            return st;
        }
        st->case_word = dup_bytes(cur(ps)->text);
        st->case_quoted = dup_q(cur(ps)->quoted, cur(ps)->text);
        ps->i++;
        skip_nl(ps);
        if (!word_is(cur(ps), "in")) {
            fail(ps, "syntax error near case");
            return st;
        }
        ps->i++;
        skip_nl(ps);
        while (!ps->failed && !word_is(cur(ps), "esac") && cur(ps)->kind != TOK_END) {
            lb_casearm_t *na = realloc(st->arms, (size_t)(st->narms + 1) * sizeof(lb_casearm_t));
            lb_casearm_t *arm;
            if (!na) {
                fail(ps, "out of memory");
                return st;
            }
            st->arms = na;
            arm = &st->arms[st->narms];
            memset(arm, 0, sizeof(*arm));
            if (cur(ps)->kind == TOK_LPAREN) ps->i++;
            while (cur(ps)->kind == TOK_WORD) {
                char **np = realloc(arm->pats, (size_t)(arm->npat + 1) * sizeof(char *));
                unsigned char **nq = realloc(arm->pq, (size_t)(arm->npat + 1) * sizeof(unsigned char *));
                if (!np || !nq) {
                    fail(ps, "out of memory");
                    return st;
                }
                arm->pats = np;
                arm->pq = nq;
                arm->pats[arm->npat] = dup_bytes(cur(ps)->text);
                arm->pq[arm->npat] = dup_q(cur(ps)->quoted, cur(ps)->text);
                arm->npat++;
                ps->i++;
                if (cur(ps)->kind == TOK_PIPE) {
                    ps->i++;
                    continue;
                }
                break;
            }
            if (cur(ps)->kind != TOK_RPAREN) {
                fail(ps, "syntax error near case");
                return st;
            }
            ps->i++;
            arm->body = parse_list(ps, case_stop, 1);
            st->narms++;
            if (cur(ps)->kind == TOK_DSEMI) {
                ps->i++;
                skip_nl(ps);
            } else {
                break;
            }
        }
        if (!word_is(cur(ps), "esac")) {
            fail(ps, "syntax error near case");
            return st;
        }
        ps->i++;
        return st;
    }
    if (word_is(cur(ps), "until")) {
        static const char *do_wait[] = {"do"};
        static const char *done_stop[] = {"done"};
        st->kind = ST_UNTIL;
        ps->i++;
        st->cond = parse_list(ps, do_wait, 1);
        if (cur(ps)->kind == TOK_SEMI) ps->i++;
        skip_nl(ps);
        if (!word_is(cur(ps), "do")) {
            fail(ps, "syntax error near until");
            return st;
        }
        ps->i++;
        st->body = parse_list(ps, done_stop, 1);
        if (!word_is(cur(ps), "done")) {
            fail(ps, "syntax error near until");
            return st;
        }
        ps->i++;
        return st;
    }
    if (word_is(cur(ps), "if")) {
        static const char *cond_stop[] = {"then"};
        static const char *body_stop[] = {"elif", "else", "fi"};
        st->kind = ST_IF;
        ps->i++;
        st->cond = parse_list(ps, cond_stop, 1);
        if (ps->failed) return st;
        if (!word_is(cur(ps), "then")) {
            fail(ps, "syntax error near if");
            return st;
        }
        ps->i++;
        st->body = parse_list(ps, body_stop, 3);
        while (!ps->failed && word_is(cur(ps), "elif")) {
            lb_list_t **nc, **nb;
            ps->i++;
            nc = realloc(st->elif_cond, (size_t)(st->nelif + 1) * sizeof(lb_list_t *));
            nb = realloc(st->elif_body, (size_t)(st->nelif + 1) * sizeof(lb_list_t *));
            if (!nc || !nb) {
                fail(ps, "out of memory");
                return st;
            }
            st->elif_cond = nc;
            st->elif_body = nb;
            st->elif_cond[st->nelif] = parse_list(ps, cond_stop, 1);
            if (!word_is(cur(ps), "then")) {
                fail(ps, "syntax error near elif");
                return st;
            }
            ps->i++;
            st->elif_body[st->nelif] = parse_list(ps, body_stop, 3);
            st->nelif++;
        }
        if (!ps->failed && word_is(cur(ps), "else")) {
            static const char *else_stop[] = {"fi"};
            ps->i++;
            st->els = parse_list(ps, else_stop, 1);
        }
        if (!word_is(cur(ps), "fi")) {
            fail(ps, "syntax error near if");
            return st;
        }
        ps->i++;
        return st;
    }
    if (word_is(cur(ps), "for")) {
        static const char *do_stop[] = {"do"};
        static const char *done_stop[] = {"done"};
        st->kind = ST_FOR;
        ps->i++;
        if (cur(ps)->kind != TOK_WORD) {
            fail(ps, "syntax error near for");
            return st;
        }
        st->name = dup_bytes(cur(ps)->text);
        ps->i++;
        if (word_is(cur(ps), "in")) {
            ps->i++;
            while (cur(ps)->kind == TOK_WORD && !word_is(cur(ps), "do")) {
                if (add_word_raw(st, cur(ps)->text, cur(ps)->quoted) != 0) {
                    fail(ps, "out of memory");
                    return st;
                }
                ps->i++;
            }
        } else {
            st->for_args = 1;
        }
        if (cur(ps)->kind == TOK_SEMI || cur(ps)->kind == TOK_NL) ps->i++;
        skip_nl(ps);
        if (!word_is(cur(ps), "do")) {
            fail(ps, "syntax error near for");
            return st;
        }
        ps->i++;
        (void)do_stop;
        st->body = parse_list(ps, done_stop, 1);
        if (!word_is(cur(ps), "done")) {
            fail(ps, "syntax error near for");
            return st;
        }
        ps->i++;
        return st;
    }
    if (word_is(cur(ps), "while")) {
        static const char *do_wait[] = {"do"};
        static const char *done_stop[] = {"done"};
        st->kind = ST_WHILE;
        ps->i++;
        st->cond = parse_list(ps, do_wait, 1);
        if (cur(ps)->kind == TOK_SEMI) ps->i++;
        skip_nl(ps);
        if (!word_is(cur(ps), "do")) {
            fail(ps, "syntax error near while");
            return st;
        }
        ps->i++;
        st->body = parse_list(ps, done_stop, 1);
        if (!word_is(cur(ps), "done")) {
            fail(ps, "syntax error near while");
            return st;
        }
        ps->i++;
        return st;
    }
    if (word_is(cur(ps), "function") && ps->i + 1 < ps->toks->n &&
        ps->toks->toks[ps->i + 1].kind == TOK_WORD) {
        /* bash: function name { ... }  or  function name() { ... } */
        static const char *none[] = {NULL};
        st->kind = ST_FUNC;
        ps->i++;
        st->name = dup_bytes(cur(ps)->text);
        ps->i++;
        if (cur(ps)->kind == TOK_LPAREN && ps->i + 1 < ps->toks->n &&
            ps->toks->toks[ps->i + 1].kind == TOK_RPAREN) {
            ps->i += 2;
        }
        skip_nl(ps);
        if (!word_is(cur(ps), "{")) {
            fail(ps, "syntax error near function");
            return st;
        }
        ps->i++;
        st->body = parse_list(ps, none, 0);
        if (!word_is(cur(ps), "}")) {
            fail(ps, "syntax error near function");
            return st;
        }
        ps->i++;
        return st;
    }
    if (cur(ps)->kind == TOK_WORD && ps->i + 2 < ps->toks->n &&
        ps->toks->toks[ps->i + 1].kind == TOK_LPAREN &&
        ps->toks->toks[ps->i + 2].kind == TOK_RPAREN) {
        static const char *none[] = {NULL};
        st->kind = ST_FUNC;
        st->name = dup_bytes(cur(ps)->text);
        ps->i += 3;
        skip_nl(ps);
        if (!word_is(cur(ps), "{")) {
            fail(ps, "syntax error near function");
            return st;
        }
        ps->i++;
        st->body = parse_list(ps, none, 0);
        if (!word_is(cur(ps), "}")) {
            fail(ps, "syntax error near function");
            return st;
        }
        ps->i++;
        return st;
    }
    st->kind = ST_PIPE;
    if (parse_pipeline(ps, &st->pipe) != 0 && !ps->failed) fail(ps, "out of memory");
    return st;
}

static lb_list_t *parse_list(parse_t *ps, const char *const *stops, int nstops) {
    lb_list_t *list = new_list();
    lb_conn_t pending = CONN_SEQ;
    int need_cmd = 0;
    int saw_cmd = 0;
    if (!list) {
        fail(ps, "out of memory");
        return NULL;
    }
    skip_nl(ps);
    while (!ps->failed && !at_stop(ps, stops, nstops)) {
        lb_stmt_t *st;
        if (cur(ps)->kind == TOK_SEMI) {
            if (!saw_cmd) {
                fail(ps, "syntax error near unexpected token ';'");
                break;
            }
            saw_cmd = 0;
            ps->i++;
            skip_nl(ps);
            pending = CONN_SEQ;
            continue;
        }
        if (cur(ps)->kind == TOK_NL) {
            saw_cmd = 0;
            ps->i++;
            skip_nl(ps);
            pending = CONN_SEQ;
            continue;
        }
        st = parse_stmt(ps, 1);
        if (!st) {
            fail(ps, "out of memory");
            break;
        }
        if (list_add(list, st, pending) != 0) {
            fail(ps, "out of memory");
            break;
        }
        saw_cmd = 1;
        {
            lb_cmd_t tmp;
            int rr;
            memset(&tmp, 0, sizeof(tmp));
            while ((rr = parse_redir(ps, &tmp)) > 0) {
            }
            if (rr < 0) {
                int j;
                for (j = 0; j < tmp.nrd; j++) {
                    free(tmp.rds[j].target);
                    free(tmp.rds[j].quoted);
                    free(tmp.rds[j].hdoc);
                }
                free(tmp.rds);
                break;
            }
            st->rds = tmp.rds;
            st->nrd = tmp.nrd;
        }
        if (ps->failed) break;
        need_cmd = 0;
        if (cur(ps)->kind == TOK_AND || cur(ps)->kind == TOK_OR) {
            pending = cur(ps)->kind == TOK_AND ? CONN_AND : CONN_OR;
            need_cmd = 1;
            saw_cmd = 0;
            ps->i++;
            skip_nl(ps);
            if (at_stop(ps, stops, nstops) || cur(ps)->kind == TOK_END) {
                fail(ps, "syntax error near unexpected token");
                break;
            }
            continue;
        }
        if (cur(ps)->kind == TOK_SEMI) {
            pending = CONN_SEQ;
            ps->i++;
            skip_nl(ps);
            continue;
        }
        if (cur(ps)->kind == TOK_NL) {
            pending = CONN_SEQ;
            ps->i++;
            skip_nl(ps);
            continue;
        }
        if (cur(ps)->kind == TOK_AMP) {
            st->background = 1;
            pending = CONN_SEQ;
            ps->i++;
            if (cur(ps)->kind == TOK_SEMI) {
                fail(ps, "syntax error near unexpected token ';'");
                break;
            }
            skip_nl(ps);
            saw_cmd = 0;
            continue;
        }
        pending = CONN_SEQ;
        if (!at_stop(ps, stops, nstops) && cur(ps)->kind != TOK_END &&
            !word_is(cur(ps), "}") && cur(ps)->kind != TOK_SEMI &&
            cur(ps)->kind != TOK_NL && cur(ps)->kind != TOK_AND && cur(ps)->kind != TOK_OR) {
            /* next statement may follow only after a separator; if another word remains, continue as sequence? */
            if (need_cmd) fail(ps, "syntax error near unexpected token");
        }
        if (at_stop(ps, stops, nstops) || cur(ps)->kind == TOK_END) break;
        if (cur(ps)->kind != TOK_AND && cur(ps)->kind != TOK_OR &&
            cur(ps)->kind != TOK_SEMI && cur(ps)->kind != TOK_NL) {
            /* Allow juxtaposition only when a terminator is next. Otherwise stop the list if nothing separates. */
            if (!word_is(cur(ps), "then") && !word_is(cur(ps), "do") && !word_is(cur(ps), "else") &&
                !word_is(cur(ps), "elif") && !word_is(cur(ps), "fi") && !word_is(cur(ps), "done") &&
                !word_is(cur(ps), "esac") &&
                !word_is(cur(ps), "}") && cur(ps)->kind != TOK_RPAREN && cur(ps)->kind != TOK_DSEMI &&
                cur(ps)->kind != TOK_AMP) {
                fail(ps, "syntax error near unexpected token");
                break;
            }
        }
    }
    (void)is_term;
    return list;
}

static lb_list_t *clone_list_inner(const lb_list_t *src);

static lb_list_t *new_list(void);

static void free_one_stmt(lb_stmt_t *st) {
    lb_list_t *list;
    if (!st) return;
    list = new_list();
    if (!list) return;
    if (list_add(list, st, CONN_SEQ) != 0) {
        free(list);
        return;
    }
    lb_list_free(list);
    free(list);
}

static lb_pipeline_t clone_pipe(const lb_pipeline_t *p) {
    lb_pipeline_t o;
    int i, j;
    memset(&o, 0, sizeof(o));
    for (i = 0; i < p->ncmd; i++) {
        lb_cmd_t *c;
        if (pipeline_add(&o) != 0) break;
        c = &o.cmds[i];
        for (j = 0; j < p->cmds[i].argc; j++) {
            char *t = dup_bytes(p->cmds[i].argv_raw[j]);
            unsigned char *q = dup_q(p->cmds[i].quoted[j], p->cmds[i].argv_raw[j]);
            cmd_add_word(c, t, q);
        }
        if (p->cmds[i].compound) {
            lb_list_t *wrap = new_list();
            lb_list_t *cl = NULL;
            if (wrap && list_add(wrap, p->cmds[i].compound, CONN_SEQ) == 0)
                cl = clone_list_inner(wrap);
            if (wrap) {
                wrap->items[0] = NULL;
                lb_list_free(wrap);
                free(wrap);
            }
            if (cl && cl->n) {
                c->compound = cl->items[0];
                cl->items[0] = NULL;
            }
            if (cl) {
                lb_list_free(cl);
                free(cl);
            }
        }
        for (j = 0; j < p->cmds[i].nrd; j++) {
            char *t = p->cmds[i].rds[j].target ? dup_bytes(p->cmds[i].rds[j].target) : NULL;
            unsigned char *q = p->cmds[i].rds[j].quoted ? dup_q(p->cmds[i].rds[j].quoted, p->cmds[i].rds[j].target) : NULL;
            cmd_add_redir(c, p->cmds[i].rds[j].kind, t, q);
            c->rds[c->nrd - 1].dup_to = p->cmds[i].rds[j].dup_to;
            if (p->cmds[i].rds[j].hdoc) {
                c->rds[c->nrd - 1].hdoc = dup_bytes(p->cmds[i].rds[j].hdoc);
                c->rds[c->nrd - 1].hdoc_expand = p->cmds[i].rds[j].hdoc_expand;
                c->rds[c->nrd - 1].hdoc_strip = p->cmds[i].rds[j].hdoc_strip;
            }
        }
    }
    return o;
}

lb_list_t *lb_list_clone(const lb_list_t *src) {
    return clone_list_inner(src);
}

static lb_list_t *clone_list_inner(const lb_list_t *src) {
    lb_list_t *o;
    int i, j;
    if (!src) return NULL;
    o = new_list();
    if (!o) return NULL;
    for (i = 0; i < src->n; i++) {
        const lb_stmt_t *s = src->items[i];
        lb_stmt_t *d = calloc(1, sizeof(*d));
        if (!d) return o;
        d->kind = s->kind;
        d->bang = s->bang;
        d->background = s->background;
        d->for_args = s->for_args;
        if (s->case_word) d->case_word = dup_bytes(s->case_word);
        if (s->case_quoted && s->case_word) d->case_quoted = dup_q(s->case_quoted, s->case_word);
        d->narms = s->narms;
        if (s->narms) {
            int a, k;
            d->arms = calloc((size_t)s->narms, sizeof(lb_casearm_t));
            for (a = 0; a < s->narms; a++) {
                d->arms[a].npat = s->arms[a].npat;
                d->arms[a].pats = calloc((size_t)s->arms[a].npat, sizeof(char *));
                d->arms[a].pq = calloc((size_t)s->arms[a].npat, sizeof(unsigned char *));
                for (k = 0; k < s->arms[a].npat; k++) {
                    d->arms[a].pats[k] = dup_bytes(s->arms[a].pats[k]);
                    d->arms[a].pq[k] = dup_q(s->arms[a].pq[k], s->arms[a].pats[k]);
                }
                d->arms[a].body = clone_list_inner(s->arms[a].body);
            }
        }
        d->pipe = clone_pipe(&s->pipe);
        d->cond = clone_list_inner(s->cond);
        d->body = clone_list_inner(s->body);
        d->els = clone_list_inner(s->els);
        d->nelif = s->nelif;
        if (s->nelif) {
            d->elif_cond = calloc((size_t)s->nelif, sizeof(lb_list_t *));
            d->elif_body = calloc((size_t)s->nelif, sizeof(lb_list_t *));
            for (j = 0; j < s->nelif; j++) {
                d->elif_cond[j] = clone_list_inner(s->elif_cond[j]);
                d->elif_body[j] = clone_list_inner(s->elif_body[j]);
            }
        }
        if (s->name) d->name = dup_bytes(s->name);
        if (s->nrd) {
            int r;
            d->rds = calloc((size_t)s->nrd, sizeof(lb_redir_t));
            d->nrd = s->nrd;
            for (r = 0; r < s->nrd; r++) {
                d->rds[r] = s->rds[r];
                d->rds[r].target = s->rds[r].target ? dup_bytes(s->rds[r].target) : NULL;
                d->rds[r].quoted = s->rds[r].quoted && s->rds[r].target ? dup_q(s->rds[r].quoted, s->rds[r].target) : NULL;
                d->rds[r].hdoc = s->rds[r].hdoc ? dup_bytes(s->rds[r].hdoc) : NULL;
            }
        }
        for (j = 0; j < s->nwords; j++) add_word_raw(d, s->words[j], s->wquoted[j]);
        list_add(o, d, src->conns[i]);
    }
    return o;
}

int lb_parse(const lb_toklist_t *toks, lb_script_t *out, char *err, size_t errn) {
    parse_t ps;
    lb_list_t *list;
    memset(out, 0, sizeof(*out));
    memset(&ps, 0, sizeof(ps));
    ps.toks = toks;
    ps.err = err;
    ps.errn = errn;
    list = parse_list(&ps, NULL, 0);
    if (!list) return -1;
    if (!ps.failed && cur(&ps)->kind != TOK_END && !word_is(cur(&ps), "}") && cur(&ps)->kind != TOK_RPAREN) {
        skip_nl(&ps);
        if (cur(&ps)->kind != TOK_END) {
            fail(&ps, "syntax error near unexpected token");
        }
    }
    if (ps.failed) {
        lb_list_free(list);
        free(list);
        return -1;
    }
    *out = *list;
    free(list);
    return 0;
}
