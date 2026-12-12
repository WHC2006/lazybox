#include "internal.h"

#include "regex.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int lb_applet_echo(lb_ctx_t *ctx, int argc, char **argv) {
    int i = 1;
    int nl = 1;
    int escapes = 0;
    while (i < argc && argv[i][0] == '-' && argv[i][1] && argv[i][2] == 0) {
        if (strcmp(argv[i], "-n") == 0) nl = 0;
        else if (strcmp(argv[i], "-e") == 0) escapes = 1;
        else break;
        i++;
    }
    for (; i < argc; i++) {
        const char *p = argv[i];
        if (!escapes) {
            if (lb_puts_fd(ctx->fd_out, p) != 0) return 1;
        } else {
            while (*p) {
                const char *start;
                if (*p == '\\' && p[1]) {
                    char c = p[1];
                    if (c == 'n') c = '\n';
                    else if (c == 't') c = '\t';
                    else if (c == '\\') c = '\\';
                    if (lb_write_all(ctx->fd_out, &c, 1) != 0) return 1;
                    p += 2;
                    continue;
                }
                start = p;
                while (*p && !(*p == '\\' && p[1])) p++;
                if (lb_write_all(ctx->fd_out, start, (size_t)(p - start)) != 0) return 1;
            }
        }
        if (i + 1 < argc && lb_puts_fd(ctx->fd_out, " ") != 0) return 1;
    }
    if (nl && lb_puts_fd(ctx->fd_out, "\n") != 0) return 1;
    return 0;
}

static int copy_fd(lb_ctx_t *ctx, int in) {
    char buf[32768];
    for (;;) {
        int r = lb_read(in, buf, sizeof(buf));
        if (r < 0) return 1;
        if (r == 0) return 0;
        if (lb_write_all(ctx->fd_out, buf, (size_t)r) != 0) return 1;
    }
}

static int cat_number, cat_show_ends, cat_show_tabs, cat_show_nonprint, cat_squeeze;
static int cat_prev_blank;

static int cat_emit(lb_ctx_t *ctx, unsigned char c, int at_eol) {
    char tmp[8];
    if (cat_show_tabs && c == '\t') return lb_puts_fd(ctx->fd_out, "^I");
    if (c == '\n') {
        if (cat_show_ends && lb_puts_fd(ctx->fd_out, "$") != 0) return 1;
        return lb_write_all(ctx->fd_out, "\n", 1);
    }
    if (cat_show_nonprint && c != '\t') {
        if (c < 32) {
            tmp[0] = '^';
            tmp[1] = (char)(c + 64);
            tmp[2] = 0;
            return lb_puts_fd(ctx->fd_out, tmp);
        }
        if (c == 127) return lb_puts_fd(ctx->fd_out, "^?");
        if (c > 127) {
            snprintf(tmp, sizeof(tmp), "M-");
            if (lb_puts_fd(ctx->fd_out, tmp) != 0) return 1;
            c = (unsigned char)(c - 128);
            if (c < 32) {
                tmp[0] = '^';
                tmp[1] = (char)(c + 64);
                tmp[2] = 0;
                return lb_puts_fd(ctx->fd_out, tmp);
            }
        }
    }
    (void)at_eol;
    return lb_write_all(ctx->fd_out, &c, 1) == 0 ? 0 : 1;
}

static int cat_copy(lb_ctx_t *ctx, int in) {
    char buf[4096];
    int at_line = 1;
    int line = 1;
    int blank_run = 0;
    if (!cat_number && !cat_show_ends && !cat_show_tabs && !cat_show_nonprint && !cat_squeeze)
        return copy_fd(ctx, in);
    for (;;) {
        int r = lb_read(in, buf, sizeof(buf));
        int i;
        if (r < 0) return 1;
        if (r == 0) return 0;
        for (i = 0; i < r; i++) {
            unsigned char c = (unsigned char)buf[i];
            if (cat_squeeze && c == '\n' && at_line) {
                blank_run++;
                if (blank_run > 1) continue;
            } else if (c != '\n') {
                blank_run = 0;
            } else {
                blank_run = 0;
            }
            if (cat_number && at_line) {
                char prefix[32];
                snprintf(prefix, sizeof(prefix), "%6d\t", line++);
                if (lb_puts_fd(ctx->fd_out, prefix) != 0) return 1;
            }
            if (cat_emit(ctx, c, c == '\n') != 0) return 1;
            at_line = c == '\n';
        }
    }
}

int lb_applet_cat(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0, start = 1;
    cat_number = cat_show_ends = cat_show_tabs = cat_show_nonprint = cat_squeeze = 0;
    cat_prev_blank = 0;
    while (start < argc && argv[start][0] == '-' && argv[start][1]) {
        const char *o;
        if (strcmp(argv[start], "--") == 0) {
            start++;
            break;
        }
        for (o = argv[start] + 1; *o; o++) {
            if (*o == 'n') cat_number = 1;
            else if (*o == 'E') cat_show_ends = 1;
            else if (*o == 'T') cat_show_tabs = 1;
            else if (*o == 'v') cat_show_nonprint = 1;
            else if (*o == 's') cat_squeeze = 1;
            else if (*o == 'A') {
                cat_show_ends = 1;
                cat_show_tabs = 1;
                cat_show_nonprint = 1;
            } else if (*o == 'e') {
                cat_show_ends = 1;
                cat_show_nonprint = 1;
            } else if (*o == 't') {
                cat_show_tabs = 1;
                cat_show_nonprint = 1;
            } else {
                lb_puts_fd(ctx->fd_err, "cat: invalid option\n");
                return 1;
            }
        }
        start++;
    }
    if (start >= argc) return cat_copy(ctx, ctx->fd_in);
    for (i = start; i < argc; i++) {
        char path[LB_PATH_MAX];
        int fd;
        if (strcmp(argv[i], "-") == 0) {
            if (cat_copy(ctx, ctx->fd_in) != 0) rc = 1;
            continue;
        }
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) {
            rc = 1;
            continue;
        }
        fd = lb_open(path, LB_O_RDONLY, 0);
        if (fd < 0) {
            char line[LB_PATH_MAX + 64];
            snprintf(line, sizeof(line), "cat: %s: %s\n", argv[i], lb_last_error());
            lb_puts_fd(ctx->fd_err, line);
            rc = 1;
            continue;
        }
        if (cat_copy(ctx, fd) != 0) rc = 1;
        lb_close(fd);
    }
    return rc;
}

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} buf_t;

static int buf_add(buf_t *b, const char *s, size_t n) {
    if (b->len + n + 1 > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 256;
        char *nd;
        while (nc < b->len + n + 1) nc *= 2;
        nd = realloc(b->data, nc);
        if (!nd) return -1;
        b->data = nd;
        b->cap = nc;
    }
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = 0;
    return 0;
}

typedef struct {
    regex_t *re;
    const char *fixed;
    int icase;
    int inv;
    int number;
    int quiet;
    int count_only;
    int list_only;
    int hits;
    int only;
    int word;
    int whole;
    int force_name;
    int hide_name;
    int silent;
    int max_count;
    int printed;
    int before;
    int after;
    int byte_off;
    int as_text;
    int nul;
} grep_opt_t;

static int grep_hit(grep_opt_t *g, const char *line);

