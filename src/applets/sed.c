#include "internal.h"
#include "textio.h"

#include "regex.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int quiet;
    int addr; /* 0 means no address, -1 means last line, -2 means regex */
    int addr2;
    int has_addr2;
    regex_t are;
    int has_are;
    regex_t are2;
    int has_are2;
    char cmd;
    regex_t re;
    int has_re;
    char *repl;
    int global;
    int nth;
    int print_sub;
    int changed;
    char *text;
    char yfrom[256];
    char yto[256];
    int in_range;
    int bad;
} sed_state_t;

static int sed_ensure(char **result, size_t *len, size_t *cap, size_t need) {
    if (*len + need + 1 <= *cap) return 0;
    {
        size_t nc = *cap ? *cap : 64;
        char *nr;
        while (nc < *len + need + 1) nc *= 2;
        nr = realloc(*result, nc);
        if (!nr) return -1;
        *result = nr;
        *cap = nc;
    }
    return 0;
}

/* Reject absurd regexec offsets (fuzz / TRE edge cases) before memcpy. */
static int sed_match_ok(size_t plen, const regmatch_t *m, size_t nmatch) {
    size_t i;
    if (m[0].rm_so < 0 || m[0].rm_eo < m[0].rm_so) return 0;
    if ((size_t)m[0].rm_so > plen || (size_t)m[0].rm_eo > plen) return 0;
    for (i = 1; i < nmatch; i++) {
        if (m[i].rm_so < 0) continue;
        if (m[i].rm_eo < m[i].rm_so) return 0;
        if ((size_t)m[i].rm_so > plen || (size_t)m[i].rm_eo > plen) return 0;
    }
    return 1;
}

static int sed_replace(const char *line, sed_state_t *st, char **out) {
    char *result = malloc(64);
    size_t len = 0, cap = 64;
    const char *p = line;
    int any = 0;
    int seen = 0;
    int want = st->nth > 0 ? st->nth : 1;
    st->changed = 0;
    if (!result) return -1;
    result[0] = 0;
    while (*p) {
        regmatch_t m[10];
        size_t i;
        size_t plen;
        int do_rep;
        memset(m, 0xff, sizeof(m)); /* rm_so=-1 when unused */
        if (regexec(&st->re, p, 10, m, p == line ? 0 : REG_NOTBOL) != 0) break;
        plen = strlen(p);
        if (!sed_match_ok(plen, m, 10)) break;
        {
            size_t add = (size_t)m[0].rm_so;
            if (sed_ensure(&result, &len, &cap, add) != 0) {
                free(result);
                return -1;
            }
            memcpy(result + len, p, add);
            len += add;
        }
        seen++;
        do_rep = st->global ? (st->nth <= 1 || seen >= st->nth) : (seen == want);
        if (!do_rep) {
            size_t ml = (size_t)(m[0].rm_eo - m[0].rm_so);
            if (sed_ensure(&result, &len, &cap, ml + 1) != 0) {
                free(result);
                return -1;
            }
            memcpy(result + len, p + m[0].rm_so, ml);
            len += ml;
            if (m[0].rm_eo == m[0].rm_so) {
                if (p[m[0].rm_eo] == 0) {
                    p += m[0].rm_eo;
                    break;
                }
                result[len++] = p[m[0].rm_eo];
                p += m[0].rm_eo + 1;
            } else {
                p += m[0].rm_eo;
            }
            continue;
        }
        st->changed = 1;
        for (i = 0; st->repl[i]; i++) {
            if (st->repl[i] == '\\' && st->repl[i + 1]) {
                char c = st->repl[++i];
                if (c >= '1' && c <= '9') {
                    int g = c - '0';
                    if (m[g].rm_so >= 0 && m[g].rm_eo >= m[g].rm_so) {
                        size_t ml = (size_t)(m[g].rm_eo - m[g].rm_so);
                        if (sed_ensure(&result, &len, &cap, ml) != 0) {
                            free(result);
                            return -1;
                        }
                        memcpy(result + len, p + m[g].rm_so, ml);
                        len += ml;
                    }
                } else if (c == '&' || c == '\\') {
                    if (sed_ensure(&result, &len, &cap, 1) != 0) {
                        free(result);
                        return -1;
                    }
                    result[len++] = c;
                } else {
                    if (sed_ensure(&result, &len, &cap, 1) != 0) {
                        free(result);
                        return -1;
                    }
                    result[len++] = c;
                }
            } else if (st->repl[i] == '&') {
                size_t ml = (size_t)(m[0].rm_eo - m[0].rm_so);
                if (sed_ensure(&result, &len, &cap, ml) != 0) {
                    free(result);
                    return -1;
                }
                memcpy(result + len, p + m[0].rm_so, ml);
                len += ml;
            } else {
                if (sed_ensure(&result, &len, &cap, 1) != 0) {
                    free(result);
                    return -1;
                }
                result[len++] = st->repl[i];
            }
        }
        any = 1;
        if (m[0].rm_eo == m[0].rm_so) {
            if (p[m[0].rm_eo] == 0) {
                p += m[0].rm_eo;
                break;
            }
            if (sed_ensure(&result, &len, &cap, 1) != 0) {
                free(result);
                return -1;
            }
            result[len++] = p[m[0].rm_eo];
            p += m[0].rm_eo + 1;
        } else {
            p += m[0].rm_eo;
        }
        if (!st->global && st->nth <= 1) break;
        if (!st->global && seen >= want) break;
    }
    {
        size_t rest = strlen(p);
        if (sed_ensure(&result, &len, &cap, rest) != 0) {
            free(result);
            return -1;
        }
        memcpy(result + len, p, rest + 1);
        len += rest;
    }
    (void)any;
    *out = result;
    return 0;
}

