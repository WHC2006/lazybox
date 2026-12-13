#include "sh.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int push_tok(lb_toklist_t *list, lb_tok_kind kind, char *text, unsigned char *quoted) {
    if (list->n == list->cap) {
        int nc = list->cap ? list->cap * 2 : 8;
        lb_tok_t *nt = realloc(list->toks, (size_t)nc * sizeof(lb_tok_t));
        if (!nt) return -1;
        list->toks = nt;
        list->cap = nc;
    }
    list->toks[list->n].kind = kind;
    list->toks[list->n].text = text;
    list->toks[list->n].quoted = quoted;
    list->toks[list->n].extra = NULL;
    list->n++;
    return 0;
}

static int word_add(char **text, unsigned char **quoted, size_t *len, size_t *cap, char c, unsigned char q) {
    if (*len + 2 > *cap) {
        size_t nc = *cap ? *cap * 2 : 16;
        char *nt = realloc(*text, nc);
        unsigned char *nq = realloc(*quoted, nc);
        if (!nt || !nq) {
            free(nt);
            free(nq);
            return -1;
        }
        *text = nt;
        *quoted = nq;
        *cap = nc;
    }
    (*text)[*len] = c;
    (*quoted)[*len] = q;
    (*len)++;
    (*text)[*len] = 0;
    (*quoted)[*len] = 0;
    return 0;
}

static int is_op_start(const char *p) {
    if (*p == '|' || *p == '<' || *p == '>' || *p == ';') return 1;
    if (*p == '&' || *p == '(' || *p == ')') return 1;
    return 0;
}

static int unclosed_subst(const char *text, const unsigned char *quoted) {
    size_t i = 0;
    if (!text) return 0;
    while (text[i]) {
        if (quoted && quoted[i] == 1) {
            i++;
            continue;
        }
        if (text[i] == '$' && text[i + 1] == '{') {
            int depth = 1;
            i += 2;
            while (text[i] && depth) {
                if (!(quoted && quoted[i] == 1)) {
                    if (text[i] == '{') depth++;
                    else if (text[i] == '}') depth--;
                }
                i++;
            }
            if (depth) return 1;
            continue;
        }
        if (text[i] == '$' && text[i + 1] == '(') {
            int depth = 1;
            i += 2;
            while (text[i] && depth) {
                if (text[i] == '(') depth++;
                else if (text[i] == ')') depth--;
                i++;
            }
            if (depth) return 1;
            continue;
        }
        if (text[i] == '`') {
            i++;
            while (text[i] && text[i] != '`') {
                if (text[i] == '\\' && text[i + 1]) i += 2;
                else i++;
            }
            if (text[i] == '`') i++;
            continue;
        }
        i++;
    }
    return 0;
}

static int is_word_break_ex(const char *p, int in_dbr) {
    if (*p == '<' || *p == '>' || *p == ';') return 1;
    if (*p == '&') return 1;
    if (*p == '|') return !in_dbr;
    if (*p == '(' || *p == ')') return !in_dbr;
    return 0;
}

static int copy_subst(const char **pp, char **text, unsigned char **quoted, size_t *len, size_t *cap, unsigned char q) {
    const char *p = *pp;
    if (p[0] == '$' && p[1] == '(') {
        int depth = 0;
        if (word_add(text, quoted, len, cap, *p, q) != 0) return -1;
        p++;
        do {
            if (*p == '(') depth++;
            else if (*p == ')') depth--;
            if (word_add(text, quoted, len, cap, *p, q) != 0) return -1;
            p++;
        } while (*p && depth > 0);
        *pp = p;
        return 1;
    }
    if (*p == '$' && p[1] == '{') {
        int depth = 1;
        if (word_add(text, quoted, len, cap, *p, q) != 0) return -1;
        p++;
        if (word_add(text, quoted, len, cap, *p, q) != 0) return -1;
        p++;
        while (*p && depth > 0) {
            if (*p == '{') depth++;
            else if (*p == '}') depth--;
            if (word_add(text, quoted, len, cap, *p, q) != 0) return -1;
            p++;
        }
        *pp = p;
        return 1;
    }
    if (*p == '`') {
        if (word_add(text, quoted, len, cap, *p, q) != 0) return -1;
        p++;
        while (*p && *p != '`') {
            if (*p == '\\' && p[1]) {
                if (word_add(text, quoted, len, cap, *p, q) != 0) return -1;
                p++;
            }
            if (word_add(text, quoted, len, cap, *p, q) != 0) return -1;
            p++;
        }
        if (*p == '`') {
            if (word_add(text, quoted, len, cap, *p, q) != 0) return -1;
            p++;
        }
        *pp = p;
        return 1;
    }
    return 0;
}