static int grep_context_stream(lb_ctx_t *ctx, int fd, grep_opt_t *g, int inv, int number,
                               const char *label, int show_name, int *matched) {
    char *data = NULL;
    size_t n = 0, cap = 0;
    char buf[4096];
    char **lines = NULL;
    size_t *offs = NULL;
    int nl = 0, capl = 0, i, last_printed = -1;
    char sep = g->nul ? '\0' : '\n';
    for (;;) {
        int r = lb_read(fd, buf, sizeof(buf));
        if (r < 0) {
            free(data);
            return 2;
        }
        if (r == 0) break;
        if (n + (size_t)r + 1 > cap) {
            cap = cap ? cap * 2 : 4096;
            while (cap < n + (size_t)r + 1) cap *= 2;
            data = realloc(data, cap);
        }
        memcpy(data + n, buf, (size_t)r);
        n += (size_t)r;
    }
    if (data) data[n] = 0;
    {
        size_t start = 0, p;
        for (p = 0; p <= n; p++) {
            if (p == n || (data && data[p] == sep)) {
                if (p == n && start == n) break;
                if (nl == capl) {
                    int nc = capl ? capl * 2 : 16;
                    lines = realloc(lines, (size_t)nc * sizeof(char *));
                    offs = realloc(offs, (size_t)nc * sizeof(size_t));
                    capl = nc;
                }
                lines[nl] = malloc(p - start + 1);
                memcpy(lines[nl], data ? data + start : "", p - start);
                lines[nl][p - start] = 0;
                if (!g->nul && p > start && lines[nl][p - start - 1] == '\r') lines[nl][p - start - 1] = 0;
                offs[nl] = start;
                nl++;
                start = p + 1;
                if (p == n) break;
            }
        }
    }
    g->hits = 0;
    for (i = 0; i < nl; i++) {
        int hit = grep_hit(g, lines[i]);
        int from, to, j;
        if (inv) hit = !hit;
        if (!hit) continue;
        *matched = 1;
        g->hits++;
        from = i - g->before;
        if (from < 0) from = 0;
        to = i + g->after;
        if (to >= nl) to = nl - 1;
        if (last_printed >= 0 && from > last_printed + 1) lb_puts_fd(ctx->fd_out, "--\n");
        if (from <= last_printed) from = last_printed + 1;
        for (j = from; j <= to; j++) {
            int is_match = j == i;
            if (g->quiet || g->count_only || g->list_only) continue;
            if (show_name) {
                lb_puts_fd(ctx->fd_out, label);
                lb_puts_fd(ctx->fd_out, is_match ? ":" : "-");
            }
            if (g->byte_off) {
                char prefix[32];
                snprintf(prefix, sizeof(prefix), "%zu%c", offs[j], is_match ? ':' : '-');
                lb_puts_fd(ctx->fd_out, prefix);
            }
            if (number) {
                char prefix[32];
                snprintf(prefix, sizeof(prefix), "%d%c", j + 1, is_match ? ':' : '-');
                lb_puts_fd(ctx->fd_out, prefix);
            }
            lb_puts_fd(ctx->fd_out, lines[j]);
            lb_puts_fd(ctx->fd_out, g->nul ? "" : "\n");
            if (g->nul) lb_write_all(ctx->fd_out, "\0", 1);
            last_printed = j;
        }
    }
    for (i = 0; i < nl; i++) free(lines[i]);
    free(lines);
    free(offs);
    free(data);
    (void)number;
    return 0;
}

static int grep_word_char(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
}

static int grep_bounds(const char *line, int so, int eo) {
    if (so > 0 && grep_word_char(line[so - 1])) return 0;
    if (line[eo] && grep_word_char(line[eo])) return 0;
    return 1;
}

static int grep_find(grep_opt_t *g, const char *line, int *so, int *eo) {
    if (g->fixed) {
        const char *p = line;
        size_t n = strlen(g->fixed);
        if (n == 0) {
            if (so) *so = 0;
            if (eo) *eo = 0;
            return 1;
        }
        for (; *p; p++) {
            size_t i = 0;
            while (i < n && p[i]) {
                char a = p[i], b = g->fixed[i];
                if (g->icase) {
                    if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
                    if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
                }
                if (a != b) break;
                i++;
            }
            if (i == n) {
                int s = (int)(p - line);
                int e = s + (int)n;
                if (g->whole && !(s == 0 && line[e] == 0)) continue;
                if (g->word && !grep_bounds(line, s, e)) continue;
                if (so) *so = s;
                if (eo) *eo = e;
                return 1;
            }
        }
        return 0;
    }
    {
        regmatch_t m;
        if (regexec(g->re, line, 1, &m, 0) != 0) return 0;
        if (g->whole && !(m.rm_so == 0 && line[m.rm_eo] == 0)) return 0;
        if (g->word && !grep_bounds(line, (int)m.rm_so, (int)m.rm_eo)) return 0;
        if (so) *so = (int)m.rm_so;
        if (eo) *eo = (int)m.rm_eo;
        return 1;
    }
}

static int grep_hit(grep_opt_t *g, const char *line) {
    return grep_find(g, line, NULL, NULL);
}

static int grep_stream(lb_ctx_t *ctx, int fd, grep_opt_t *g, int inv, int number,
                       const char *label, int show_name, int *matched) {
    buf_t acc = {0};
    char tmp[4096];
    int lineno = 0;
    g->hits = 0;
    g->printed = 0;
    for (;;) {
        int r = lb_read(fd, tmp, sizeof(tmp));
        char *nl;
        if (r < 0) {
            free(acc.data);
            return 2;
        }
        if (r > 0 && buf_add(&acc, tmp, (size_t)r) != 0) {
            free(acc.data);
            return 2;
        }
        while (acc.data && (nl = memchr(acc.data, '\n', acc.len)) != NULL) {
            size_t linelen = (size_t)(nl - acc.data);
            size_t rest;
            char *line = malloc(linelen + 1);
            int hit;
            if (!line) {
                free(acc.data);
                return 2;
            }
            memcpy(line, acc.data, linelen);
            line[linelen] = 0;
            if (linelen && line[linelen - 1] == '\r') line[linelen - 1] = 0;
            lineno++;
            hit = grep_hit(g, line);
            if (inv) hit = !hit;
            if (hit && g->max_count > 0 && g->printed >= g->max_count) hit = 0;
            if (hit) {
                char prefix[64];
                int so = 0, eo = 0;
                *matched = 1;
                g->hits++;
                g->printed++;
                if (!g->quiet && !g->count_only && !g->list_only) {
                    int show = show_name;
                    if (g->force_name) show = 1;
                    if (g->hide_name) show = 0;
                    if (show) {
                        lb_puts_fd(ctx->fd_out, label);
                        lb_puts_fd(ctx->fd_out, ":");
                    }
                    if (number) {
                        snprintf(prefix, sizeof(prefix), "%d:", lineno);
                        lb_puts_fd(ctx->fd_out, prefix);
                    }
                    if (g->only && !inv) {
                        const char *cur = line;
                        while (grep_find(g, cur, &so, &eo) && eo > so) {
                            lb_write_all(ctx->fd_out, cur + so, (size_t)(eo - so));
                            lb_puts_fd(ctx->fd_out, "\n");
                            cur += eo;
                            if (*cur == 0) break;
                        }
                    } else {
                        lb_puts_fd(ctx->fd_out, line);
                        lb_puts_fd(ctx->fd_out, "\n");
                    }
                }
            }
            free(line);
            rest = acc.len - linelen - 1;
            memmove(acc.data, nl + 1, rest);
            acc.len = rest;
            if (acc.data) acc.data[acc.len] = 0;
        }
        if (r == 0) break;
    }
    if (acc.len) {
        int hit;
        lineno++;
        hit = grep_hit(g, acc.data);
        if (inv) hit = !hit;
        if (hit && g->max_count > 0 && g->printed >= g->max_count) hit = 0;
        if (hit) {
            char prefix[64];
            int so = 0, eo = 0;
            *matched = 1;
            g->hits++;
            g->printed++;
            if (!g->quiet && !g->count_only && !g->list_only) {
                int show = show_name;
                if (g->force_name) show = 1;
                if (g->hide_name) show = 0;
                if (show) {
                    lb_puts_fd(ctx->fd_out, label);
                    lb_puts_fd(ctx->fd_out, ":");
                }
                if (number) {
                    snprintf(prefix, sizeof(prefix), "%d:", lineno);
                    lb_puts_fd(ctx->fd_out, prefix);
                }
                if (g->only && !inv) {
                    const char *cur = acc.data;
                    while (grep_find(g, cur, &so, &eo) && eo > so) {
                        lb_write_all(ctx->fd_out, cur + so, (size_t)(eo - so));
                        lb_puts_fd(ctx->fd_out, "\n");
                        cur += eo;
                        if (*cur == 0) break;
                    }
                } else {
                    lb_puts_fd(ctx->fd_out, acc.data);
                    lb_puts_fd(ctx->fd_out, "\n");
                }
            }
        }
    }
    free(acc.data);
    return 0;
}

static int grep_one_file(lb_ctx_t *ctx, grep_opt_t *go, int inv, int number, const char *shown,
                         const char *path, int show_name, int *matched, int many) {
    int fd = lb_open(path, LB_O_RDONLY, 0);
    int src;
    int before;
    if (fd < 0) {
        if (!go->silent) {
            char line[LB_PATH_MAX + 64];
            snprintf(line, sizeof(line), "grep: %s: %s\n", shown, lb_last_error());
            lb_puts_fd(ctx->fd_err, line);
        }
        return 2;
    }
    before = *matched;
    if (go->before || go->after || go->byte_off || go->nul)
        src = grep_context_stream(ctx, fd, go, inv, number, shown, show_name, matched);
    else
        src = grep_stream(ctx, fd, go, inv, number, shown, show_name, matched);
    lb_close(fd);
    if (src) return src;
    if (go->count_only && !go->quiet) {
        char line[LB_PATH_MAX + 32];
        if (many) snprintf(line, sizeof(line), "%s:%d\n", shown, go->hits);
        else snprintf(line, sizeof(line), "%d\n", go->hits);
        lb_puts_fd(ctx->fd_out, line);
    }
    if (go->list_only && !go->quiet && *matched && go->hits) {
        lb_puts_fd(ctx->fd_out, shown);
        lb_puts_fd(ctx->fd_out, "\n");
    }
    (void)before;
    return 0;
}