static int sed_line(lb_ctx_t *ctx, const char *line, int lineno, void *ud) {
    sed_state_t *st = ud;
    int selected = st->addr == 0 || st->addr == lineno;
    int deleted = 0;
    char *work = NULL;
    const char *print = line;
    if (selected && st->cmd == 'd') deleted = 1;
    if (selected && st->cmd == 's') {
        if (sed_replace(line, st, &work) != 0) return 1;
        print = work;
    }
    if (selected && st->cmd == 'p') {
        lb_puts_fd(ctx->fd_out, line);
        lb_puts_fd(ctx->fd_out, "\n");
    }
    if (!st->quiet && !deleted) {
        lb_puts_fd(ctx->fd_out, print);
        lb_puts_fd(ctx->fd_out, "\n");
    }
    free(work);
    return 0;
}

static int sed_extended;

static int sed_parse_addr(const char **pp, sed_state_t *st, int second) {
    const char *p = *pp;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '$') {
        if (second) st->addr2 = -1;
        else st->addr = -1;
        *pp = p + 1;
        return 0;
    }
    if (*p >= '0' && *p <= '9') {
        int v = atoi(p);
        while (*p >= '0' && *p <= '9') p++;
        if (second) st->addr2 = v;
        else st->addr = v;
        *pp = p;
        return 0;
    }
    if (*p == '/') {
        char pat[256];
        size_t n = 0;
        regex_t *dst;
        p++;
        while (*p && *p != '/' && n + 1 < sizeof(pat)) pat[n++] = *p++;
        if (*p != '/') return -1;
        p++;
        pat[n] = 0;
        dst = second ? &st->are2 : &st->are;
        if (regcomp(dst, pat, sed_extended ? REG_EXTENDED : 0) != 0) return -1;
        if (second) {
            st->has_are2 = 1;
            st->addr2 = -2;
        } else {
            st->has_are = 1;
            st->addr = -2;
        }
        *pp = p;
        return 0;
    }
    return 1;
}

