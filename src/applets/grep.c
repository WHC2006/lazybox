#include "internal.h"
#include "textio.h"

#include "regex.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
    lb_buf_t acc = {0};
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
        if (r > 0 && lb_buf_add(&acc, tmp, (size_t)r) != 0) {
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