static int grep_tree(lb_ctx_t *ctx, grep_opt_t *go, int inv, int number, const char *shown,
                     const char *path, int *matched, int *rc) {
    lb_stat_t st;
    if (lb_stat(path, &st) != 0) {
        *rc = 2;
        return 0;
    }
    if (st.is_dir) {
        lb_dir_t *dir = lb_opendir(path);
        lb_dirent_t ent;
        if (!dir) {
            *rc = 2;
            return 0;
        }
        while (lb_readdir(dir, &ent) == 1) {
            char child[LB_PATH_MAX];
            char shown_child[LB_PATH_MAX];
            if (lb_path_join(path, ent.name, child, sizeof(child)) != 0) continue;
            snprintf(shown_child, sizeof(shown_child), "%s/%s", shown, ent.name);
            grep_tree(ctx, go, inv, number, shown_child, child, matched, rc);
            if (go->quiet && *matched) {
                lb_closedir(dir);
                return 0;
            }
        }
        lb_closedir(dir);
        return 0;
    }
    if (grep_one_file(ctx, go, inv, number, shown, path, 1, matched, 1) != 0) *rc = 2;
    return 0;
}

int lb_applet_grep(lb_ctx_t *ctx, int argc, char **argv) {
    lb_getopt_t g;
    int opt, icase = 0, inv = 0, number = 0, recursive = 0, extended = 0, fixed = 0;
    int matched = 0, rc, files, i;
    regex_t re;
    int flags = REG_NEWLINE;
    const char *pat = NULL;
    grep_opt_t go;
    if (argc > 0 && argv[0] && strcmp(argv[0], "egrep") == 0) extended = 1;
    if (argc > 0 && argv[0] && strcmp(argv[0], "fgrep") == 0) fixed = 1;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-P") == 0 || strcmp(argv[i], "--perl-regexp") == 0) {
            lb_puts_fd(ctx->fd_err, "grep: -P (PCRE) not supported\n");
            return 2;
        }
    }
    lb_getopt_init(&g, argc, argv, "invrEcFclqowxHhe:sm:A:B:C:baz");
    memset(&go, 0, sizeof(go));
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'i') icase = 1;
        else if (opt == 'n') number = 1;
        else if (opt == 'v') inv = 1;
        else if (opt == 'r') recursive = 1;
        else if (opt == 'E') extended = 1;
        else if (opt == 'F') fixed = 1;
        else if (opt == 'c') go.count_only = 1;
        else if (opt == 'l') go.list_only = 1;
        else if (opt == 'q') go.quiet = 1;
        else if (opt == 'o') go.only = 1;
        else if (opt == 'w') go.word = 1;
        else if (opt == 'x') go.whole = 1;
        else if (opt == 'H') go.force_name = 1;
        else if (opt == 'h') go.hide_name = 1;
        else if (opt == 'e') pat = g.optarg;
        else if (opt == 's') go.silent = 1;
        else if (opt == 'm') go.max_count = atoi(g.optarg);
        else if (opt == 'A') go.after = atoi(g.optarg);
        else if (opt == 'B') go.before = atoi(g.optarg);
        else if (opt == 'C') go.before = go.after = atoi(g.optarg);
        else if (opt == 'b') go.byte_off = 1;
        else if (opt == 'a') go.as_text = 1;
        else if (opt == 'z') go.nul = 1;
        else {
            lb_puts_fd(ctx->fd_err, "grep: invalid option\n");
            return 2;
        }
    }
    if (!pat) {
        if (g.optind >= argc) {
            lb_puts_fd(ctx->fd_err, "grep: missing pattern\n");
            return 2;
        }
        pat = argv[g.optind++];
    }
    go.icase = icase;
    go.inv = inv;
    go.number = number;
    go.re = &re;
    if (fixed) go.fixed = pat;
    else {
        if (icase) flags |= REG_ICASE;
        if (extended) flags |= REG_EXTENDED;
        if (regcomp(&re, pat, flags) != 0) {
            lb_puts_fd(ctx->fd_err, "grep: invalid pattern\n");
            return 2;
        }
    }
    files = argc - g.optind;
    if (files <= 0 && !recursive) {
        if (go.before || go.after || go.byte_off || go.nul)
            rc = grep_context_stream(ctx, ctx->fd_in, &go, inv, number, "", 0, &matched);
        else
            rc = grep_stream(ctx, ctx->fd_in, &go, inv, number, "", 0, &matched);
        if (!fixed) regfree(&re);
        if (rc) return rc;
        if (go.count_only && !go.quiet) {
            char line[32];
            snprintf(line, sizeof(line), "%d\n", go.hits);
            lb_puts_fd(ctx->fd_out, line);
        }
        return matched ? 0 : 1;
    }
    rc = 0;
    if (files <= 0 && recursive) {
        char path[LB_PATH_MAX];
        if (lb_path_resolve(ctx, ".", path, sizeof(path)) == 0)
            grep_tree(ctx, &go, inv, number, ".", path, &matched, &rc);
    }
    for (i = g.optind; i < argc; i++) {
        char path[LB_PATH_MAX];
        lb_stat_t st;
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) {
            rc = 2;
            continue;
        }
        if (recursive && lb_stat(path, &st) == 0 && st.is_dir) {
            grep_tree(ctx, &go, inv, number, argv[i], path, &matched, &rc);
        } else if (grep_one_file(ctx, &go, inv, number, argv[i], path, files > 1 || recursive, &matched,
                                 files > 1 || recursive) != 0) {
            rc = 2;
        }
        if (go.quiet && matched) break;
    }
    if (!fixed) regfree(&re);
    if (rc) return rc;
    return matched ? 0 : 1;
}

typedef int (*line_fn)(lb_ctx_t *ctx, const char *line, int lineno, void *ud);

static int read_lines(int fd, line_fn fn, lb_ctx_t *ctx, void *ud) {
    buf_t acc = {0};
    char tmp[4096];
    int lineno = 0;
    int rc = 0;
    for (;;) {
        int r = lb_read(fd, tmp, sizeof(tmp));
        char *nl;
        if (r < 0) {
            free(acc.data);
            return 1;
        }
        if (r > 0 && buf_add(&acc, tmp, (size_t)r) != 0) {
            free(acc.data);
            return 1;
        }
        while (acc.data && (nl = memchr(acc.data, '\n', acc.len)) != NULL) {
            size_t linelen = (size_t)(nl - acc.data);
            size_t rest;
            char *line = malloc(linelen + 1);
            if (!line) {
                free(acc.data);
                return 1;
            }
            memcpy(line, acc.data, linelen);
            line[linelen] = 0;
            if (linelen && line[linelen - 1] == '\r') line[linelen - 1] = 0;
            lineno++;
            if (fn(ctx, line, lineno, ud) != 0) rc = 1;
            free(line);
            rest = acc.len - linelen - 1;
            memmove(acc.data, nl + 1, rest);
            acc.len = rest;
            if (acc.data) acc.data[acc.len] = 0;
            if (rc) {
                free(acc.data);
                return rc;
            }
        }
        if (r == 0) break;
    }
    if (acc.len) {
        lineno++;
        if (fn(ctx, acc.data, lineno, ud) != 0) rc = 1;
    }
    free(acc.data);
    return rc;
}

typedef struct {
    int limit;
    int stop;
} head_state_t;

static int head_line(lb_ctx_t *ctx, const char *line, int lineno, void *ud) {
    head_state_t *st = ud;
    if (lineno > st->limit) {
        st->stop = 1;
        return 0;
    }
    if (lb_puts_fd(ctx->fd_out, line) != 0) return 1;
    return lb_puts_fd(ctx->fd_out, "\n") == 0 ? 0 : 1;
}

/* head -5 / tail -1: the count as part of the first flag (coreutils, busybox). */
static int shorthand_n(const char *a) {
    int v = 0;
    if (!a || a[0] != '-' || a[1] < '0' || a[1] > '9') return -1;
    for (a++; *a; a++) {
        if (*a < '0' || *a > '9') return -1;
        v = v * 10 + (*a - '0');
        if (v > 100000000) return -1;
    }
    return v;
}

static int head_bytes = -1;
static int head_quiet, head_verbose, tail_follow;

static void head_header(lb_ctx_t *ctx, const char *name, int files, int index) {
    char line[LB_PATH_MAX + 8];
    if (head_quiet) return;
    if (!head_verbose && files <= 1) return;
    if (index) lb_puts_fd(ctx->fd_out, "\n");
    snprintf(line, sizeof(line), "==> %s <==\n", name);
    lb_puts_fd(ctx->fd_out, line);
}