static const char *parse_sed(const char *script, sed_state_t *st) {
    const char *p = script;
    memset(st, 0, sizeof(*st));
    while (*p == ' ' || *p == '\t') p++;
    if (sed_parse_addr(&p, st, 0) < 0) return NULL;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == ',') {
        p++;
        st->has_addr2 = 1;
        if (sed_parse_addr(&p, st, 1) != 0) return NULL;
    }
    while (*p == ' ' || *p == '\t') p++;
    st->cmd = *p;
    if (!st->cmd) return NULL;
    p++;
    if (st->cmd == 'd' || st->cmd == 'p' || st->cmd == 'q' || st->cmd == '=' || st->cmd == 'N' ||
        st->cmd == 'P' || st->cmd == 'D') {
        while (*p == ' ' || *p == '\t') p++;
        return p;
    }
    if (st->cmd == 'a' || st->cmd == 'i' || st->cmd == 'c') {
        if (*p == '\\') p++;
        while (*p == ' ' || *p == '\t') p++;
        st->text = malloc(strlen(p) + 1);
        if (!st->text) return NULL;
        strcpy(st->text, p);
        return p + strlen(p);
    }
    if (st->cmd == 'y') {
        char delim;
        size_t nf = 0, nt = 0;
        if (!*p) return NULL;
        delim = *p++;
        while (*p && *p != delim && nf + 1 < sizeof(st->yfrom)) st->yfrom[nf++] = *p++;
        if (*p != delim) return NULL;
        p++;
        while (*p && *p != delim && nt + 1 < sizeof(st->yto)) st->yto[nt++] = *p++;
        if (*p != delim) return NULL;
        p++;
        st->yfrom[nf] = 0;
        st->yto[nt] = 0;
        return p;
    }
    if (st->cmd != 's' || !*p) return NULL;
    {
        char delim = *p;
        const char *a = p + 1;
        const char *b = strchr(a, delim);
        const char *c;
        char *pat;
        size_t plen, rlen;
        if (!b) return NULL;
        c = strchr(b + 1, delim);
        if (!c) return NULL;
        plen = (size_t)(b - a);
        rlen = (size_t)(c - (b + 1));
        pat = malloc(plen + 1);
        st->repl = malloc(rlen + 1);
        if (!pat || !st->repl) {
            free(pat);
            return NULL;
        }
        memcpy(pat, a, plen);
        pat[plen] = 0;
        memcpy(st->repl, b + 1, rlen);
        st->repl[rlen] = 0;
        p = c + 1;
        while (*p && *p != ';' && *p != '\n') {
            if (*p == 'g') st->global = 1;
            else if (*p == 'p') st->print_sub = 1;
            else if (*p >= '0' && *p <= '9') {
                st->nth = atoi(p);
                while (p[1] >= '0' && p[1] <= '9') p++;
            }
            p++;
        }
        if (regcomp(&st->re, pat, sed_extended ? REG_EXTENDED : 0) != 0) {
            free(pat);
            return NULL;
        }
        st->has_re = 1;
        free(pat);
        return p;
    }
}

typedef struct {
    sed_state_t cmds[32];
    int n;
    int quiet;
    int quit;
    char **lines;
    int nlines;
    int caplines;
} sed_prog_t;

static int sed_addr_hit(sed_state_t *st, const char *line, int lineno, int last, int second) {
    int addr = second ? st->addr2 : st->addr;
    int has = second ? st->has_are2 : st->has_are;
    regex_t *re = second ? &st->are2 : &st->are;
    if (addr == 0 && !second) return 1;
    if (addr == -1) return last;
    if (addr == -2 && has) return regexec(re, line, 0, NULL, 0) == 0;
    return addr == lineno;
}

static int sed_selected(sed_state_t *st, const char *line, int lineno, int last) {
    if (!st->has_addr2) {
        if (st->addr == 0) return 1;
        return sed_addr_hit(st, line, lineno, last, 0);
    }
    if (!st->in_range) {
        if (!sed_addr_hit(st, line, lineno, last, 0)) return 0;
        st->in_range = 1;
    }
    if (sed_addr_hit(st, line, lineno, last, 1)) st->in_range = 0;
    return 1;
}

