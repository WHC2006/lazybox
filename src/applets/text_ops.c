#include "internal.h"

#include "regex.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int lb_applet_echo(lb_ctx_t *ctx, int argc, char **argv) {
    int i = 1;
    int nl = 1;
    if (i < argc && strcmp(argv[i], "-n") == 0) {
        nl = 0;
        i++;
    }
    for (; i < argc; i++) {
        if (i > 1 && !(i == 2 && !nl && strcmp(argv[1], "-n") == 0) && !(nl && i == 1)) {
            /* spacing handled below */
        }
        if (lb_puts_fd(ctx->fd_out, argv[i]) != 0) return 1;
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

int lb_applet_cat(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0;
    if (argc < 2) return copy_fd(ctx, ctx->fd_in);
    for (i = 1; i < argc; i++) {
        char path[LB_PATH_MAX];
        int fd;
        if (strcmp(argv[i], "-") == 0) {
            if (copy_fd(ctx, ctx->fd_in) != 0) rc = 1;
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
        if (copy_fd(ctx, fd) != 0) rc = 1;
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
} grep_opt_t;

static int grep_hit(grep_opt_t *g, const char *line) {
    if (g->fixed) {
        const char *p = line;
        size_t n = strlen(g->fixed);
        if (n == 0) return 1;
        if (!g->icase) return strstr(line, g->fixed) != NULL;
        for (; *p; p++) {
            size_t i = 0;
            while (i < n && p[i]) {
                char a = p[i], b = g->fixed[i];
                if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
                if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
                if (a != b) break;
                i++;
            }
            if (i == n) return 1;
        }
        return 0;
    }
    return regexec(g->re, line, 0, NULL, 0) == 0;
}

static int grep_stream(lb_ctx_t *ctx, int fd, grep_opt_t *g, int inv, int number,
                       const char *label, int show_name, int *matched) {
    buf_t acc = {0};
    char tmp[4096];
    int lineno = 0;
    g->hits = 0;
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
            if (hit) {
                char prefix[64];
                *matched = 1;
                g->hits++;
                if (!g->quiet && !g->count_only && !g->list_only) {
                    if (show_name) {
                        lb_puts_fd(ctx->fd_out, label);
                        lb_puts_fd(ctx->fd_out, ":");
                    }
                    if (number) {
                        snprintf(prefix, sizeof(prefix), "%d:", lineno);
                        lb_puts_fd(ctx->fd_out, prefix);
                    }
                    lb_puts_fd(ctx->fd_out, line);
                    lb_puts_fd(ctx->fd_out, "\n");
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
        if (hit) {
            char prefix[64];
            *matched = 1;
            g->hits++;
            if (!g->quiet && !g->count_only && !g->list_only) {
                if (show_name) {
                    lb_puts_fd(ctx->fd_out, label);
                    lb_puts_fd(ctx->fd_out, ":");
                }
                if (number) {
                    snprintf(prefix, sizeof(prefix), "%d:", lineno);
                    lb_puts_fd(ctx->fd_out, prefix);
                }
                lb_puts_fd(ctx->fd_out, acc.data);
                lb_puts_fd(ctx->fd_out, "\n");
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
        char line[LB_PATH_MAX + 64];
        snprintf(line, sizeof(line), "grep: %s: %s\n", shown, lb_last_error());
        lb_puts_fd(ctx->fd_err, line);
        return 2;
    }
    before = *matched;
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
    const char *pat;
    grep_opt_t go;
    lb_getopt_init(&g, argc, argv, "invrEcFclq");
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
        else {
            lb_puts_fd(ctx->fd_err, "grep: invalid option\n");
            return 2;
        }
    }
    if (g.optind >= argc) {
        lb_puts_fd(ctx->fd_err, "grep: missing pattern\n");
        return 2;
    }
    pat = argv[g.optind++];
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

static int parse_n(lb_getopt_t *g, int argc, char **argv, const char *opts, int *n, int *optind_out) {
    int opt;
    *n = 10;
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
        } else {
            return -1;
        }
    }
    *optind_out = g->optind;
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
    if (parse_n(&g, argc, argv, "n:", &n, &optind) != 0) {
        lb_puts_fd(ctx->fd_err, "head: invalid option\n");
        return 1;
    }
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
    if (parse_n(&g, argc, argv, "n:", &n, &optind) != 0) {
        lb_puts_fd(ctx->fd_err, "tail: invalid option\n");
        return 1;
    }
    memset(&st, 0, sizeof(st));
    st.limit = n;
    rc = foreach_input(ctx, argc, argv, optind, NULL, &st, tail_run);
    free(st.lines);
    return rc;
}

typedef struct {
    int lines, words, bytes;
    int show_l, show_w, show_c;
    const char *name;
    long t_lines, t_words, t_bytes;
    int files;
} wc_state_t;

static int wc_count_fd(lb_ctx_t *ctx, int fd, void *ud) {
    wc_state_t *st = ud;
    char buf[4096];
    int in_word = 0;
    st->lines = st->words = st->bytes = 0;
    for (;;) {
        int r = lb_read(fd, buf, sizeof(buf));
        int i;
        if (r < 0) return 1;
        if (r == 0) break;
        st->bytes += r;
        for (i = 0; i < r; i++) {
            unsigned char c = (unsigned char)buf[i];
            if (c == '\n') st->lines++;
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') in_word = 0;
            else if (!in_word) {
                in_word = 1;
                st->words++;
            }
        }
    }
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
    lb_getopt_init(&g, argc, argv, "lwc");
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'l') st.show_l = 1;
        else if (opt == 'w') st.show_w = 1;
        else if (opt == 'c') st.show_c = 1;
        else {
            lb_puts_fd(ctx->fd_err, "wc: invalid option\n");
            return 1;
        }
    }
    if (!st.show_l && !st.show_w && !st.show_c) st.show_l = st.show_w = st.show_c = 1;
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
    int addr; /* 0 means no address */
    char cmd;
    regex_t re;
    int has_re;
    char *repl;
    int global;
    int bad;
} sed_state_t;

static int sed_replace(const char *line, sed_state_t *st, char **out) {
    char *result = malloc(1);
    size_t len = 0;
    const char *p = line;
    int any = 0;
    if (!result) return -1;
    result[0] = 0;
    while (*p) {
        regmatch_t m;
        size_t i;
        if (regexec(&st->re, p, 1, &m, p == line ? 0 : REG_NOTBOL) != 0) break;
        if (m.rm_so < 0) break;
        {
            size_t add = (size_t)m.rm_so;
            char *nr = realloc(result, len + add + strlen(st->repl) + strlen(line) + 8);
            if (!nr) {
                free(result);
                return -1;
            }
            result = nr;
            memcpy(result + len, p, add);
            len += add;
        }
        for (i = 0; st->repl[i]; i++) {
            if (st->repl[i] == '&') {
                size_t ml = (size_t)(m.rm_eo - m.rm_so);
                char *nr = realloc(result, len + ml + strlen(st->repl) + 8);
                if (!nr) {
                    free(result);
                    return -1;
                }
                result = nr;
                memcpy(result + len, p + m.rm_so, ml);
                len += ml;
            } else {
                result[len++] = st->repl[i];
            }
        }
        any = 1;
        if (m.rm_eo == m.rm_so) {
            if (p[m.rm_eo] == 0) {
                p += m.rm_eo;
                break;
            }
            result[len++] = p[m.rm_eo];
            p += m.rm_eo + 1;
        } else {
            p += m.rm_eo;
        }
        if (!st->global) break;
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

static int parse_sed(const char *script, sed_state_t *st) {
    const char *p = script;
    memset(st, 0, sizeof(*st));
    if (*p >= '0' && *p <= '9') {
        st->addr = atoi(p);
        while (*p >= '0' && *p <= '9') p++;
    }
    st->cmd = *p;
    if (st->cmd == 'd' || st->cmd == 'p') return p[1] == 0 ? 0 : -1;
    if (st->cmd != 's' || p[1] == 0) return -1;
    {
        char delim = p[1];
        const char *a = p + 2;
        const char *b = strchr(a, delim);
        const char *c;
        char *pat;
        size_t plen, rlen;
        if (!b) return -1;
        c = strchr(b + 1, delim);
        if (!c) return -1;
        plen = (size_t)(b - a);
        rlen = (size_t)(c - (b + 1));
        pat = malloc(plen + 1);
        st->repl = malloc(rlen + 1);
        if (!pat || !st->repl) {
            free(pat);
            return -1;
        }
        memcpy(pat, a, plen);
        pat[plen] = 0;
        memcpy(st->repl, b + 1, rlen);
        st->repl[rlen] = 0;
        if (strchr(c + 1, 'g')) st->global = 1;
        if (regcomp(&st->re, pat, 0) != 0) {
            free(pat);
            return -1;
        }
        st->has_re = 1;
        free(pat);
    }
    return 0;
}

int lb_applet_sed(lb_ctx_t *ctx, int argc, char **argv) {
    lb_getopt_t g;
    int opt, rc;
    sed_state_t st;
    const char *script;
    lb_getopt_init(&g, argc, argv, "n");
    memset(&st, 0, sizeof(st));
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'n') st.quiet = 1;
        else {
            lb_puts_fd(ctx->fd_err, "sed: invalid option\n");
            return 1;
        }
    }
    if (g.optind >= argc) {
        lb_puts_fd(ctx->fd_err, "sed: missing script\n");
        return 1;
    }
    script = argv[g.optind++];
    {
        int quiet = st.quiet;
        if (parse_sed(script, &st) != 0) {
            lb_puts_fd(ctx->fd_err, "sed: invalid script\n");
            return 1;
        }
        st.quiet = quiet;
    }
    rc = foreach_input(ctx, argc, argv, g.optind, sed_line, &st, NULL);
    if (st.has_re) regfree(&st.re);
    free(st.repl);
    return rc;
}

int lb_applet_xargs(lb_ctx_t *ctx, int argc, char **argv) {
    char *data = NULL;
    size_t len = 0, cap = 0;
    char buf[4096];
    char **args = NULL;
    int nargs = 0, capn = 0;
    int i, rc;
    char *p;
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
    while (*p) {
        char *start;
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (!*p) break;
        start = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') p++;
        if (*p) *p++ = 0;
        if (nargs == capn) {
            int nc = capn ? capn * 2 : 8;
            char **na = realloc(args, (size_t)nc * sizeof(char *));
            if (!na) break;
            args = na;
            capn = nc;
        }
        args[nargs++] = start;
    }
    {
        int base = argc > 1 ? argc - 1 : 1;
        int total = base + nargs;
        char **run = calloc((size_t)total + 1, sizeof(char *));
        if (!run) {
            free(args);
            free(data);
            return 1;
        }
        if (argc > 1) {
            for (i = 1; i < argc; i++) run[i - 1] = argv[i];
        } else {
            run[0] = "echo";
        }
        for (i = 0; i < nargs; i++) run[base + i] = args[i];
        rc = lb_exec_argv(ctx, total, run);
        free(run);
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

static int cmp_line(const void *a, const void *b) {
    const char *sa = *(char *const *)a;
    const char *sb = *(char *const *)b;
    int c;
    if (sort_numeric) {
        double da = strtod(sa, NULL);
        double db = strtod(sb, NULL);
        if (da < db) c = -1;
        else if (da > db) c = 1;
        else c = strcmp(sa, sb);
    } else {
        c = strcmp(sa, sb);
    }
    return sort_reverse ? -c : c;
}

int lb_applet_sort(lb_ctx_t *ctx, int argc, char **argv) {
    lb_getopt_t g;
    int opt, i, unique = 0;
    lines_t ls;
    memset(&ls, 0, sizeof(ls));
    sort_reverse = 0;
    sort_numeric = 0;
    lb_getopt_init(&g, argc, argv, "rnu");
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'r') sort_reverse = 1;
        else if (opt == 'n') sort_numeric = 1;
        else if (opt == 'u') unique = 1;
        else {
            lb_puts_fd(ctx->fd_err, "sort: invalid option\n");
            return 1;
        }
    }
    if (load_lines(ctx, argc, argv, g.optind, &ls) != 0) {
        lb_puts_fd(ctx->fd_err, "sort: read failed\n");
        return 1;
    }
    if (ls.n) qsort(ls.lines, (size_t)ls.n, sizeof(char *), cmp_line);
    {
        const char *prev = NULL;
        for (i = 0; i < ls.n; i++) {
            if (unique && prev && strcmp(ls.lines[i], prev) == 0) continue;
            lb_puts_fd(ctx->fd_out, ls.lines[i]);
            lb_puts_fd(ctx->fd_out, "\n");
            prev = ls.lines[i];
        }
    }
    for (i = 0; i < ls.n; i++) free(ls.lines[i]);
    free(ls.lines);
    return 0;
}

int lb_applet_uniq(lb_ctx_t *ctx, int argc, char **argv) {
    lb_getopt_t g;
    int opt, count = 0, onlydup = 0, i;
    lines_t ls;
    memset(&ls, 0, sizeof(ls));
    lb_getopt_init(&g, argc, argv, "cd");
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'c') count = 1;
        else if (opt == 'd') onlydup = 1;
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
        while (j < ls.n && strcmp(ls.lines[j], ls.lines[i]) == 0) j++;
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
} cut_state_t;

static int cut_line(lb_ctx_t *ctx, const char *line, int lineno, void *ud) {
    cut_state_t *st = ud;
    int first = 1;
    (void)lineno;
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
    lb_getopt_init(&g, argc, argv, "d:f:c:");
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'd') st.delim = g.optarg[0];
        else if (opt == 'f') st.fields = g.optarg;
        else if (opt == 'c') st.chars = g.optarg;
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
    int del = 0;
    int argi = 1;
    unsigned char set1[512], set2[512];
    int n1, n2 = 0;
    unsigned char table[256];
    unsigned char drop[256];
    int i;
    char buf[4096];
    if (argi < argc && strcmp(argv[argi], "-d") == 0) {
        del = 1;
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
    } else {
        for (i = 0; i < n1; i++) {
            unsigned char to = n2 ? set2[i < n2 ? i : n2 - 1] : set1[i];
            table[set1[i]] = to;
        }
    }
    for (;;) {
        int r = lb_read(ctx->fd_in, buf, sizeof(buf));
        int w = 0;
        if (r < 0) return 1;
        if (r == 0) break;
        for (i = 0; i < r; i++) {
            unsigned char c = (unsigned char)buf[i];
            if (drop[c]) continue;
            buf[w++] = (char)table[c];
        }
        if (w && lb_write_all(ctx->fd_out, buf, (size_t)w) != 0) return 1;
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
                    spec[n++] = (conv == 's') ? 's' : 'c';
                    spec[n] = 0;
                    if (conv == 's')
                        snprintf(buf, sizeof(buf), spec, val ? val : "");
                    else
                        snprintf(buf, sizeof(buf), spec,
                                 (val && val[0]) ? val[0] : 0);
                    if (lb_puts_fd(ctx->fd_out, buf) != 0) return 1;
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
    char line[32];
    if (argc == 2) last = strtoll(argv[1], NULL, 10);
    else if (argc == 3) { first = strtoll(argv[1], NULL, 10); last = strtoll(argv[2], NULL, 10); }
    else if (argc == 4) {
        first = strtoll(argv[1], NULL, 10);
        inc = strtoll(argv[2], NULL, 10);
        last = strtoll(argv[3], NULL, 10);
    } else {
        lb_puts_fd(ctx->fd_err, "seq: usage: seq [first [inc]] last\n");
        return 1;
    }
    if (inc == 0) {
        lb_puts_fd(ctx->fd_err, "seq: increment must not be 0\n");
        return 1;
    }
    for (long long v = first; (inc > 0) ? v <= last : v >= last; v += inc) {
        snprintf(line, sizeof(line), "%lld\n", v);
        if (lb_puts_fd(ctx->fd_out, line) != 0) return 1;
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
        fds[nf] = lb_open(argv[i], LB_O_WRONLY | LB_O_CREAT | (append ? LB_O_APPEND : LB_O_TRUNC), 0666);
        if (fds[nf] < 0) {
            lb_puts_fd(ctx->fd_err, "tee: cannot open ");
            lb_puts_fd(ctx->fd_err, argv[i]);
            lb_puts_fd(ctx->fd_err, "\n");
            rc = 1;
            continue;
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