static int parse_n(lb_getopt_t *g, int argc, char **argv, const char *opts, int *n, int *optind_out) {
    int opt;
    *n = 10;
    head_bytes = -1;
    head_quiet = 0;
    head_verbose = 0;
    tail_follow = 0;
    if (argc > 1) {
        int sh = shorthand_n(argv[1]);
        if (sh >= 0) {
            *n = sh;
            *optind_out = 2;
            memset(g, 0, sizeof(*g));
            g->optind = 2;
            return 0;
        }
    }
    lb_getopt_init(g, argc, argv, opts);
    while ((opt = lb_getopt_next(g)) != -1) {
        if (opt == 'n') {
            *n = atoi(g->optarg);
            if (*n < 0) *n = 0;
        } else if (opt == 'c') {
            head_bytes = atoi(g->optarg);
            if (head_bytes < 0) head_bytes = 0;
        } else if (opt == 'q') {
            head_quiet = 1;
        } else if (opt == 'v') {
            head_verbose = 1;
        } else if (opt == 'f') {
            tail_follow = 1;
        } else {
            return -1;
        }
    }
    *optind_out = g->optind;
    return 0;
}

static int copy_bytes(lb_ctx_t *ctx, int argc, char **argv, int optind, int nbytes, int tail) {
    int i;
    int start = optind;
    if (start >= argc) start = argc;
    if (optind >= argc) {
        char *data = NULL;
        size_t n = 0, cap = 0;
        char buf[4096];
        for (;;) {
            int r = lb_read(ctx->fd_in, buf, sizeof(buf));
            if (r < 0) {
                free(data);
                return 1;
            }
            if (r == 0) break;
            if (n + (size_t)r + 1 > cap) {
                cap = cap ? cap * 2 : 4096;
                while (cap < n + (size_t)r + 1) cap *= 2;
                data = realloc(data, cap);
            }
            memcpy(data + n, buf, (size_t)r);
            n += (size_t)r;
        }
        if (tail) {
            size_t off = n > (size_t)nbytes ? n - (size_t)nbytes : 0;
            if (data && n) lb_write_all(ctx->fd_out, data + off, n - off);
        } else if (data) {
            size_t m = n < (size_t)nbytes ? n : (size_t)nbytes;
            lb_write_all(ctx->fd_out, data, m);
        }
        free(data);
        return 0;
    }
    for (i = optind; i < argc; i++) {
        char path[LB_PATH_MAX];
        int fd;
        char *data = NULL;
        size_t n = 0, cap = 0;
        char buf[4096];
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) return 1;
        fd = lb_open(path, LB_O_RDONLY, 0);
        if (fd < 0) return 1;
        for (;;) {
            int r = lb_read(fd, buf, sizeof(buf));
            if (r <= 0) break;
            if (n + (size_t)r + 1 > cap) {
                cap = cap ? cap * 2 : 4096;
                while (cap < n + (size_t)r + 1) cap *= 2;
                data = realloc(data, cap);
            }
            memcpy(data + n, buf, (size_t)r);
            n += (size_t)r;
        }
        lb_close(fd);
        if (tail) {
            size_t off = n > (size_t)nbytes ? n - (size_t)nbytes : 0;
            if (data && n) lb_write_all(ctx->fd_out, data + off, n - off);
        } else if (data) {
            size_t m = n < (size_t)nbytes ? n : (size_t)nbytes;
            lb_write_all(ctx->fd_out, data, m);
        }
        free(data);
    }
    return 0;
}

static int foreach_input(lb_ctx_t *ctx, int argc, char **argv, int optind, line_fn fn, void *ud,
                         int (*whole)(lb_ctx_t *, int, void *)) {
    int i, rc = 0;
    if (optind >= argc) {
        if (whole) return whole(ctx, ctx->fd_in, ud);
        return read_lines(ctx->fd_in, fn, ctx, ud);
    }
    for (i = optind; i < argc; i++) {
        char path[LB_PATH_MAX];
        int fd;
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) {
            rc = 1;
            continue;
        }
        fd = lb_open(path, LB_O_RDONLY, 0);
        if (fd < 0) {
            char line[LB_PATH_MAX + 64];
            snprintf(line, sizeof(line), "%s: %s\n", argv[i], lb_last_error());
            lb_puts_fd(ctx->fd_err, line);
            rc = 1;
            continue;
        }
        if (whole) {
            if (whole(ctx, fd, ud) != 0) rc = 1;
        } else if (read_lines(fd, fn, ctx, ud) != 0) {
            rc = 1;
        }
        lb_close(fd);
    }
    return rc;
}

int lb_applet_head(lb_ctx_t *ctx, int argc, char **argv) {
    lb_getopt_t g;
    int n, optind;
    head_state_t st;
    if (parse_n(&g, argc, argv, "n:c:qv", &n, &optind) != 0) {
        lb_puts_fd(ctx->fd_err, "head: invalid option\n");
        return 1;
    }
    if (optind < argc) {
        int fi, files = argc - optind, rc = 0;
        for (fi = optind; fi < argc; fi++) {
            char path[LB_PATH_MAX];
            int fd;
            head_state_t one;
            head_header(ctx, argv[fi], files, fi != optind);
            if (lb_path_resolve(ctx, argv[fi], path, sizeof(path)) != 0) {
                rc = 1;
                continue;
            }
            fd = lb_open(path, LB_O_RDONLY, 0);
            if (fd < 0) {
                rc = 1;
                continue;
            }
            if (head_bytes >= 0) {
                char buf[4096];
                int left = head_bytes;
                while (left > 0) {
                    int want = left > (int)sizeof(buf) ? (int)sizeof(buf) : left;
                    int r = lb_read(fd, buf, (size_t)want);
                    if (r <= 0) break;
                    lb_write_all(ctx->fd_out, buf, (size_t)r);
                    left -= r;
                }
            } else {
                one.limit = n;
                one.stop = 0;
                read_lines(fd, head_line, ctx, &one);
            }
            lb_close(fd);
        }
        return rc;
    }
    if (head_bytes >= 0) return copy_bytes(ctx, argc, argv, optind, head_bytes, 0);
    st.limit = n;
    st.stop = 0;
    return foreach_input(ctx, argc, argv, optind, head_line, &st, NULL);
}

typedef struct {
    char **lines;
    int n;
    int cap;
    int limit;
} tail_state_t;

static int tail_collect(lb_ctx_t *ctx, const char *line, int lineno, void *ud) {
    tail_state_t *st = ud;
    char *copy;
    (void)ctx;
    (void)lineno;
    if (st->limit <= 0) return 0;
    copy = malloc(strlen(line) + 1);
    if (!copy) return 1;
    strcpy(copy, line);
    if (st->n < st->limit) {
        if (st->n == st->cap) {
            int nc = st->cap ? st->cap * 2 : 16;
            char **nl = realloc(st->lines, (size_t)nc * sizeof(char *));
            if (!nl) {
                free(copy);
                return 1;
            }
            st->lines = nl;
            st->cap = nc;
        }
        st->lines[st->n++] = copy;
    } else {
        free(st->lines[0]);
        memmove(st->lines, st->lines + 1, (size_t)(st->n - 1) * sizeof(char *));
        st->lines[st->n - 1] = copy;
    }
    return 0;
}

static int tail_run(lb_ctx_t *ctx, int fd, void *ud) {
    tail_state_t *st = ud;
    int i, rc;
    st->n = 0;
    rc = read_lines(fd, tail_collect, ctx, st);
    for (i = 0; i < st->n; i++) {
        lb_puts_fd(ctx->fd_out, st->lines[i]);
        lb_puts_fd(ctx->fd_out, "\n");
        free(st->lines[i]);
    }
    st->n = 0;
    return rc;
}

int lb_applet_tail(lb_ctx_t *ctx, int argc, char **argv) {
    lb_getopt_t g;
    int n, optind, rc;
    tail_state_t st;
    if (parse_n(&g, argc, argv, "n:c:qvf", &n, &optind) != 0) {
        lb_puts_fd(ctx->fd_err, "tail: invalid option\n");
        return 1;
    }
    if (optind < argc) {
        int fi, files = argc - optind, rc = 0;
        for (fi = optind; fi < argc; fi++) {
            char path[LB_PATH_MAX];
            int fd;
            tail_state_t one;
            head_header(ctx, argv[fi], files, fi != optind);
            if (lb_path_resolve(ctx, argv[fi], path, sizeof(path)) != 0) {
                rc = 1;
                continue;
            }
            fd = lb_open(path, LB_O_RDONLY, 0);
            if (fd < 0) {
                rc = 1;
                continue;
            }
            memset(&one, 0, sizeof(one));
            one.limit = n;
            if (head_bytes >= 0) {
                /* byte mode still uses the shared collector below via lines */
            }
            tail_run(ctx, fd, &one);
            free(one.lines);
            if (tail_follow) {
                char buf[4096];
                for (;;) {
                    int r = lb_read(fd, buf, sizeof(buf));
                    if (r <= 0) break;
                    lb_write_all(ctx->fd_out, buf, (size_t)r);
                }
            }
            lb_close(fd);
        }
        return rc;
    }
    if (tail_follow) {
        tail_state_t one;
        char buf[4096];
        memset(&one, 0, sizeof(one));
        one.limit = n;
        tail_run(ctx, ctx->fd_in, &one);
        free(one.lines);
        for (;;) {
            int r = lb_read(ctx->fd_in, buf, sizeof(buf));
            if (r <= 0) break;
            lb_write_all(ctx->fd_out, buf, (size_t)r);
        }
        return 0;
    }
    if (head_bytes >= 0) return copy_bytes(ctx, argc, argv, optind, head_bytes, 1);
    memset(&st, 0, sizeof(st));
    st.limit = n;
    rc = foreach_input(ctx, argc, argv, optind, NULL, &st, tail_run);
    free(st.lines);
    return rc;
}