/* Returns: 0 ok, 1 error, 2 deleted (suppress auto-print), 3 D-restart with remaining pattern space. */
static int sed_apply(lb_ctx_t *ctx, sed_prog_t *prog, char **pspace, int *lineno, int *line_idx, int last) {
    char *cur = *pspace;
    int i;
    int deleted = 0;
    int replaced = 0;
    for (i = 0; i < prog->n; i++) {
        sed_state_t *st = &prog->cmds[i];
        int selected;
        if (prog->quit) break;
        selected = sed_selected(st, cur, *lineno, last);
        if (!selected) continue;
        if (st->cmd == 'd') {
            deleted = 1;
            break;
        }
        if (st->cmd == 'N') {
            if (*line_idx + 1 < prog->nlines) {
                char *next = prog->lines[++(*line_idx)];
                size_t nl = strlen(cur), nn = strlen(next);
                char *joined = malloc(nl + nn + 2);
                if (!joined) return 1;
                memcpy(joined, cur, nl);
                joined[nl] = '\n';
                memcpy(joined + nl + 1, next, nn + 1);
                free(cur);
                cur = joined;
                *pspace = cur;
                (*lineno)++;
            } else {
                deleted = 1;
                prog->quit = 1;
                break;
            }
            continue;
        }
        if (st->cmd == 'P') {
            const char *nl = strchr(cur, '\n');
            if (nl) lb_write_all(ctx->fd_out, cur, (size_t)(nl - cur));
            else lb_puts_fd(ctx->fd_out, cur);
            lb_puts_fd(ctx->fd_out, "\n");
            continue;
        }
        if (st->cmd == 'D') {
            char *nl = strchr(cur, '\n');
            if (nl) {
                char *rest = malloc(strlen(nl + 1) + 1);
                if (!rest) return 1;
                strcpy(rest, nl + 1);
                free(cur);
                *pspace = rest;
                return 3;
            }
            deleted = 1;
            break;
        }
        if (st->cmd == 'q') {
            if (!prog->quiet && !deleted) {
                lb_puts_fd(ctx->fd_out, cur);
                lb_puts_fd(ctx->fd_out, "\n");
            }
            prog->quit = 1;
            return 0;
        }
        if (st->cmd == '=') {
            char num[32];
            snprintf(num, sizeof(num), "%d\n", *lineno);
            lb_puts_fd(ctx->fd_out, num);
        }
        if (st->cmd == 'i') {
            lb_puts_fd(ctx->fd_out, st->text ? st->text : "");
            lb_puts_fd(ctx->fd_out, "\n");
        }
        if (st->cmd == 'c') {
            lb_puts_fd(ctx->fd_out, st->text ? st->text : "");
            lb_puts_fd(ctx->fd_out, "\n");
            deleted = 1;
            replaced = 1;
            break;
        }
        if (st->cmd == 'y') {
            size_t k, j;
            for (k = 0; cur[k]; k++) {
                for (j = 0; st->yfrom[j]; j++) {
                    if (cur[k] == st->yfrom[j]) {
                        if (st->yto[j]) cur[k] = st->yto[j];
                        break;
                    }
                }
            }
        }
        if (st->cmd == 's') {
            char *work = NULL;
            if (sed_replace(cur, st, &work) != 0) return 1;
            free(cur);
            cur = work;
            *pspace = cur;
            if (st->print_sub && st->changed) {
                lb_puts_fd(ctx->fd_out, cur);
                lb_puts_fd(ctx->fd_out, "\n");
            }
        }
        if (st->cmd == 'p') {
            lb_puts_fd(ctx->fd_out, cur);
            lb_puts_fd(ctx->fd_out, "\n");
        }
        if (st->cmd == 'a') {
            if (!prog->quiet) {
                lb_puts_fd(ctx->fd_out, cur);
                lb_puts_fd(ctx->fd_out, "\n");
            }
            lb_puts_fd(ctx->fd_out, st->text ? st->text : "");
            lb_puts_fd(ctx->fd_out, "\n");
            deleted = 1;
            replaced = 1;
        }
    }
    if (!prog->quiet && !deleted) {
        lb_puts_fd(ctx->fd_out, cur);
        lb_puts_fd(ctx->fd_out, "\n");
    }
    (void)replaced;
    (void)sed_line;
    return deleted ? 2 : 0;
}

