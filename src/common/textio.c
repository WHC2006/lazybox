#include "internal.h"
#include "textio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int lb_buf_add(lb_buf_t *b, const char *s, size_t n) {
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

int lb_read_lines(int fd, lb_line_fn fn, lb_ctx_t *ctx, void *ud) {
    lb_buf_t acc = {0};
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
        if (r > 0 && lb_buf_add(&acc, tmp, (size_t)r) != 0) {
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

/* head -5 / tail -1: the count as part of the first flag (coreutils, busybox). */
int lb_ht_shorthand_n(const char *a) {
    int v = 0;
    if (!a || a[0] != '-' || a[1] < '0' || a[1] > '9') return -1;
    for (a++; *a; a++) {
        if (*a < '0' || *a > '9') return -1;
        v = v * 10 + (*a - '0');
        if (v > 100000000) return -1;
    }
    return v;
}

int lb_ht_bytes = -1;

int lb_ht_quiet, lb_ht_verbose, lb_ht_follow;
int lb_ht_from, lb_ht_neg;

void lb_ht_header(lb_ctx_t *ctx, const char *name, int files, int index) {
    char line[LB_PATH_MAX + 8];
    if (lb_ht_quiet) return;
    if (!lb_ht_verbose && files <= 1) return;
    if (index) lb_puts_fd(ctx->fd_out, "\n");
    snprintf(line, sizeof(line), "==> %s <==\n", name);
    lb_puts_fd(ctx->fd_out, line);
}

int lb_ht_parse_n(lb_getopt_t *g, int argc, char **argv, const char *opts, int *n, int *optind_out) {
    int opt;
    *n = 10;
    lb_ht_bytes = -1;
    lb_ht_quiet = 0;
    lb_ht_verbose = 0;
    lb_ht_follow = 0;
    lb_ht_from = 0;
    lb_ht_neg = 0;
    if (argc > 1) {
        int sh = lb_ht_shorthand_n(argv[1]);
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
            if (g->optarg[0] == '+') lb_ht_from = 1;
            if (g->optarg[0] == '-') lb_ht_neg = 1;
            *n = atoi(g->optarg);
            if (*n < 0) *n = -*n;
        } else if (opt == 'c') {
            if (g->optarg[0] == '+') lb_ht_from = 1;
            if (g->optarg[0] == '-') lb_ht_neg = 1;
            lb_ht_bytes = atoi(g->optarg);
            if (lb_ht_bytes < 0) lb_ht_bytes = -lb_ht_bytes;
        } else if (opt == 'q') {
            lb_ht_quiet = 1;
        } else if (opt == 'v') {
            lb_ht_verbose = 1;
        } else if (opt == 'f') {
            lb_ht_follow = 1;
        } else {
            return -1;
        }
    }
    *optind_out = g->optind;
    return 0;
}

int lb_ht_copy_bytes(lb_ctx_t *ctx, int argc, char **argv, int optind, int nbytes, int tail) {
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
            size_t off;
            if (lb_ht_from) off = nbytes > 0 ? (size_t)(nbytes - 1) : 0;
            else off = n > (size_t)nbytes ? n - (size_t)nbytes : 0;
            if (off > n) off = n;
            if (data && n) lb_write_all(ctx->fd_out, data + off, n - off);
        } else if (data) {
            size_t m;
            if (lb_ht_neg) m = n > (size_t)nbytes ? n - (size_t)nbytes : 0;
            else m = n < (size_t)nbytes ? n : (size_t)nbytes;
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
            size_t off;
            if (lb_ht_from) off = nbytes > 0 ? (size_t)(nbytes - 1) : 0;
            else off = n > (size_t)nbytes ? n - (size_t)nbytes : 0;
            if (off > n) off = n;
            if (data && n) lb_write_all(ctx->fd_out, data + off, n - off);
        } else if (data) {
            size_t m;
            if (lb_ht_neg) m = n > (size_t)nbytes ? n - (size_t)nbytes : 0;
            else m = n < (size_t)nbytes ? n : (size_t)nbytes;
            lb_write_all(ctx->fd_out, data, m);
        }
        free(data);
    }
    return 0;
}

int lb_foreach_input(lb_ctx_t *ctx, int argc, char **argv, int optind, lb_line_fn fn, void *ud,
                         int (*whole)(lb_ctx_t *, int, void *)) {
    int i, rc = 0;
    if (optind >= argc) {
        if (whole) return whole(ctx, ctx->fd_in, ud);
        return lb_read_lines(ctx->fd_in, fn, ctx, ud);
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
        } else if (lb_read_lines(fd, fn, ctx, ud) != 0) {
            rc = 1;
        }
        lb_close(fd);
    }
    return rc;
}

int lb_lines_add(lb_lines_t *ls, const char *line) {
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

int lb_collect_line(lb_ctx_t *ctx, const char *line, int lineno, void *ud) {
    (void)ctx;
    (void)lineno;
    return lb_lines_add(ud, line);
}

int lb_load_lines(lb_ctx_t *ctx, int argc, char **argv, int optind, lb_lines_t *ls) {
    int i;
    if (optind >= argc) return lb_read_lines(ctx->fd_in, lb_collect_line, ctx, ls);
    for (i = optind; i < argc; i++) {
        char path[LB_PATH_MAX];
        int fd;
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) return 1;
        fd = lb_open(path, LB_O_RDONLY, 0);
        if (fd < 0) return 1;
        if (lb_read_lines(fd, lb_collect_line, ctx, ls) != 0) {
            lb_close(fd);
            return 1;
        }
        lb_close(fd);
    }
    return 0;
}