typedef struct {
    int lines, words, bytes;
    int show_l, show_w, show_c, show_L;
    int max_len, cur_len, t_max;
    const char *name;
    long t_lines, t_words, t_bytes;
    int files;
} wc_state_t;

static int wc_count_fd(lb_ctx_t *ctx, int fd, void *ud) {
    wc_state_t *st = ud;
    char buf[4096];
    int in_word = 0;
    st->lines = st->words = st->bytes = 0;
    st->max_len = st->cur_len = 0;
    for (;;) {
        int r = lb_read(fd, buf, sizeof(buf));
        int i;
        if (r < 0) return 1;
        if (r == 0) break;
        st->bytes += r;
        for (i = 0; i < r; i++) {
            unsigned char c = (unsigned char)buf[i];
            if (c == '\n') {
                st->lines++;
                if (st->cur_len > st->max_len) st->max_len = st->cur_len;
                st->cur_len = 0;
            } else {
                st->cur_len++;
            }
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') in_word = 0;
            else if (!in_word) {
                in_word = 1;
                st->words++;
            }
        }
    }
    if (st->cur_len > st->max_len) st->max_len = st->cur_len;
    if (st->max_len > st->t_max) st->t_max = st->max_len;
    st->t_lines += st->lines;
    st->t_words += st->words;
    st->t_bytes += st->bytes;
    {
        char out[128];
        int n = 0;
        out[0] = 0;
        if (st->show_l) n += snprintf(out + n, sizeof(out) - (size_t)n, "%s%d", n ? " " : "", st->lines);
        if (st->show_w) n += snprintf(out + n, sizeof(out) - (size_t)n, "%s%d", n ? " " : "", st->words);
        if (st->show_c) n += snprintf(out + n, sizeof(out) - (size_t)n, "%s%d", n ? " " : "", st->bytes);
        if (st->show_L) n += snprintf(out + n, sizeof(out) - (size_t)n, "%s%d", n ? " " : "", st->max_len);
        (void)ctx;
        lb_puts_fd(ctx->fd_out, out);
        if (st->name) {
            lb_puts_fd(ctx->fd_out, " ");
            lb_puts_fd(ctx->fd_out, st->name);
        }
        lb_puts_fd(ctx->fd_out, "\n");
    }
    return 0;
}

int lb_applet_wc(lb_ctx_t *ctx, int argc, char **argv) {
    lb_getopt_t g;
    int opt, i, rc = 0;
    wc_state_t st;
    memset(&st, 0, sizeof(st));
    lb_getopt_init(&g, argc, argv, "lwcmL");
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'l') st.show_l = 1;
        else if (opt == 'w') st.show_w = 1;
        else if (opt == 'c' || opt == 'm') st.show_c = 1;
        else if (opt == 'L') st.show_L = 1;
        else {
            lb_puts_fd(ctx->fd_err, "wc: invalid option\n");
            return 1;
        }
    }
    if (!st.show_l && !st.show_w && !st.show_c && !st.show_L) st.show_l = st.show_w = st.show_c = 1;
    if (g.optind >= argc) {
        st.name = NULL;
        return wc_count_fd(ctx, ctx->fd_in, &st);
    }
    st.files = argc - g.optind;
    for (i = g.optind; i < argc; i++) {
        char path[LB_PATH_MAX];
        int fd;
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) {
            rc = 1;
            continue;
        }
        fd = lb_open(path, LB_O_RDONLY, 0);
        if (fd < 0) {
            lb_puts_fd(ctx->fd_err, "wc: cannot open\n");
            rc = 1;
            continue;
        }
        st.name = argv[i];
        if (wc_count_fd(ctx, fd, &st) != 0) rc = 1;
        lb_close(fd);
    }
    return rc;
}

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

static int sed_replace(const char *line, sed_state_t *st, char **out) {
    char *result = malloc(1);
    size_t len = 0;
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
        int do_rep;
        memset(m, 0xff, sizeof(m)); /* rm_so=-1 when unused */
        if (regexec(&st->re, p, 10, m, p == line ? 0 : REG_NOTBOL) != 0) break;
        if (m[0].rm_so < 0) break;
        {
            size_t add = (size_t)m[0].rm_so;
            char *nr = realloc(result, len + add + strlen(st->repl) + strlen(line) + 8);
            if (!nr) {
                free(result);
                return -1;
            }
            result = nr;
            memcpy(result + len, p, add);
            len += add;
        }
        seen++;
        do_rep = st->global ? (st->nth <= 1 || seen >= st->nth) : (seen == want);
        if (!do_rep) {
            size_t ml = (size_t)(m[0].rm_eo - m[0].rm_so);
            char *nr = realloc(result, len + ml + 1);
            if (!nr) {
                free(result);
                return -1;
            }
            result = nr;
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
                        char *nr = realloc(result, len + ml + strlen(st->repl) + 8);
                        if (!nr) {
                            free(result);
                            return -1;
                        }
                        result = nr;
                        memcpy(result + len, p + m[g].rm_so, ml);
                        len += ml;
                    }
                } else if (c == '&' || c == '\\') {
                    char *nr = realloc(result, len + 2);
                    if (!nr) {
                        free(result);
                        return -1;
                    }
                    result = nr;
                    result[len++] = c;
                } else {
                    char *nr = realloc(result, len + 2);
                    if (!nr) {
                        free(result);
                        return -1;
                    }
                    result = nr;
                    result[len++] = c;
                }
            } else if (st->repl[i] == '&') {
                size_t ml = (size_t)(m[0].rm_eo - m[0].rm_so);
                char *nr = realloc(result, len + ml + strlen(st->repl) + 8);
                if (!nr) {
                    free(result);
                    return -1;
                }
                result = nr;
                memcpy(result + len, p + m[0].rm_so, ml);
                len += ml;
            } else {
                char *nr = realloc(result, len + 2);
                if (!nr) {
                    free(result);
                    return -1;
                }
                result = nr;
                result[len++] = st->repl[i];
            }
        }
        any = 1;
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
        if (!st->global && st->nth <= 1) break;
        if (!st->global && seen >= want) break;
    }
    {
        size_t rest = strlen(p);
        char *nr = realloc(result, len + rest + 1);
        if (!nr) {
            free(result);
            return -1;
        }
        result = nr;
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
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0) {
            lb_puts_fd(ctx->fd_out, "Usage: sed [-n] [-E|-r] [-e script] [-f file] [script] [file...]\n");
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
        else if (opt == 'i') inplace = 1;
        else if (opt == 'r' || opt == 'E') sed_extended = 1;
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
        rc = foreach_input(ctx, argc, argv, g.optind, sed_prog_line, &prog, NULL);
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
            if (read_lines(fd, sed_prog_line, ctx, &prog) != 0) rc = 1;
            if (sed_flush(ctx, &prog) != 0) rc = 1;
            ctx->fd_out = saved;
            lb_close(fd);
            lb_close(out);
            lb_unlink(path);
            if (lb_rename(tmp, path) != 0) rc = 1;
        }
        if (g.optind >= argc) rc = foreach_input(ctx, argc, argv, g.optind, sed_prog_line, &prog, NULL);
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

typedef struct {
    char **lines;
    int n;
    int cap;
} lines_t;

static int lines_add(lines_t *ls, const char *line) {
    char *copy;
    if (ls->n == ls->cap) {
        int nc = ls->cap ? ls->cap * 2 : 16;
        char **nl = realloc(ls->lines, (size_t)nc * sizeof(char *));
        if (!nl) return -1;
        ls->lines = nl;
        ls->cap = nc;
    }
    copy = malloc(strlen(line) + 1);
    if (!copy) return -1;
    strcpy(copy, line);
    ls->lines[ls->n++] = copy;
    return 0;
}

static int collect_line(lb_ctx_t *ctx, const char *line, int lineno, void *ud) {
    (void)ctx;
    (void)lineno;
    return lines_add(ud, line);
}

static int load_lines(lb_ctx_t *ctx, int argc, char **argv, int optind, lines_t *ls) {
    int i;
    if (optind >= argc) return read_lines(ctx->fd_in, collect_line, ctx, ls);
    for (i = optind; i < argc; i++) {
        char path[LB_PATH_MAX];
        int fd;
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) return 1;
        fd = lb_open(path, LB_O_RDONLY, 0);
        if (fd < 0) return 1;
        if (read_lines(fd, collect_line, ctx, ls) != 0) {
            lb_close(fd);
            return 1;
        }
        lb_close(fd);
    }
    return 0;
}