static int sed_prog_line(lb_ctx_t *ctx, const char *line, int lineno, void *ud) {
    sed_prog_t *prog = ud;
    char *copy;
    (void)ctx;
    (void)lineno;
    if (prog->nlines == prog->caplines) {
        int nc = prog->caplines ? prog->caplines * 2 : 32;
        char **nl = realloc(prog->lines, (size_t)nc * sizeof(char *));
        if (!nl) return 1;
        prog->lines = nl;
        prog->caplines = nc;
    }
    copy = malloc(strlen(line) + 1);
    if (!copy) return 1;
    strcpy(copy, line);
    prog->lines[prog->nlines++] = copy;
    return 0;
}

static int sed_flush(lb_ctx_t *ctx, sed_prog_t *prog) {
    int i = 0, rc = 0;
    while (i < prog->nlines && !prog->quit) {
        char *ps = malloc(strlen(prog->lines[i]) + 1);
        int lineno = i + 1;
        int last;
        int ar;
        if (!ps) {
            rc = 1;
            break;
        }
        strcpy(ps, prog->lines[i]);
        for (;;) {
            last = (i + 1 >= prog->nlines);
            ar = sed_apply(ctx, prog, &ps, &lineno, &i, last);
            if (ar == 3) continue; /* D: restart cycle with remaining pattern space */
            if (ar == 1) rc = 1;
            break;
        }
        free(ps);
        i++;
    }
    for (i = 0; i < prog->nlines; i++) free(prog->lines[i]);
    prog->nlines = 0;
    return rc;
}

static int sed_add(sed_prog_t *prog, const char *script) {
    const char *p = script;
    while (p && *p) {
        const char *next;
        while (*p == ';' || *p == '\n' || *p == ' ') p++;
        if (!*p) break;
        if (prog->n >= 32) return -1;
        next = parse_sed(p, &prog->cmds[prog->n]);
        if (!next) return -1;
        prog->n++;
        p = next;
    }
    return 0;
}

static char *sed_read_file(const char *path, size_t *outn) {
    int fd = lb_open(path, LB_O_RDONLY, 0);
    size_t cap = 1024, n = 0;
    char *buf;
    if (fd < 0) return NULL;
    buf = malloc(cap);
    if (!buf) {
        lb_close(fd);
        return NULL;
    }
    for (;;) {
        int r;
        if (n + 512 + 1 > cap) {
            char *nb;
            cap *= 2;
            nb = realloc(buf, cap);
            if (!nb) {
                free(buf);
                lb_close(fd);
                return NULL;
            }
            buf = nb;
        }
        r = lb_read(fd, buf + n, 512);
        if (r < 0) {
            free(buf);
            lb_close(fd);
            return NULL;
        }
        if (r == 0) break;
        n += (size_t)r;
    }
    buf[n] = 0;
    lb_close(fd);
    if (outn) *outn = n;
    return buf;
}