static int read_hdoc_body(const char **pp, char **body, int strip) {
    const char *p = *pp;
    char *buf = calloc(1, 1);
    size_t len = 0;
    if (!buf) return -1;
    while (*p) {
        const char *start = p;
        const char *line;
        size_t n;
        char *nb;
        while (*p && *p != '\n') p++;
        line = start;
        n = (size_t)(p - start);
        if (n && line[n - 1] == '\r') n--;
        {
            const char *cmp = line;
            size_t cn = n;
            if (strip) {
                while (cn && (*cmp == '\t')) {
                    cmp++;
                    cn--;
                }
            }
            /* delimiter comparison happens in caller via stored delimiter; body includes lines */
            (void)cmp;
            (void)cn;
        }
        nb = realloc(buf, len + n + 2);
        if (!nb) {
            free(buf);
            return -1;
        }
        buf = nb;
        memcpy(buf + len, line, n);
        len += n;
        buf[len++] = '\n';
        buf[len] = 0;
        if (*p == '\n') p++;
        *pp = p;
        /* caller stops by comparing; this helper reads one line into body via side effect */
        break;
    }
    *body = buf;
    return 0;
}

int lb_lex(const char *line, lb_toklist_t *out, char *err, size_t errn) {
    const char *p = line;
    int pending[16];
    int npend = 0;
    int in_dbr = 0;
    memset(out, 0, sizeof(*out));
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\r') p++;
        if (!*p) break;
        if (*p == '\n') {
            if (push_tok(out, TOK_NL, NULL, NULL) != 0) goto oom;
            p++;
            if (npend) {
                int pi;
                for (pi = 0; pi < npend; pi++) {
                    int ti = pending[pi];
                    const char *delim = out->toks[ti].text ? out->toks[ti].text : "";
                    int strip = ti > 0 && out->toks[ti - 1].kind == TOK_HDOC_STRIP;
                    char *body = calloc(1, 1);
                    size_t bl = 0;
                    if (!body) goto oom;
                    while (*p) {
                        const char *start = p;
                        size_t n, cn;
                        const char *cmp;
                        char *nb;
                        while (*p && *p != '\n') p++;
                        n = (size_t)(p - start);
                        if (n && start[n - 1] == '\r') n--;
                        cmp = start;
                        cn = n;
                        if (strip) {
                            while (cn && *cmp == '\t') {
                                cmp++;
                                cn--;
                            }
                        }
                        if (cn == strlen(delim) && memcmp(cmp, delim, cn) == 0) {
                            if (*p == '\n') p++;
                            break;
                        }
                        nb = realloc(body, bl + n + 2);
                        if (!nb) {
                            free(body);
                            goto oom;
                        }
                        body = nb;
                        if (strip) {
                            const char *s = start;
                            size_t left = n;
                            while (left && *s == '\t') {
                                s++;
                                left--;
                            }
                            memcpy(body + bl, s, left);
                            bl += left;
                        } else {
                            memcpy(body + bl, start, n);
                            bl += n;
                        }
                        body[bl++] = '\n';
                        body[bl] = 0;
                        if (*p == '\n') p++;
                    }
                    out->toks[ti].extra = body;
                }
                npend = 0;
            }
            continue;
        }
        if (*p == '(' && !in_dbr) {
            if (push_tok(out, TOK_LPAREN, NULL, NULL) != 0) goto oom;
            p++;
            continue;
        }
        if (*p == ')' && !in_dbr) {
            if (push_tok(out, TOK_RPAREN, NULL, NULL) != 0) goto oom;
            p++;
            continue;
        }
        if (*p == '&') {
            if (p[1] == '&') {
                if (push_tok(out, TOK_AND, NULL, NULL) != 0) goto oom;
                p += 2;
            } else if (p[1] == '>') {
                /* &> file — redirect stdout and stderr */
                if (push_tok(out, TOK_AND_OUT, NULL, NULL) != 0) goto oom;
                p += 2;
                if (*p == '>') p++; /* &>> treated as &> for now */
            } else {
                if (push_tok(out, TOK_AMP, NULL, NULL) != 0) goto oom;
                p++;
            }
            continue;
        }
        if (*p == '#') {
            while (*p && *p != '\n') p++;
            continue;
        }
        if (*p == ';') {
            if (p[1] == ';') {
                if (push_tok(out, TOK_DSEMI, NULL, NULL) != 0) goto oom;
                p += 2;
            } else {
                if (push_tok(out, TOK_SEMI, NULL, NULL) != 0) goto oom;
                p++;
            }
            continue;
        }
        if (*p == '|') {
            if (p[1] == '|') {
                if (push_tok(out, TOK_OR, NULL, NULL) != 0) goto oom;
                p += 2;
                continue;
            }
            if (!in_dbr) {
                if (push_tok(out, TOK_PIPE, NULL, NULL) != 0) goto oom;
                p++;
                continue;
            }
            /* inside [[ ]]: '|' is part of a regex word */
        }
        if (*p == '<' && p[1] == '&') {
            char *fd = malloc(2);
            if (!fd) goto oom;
            fd[0] = '0';
            fd[1] = 0;
            if (push_tok(out, TOK_DUP, fd, NULL) != 0) {
                free(fd);
                goto oom;
            }
            p += 2;
            continue;
        }
        if ((*p == '<' || *p == '>') && p[1] == '(') {
            /* Process substitution <(cmd) / >(cmd) as a single word */
            char *text = NULL;
            unsigned char *quoted = NULL;
            size_t len = 0, cap = 0;
            int depth = 1;
            if (word_add(&text, &quoted, &len, &cap, *p, 0) != 0) goto oom;
            p++; /* < or > */
            if (word_add(&text, &quoted, &len, &cap, *p, 0) != 0) goto oom;
            p++; /* ( */
            while (*p && depth > 0) {
                if (*p == '(') depth++;
                else if (*p == ')') depth--;
                if (word_add(&text, &quoted, &len, &cap, *p, 0) != 0) goto oom;
                p++;
            }
            if (push_tok(out, TOK_WORD, text, quoted) != 0) {
                free(text);
                free(quoted);
                goto oom;
            }
            continue;
        }
        if (*p == '<') {
            if (p[1] == '<' && p[2] == '<') {
                /* <<< word — here-string */
                if (push_tok(out, TOK_HSTR, NULL, NULL) != 0) goto oom;
                p += 3;
                continue;
            }
            if (p[1] == '<') {
                lb_tok_kind hk = TOK_HDOC;
                p += 2;
                if (*p == '-') {
                    hk = TOK_HDOC_STRIP;
                    p++;
                }
                if (push_tok(out, hk, NULL, NULL) != 0) goto oom;
                if (npend < 16) pending[npend++] = out->n; /* delimiter is next word; store its future index */
                continue;
            }
            if (push_tok(out, TOK_IN, NULL, NULL) != 0) goto oom;
            p++;
            continue;
        }
        if (*p == '>' && p[1] == '&') {
            /* >&N → dup; >& word (non-digit) → and-out like &> */
            const char *q = p + 2;
            while (*q == ' ' || *q == '\t') q++;
            if (*q && *q >= '0' && *q <= '9') {
                char *fd = malloc(2);
                if (!fd) goto oom;
                fd[0] = '1';
                fd[1] = 0;
                if (push_tok(out, TOK_DUP, fd, NULL) != 0) {
                    free(fd);
                    goto oom;
                }
                p += 2;
                continue;
            }
            if (*q == '-' || (*q && *q != '\n' && *q != ';' && *q != '|' && *q != '&')) {
                if (push_tok(out, TOK_AND_OUT, NULL, NULL) != 0) goto oom;
                p += 2;
                continue;
            }
            char *fd = malloc(2);
            if (!fd) goto oom;
            fd[0] = '1';
            fd[1] = 0;
            if (push_tok(out, TOK_DUP, fd, NULL) != 0) {
                free(fd);
                goto oom;
            }
            p += 2;
            continue;
        }
        if (*p == '<' && p[1] == '&') {
            char *fd = malloc(2);
            if (!fd) goto oom;
            fd[0] = '0';
            fd[1] = 0;
            if (push_tok(out, TOK_DUP, fd, NULL) != 0) {
                free(fd);
                goto oom;
            }
            p += 2;
            continue;
        }
        if (*p == '>') {
            p++;
            if (*p == '>') {
                if (push_tok(out, TOK_APPEND, NULL, NULL) != 0) goto oom;
                p++;
            } else {
                if (push_tok(out, TOK_OUT, NULL, NULL) != 0) goto oom;
            }
            continue;
        }
        if (*p >= '0' && *p <= '9') {
            const char *q = p;
            int fdn = 0;
            while (*q >= '0' && *q <= '9') {
                fdn = fdn * 10 + (*q - '0');
                q++;
            }
            if ((*q == '>' || *q == '<') && (fdn > 2 || q > p + 1)) {
                p = q;
                if (*p == '>' && p[1] == '>') p += 2;
                else if ((*p == '>' || *p == '<') && p[1] == '&') p += 2;
                else p++;
                if (push_tok(out, TOK_FD, NULL, NULL) != 0) goto oom;
                continue;
            }
        }
        /* N> N>> N>&M N< when the digit begins a token */
        if ((*p == '0' || *p == '1' || *p == '2') && (p[1] == '>' || p[1] == '<')) {
            int src = *p - '0';
            p += 2;
            if (p[-1] == '>' && *p == '&') {
                char *fd = malloc(2);
                if (!fd) goto oom;
                fd[0] = (char)('0' + src);
                fd[1] = 0;
                if (push_tok(out, TOK_DUP, fd, NULL) != 0) {
                    free(fd);
                    goto oom;
                }
                p++;
                continue;
            }
            if (p[-1] == '<' && *p == '&') {
                char *fd = malloc(2);
                if (!fd) goto oom;
                fd[0] = (char)('0' + src);
                fd[1] = 0;
                if (push_tok(out, TOK_DUP, fd, NULL) != 0) {
                    free(fd);
                    goto oom;
                }
                p++;
                continue;
            }
            if (p[-1] == '>' && *p == '>') {
                if (push_tok(out, src == 2 ? TOK_ERR_APPEND : TOK_APPEND, NULL, NULL) != 0) goto oom;
                p++;
            } else if (p[-1] == '>') {
                if (push_tok(out, src == 2 ? TOK_ERR : TOK_OUT, NULL, NULL) != 0) goto oom;
            } else {
                if (push_tok(out, TOK_IN, NULL, NULL) != 0) goto oom;
            }
            continue;
        }
        /* 2> 2>> 2>&1 only when 2 begins a token */
        if (*p == '2' && p[1] == '>') {
            p += 2;
            if (p[0] == '&' && p[1] == '1' &&
                (p[2] == '\0' || p[2] == ' ' || p[2] == '\t' || is_op_start(p + 2))) {
                if (push_tok(out, TOK_ERR_TO_OUT, NULL, NULL) != 0) goto oom;
                p += 2;
            } else if (*p == '>') {
                if (push_tok(out, TOK_ERR_APPEND, NULL, NULL) != 0) goto oom;
                p++;
            } else {
                if (push_tok(out, TOK_ERR, NULL, NULL) != 0) goto oom;
            }
            continue;
        }
        {
            char *text = NULL;
            unsigned char *quoted = NULL;
            size_t len = 0, cap = 0;
            while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') {
                /* name=(...) array assignment: keep parentheses inside the word (quoted so IFS
                 * does not split on spaces inside the list). */
                if (*p == '(' && len > 0 && text[len - 1] == '=') {
                    int depth = 0;
                    do {
                        if (*p == '(') depth++;
                        else if (*p == ')') depth--;
                        if (word_add(&text, &quoted, &len, &cap, *p, 1) != 0) goto oom_word;
                        p++;
                    } while (*p && depth > 0);
                    continue;
                }
                if (is_word_break_ex(p, in_dbr)) break;
                /* $'...' ANSI-C quoting */
                if (*p == '$' && p[1] == '\'') {
                    p += 2;
                    while (*p && *p != '\'') {
                        unsigned char ch;
                        if (*p == '\\' && p[1]) {
                            p++;
                            switch (*p) {
                            case 'n': ch = '\n'; p++; break;
                            case 't': ch = '\t'; p++; break;
                            case 'r': ch = '\r'; p++; break;
                            case 'a': ch = '\a'; p++; break;
                            case 'b': ch = '\b'; p++; break;
                            case 'f': ch = '\f'; p++; break;
                            case 'v': ch = '\v'; p++; break;
                            case '\\': ch = '\\'; p++; break;
                            case '\'': ch = '\''; p++; break;
                            case '"': ch = '"'; p++; break;
                            case 'e':
                            case 'E': ch = 0x1b; p++; break;
                            case 'x': {
                                int v = 0, nd = 0;
                                p++;
                                while (nd < 2 && ((*p >= '0' && *p <= '9') ||
                                                   (*p >= 'a' && *p <= 'f') ||
                                                   (*p >= 'A' && *p <= 'F'))) {
                                    v <<= 4;
                                    if (*p >= '0' && *p <= '9') v |= *p - '0';
                                    else if (*p >= 'a' && *p <= 'f') v |= *p - 'a' + 10;
                                    else v |= *p - 'A' + 10;
                                    p++;
                                    nd++;
                                }
                                ch = (unsigned char)v;
                                break;
                            }
                            case '0': case '1': case '2': case '3':
                            case '4': case '5': case '6': case '7': {
                                int v = 0, nd = 0;
                                while (nd < 3 && *p >= '0' && *p <= '7') {
                                    v = v * 8 + (*p - '0');
                                    p++;
                                    nd++;
                                }
                                ch = (unsigned char)v;
                                break;
                            }
                            default:
                                ch = (unsigned char)*p;
                                p++;
                                break;
                            }
                            if (word_add(&text, &quoted, &len, &cap, (char)ch, 1) != 0) goto oom_word;
                            continue;
                        }
                        if (word_add(&text, &quoted, &len, &cap, *p, 1) != 0) goto oom_word;
                        p++;
                    }
                    if (*p != '\'') {
                        snprintf(err, errn, "unterminated quote");
                        free(text);
                        free(quoted);
                        lb_toklist_free(out);
                        return -1;
                    }
                    p++;
                    continue;
                }
                if (*p == '\'') {
                    p++;
                    while (*p && *p != '\'') {
                        if (word_add(&text, &quoted, &len, &cap, *p, 1) != 0) goto oom_word;
                        p++;
                    }
                    if (*p != '\'') {
                        snprintf(err, errn, "unterminated quote");
                        free(text);
                        free(quoted);
                        lb_toklist_free(out);
                        return -1;
                    }
                    p++;
                    continue;
                }
                if (*p == '"') {
                    p++;
                    while (*p && *p != '"') {
                        int cs;
                        if (*p == '\\' && p[1] == '\n') {
                            p += 2;
                            continue;
                        }
                        if (*p == '\\' && (p[1] == '"' || p[1] == '\\' || p[1] == '$' || p[1] == '`' || p[1] == '\n')) {
                            p++;
                            if (word_add(&text, &quoted, &len, &cap, *p, 1) != 0) goto oom_word;
                            p++;
                            continue;
                        }
                        cs = copy_subst(&p, &text, &quoted, &len, &cap, 2);
                        if (cs < 0) goto oom_word;
                        if (cs > 0) continue;
                        if (word_add(&text, &quoted, &len, &cap, *p, 2) != 0) goto oom_word;
                        p++;
                    }
                    if (*p != '"') {
                        snprintf(err, errn, "unterminated quote");
                        free(text);
                        free(quoted);
                        lb_toklist_free(out);
                        return -1;
                    }
                    p++;
                    continue;
                }
                if (*p == '\\' && p[1] == '\n') {
                    p += 2;
                    continue;
                }
                if (*p == '\\' && p[1] == '\r' && p[2] == '\n') {
                    p += 3;
                    continue;
                }
                if (*p == '\\' && p[1]) {
                    p++;
                    if (word_add(&text, &quoted, &len, &cap, *p, 1) != 0) goto oom_word;
                    p++;
                    continue;
                }
                {
                    int cs = copy_subst(&p, &text, &quoted, &len, &cap, 0);
                    if (cs < 0) goto oom_word;
                    if (cs > 0) continue;
                }
                if (word_add(&text, &quoted, &len, &cap, *p, 0) != 0) goto oom_word;
                p++;
            }
            if (!text) {
                text = calloc(1, 1);
                quoted = calloc(1, 1);
                if (!text || !quoted) goto oom_word;
            }
            if (unclosed_subst(text, quoted)) {
                snprintf(err, errn, "syntax error: unclosed expansion");
                free(text);
                free(quoted);
                lb_toklist_free(out);
                return -1;
            }
            if (push_tok(out, TOK_WORD, text, quoted) != 0) {
                free(text);
                free(quoted);
                goto oom;
            }
            if (strcmp(text, "[[") == 0) in_dbr = 1;
            else if (strcmp(text, "]]") == 0) in_dbr = 0;
            if (npend && pending[npend - 1] == out->n - 1) {
                /* pending stored the index the delimiter word would occupy */
            }
            continue;
oom_word:
            free(text);
            free(quoted);
            goto oom;
        }
    }
    if (npend) {
        int pi;
        for (pi = 0; pi < npend; pi++) {
            int ti = pending[pi];
            const char *delim;
            int strip;
            char *body;
            size_t bl = 0;
            if (ti < 0 || ti >= out->n) continue;
            delim = out->toks[ti].text ? out->toks[ti].text : "";
            strip = ti > 0 && out->toks[ti - 1].kind == TOK_HDOC_STRIP;
            body = calloc(1, 1);
            if (!body) goto oom;
            while (*p) {
                const char *start = p;
                size_t n, cn;
                const char *cmp;
                char *nb;
                while (*p && *p != '\n') p++;
                n = (size_t)(p - start);
                if (n && start[n - 1] == '\r') n--;
                cmp = start;
                cn = n;
                if (strip) {
                    while (cn && *cmp == '\t') {
                        cmp++;
                        cn--;
                    }
                }
                if (cn == strlen(delim) && memcmp(cmp, delim, cn) == 0) {
                    if (*p == '\n') p++;
                    break;
                }
                nb = realloc(body, bl + n + 2);
                if (!nb) {
                    free(body);
                    goto oom;
                }
                body = nb;
                memcpy(body + bl, start, n);
                bl += n;
                body[bl++] = '\n';
                body[bl] = 0;
                if (*p == '\n') p++;
            }
            out->toks[ti].extra = body;
        }
    }
    if (push_tok(out, TOK_END, NULL, NULL) != 0) goto oom;
    (void)read_hdoc_body;
    return 0;
oom:
    snprintf(err, errn, "out of memory");
    lb_toklist_free(out);
    return -1;
}

void lb_toklist_free(lb_toklist_t *list) {
    int i;
    if (!list) return;
    for (i = 0; i < list->n; i++) {
        free(list->toks[i].text);
        free(list->toks[i].quoted);
        free(list->toks[i].extra);
    }
    free(list->toks);
    list->toks = NULL;
    list->n = 0;
    list->cap = 0;
}