static int sort_reverse;
static int sort_numeric;
static int sort_key;
static char sort_sep;
static int sort_fold, sort_blank, sort_dict, sort_month, sort_version;

static int sort_month_value(const char *s) {
    static const char *m[] = {"jan", "feb", "mar", "apr", "may", "jun",
                              "jul", "aug", "sep", "oct", "nov", "dec"};
    char a = s[0], b = s[1], c = s[2];
    int i;
    if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
    if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
    if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    for (i = 0; i < 12; i++)
        if (m[i][0] == a && m[i][1] == b && m[i][2] == c) return i + 1;
    return 0;
}

static int sort_cmp_text(const char *sa, const char *sb) {
    if (sort_blank) {
        while (*sa == ' ' || *sa == '\t') sa++;
        while (*sb == ' ' || *sb == '\t') sb++;
    }
    if (sort_month) {
        while (*sa == ' ' || *sa == '\t') sa++;
        while (*sb == ' ' || *sb == '\t') sb++;
        return sort_month_value(sa) - sort_month_value(sb);
    }
    if (sort_version) {
        while (*sa || *sb) {
            if (*sa >= '0' && *sa <= '9' && *sb >= '0' && *sb <= '9') {
                long va = 0, vb = 0;
                while (*sa == '0') sa++;
                while (*sb == '0') sb++;
                while (*sa >= '0' && *sa <= '9') va = va * 10 + (*sa++ - '0');
                while (*sb >= '0' && *sb <= '9') vb = vb * 10 + (*sb++ - '0');
                if (va != vb) return va < vb ? -1 : 1;
                continue;
            }
            if (*sa != *sb) return (unsigned char)*sa < (unsigned char)*sb ? -1 : 1;
            if (*sa) sa++;
            if (*sb) sb++;
        }
        return 0;
    }
    while (*sa || *sb) {
        unsigned char ca = (unsigned char)*sa, cb = (unsigned char)*sb;
        if (sort_dict) {
            while (*sa && !((*sa >= 'a' && *sa <= 'z') || (*sa >= 'A' && *sa <= 'Z') ||
                            (*sa >= '0' && *sa <= '9') || *sa == ' ' || *sa == '\t'))
                sa++;
            while (*sb && !((*sb >= 'a' && *sb <= 'z') || (*sb >= 'A' && *sb <= 'Z') ||
                            (*sb >= '0' && *sb <= '9') || *sb == ' ' || *sb == '\t'))
                sb++;
            ca = (unsigned char)*sa;
            cb = (unsigned char)*sb;
        }
        if (sort_fold) {
            if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca - 'A' + 'a');
            if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb - 'A' + 'a');
        }
        if (ca != cb) return ca < cb ? -1 : 1;
        if (*sa) sa++;
        if (*sb) sb++;
    }
    return 0;
}

static const char *sort_field(const char *s) {
    int k;
    if (sort_key <= 1 && !sort_sep) return s;
    if (!sort_sep) {
        while (*s == ' ' || *s == '\t') s++;
        for (k = 1; k < sort_key && *s; k++) {
            while (*s && *s != ' ' && *s != '\t') s++;
            while (*s == ' ' || *s == '\t') s++;
        }
        return s;
    }
    for (k = 1; k < sort_key && *s; k++) {
        while (*s && *s != sort_sep) s++;
        if (*s == sort_sep) s++;
    }
    return s;
}

static int cmp_line(const void *a, const void *b) {
    const char *sa = sort_field(*(char *const *)a);
    const char *sb = sort_field(*(char *const *)b);
    int c;
    if (sort_numeric) {
        double da = strtod(sa, NULL);
        double db = strtod(sb, NULL);
        if (da < db) c = -1;
        else if (da > db) c = 1;
        else c = strcmp(sa, sb);
    } else {
        c = sort_cmp_text(sa, sb);
    }
    return sort_reverse ? -c : c;
}

int lb_applet_sort(lb_ctx_t *ctx, int argc, char **argv) {
    lb_getopt_t g;
    int opt, i, unique = 0, check = 0, stable = 0;
    const char *outfile = NULL;
    lines_t ls;
    memset(&ls, 0, sizeof(ls));
    sort_reverse = 0;
    sort_numeric = 0;
    sort_key = 0;
    sort_sep = 0;
    sort_fold = sort_blank = sort_dict = sort_month = sort_version = 0;
    lb_getopt_init(&g, argc, argv, "rnuk:t:fbdMVcso:");
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'r') sort_reverse = 1;
        else if (opt == 'n') sort_numeric = 1;
        else if (opt == 'u') unique = 1;
        else if (opt == 'k') sort_key = atoi(g.optarg);
        else if (opt == 't') sort_sep = g.optarg[0];
        else if (opt == 'f') sort_fold = 1;
        else if (opt == 'b') sort_blank = 1;
        else if (opt == 'd') sort_dict = 1;
        else if (opt == 'M') sort_month = 1;
        else if (opt == 'V') sort_version = 1;
        else if (opt == 'c') check = 1;
        else if (opt == 's') stable = 1;
        else if (opt == 'o') outfile = g.optarg;
        else {
            lb_puts_fd(ctx->fd_err, "sort: invalid option\n");
            return 1;
        }
    }
    if (load_lines(ctx, argc, argv, g.optind, &ls) != 0) {
        lb_puts_fd(ctx->fd_err, "sort: read failed\n");
        return 1;
    }
    if (check) {
        int bad = 0;
        for (i = 1; i < ls.n; i++) {
            if (cmp_line(&ls.lines[i - 1], &ls.lines[i]) > 0) bad = 1;
        }
        for (i = 0; i < ls.n; i++) free(ls.lines[i]);
        free(ls.lines);
        return bad ? 1 : 0;
    }
    if (stable && ls.n) {
        int a, b;
        for (a = 1; a < ls.n; a++) {
            char *key = ls.lines[a];
            b = a - 1;
            while (b >= 0 && cmp_line(&ls.lines[b], &key) > 0) {
                ls.lines[b + 1] = ls.lines[b];
                b--;
            }
            ls.lines[b + 1] = key;
        }
    } else if (ls.n) {
        qsort(ls.lines, (size_t)ls.n, sizeof(char *), cmp_line);
    }
    {
        const char *prev = NULL;
        int outfd = ctx->fd_out;
        int opened = -1;
        if (outfile) {
            char path[LB_PATH_MAX];
            if (lb_path_resolve(ctx, outfile, path, sizeof(path)) == 0)
                opened = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0666);
            if (opened >= 0) outfd = opened;
        }
        for (i = 0; i < ls.n; i++) {
            if (unique && prev && strcmp(ls.lines[i], prev) == 0) continue;
            lb_puts_fd(outfd, ls.lines[i]);
            lb_puts_fd(outfd, "\n");
            prev = ls.lines[i];
        }
        if (opened >= 0) lb_close(opened);
    }
    for (i = 0; i < ls.n; i++) free(ls.lines[i]);
    free(ls.lines);
    return 0;
}

int lb_applet_uniq(lb_ctx_t *ctx, int argc, char **argv) {
    lb_getopt_t g;
    int opt, count = 0, onlydup = 0, onlyuniq = 0, i;
    int icase = 0, skip_fields = 0, skip_chars = 0, width = -1;
    lines_t ls;
    memset(&ls, 0, sizeof(ls));
    lb_getopt_init(&g, argc, argv, "cduif:s:w:");
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'c') count = 1;
        else if (opt == 'd') onlydup = 1;
        else if (opt == 'u') onlyuniq = 1;
        else if (opt == 'i') icase = 1;
        else if (opt == 'f') skip_fields = atoi(g.optarg);
        else if (opt == 's') skip_chars = atoi(g.optarg);
        else if (opt == 'w') width = atoi(g.optarg);
        else {
            lb_puts_fd(ctx->fd_err, "uniq: invalid option\n");
            return 1;
        }
    }
    if (g.optind < argc) {
        char path[LB_PATH_MAX];
        int fd;
        if (lb_path_resolve(ctx, argv[g.optind], path, sizeof(path)) != 0) return 1;
        fd = lb_open(path, LB_O_RDONLY, 0);
        if (fd < 0) return 1;
        read_lines(fd, collect_line, ctx, &ls);
        lb_close(fd);
    } else {
        read_lines(ctx->fd_in, collect_line, ctx, &ls);
    }
    i = 0;
    while (i < ls.n) {
        int j = i + 1;
        char prefix[32];
        while (j < ls.n) {
            const char *a = ls.lines[i], *b = ls.lines[j];
            int f, k, same = 1;
            for (f = 0; f < skip_fields; f++) {
                while (*a == ' ' || *a == '\t') a++;
                while (*a && *a != ' ' && *a != '\t') a++;
                while (*b == ' ' || *b == '\t') b++;
                while (*b && *b != ' ' && *b != '\t') b++;
            }
            for (k = 0; k < skip_chars && *a; k++) a++;
            for (k = 0; k < skip_chars && *b; k++) b++;
            for (k = 0; width < 0 || k < width; k++) {
                char ca = a[k], cb = b[k];
                if (icase) {
                    if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
                    if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
                }
                if (ca != cb) {
                    same = 0;
                    break;
                }
                if (!ca) break;
            }
            if (!same) break;
            j++;
        }
        if (onlyuniq && j - i != 1) {
            i = j;
            continue;
        }
        if (!onlydup || j - i > 1) {
            if (count) {
                snprintf(prefix, sizeof(prefix), "%d ", j - i);
                lb_puts_fd(ctx->fd_out, prefix);
            }
            lb_puts_fd(ctx->fd_out, ls.lines[i]);
            lb_puts_fd(ctx->fd_out, "\n");
        }
        i = j;
    }
    for (i = 0; i < ls.n; i++) free(ls.lines[i]);
    free(ls.lines);
    return 0;
}