int lb_applet_sed(lb_ctx_t *ctx, int argc, char **argv) {
    lb_getopt_t g;
    int opt, rc = 0, inplace = 0, i;
    sed_prog_t prog;
    const char *scripts[16];
    int ns = 0;
    const char *script_file = NULL;
    const char *backup_suffix = NULL;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0) {
            lb_puts_fd(ctx->fd_out,
                       "Usage: sed [-n] [-E|-r] [-i[SUFFIX]] [-e script] [-f file] [script] [file...]\n");
            return 0;
        }
        if (strcmp(argv[i], "--regexp-extended") == 0) argv[i] = "-E";
    }
    lb_getopt_init(&g, argc, argv, "ne:f:irE");
    memset(&prog, 0, sizeof(prog));
    sed_extended = 0;
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'n') prog.quiet = 1;
        else if (opt == 'e' && ns < 16) scripts[ns++] = g.optarg;
        else if (opt == 'f') script_file = g.optarg;
        else if (opt == 'i') {
            inplace = 1;
            /* -iSUFFIX keeps the suffix in the same argv word */
            if (g.optpos > 0 && g.argv[g.optind] && g.argv[g.optind][g.optpos]) {
                backup_suffix = g.argv[g.optind] + g.optpos;
                g.optind++;
                g.optpos = 0;
            }
        } else if (opt == 'r' || opt == 'E') sed_extended = 1;
        else {
            lb_puts_fd(ctx->fd_err, "sed: invalid option\n");
            return 1;
        }
    }
    if (script_file) {
        char path[LB_PATH_MAX];
        char *text;
        char *p;
        if (lb_path_resolve(ctx, script_file, path, sizeof(path)) != 0) return 1;
        text = sed_read_file(path, NULL);
        if (!text) {
            lb_puts_fd(ctx->fd_err, "sed: cannot read script\n");
            return 1;
        }
        p = text;
        while (*p) {
            char *nl = strchr(p, '\n');
            if (nl) *nl = 0;
            if (*p && sed_add(&prog, p) != 0) {
                free(text);
                lb_puts_fd(ctx->fd_err, "sed: invalid script\n");
                return 1;
            }
            if (!nl) break;
            p = nl + 1;
        }
        free(text);
    }
    for (i = 0; i < ns; i++) {
        if (sed_add(&prog, scripts[i]) != 0) {
            lb_puts_fd(ctx->fd_err, "sed: invalid script\n");
            return 1;
        }
    }
    if (prog.n == 0) {
        if (g.optind >= argc) {
            lb_puts_fd(ctx->fd_err, "sed: missing script\n");
            return 1;
        }
        if (sed_add(&prog, argv[g.optind++]) != 0) {
            lb_puts_fd(ctx->fd_err, "sed: invalid script\n");
            return 1;
        }
    }
    if (!inplace) {
        rc = lb_foreach_input(ctx, argc, argv, g.optind, sed_prog_line, &prog, NULL);
        if (sed_flush(ctx, &prog) != 0) rc = 1;
    } else {
        for (i = g.optind; i < argc; i++) {
            char path[LB_PATH_MAX];
            char tmp[LB_PATH_MAX];
            int fd, out;
            int saved = ctx->fd_out;
            if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) {
                rc = 1;
                continue;
            }
            fd = lb_open(path, LB_O_RDONLY, 0);
            if (fd < 0) {
                rc = 1;
                continue;
            }
            snprintf(tmp, sizeof(tmp), "%.*s.sedtmp", (int)(sizeof(tmp) - 8), path);
            out = lb_open(tmp, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0644);
            if (out < 0) {
                lb_close(fd);
                rc = 1;
                continue;
            }
            ctx->fd_out = out;
            if (lb_read_lines(fd, sed_prog_line, ctx, &prog) != 0) rc = 1;
            if (sed_flush(ctx, &prog) != 0) rc = 1;
            ctx->fd_out = saved;
            lb_close(fd);
            lb_close(out);
            if (backup_suffix && backup_suffix[0]) {
                char bak[LB_PATH_MAX];
                if (snprintf(bak, sizeof(bak), "%s%s", path, backup_suffix) >= (int)sizeof(bak) ||
                    lb_rename(path, bak) != 0) {
                    lb_unlink(tmp);
                    rc = 1;
                    continue;
                }
            } else {
                lb_unlink(path);
            }
            if (lb_rename(tmp, path) != 0) rc = 1;
        }
        if (g.optind >= argc) rc = lb_foreach_input(ctx, argc, argv, g.optind, sed_prog_line, &prog, NULL);
    }
    for (i = 0; i < prog.n; i++) {
        if (prog.cmds[i].has_re) regfree(&prog.cmds[i].re);
        if (prog.cmds[i].has_are) regfree(&prog.cmds[i].are);
        if (prog.cmds[i].has_are2) regfree(&prog.cmds[i].are2);
        free(prog.cmds[i].repl);
        free(prog.cmds[i].text);
    }
    free(prog.lines);
    return rc;
}