static int field_wanted(const char *list, int idx) {
    const char *p = list;
    while (*p) {
        int v = atoi(p);
        if (v == idx) return 1;
        while (*p && *p != ',') p++;
        if (*p == ',') p++;
    }
    return 0;
}

typedef struct {
    char delim;
    const char *fields;
    const char *chars;
    int skip;
} cut_state_t;

static int cut_line(lb_ctx_t *ctx, const char *line, int lineno, void *ud) {
    cut_state_t *st = ud;
    int first = 1;
    (void)lineno;
    if (st->skip && st->fields && !strchr(line, st->delim)) return 0;
    if (st->chars) {
        int i;
        for (i = 0; line[i]; i++) {
            if (field_wanted(st->chars, i + 1)) lb_write_all(ctx->fd_out, line + i, 1);
        }
        return lb_puts_fd(ctx->fd_out, "\n") == 0 ? 0 : 1;
    }
    {
        int idx = 1;
        const char *p = line;
        while (*p) {
            const char *start = p;
            while (*p && *p != st->delim) p++;
            if (field_wanted(st->fields, idx)) {
                if (!first) lb_write_all(ctx->fd_out, &st->delim, 1);
                lb_write_all(ctx->fd_out, start, (size_t)(p - start));
                first = 0;
            }
            idx++;
            if (*p == st->delim) p++;
        }
    }
    return lb_puts_fd(ctx->fd_out, "\n") == 0 ? 0 : 1;
}

int lb_applet_cut(lb_ctx_t *ctx, int argc, char **argv) {
    lb_getopt_t g;
    int opt;
    cut_state_t st;
    memset(&st, 0, sizeof(st));
    st.delim = '\t';
    lb_getopt_init(&g, argc, argv, "d:f:c:sb:");
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'd') st.delim = g.optarg[0];
        else if (opt == 'f') st.fields = g.optarg;
        else if (opt == 'c' || opt == 'b') st.chars = g.optarg;
        else if (opt == 's') st.skip = 1;
        else {
            lb_puts_fd(ctx->fd_err, "cut: invalid option\n");
            return 1;
        }
    }
    if (!st.fields && !st.chars) {
        lb_puts_fd(ctx->fd_err, "cut: missing list\n");
        return 1;
    }
    return foreach_input(ctx, argc, argv, g.optind, cut_line, &st, NULL);
}

static int expand_set(const char *spec, unsigned char *map) {
    size_t i = 0;
    int n = 0;
    unsigned char out[512];
    while (spec[i] && n < 512) {
        if (spec[i + 1] == '-' && spec[i + 2]) {
            unsigned char a = (unsigned char)spec[i];
            unsigned char b = (unsigned char)spec[i + 2];
            unsigned char c;
            if (a <= b) {
                for (c = a; c <= b && n < 512; c++) out[n++] = c;
            }
            i += 3;
        } else {
            out[n++] = (unsigned char)spec[i++];
        }
    }
    for (i = 0; i < (size_t)n; i++) map[i] = out[i];
    return n;
}

int lb_applet_tr(lb_ctx_t *ctx, int argc, char **argv) {
    int del = 0, squeeze = 0, complement = 0;
    int argi = 1;
    unsigned char set1[512], set2[512];
    int n1, n2 = 0;
    unsigned char table[256];
    unsigned char drop[256];
    int i;
    char buf[4096];
    while (argi < argc && argv[argi][0] == '-' && argv[argi][1]) {
        const char *o;
        for (o = argv[argi] + 1; *o; o++) {
            if (*o == 'd') del = 1;
            else if (*o == 's') squeeze = 1;
            else if (*o == 'c' || *o == 'C') complement = 1;
            else {
                lb_puts_fd(ctx->fd_err, "tr: invalid option\n");
                return 1;
            }
        }
        argi++;
    }
    if (argi >= argc) {
        lb_puts_fd(ctx->fd_err, "tr: missing operand\n");
        return 1;
    }
    n1 = expand_set(argv[argi++], set1);
    if (!del) {
        if (argi >= argc) {
            lb_puts_fd(ctx->fd_err, "tr: missing operand\n");
            return 1;
        }
        n2 = expand_set(argv[argi], set2);
    }
    for (i = 0; i < 256; i++) {
        table[i] = (unsigned char)i;
        drop[i] = 0;
    }
    if (del) {
        for (i = 0; i < n1; i++) drop[set1[i]] = 1;
        if (complement) {
            for (i = 0; i < 256; i++) drop[i] = (unsigned char)!drop[i];
        }
    } else {
        unsigned char inset[256];
        memset(inset, 0, sizeof(inset));
        for (i = 0; i < n1; i++) inset[set1[i]] = 1;
        for (i = 0; i < 256; i++) {
            int hit = complement ? !inset[i] : inset[i];
            if (!hit) continue;
            if (n2) table[i] = set2[i < n2 ? i : n2 - 1];
        }
        if (!complement) {
            for (i = 0; i < n1; i++) {
                unsigned char to = n2 ? set2[i < n2 ? i : n2 - 1] : set1[i];
                table[set1[i]] = to;
            }
        }
    }
    {
        int prev = -1;
        unsigned char squeeze_set[256];
        memset(squeeze_set, 0, sizeof(squeeze_set));
        if (squeeze) {
            int nset = del ? n1 : (n2 ? n2 : n1);
            unsigned char *src = del ? set1 : (n2 ? set2 : set1);
            for (i = 0; i < nset; i++) squeeze_set[src[i]] = 1;
            if (complement && del) {
                for (i = 0; i < 256; i++) squeeze_set[i] = (unsigned char)!squeeze_set[i];
            }
        }
        for (;;) {
            int r = lb_read(ctx->fd_in, buf, sizeof(buf));
            int w = 0;
            if (r < 0) return 1;
            if (r == 0) break;
            for (i = 0; i < r; i++) {
                unsigned char c = (unsigned char)buf[i];
                unsigned char outc;
                if (drop[c]) continue;
                outc = table[c];
                if (squeeze && squeeze_set[outc] && prev == outc) continue;
                buf[w++] = (char)outc;
                prev = outc;
            }
            if (w && lb_write_all(ctx->fd_out, buf, (size_t)w) != 0) return 1;
        }
    }
    return 0;
}

/* printf: the format is reused while arguments remain, as POSIX says. The
 * conversion spec is handed to snprintf unchanged once its type is known, so
 * flags, width and precision behave the way a script expects. */
static const char *put_escaped(lb_ctx_t *ctx, const char *p) {
    char out[8];
    switch (*p) {
        case 'n': return lb_puts_fd(ctx->fd_out, "\n") == 0 ? p + 1 : NULL;
        case 't': return lb_puts_fd(ctx->fd_out, "\t") == 0 ? p + 1 : NULL;
        case 'r': return lb_puts_fd(ctx->fd_out, "\r") == 0 ? p + 1 : NULL;
        case 'a': return lb_puts_fd(ctx->fd_out, "\a") == 0 ? p + 1 : NULL;
        case 'b': return lb_puts_fd(ctx->fd_out, "\b") == 0 ? p + 1 : NULL;
        case 'f': return lb_puts_fd(ctx->fd_out, "\f") == 0 ? p + 1 : NULL;
        case 'v': return lb_puts_fd(ctx->fd_out, "\v") == 0 ? p + 1 : NULL;
        case '\\': return lb_puts_fd(ctx->fd_out, "\\") == 0 ? p + 1 : NULL;
        case 'c': return NULL; /* \c: stop all output */
        case 'x': {
            unsigned v = 0;
            int n = 0;
            const char *q = p + 1;
            while (n < 2 && ((*q >= '0' && *q <= '9') || (*q >= 'a' && *q <= 'f') ||
                             (*q >= 'A' && *q <= 'F'))) {
                v = v * 16u + (unsigned)(*q <= '9' ? *q - '0' : (*q | 32) - 'a' + 10);
                q++;
                n++;
            }
            if (n == 0) return lb_puts_fd(ctx->fd_out, "x") == 0 ? p + 1 : NULL;
            out[0] = (char)v;
            return lb_write_all(ctx->fd_out, out, 1) == 0 ? q : NULL;
        }
        default:
            if (*p >= '0' && *p <= '7') {
                unsigned v = 0;
                int n = 0;
                const char *q = p;
                while (n < 3 && *q >= '0' && *q <= '7') {
                    v = v * 8u + (unsigned)(*q - '0');
                    q++;
                    n++;
                }
                out[0] = (char)v;
                return lb_write_all(ctx->fd_out, out, 1) == 0 ? q : NULL;
            }
            out[0] = '\\';
            if (lb_write_all(ctx->fd_out, out, 1) != 0) return NULL;
            return p; /* re-dispatch the unknown byte as itself */
    }
}

int lb_applet_printf(lb_ctx_t *ctx, int argc, char **argv) {
    const char *fmt;
    int argi = 2;
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "printf: missing format\n");
        return 1;
    }
    fmt = argv[1];
    for (;;) {
        const char *p = fmt;
        int consumed = 0;
        while (*p) {
            if (*p == '\\') {
                const char *next = put_escaped(ctx, p + 1);
                if (!next) return p[1] == 'c' ? 0 : 1; /* \c stops output */
                p = next;
                continue;
            }
            if (*p != '%') {
                if (lb_write_all(ctx->fd_out, p, 1) != 0) return 1;
                p++;
                continue;
            }
            if (p[1] == '%') {
                if (lb_puts_fd(ctx->fd_out, "%") != 0) return 1;
                p += 2;
                continue;
            }
            {
                char spec[32], buf[512];
                size_t n = 0;
                const char *q = p + 1;
                const char *val;
                char conv;
                spec[n++] = '%';
                while (*q && strchr("-+ #0", *q) && n < sizeof(spec) - 4)
                    spec[n++] = *q++;
                while (*q >= '0' && *q <= '9' && n < sizeof(spec) - 4)
                    spec[n++] = *q++;
                if (*q == '.') {
                    spec[n++] = *q++;
                    while (*q >= '0' && *q <= '9' && n < sizeof(spec) - 4)
                        spec[n++] = *q++;
                }
                conv = *q;
                if (!conv) {
                    lb_puts_fd(ctx->fd_err, "printf: incomplete conversion\n");
                    return 1;
                }
                val = argi < argc ? argv[argi] : NULL;
                if (val) {
                    argi++;
                    consumed = 1;
                }
                if (conv == 'b') {
                    /* bash: the argument carries its own escapes */
                    const char *t = val ? val : "";
                    while (*t) {
                        if (*t == '\\') {
                            const char *next = put_escaped(ctx, t + 1);
                            if (!next) return 0;
                            t = next;
                            continue;
                        }
                        if (lb_write_all(ctx->fd_out, t, 1) != 0) return 1;
                        t++;
                    }
                } else if (conv == 's' || conv == 'c') {
                    if (conv == 's' && n == 1) {
                        /* plain %s: stream full string (no 512-byte snprintf cap) */
                        const char *s = val ? val : "";
                        if (s[0] && lb_write_all(ctx->fd_out, s, strlen(s)) != 0) return 1;
                    } else if (conv == 's') {
                        char *dyn = NULL;
                        size_t need = (val ? strlen(val) : 0) + 64;
                        spec[n++] = 's';
                        spec[n] = 0;
                        dyn = malloc(need);
                        if (!dyn) return 1;
                        snprintf(dyn, need, spec, val ? val : "");
                        if (lb_puts_fd(ctx->fd_out, dyn) != 0) {
                            free(dyn);
                            return 1;
                        }
                        free(dyn);
                    } else {
                        spec[n++] = 'c';
                        spec[n] = 0;
                        snprintf(buf, sizeof(buf), spec, (val && val[0]) ? val[0] : 0);
                        if (lb_puts_fd(ctx->fd_out, buf) != 0) return 1;
                    }
                } else if (strchr("diouxX", conv)) {
                    long long v = val ? strtoll(val, NULL, 0) : 0;
                    spec[n++] = conv;
                    spec[n] = 0;
                    if (conv == 'd' || conv == 'i')
                        snprintf(buf, sizeof(buf), spec, v);
                    else
                        snprintf(buf, sizeof(buf), spec, (unsigned long long)v);
                    if (lb_puts_fd(ctx->fd_out, buf) != 0) return 1;
                } else if (strchr("eEfgG", conv)) {
                    double d = val ? strtod(val, NULL) : 0.0;
                    spec[n++] = conv;
                    spec[n] = 0;
                    snprintf(buf, sizeof(buf), spec, d);
                    if (lb_puts_fd(ctx->fd_out, buf) != 0) return 1;
                } else {
                    /* Not a conversion we know: print it as written. */
                    if (lb_write_all(ctx->fd_out, p, (size_t)(q - p + 1)) != 0)
                        return 1;
                }
                p = q + 1;
            }
        }
        /* POSIX: repeat only while arguments are left AND the pass used one,
         * otherwise "printf 'hi' a" would loop for ever. */
        if (!consumed || argi >= argc) return 0;
    }
}

/* seq [first [inc]] last — integers only, like the common case. */
int lb_applet_seq(lb_ctx_t *ctx, int argc, char **argv) {
    long long first = 1, inc = 1, last = 1;
    char line[64];
    const char *sep = "\n";
    int equal = 0;
    int nums[3];
    int nn = 0;
    int i;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-s") == 0 && i + 1 < argc) sep = argv[++i];
        else if (strcmp(argv[i], "-w") == 0) equal = 1;
        else if (nn < 3) nums[nn++] = (int)strtoll(argv[i], NULL, 10);
        else {
            lb_puts_fd(ctx->fd_err, "seq: usage: seq [first [inc]] last\n");
            return 1;
        }
    }
    if (nn == 1) last = nums[0];
    else if (nn == 2) { first = nums[0]; last = nums[1]; }
    else if (nn == 3) { first = nums[0]; inc = nums[1]; last = nums[2]; }
    else {
        lb_puts_fd(ctx->fd_err, "seq: usage: seq [first [inc]] last\n");
        return 1;
    }
    if (inc == 0) {
        lb_puts_fd(ctx->fd_err, "seq: increment must not be 0\n");
        return 1;
    }
    {
        int width = 1;
        long long t = last < 0 ? -last : last;
        long long f = first < 0 ? -first : first;
        if (f > t) t = f;
        while (t >= 10) {
            width++;
            t /= 10;
        }
        for (long long v = first; (inc > 0) ? v <= last : v >= last; v += inc) {
            int lastv = (inc > 0) ? (v + inc > last) : (v + inc < last);
            if (equal) snprintf(line, sizeof(line), "%0*lld", width, v);
            else snprintf(line, sizeof(line), "%lld", v);
            if (lb_puts_fd(ctx->fd_out, line) != 0) return 1;
            if (lb_puts_fd(ctx->fd_out, lastv ? "\n" : sep) != 0) return 1;
        }
    }
    return 0;
}

/* tee [-a] [file...] — copy stdin to stdout and to every file. */
int lb_applet_tee(lb_ctx_t *ctx, int argc, char **argv) {
    int append = 0, i, rc = 0;
    int fds[16], nf = 0;
    char buf[32768];
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-a") == 0) { append = 1; continue; }
        if (nf >= (int)(sizeof(fds) / sizeof(fds[0]))) break;
        {
            char path[LB_PATH_MAX];
            if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) {
                lb_puts_fd(ctx->fd_err, "tee: cannot open ");
                lb_puts_fd(ctx->fd_err, argv[i]);
                lb_puts_fd(ctx->fd_err, "\n");
                rc = 1;
                continue;
            }
            fds[nf] = lb_open(path, LB_O_WRONLY | LB_O_CREAT | (append ? LB_O_APPEND : LB_O_TRUNC), 0666);
            if (fds[nf] < 0) {
                lb_puts_fd(ctx->fd_err, "tee: cannot open ");
                lb_puts_fd(ctx->fd_err, argv[i]);
                lb_puts_fd(ctx->fd_err, "\n");
                rc = 1;
                continue;
            }
        }
        nf++;
    }
    for (;;) {
        int r = lb_read(ctx->fd_in, buf, sizeof(buf));
        if (r < 0) { rc = 1; break; }
        if (r == 0) break;
        if (lb_write_all(ctx->fd_out, buf, (size_t)r) != 0) { rc = 1; break; }
        for (i = 0; i < nf; i++)
            if (lb_write_all(fds[i], buf, (size_t)r) != 0) rc = 1;
    }
    for (i = 0; i < nf; i++) lb_close(fds[i]);
    return rc;
}
