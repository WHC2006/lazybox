#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>

static int fail_cmd(lb_ctx_t *ctx, const char *name) {
    char line[256];
    snprintf(line, sizeof(line), "%s: %s\n", name, lb_last_error());
    lb_puts_fd(ctx->fd_err, line);
    return 1;
}

static char *slurp_fd(int fd, size_t *outn) {
    size_t cap = 4096, n = 0;
    char *buf = malloc(cap);
    if (!buf) return NULL;
    for (;;) {
        int r;
        if (n + 4096 + 1 > cap) {
            size_t nc;
            char *nb;
            if (lb_size_grow(cap, n + 4096 + 1, &nc) != 0) {
                free(buf);
                return NULL;
            }
            nb = realloc(buf, nc);
            if (!nb) {
                free(buf);
                return NULL;
            }
            buf = nb;
            cap = nc;
        }
        r = lb_read(fd, buf + n, 4096);
        if (r < 0) {
            free(buf);
            return NULL;
        }
        if (r == 0) break;
        n += (size_t)r;
    }
    buf[n] = 0;
    if (outn) *outn = n;
    return buf;
}

static char *slurp_arg(lb_ctx_t *ctx, const char *name, size_t *outn) {
    char path[LB_PATH_MAX];
    int fd;
    char *data;
    if (!name || strcmp(name, "-") == 0) return slurp_fd(ctx->fd_in, outn);
    if (lb_path_resolve(ctx, name, path, sizeof(path)) != 0) return NULL;
    fd = lb_open(path, LB_O_RDONLY, 0);
    if (fd < 0) return NULL;
    data = slurp_fd(fd, outn);
    lb_close(fd);
    return data;
}

static int write_path(lb_ctx_t *ctx, const char *name, const void *data, size_t n) {
    char path[LB_PATH_MAX];
    int fd;
    int rc;
    if (lb_path_resolve(ctx, name, path, sizeof(path)) != 0) return -1;
    fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0666);
    if (fd < 0) return -1;
    rc = lb_write_all(fd, data, n);
    lb_close(fd);
    return rc;
}

static const char *base_name(const char *path) {
    const char *s = path;
    const char *p;
    for (p = path; *p; p++) {
        if (*p == '/' || *p == '\\') s = p + 1;
    }
    return s;
}

static int mkdir_parents(const char *path) {
    char tmp[LB_PATH_MAX];
    size_t i;
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (i = 1; tmp[i]; i++) {
        if (tmp[i] == '/' || tmp[i] == '\\') {
            char save = tmp[i];
            tmp[i] = 0;
            if (tmp[0]) lb_mkdir(tmp);
            tmp[i] = save;
        }
    }
    return 0;
}

static int copy_bytes(const char *src, const char *dst) {
    int in, out;
    char buf[8192];
    in = lb_open(src, LB_O_RDONLY, 0);
    if (in < 0) return -1;
    out = lb_open(dst, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0666);
    if (out < 0) {
        lb_close(in);
        return -1;
    }
    for (;;) {
        int r = lb_read(in, buf, sizeof(buf));
        if (r < 0) {
            lb_close(in);
            lb_close(out);
            return -1;
        }
        if (r == 0) break;
        if (lb_write_all(out, buf, (size_t)r) != 0) {
            lb_close(in);
            lb_close(out);
            return -1;
        }
    }
    lb_close(in);
    lb_close(out);
    return 0;
}

typedef struct {
    char **v;
    int n;
    int cap;
} lines_t;

static int lines_push(lines_t *ls, const char *s, size_t n) {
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

static void lines_free(lines_t *ls) {
    int i;
    for (i = 0; i < ls->n; i++) free(ls->v[i]);
    free(ls->v);
}

static int split_lines(const char *data, size_t n, lines_t *ls) {
    size_t i = 0, start = 0;
    memset(ls, 0, sizeof(*ls));
    while (i < n) {
        if (data[i] == '\n') {
            size_t len = i - start;
            if (len && data[i - 1] == '\r') len--;
            if (lines_push(ls, data + start, len) != 0) return -1;
            start = i + 1;
        }
        i++;
    }
    if (start < n) {
        if (lines_push(ls, data + start, n - start) != 0) return -1;
    }
    return 0;
}

static int each_input(lb_ctx_t *ctx, int argc, char **argv, int start,
                      int (*fn)(lb_ctx_t *, const char *, size_t, void *), void *arg) {
    int i, rc = 0;
    if (start >= argc) {
        size_t n = 0;
        char *data = slurp_fd(ctx->fd_in, &n);
        if (!data) return 1;
        rc = fn(ctx, data, n, arg);
        free(data);
        return rc;
    }
    for (i = start; i < argc; i++) {
        size_t n = 0;
        char *data = slurp_arg(ctx, argv[i], &n);
        if (!data) {
            rc = 1;
            continue;
        }
        if (fn(ctx, data, n, arg) != 0) rc = 1;
        free(data);
    }
    return rc;
}

int lb_applet_pwd(lb_ctx_t *ctx, int argc, char **argv) {
    (void)argc;
    (void)argv;
    lb_puts_fd(ctx->fd_out, ctx->cwd);
    lb_puts_fd(ctx->fd_out, "\n");
    return 0;
}

int lb_applet_printenv(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0;
    if (lb_vars_ensure(ctx) != 0) return 1;
    if (argc < 2) {
        for (i = 0; i < ctx->var_n; i++) {
            if (!ctx->vars[i].exported) continue;
            lb_puts_fd(ctx->fd_out, ctx->vars[i].name);
            lb_puts_fd(ctx->fd_out, "=");
            lb_puts_fd(ctx->fd_out, ctx->vars[i].value);
            lb_puts_fd(ctx->fd_out, "\n");
        }
        return 0;
    }
    for (i = 1; i < argc; i++) {
        const char *val = NULL;
        if (lb_ctx_env_get(ctx, argv[i], &val) != 0 || !val) {
            rc = 1;
            continue;
        }
        lb_puts_fd(ctx->fd_out, val);
        lb_puts_fd(ctx->fd_out, "\n");
    }
    return rc;
}

static int is_int(const char *s, long *out) {
    char *end = NULL;
    long v;
    if (!s || !*s) return 0;
    v = strtol(s, &end, 10);
    if (!end || *end) return 0;
    *out = v;
    return 1;
}

int lb_applet_test(lb_ctx_t *ctx, int argc, char **argv) {
    int neg = 0;
    int status = 1;
    int n = argc - 1;
    char **a = argv + 1;
    /* BusyBox: `[` is test with a required closing `]`. */
    if (argv[0]) {
        const char *bn = argv[0];
        const char *p;
        for (p = bn; *p; p++) if (*p == '/' || *p == '\\') bn = p + 1;
        if (strcmp(bn, "[") == 0) {
            if (argc < 2 || strcmp(argv[argc - 1], "]") != 0) {
                lb_puts_fd(ctx->fd_err, "[: missing ]\n");
                return 2;
            }
            n = argc - 2;
        }
    }
    if (n > 0 && strcmp(a[0], "!") == 0) {
        neg = 1;
        a++;
        n--;
    }
    if (n == 0) status = 1;
    else if (n == 1) status = a[0][0] ? 0 : 1;
    else if (n == 2 && a[0][0] == '-') {
        char path[LB_PATH_MAX];
        lb_stat_t st;
        int exists;
        if (strcmp(a[0], "-z") == 0) status = a[1][0] ? 1 : 0;
        else if (strcmp(a[0], "-n") == 0) status = a[1][0] ? 0 : 1;
        else if (strcmp(a[0], "-e") == 0 || strcmp(a[0], "-f") == 0 || strcmp(a[0], "-d") == 0) {
            if (lb_path_resolve(ctx, a[1], path, sizeof(path)) != 0) status = 1;
            else {
                exists = lb_stat(path, &st) == 0;
                if (!exists) status = 1;
                else if (strcmp(a[0], "-e") == 0) status = 0;
                else if (strcmp(a[0], "-f") == 0) status = st.is_reg ? 0 : 1;
                else status = st.is_dir ? 0 : 1;
            }
        } else return 2;
    } else if (n == 3) {
        if (strcmp(a[1], "=") == 0) status = strcmp(a[0], a[2]) == 0 ? 0 : 1;
        else if (strcmp(a[1], "!=") == 0) status = strcmp(a[0], a[2]) != 0 ? 0 : 1;
        else {
            long x, y;
            if (!is_int(a[0], &x) || !is_int(a[2], &y)) return 2;
            if (strcmp(a[1], "-eq") == 0) status = x == y ? 0 : 1;
            else if (strcmp(a[1], "-ne") == 0) status = x != y ? 0 : 1;
            else if (strcmp(a[1], "-lt") == 0) status = x < y ? 0 : 1;
            else if (strcmp(a[1], "-gt") == 0) status = x > y ? 0 : 1;
            else return 2;
        }
    } else return 2;
    if (neg) status = status == 0 ? 1 : 0;
    return status;
}

int lb_applet_install(lb_ctx_t *ctx, int argc, char **argv) {
    const char *src = NULL, *dst = NULL;
    int mode = -1;
    int make_dir = 0;
    int i;
    char sp[LB_PATH_MAX], dp[LB_PATH_MAX];
    lb_stat_t st;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-m") == 0 && i + 1 < argc) {
            mode = (int)strtol(argv[++i], NULL, 8);
        } else if (strcmp(argv[i], "-D") == 0) {
            make_dir = 1;
        } else if (strcmp(argv[i], "-d") == 0) {
            make_dir = 1;
            if (!src) {
                src = argv[i];
            }
        } else if (!src) src = argv[i];
        else dst = argv[i];
    }
    if (make_dir && src && !dst && strcmp(src, "-d") != 0) {
        if (lb_path_resolve(ctx, src, dp, sizeof(dp)) != 0) return 1;
        if (lb_mkdir(dp) != 0) return fail_cmd(ctx, "install");
        if (mode >= 0) lb_chmod(dp, (unsigned)mode);
        return 0;
    }
    if (argc > 1 && strcmp(argv[1], "-d") == 0) {
        for (i = 2; i < argc; i++) {
            if (argv[i][0] == '-') {
                if (strcmp(argv[i], "-m") == 0) i++;
                continue;
            }
            if (lb_path_resolve(ctx, argv[i], dp, sizeof(dp)) != 0) return 1;
            if (lb_mkdir(dp) != 0) return fail_cmd(ctx, "install");
            if (mode >= 0) lb_chmod(dp, (unsigned)mode);
        }
        return 0;
    }
    if (!src || !dst) {
        lb_puts_fd(ctx->fd_err, "install: missing operand\n");
        return 1;
    }
    if (lb_path_resolve(ctx, src, sp, sizeof(sp)) != 0) return 1;
    if (lb_path_resolve(ctx, dst, dp, sizeof(dp)) != 0) return 1;
    if (lb_stat(dp, &st) == 0 && st.is_dir) {
        char joined[LB_PATH_MAX];
        if (lb_path_join(dp, base_name(sp), joined, sizeof(joined)) != 0) return 1;
        snprintf(dp, sizeof(dp), "%s", joined);
    }
    if (make_dir) mkdir_parents(dp);
    if (copy_bytes(sp, dp) != 0) return fail_cmd(ctx, "install");
    if (mode >= 0 && lb_chmod(dp, (unsigned)mode) != 0) return fail_cmd(ctx, "install");
    return 0;
}

int lb_applet_mkfifo(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0;
    if (argc < 2) return 1;
    for (i = 1; i < argc; i++) {
        char path[LB_PATH_MAX];
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0 || lb_mkfifo(path, 0666) != 0) {
            fail_cmd(ctx, "mkfifo");
            rc = 1;
        }
    }
    return rc;
}

int lb_applet_unlink(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    if (argc != 2) return 1;
    if (lb_path_resolve(ctx, argv[1], path, sizeof(path)) != 0) return 1;
    if (lb_unlink(path) != 0) return fail_cmd(ctx, "unlink");
    return 0;
}

int lb_applet_link(lb_ctx_t *ctx, int argc, char **argv) {
    char a[LB_PATH_MAX], b[LB_PATH_MAX];
    if (argc != 3) return 1;
    if (lb_path_resolve(ctx, argv[1], a, sizeof(a)) != 0) return 1;
    if (lb_path_resolve(ctx, argv[2], b, sizeof(b)) != 0) return 1;
    if (lb_link(a, b) != 0) return fail_cmd(ctx, "link");
    return 0;
}

int lb_applet_truncate(lb_ctx_t *ctx, int argc, char **argv) {
    long long size = -1;
    int i, rc = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-s") == 0 && i + 1 < argc) {
            size = strtoll(argv[++i], NULL, 10);
        } else if (argv[i][0] == '-' && argv[i][1] == 's') {
            size = strtoll(argv[i] + 2, NULL, 10);
        }
    }
    if (size < 0) {
        lb_puts_fd(ctx->fd_err, "truncate: need -s size\n");
        return 1;
    }
    for (i = 1; i < argc; i++) {
        char path[LB_PATH_MAX];
        if (strcmp(argv[i], "-s") == 0) {
            i++;
            continue;
        }
        if (argv[i][0] == '-') continue;
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0 || lb_truncate(path, size) != 0) {
            fail_cmd(ctx, "truncate");
            rc = 1;
        }
    }
    return rc;
}

int lb_applet_fsync(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0;
    if (argc < 2) return 1;
    for (i = 1; i < argc; i++) {
        char path[LB_PATH_MAX];
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0 || lb_fsync_path(path) != 0) {
            fail_cmd(ctx, "fsync");
            rc = 1;
        }
    }
    return rc;
}

static int do_tac(lb_ctx_t *ctx, const char *data, size_t n, void *arg) {
    lines_t ls;
    int i;
    (void)arg;
    if (split_lines(data, n, &ls) != 0) return 1;
    for (i = ls.n - 1; i >= 0; i--) {
        lb_puts_fd(ctx->fd_out, ls.v[i]);
        lb_puts_fd(ctx->fd_out, "\n");
    }
    lines_free(&ls);
    return 0;
}

int lb_applet_tac(lb_ctx_t *ctx, int argc, char **argv) {
    return each_input(ctx, argc, argv, 1, do_tac, NULL);
}

static int nl_all;

static int do_nl_all(lb_ctx_t *ctx, const char *data, size_t n, void *arg) {
    lines_t ls;
    int i, num = 1;
    (void)arg;
    if (split_lines(data, n, &ls) != 0) return 1;
    for (i = 0; i < ls.n; i++) {
        char line[32];
        if (nl_all || ls.v[i][0]) {
            snprintf(line, sizeof(line), "%6d\t", num++);
            lb_puts_fd(ctx->fd_out, line);
        }
        lb_puts_fd(ctx->fd_out, ls.v[i]);
        lb_puts_fd(ctx->fd_out, "\n");
    }
    lines_free(&ls);
    return 0;
}

int lb_applet_nl(lb_ctx_t *ctx, int argc, char **argv) {
    int start = 1;
    nl_all = 0;
    if (argc >= 3 && strcmp(argv[1], "-b") == 0 && strcmp(argv[2], "a") == 0) {
        nl_all = 1;
        start = 3;
    }
    return each_input(ctx, argc, argv, start, do_nl_all, NULL);
}

int lb_applet_paste(lb_ctx_t *ctx, int argc, char **argv) {
    const char *delim = "\t";
    int start = 1;
    lines_t *files;
    int nf = 0, i, row, rows = 0;
    if (argc >= 3 && strcmp(argv[1], "-d") == 0) {
        delim = argv[2];
        start = 3;
    }
    if (start >= argc) {
        size_t n = 0;
        char *data = slurp_fd(ctx->fd_in, &n);
        lines_t ls;
        if (!data) return 1;
        if (split_lines(data, n, &ls) != 0) {
            free(data);
            return 1;
        }
        for (i = 0; i < ls.n; i++) {
            if (i) lb_puts_fd(ctx->fd_out, delim);
            lb_puts_fd(ctx->fd_out, ls.v[i]);
        }
        if (ls.n) lb_puts_fd(ctx->fd_out, "\n");
        lines_free(&ls);
        free(data);
        return 0;
    }
    nf = argc - start;
    files = calloc((size_t)nf, sizeof(lines_t));
    if (!files) return 1;
    for (i = 0; i < nf; i++) {
        size_t n = 0;
        char *data = slurp_arg(ctx, argv[start + i], &n);
        if (!data || split_lines(data, n, &files[i]) != 0) {
            free(data);
            continue;
        }
        free(data);
        if (files[i].n > rows) rows = files[i].n;
    }
    if (nf == 1) {
        for (i = 0; i < files[0].n; i++) {
            lb_puts_fd(ctx->fd_out, files[0].v[i]);
            lb_puts_fd(ctx->fd_out, "\n");
        }
    } else {
        for (row = 0; row < rows; row++) {
            for (i = 0; i < nf; i++) {
                if (i) lb_puts_fd(ctx->fd_out, delim);
                if (row < files[i].n) lb_puts_fd(ctx->fd_out, files[i].v[row]);
            }
            lb_puts_fd(ctx->fd_out, "\n");
        }
    }
    for (i = 0; i < nf; i++) lines_free(&files[i]);
    free(files);
    return 0;
}

static int do_fold(lb_ctx_t *ctx, const char *data, size_t n, void *arg) {
    int width = arg ? *(int *)arg : 80;
    int col = 0;
    size_t i;
    if (width < 1) width = 80;
    for (i = 0; i < n; i++) {
        if (data[i] == '\n') {
            lb_write_all(ctx->fd_out, data + i, 1);
            col = 0;
            continue;
        }
        if (col >= width) {
            lb_puts_fd(ctx->fd_out, "\n");
            col = 0;
        }
        lb_write_all(ctx->fd_out, data + i, 1);
        col++;
    }
    return 0;
}

int lb_applet_fold(lb_ctx_t *ctx, int argc, char **argv) {
    int width = 80;
    int start = 1;
    if (argc >= 3 && strcmp(argv[1], "-w") == 0) {
        width = atoi(argv[2]);
        start = 3;
    } else if (argc >= 2 && strncmp(argv[1], "-w", 2) == 0 && argv[1][2]) {
        width = atoi(argv[1] + 2);
        start = 2;
    }
    return each_input(ctx, argc, argv, start, do_fold, &width);
}

static int do_expand(lb_ctx_t *ctx, const char *data, size_t n, void *arg) {
    int col = 0;
    size_t i;
    (void)arg;
    for (i = 0; i < n; i++) {
        if (data[i] == '\t') {
            int spaces = 8 - (col % 8);
            while (spaces--) {
                lb_puts_fd(ctx->fd_out, " ");
                col++;
            }
        } else {
            lb_write_all(ctx->fd_out, data + i, 1);
            if (data[i] == '\n') col = 0;
            else col++;
        }
    }
    return 0;
}

int lb_applet_expand(lb_ctx_t *ctx, int argc, char **argv) {
    return each_input(ctx, argc, argv, 1, do_expand, NULL);
}

static int do_unexpand(lb_ctx_t *ctx, const char *data, size_t n, void *arg) {
    size_t i = 0;
    int col = 0;
    (void)arg;
    while (i < n) {
        if (data[i] == ' ') {
            int start_col = col;
            int spaces = 0;
            while (i < n && data[i] == ' ') {
                spaces++;
                col++;
                i++;
                if (col % 8 == 0 && spaces > 1) {
                    lb_puts_fd(ctx->fd_out, "\t");
                    spaces = 0;
                    start_col = col;
                }
            }
            (void)start_col;
            while (spaces--) lb_puts_fd(ctx->fd_out, " ");
            continue;
        }
        lb_write_all(ctx->fd_out, data + i, 1);
        if (data[i] == '\n') col = 0;
        else if (data[i] == '\t') col += 8 - (col % 8);
        else col++;
        i++;
    }
    return 0;
}

int lb_applet_unexpand(lb_ctx_t *ctx, int argc, char **argv) {
    return each_input(ctx, argc, argv, 1, do_unexpand, NULL);
}

static int do_rev(lb_ctx_t *ctx, const char *data, size_t n, void *arg) {
    lines_t ls;
    int i;
    (void)arg;
    if (split_lines(data, n, &ls) != 0) return 1;
    for (i = 0; i < ls.n; i++) {
        size_t len = strlen(ls.v[i]);
        size_t a = 0, b = len;
        while (b > a) {
            char c = ls.v[i][a];
            ls.v[i][a] = ls.v[i][b - 1];
            ls.v[i][b - 1] = c;
            a++;
            b--;
        }
        lb_puts_fd(ctx->fd_out, ls.v[i]);
        lb_puts_fd(ctx->fd_out, "\n");
    }
    lines_free(&ls);
    return 0;
}

int lb_applet_rev(lb_ctx_t *ctx, int argc, char **argv) {
    return each_input(ctx, argc, argv, 1, do_rev, NULL);
}

int lb_applet_comm(lb_ctx_t *ctx, int argc, char **argv) {
    int show1 = 1, show2 = 1, show3 = 1;
    int i = 1;
    lines_t a, b;
    size_t na = 0, nb = 0;
    char *da, *db;
    int ia = 0, ib = 0;
    while (i < argc && argv[i][0] == '-' && argv[i][1]) {
        const char *p = argv[i] + 1;
        for (; *p; p++) {
            if (*p == '1') show1 = 0;
            else if (*p == '2') show2 = 0;
            else if (*p == '3') show3 = 0;
        }
        i++;
    }
    if (i + 1 >= argc) return 1;
    da = slurp_arg(ctx, argv[i], &na);
    db = slurp_arg(ctx, argv[i + 1], &nb);
    if (!da || !db) {
        free(da);
        free(db);
        return 1;
    }
    split_lines(da, na, &a);
    split_lines(db, nb, &b);
    free(da);
    free(db);
    while (ia < a.n || ib < b.n) {
        int cmp;
        if (ia >= a.n) cmp = 1;
        else if (ib >= b.n) cmp = -1;
        else cmp = strcmp(a.v[ia], b.v[ib]);
        if (cmp < 0) {
            if (show1) {
                lb_puts_fd(ctx->fd_out, a.v[ia]);
                lb_puts_fd(ctx->fd_out, "\n");
            }
            ia++;
        } else if (cmp > 0) {
            if (show2) {
                if (show1) lb_puts_fd(ctx->fd_out, "\t");
                lb_puts_fd(ctx->fd_out, b.v[ib]);
                lb_puts_fd(ctx->fd_out, "\n");
            }
            ib++;
        } else {
            if (show3) {
                if (show1) lb_puts_fd(ctx->fd_out, "\t");
                if (show2) lb_puts_fd(ctx->fd_out, "\t");
                lb_puts_fd(ctx->fd_out, a.v[ia]);
                lb_puts_fd(ctx->fd_out, "\n");
            }
            ia++;
            ib++;
        }
    }
    lines_free(&a);
    lines_free(&b);
    return 0;
}

int lb_applet_split(lb_ctx_t *ctx, int argc, char **argv) {
    int lines_per = 1000;
    int bytes_per = 0;
    const char *prefix = "x";
    const char *input = NULL;
    int i;
    size_t n = 0;
    char *data;
    lines_t ls;
    int idx = 0;
    int file_no = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-l") == 0 && i + 1 < argc) lines_per = atoi(argv[++i]);
        else if (strcmp(argv[i], "-b") == 0 && i + 1 < argc) bytes_per = atoi(argv[++i]);
        else if (!input) input = argv[i];
        else prefix = argv[i];
    }
    if (lines_per < 1) lines_per = 1000;
    data = input ? slurp_arg(ctx, input, &n) : slurp_fd(ctx->fd_in, &n);
    if (!data) return 1;
    if (bytes_per > 0) {
        size_t off = 0;
        int file_no_b = 0;
        while (off < n || (n == 0 && file_no_b == 0)) {
            char name[LB_PATH_MAX];
            size_t take = n - off;
            int a = file_no_b / 26;
            int b = file_no_b % 26;
            if (take > (size_t)bytes_per) take = (size_t)bytes_per;
            if (a > 25) a = 25;
            snprintf(name, sizeof(name), "%s%c%c", prefix, 'a' + a, 'a' + b);
            if (write_path(ctx, name, data + off, take) != 0) {
                free(data);
                return 1;
            }
            off += take;
            file_no_b++;
            if (n == 0) break;
        }
        free(data);
        return 0;
    }
    if (split_lines(data, n, &ls) != 0) {
        free(data);
        return 1;
    }
    free(data);
    while (idx < ls.n || (ls.n == 0 && file_no == 0)) {
        char name[LB_PATH_MAX];
        char *out = NULL;
        size_t used = 0, cap = 0;
        int count = 0;
        int a = file_no / 26;
        int b = file_no % 26;
        if (a > 25) a = 25;
        snprintf(name, sizeof(name), "%s%c%c", prefix, 'a' + a, 'a' + b);
        while (idx < ls.n && count < lines_per) {
            size_t len = strlen(ls.v[idx]);
            if (used + len + 2 > cap) {
                size_t nc = cap ? cap * 2 : 256;
                char *nb;
                while (nc < used + len + 2) nc *= 2;
                nb = realloc(out, nc);
                if (!nb) {
                    free(out);
                    lines_free(&ls);
                    return 1;
                }
                out = nb;
                cap = nc;
            }
            memcpy(out + used, ls.v[idx], len);
            used += len;
            out[used++] = '\n';
            idx++;
            count++;
        }
        if (write_path(ctx, name, out ? out : "", used) != 0) {
            free(out);
            lines_free(&ls);
            return 1;
        }
        free(out);
        file_no++;
        if (ls.n == 0) break;
    }
    lines_free(&ls);
    return 0;
}

int lb_applet_cmp(lb_ctx_t *ctx, int argc, char **argv) {
    int silent = 0;
    const char *fa = NULL, *fb = NULL;
    int i;
    size_t na = 0, nb = 0;
    char *da, *db;
    size_t n, k;
    size_t line = 1;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-s") == 0) silent = 1;
        else if (!fa) fa = argv[i];
        else fb = argv[i];
    }
    if (!fa || !fb) return 2;
    da = slurp_arg(ctx, fa, &na);
    db = slurp_arg(ctx, fb, &nb);
    if (!da || !db) {
        free(da);
        free(db);
        return 2;
    }
    n = na < nb ? na : nb;
    for (k = 0; k < n; k++) {
        if (da[k] != db[k]) {
            if (!silent) {
                char msg[256];
                snprintf(msg, sizeof(msg), "%s %s differ: char %zu, line %zu\n", fa, fb, k + 1, line);
                lb_puts_fd(ctx->fd_out, msg);
            }
            free(da);
            free(db);
            return 1;
        }
        if (da[k] == '\n') line++;
    }
    if (na != nb) {
        if (!silent) {
            char msg[256];
            snprintf(msg, sizeof(msg), "cmp: EOF on %s\n", na < nb ? fa : fb);
            lb_puts_fd(ctx->fd_err, msg);
        }
        free(da);
        free(db);
        return 1;
    }
    free(da);
    free(db);
    return 0;
}

static int do_strings(lb_ctx_t *ctx, const char *data, size_t n, void *arg) {
    int min = arg ? *(int *)arg : 4;
    size_t i = 0;
    if (min < 1) min = 4;
    while (i < n) {
        size_t start = i;
        while (i < n && (unsigned char)data[i] >= 32 && (unsigned char)data[i] < 127) i++;
        if ((int)(i - start) >= min) {
            lb_write_all(ctx->fd_out, data + start, i - start);
            lb_puts_fd(ctx->fd_out, "\n");
        }
        if (i < n) i++;
    }
    return 0;
}

int lb_applet_strings(lb_ctx_t *ctx, int argc, char **argv) {
    int min = 4;
    int start = 1;
    if (argc >= 3 && strcmp(argv[1], "-n") == 0) {
        min = atoi(argv[2]);
        start = 3;
    }
    return each_input(ctx, argc, argv, start, do_strings, &min);
}

static void dump_hex(lb_ctx_t *ctx, const unsigned char *data, size_t n, int canonical) {
    size_t off = 0;
    while (off < n) {
        char line[128];
        size_t chunk = n - off > 16 ? 16 : n - off;
        size_t i;
        int pos = 0;
        pos += snprintf(line + pos, sizeof(line) - (size_t)pos, "%08zx", off);
        for (i = 0; i < 16; i++) {
            if (canonical && i == 8) line[pos++] = ' ';
            if (i < chunk) pos += snprintf(line + pos, sizeof(line) - (size_t)pos, " %02x", data[off + i]);
            else pos += snprintf(line + pos, sizeof(line) - (size_t)pos, "   ");
        }
        if (canonical) {
            line[pos++] = ' ';
            line[pos++] = ' ';
            line[pos++] = '|';
            for (i = 0; i < chunk; i++) {
                unsigned char c = data[off + i];
                line[pos++] = (c >= 32 && c < 127) ? (char)c : '.';
            }
            line[pos++] = '|';
        }
        line[pos++] = '\n';
        line[pos] = 0;
        lb_puts_fd(ctx->fd_out, line);
        off += chunk;
    }
    if (canonical) {
        char end[16];
        snprintf(end, sizeof(end), "%08zx\n", n);
        lb_puts_fd(ctx->fd_out, end);
    }
}

static int dump_inputs(lb_ctx_t *ctx, int argc, char **argv, int start, int canonical) {
    int i;
    if (start >= argc) {
        size_t n = 0;
        char *data = slurp_fd(ctx->fd_in, &n);
        if (!data) return 1;
        dump_hex(ctx, (unsigned char *)data, n, canonical);
        free(data);
        return 0;
    }
    for (i = start; i < argc; i++) {
        size_t n = 0;
        char *data;
        if (strcmp(argv[i], "-C") == 0) continue;
        data = slurp_arg(ctx, argv[i], &n);
        if (!data) return 1;
        dump_hex(ctx, (unsigned char *)data, n, canonical);
        free(data);
    }
    return 0;
}

int lb_applet_od(lb_ctx_t *ctx, int argc, char **argv) {
    /* od [-A n|d|x|o] [-t x1|x2|x4|c|d1|o1|a] [-c|-x|-o|-d] [-v] [FILE] */
    int i, start = argc;
    char addr_fmt = 'o'; /* GNU default: octal offset */
    char type = 'o';     /* GNU default: -t o2 */
    int width = 2;
    size_t skip = 0;
    long limit = -1;
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1] || strcmp(a, "-") == 0) { start = i; break; }
        if (strcmp(a, "--") == 0) { start = i + 1; break; }
        {
            int j;
            for (j = 1; a[j]; j++) {
                if (a[j] == 'c') { type = 'c'; width = 1; }
                else if (a[j] == 'x') { type = 'x'; width = 2; }
                else if (a[j] == 'o') { type = 'o'; width = 2; }
                else if (a[j] == 'd') { type = 'd'; width = 2; }
                else if (a[j] == 'v') { /* show all, we always do */ }
                else if (a[j] == 'A' || a[j] == 't' || a[j] == 'j' || a[j] == 'N') {
                    const char *val = a[j + 1] ? a + j + 1 : (i + 1 < argc ? argv[++i] : NULL);
                    if (!val) {
                        lb_puts_fd(ctx->fd_err, "od: option requires an argument\n");
                        return 1;
                    }
                    if (a[j] == 'A') addr_fmt = val[0];
                    else if (a[j] == 'j') skip = (size_t)strtoul(val, NULL, 0);
                    else if (a[j] == 'N') limit = strtol(val, NULL, 0);
                    else {
                        type = val[0];
                        width = val[1] >= '1' && val[1] <= '8' ? val[1] - '0' : 1;
                        if (type == 'c' || type == 'a') width = 1;
                    }
                    break;
                } else {
                    lb_puts_fd(ctx->fd_err, "od: invalid option\n");
                    return 1;
                }
            }
        }
    }
    {
        size_t n = 0, off;
        char *data;
        if (start < argc) data = slurp_arg(ctx, argv[start], &n);
        else data = slurp_fd(ctx->fd_in, &n);
        if (!data) return 1;
        if (skip > n) skip = n;
        data += skip;
        n -= skip;
        if (limit >= 0 && (size_t)limit < n) n = (size_t)limit;
        for (off = 0; off < n; off += 16) {
            size_t chunk = n - off > 16 ? 16 : n - off;
            size_t k;
            char line[512];
            int pos = 0;
            if (addr_fmt == 'd') pos += snprintf(line + pos, sizeof(line) - (size_t)pos, "%07zu", off + skip);
            else if (addr_fmt == 'x') pos += snprintf(line + pos, sizeof(line) - (size_t)pos, "%06zx", off + skip);
            else if (addr_fmt != 'n') pos += snprintf(line + pos, sizeof(line) - (size_t)pos, "%07zo", off + skip);
            for (k = 0; k < chunk; k += (size_t)width) {
                unsigned long v = 0;
                int b;
                for (b = width - 1; b >= 0; b--) {
                    v <<= 8;
                    if (k + (size_t)b < chunk) v |= (unsigned char)data[off + k + (size_t)b];
                }
                if (type == 'c' || type == 'a') {
                    unsigned char c = (unsigned char)data[off + k];
                    if (c == '\n') pos += snprintf(line + pos, sizeof(line) - (size_t)pos, "  \\n");
                    else if (c == '\t') pos += snprintf(line + pos, sizeof(line) - (size_t)pos, "  \\t");
                    else if (c == '\0') pos += snprintf(line + pos, sizeof(line) - (size_t)pos, "  \\0");
                    else if (c >= 32 && c < 127) pos += snprintf(line + pos, sizeof(line) - (size_t)pos, "   %c", c);
                    else pos += snprintf(line + pos, sizeof(line) - (size_t)pos, " %03o", c);
                } else if (type == 'x') {
                    pos += snprintf(line + pos, sizeof(line) - (size_t)pos, " %0*lx", width * 2, v);
                } else if (type == 'd') {
                    pos += snprintf(line + pos, sizeof(line) - (size_t)pos, " %0*lu", width == 1 ? 3 : width == 2 ? 5 : 10, v);
                } else {
                    pos += snprintf(line + pos, sizeof(line) - (size_t)pos, " %0*lo", width == 1 ? 3 : width == 2 ? 6 : 11, v);
                }
            }
            line[pos++] = '\n';
            line[pos] = 0;
            lb_puts_fd(ctx->fd_out, line);
        }
        if (addr_fmt != 'n') {
            char end[32];
            if (addr_fmt == 'd') snprintf(end, sizeof(end), "%07zu\n", n + skip);
            else if (addr_fmt == 'x') snprintf(end, sizeof(end), "%06zx\n", n + skip);
            else snprintf(end, sizeof(end), "%07zo\n", n + skip);
            lb_puts_fd(ctx->fd_out, end);
        }
        free(data - skip);
        return 0;
    }
}

int lb_applet_hexdump(lb_ctx_t *ctx, int argc, char **argv) {
    int canonical = 0;
    int i;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-C") == 0) canonical = 1;
    }
    return dump_inputs(ctx, argc, argv, 1, canonical);
}

int lb_applet_hd(lb_ctx_t *ctx, int argc, char **argv) {
    return dump_inputs(ctx, argc, argv, 1, 1);
}

static unsigned long cksum_bytes(const unsigned char *p, size_t n) {
    unsigned long crc = 0;
    size_t i, len = n;
    for (i = 0; i < n; i++) {
        int b;
        crc ^= (unsigned long)p[i] << 24;
        for (b = 0; b < 8; b++) {
            if (crc & 0x80000000UL) crc = ((crc << 1) ^ 0x04C11DB7UL) & 0xffffffffUL;
            else crc = (crc << 1) & 0xffffffffUL;
        }
    }
    while (len) {
        int b;
        crc ^= (len & 0xff) << 24;
        for (b = 0; b < 8; b++) {
            if (crc & 0x80000000UL) crc = ((crc << 1) ^ 0x04C11DB7UL) & 0xffffffffUL;
            else crc = (crc << 1) & 0xffffffffUL;
        }
        len >>= 8;
    }
    return (~crc) & 0xffffffffUL;
}

static int sum_one(lb_ctx_t *ctx, const char *name, int bsd) {
    size_t n = 0;
    char *data = name ? slurp_arg(ctx, name, &n) : slurp_fd(ctx->fd_in, &n);
    char line[LB_PATH_MAX + 64];
    if (!data) return 1;
    if (bsd) {
        unsigned sum = 0;
        size_t i;
        unsigned blocks;
        for (i = 0; i < n; i++) {
            sum = (sum >> 1) | ((sum & 1) << 15);
            sum = (sum + (unsigned char)data[i]) & 0xffff;
        }
        blocks = (unsigned)((n + 1023) / 1024);
        if (name) snprintf(line, sizeof(line), "%05u %5u %s\n", sum, blocks, name);
        else snprintf(line, sizeof(line), "%05u %5u\n", sum, blocks);
    } else {
        unsigned long crc = cksum_bytes((unsigned char *)data, n);
        if (name) snprintf(line, sizeof(line), "%lu %zu %s\n", crc, n, name);
        else snprintf(line, sizeof(line), "%lu %zu\n", crc, n);
    }
    free(data);
    lb_puts_fd(ctx->fd_out, line);
    return 0;
}

int lb_applet_cksum(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0;
    if (argc < 2) return sum_one(ctx, NULL, 0);
    for (i = 1; i < argc; i++) {
        if (sum_one(ctx, argv[i], 0) != 0) rc = 1;
    }
    return rc;
}

int lb_applet_sum(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0;
    if (argc < 2) return sum_one(ctx, NULL, 1);
    for (i = 1; i < argc; i++) {
        if (sum_one(ctx, argv[i], 1) != 0) rc = 1;
    }
    return rc;
}

typedef struct {
    uint32_t h[5];
    uint64_t bits;
    unsigned char buf[64];
    size_t used;
} sha1_t;

static uint32_t rotl32(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }

static void sha1_init(sha1_t *s) {
    s->h[0] = 0x67452301;
    s->h[1] = 0xefcdab89;
    s->h[2] = 0x98badcfe;
    s->h[3] = 0x10325476;
    s->h[4] = 0xc3d2e1f0;
    s->bits = 0;
    s->used = 0;
}

static void sha1_block(sha1_t *s, const unsigned char *p) {
    uint32_t w[80], a, b, c, d, e;
    int i;
    for (i = 0; i < 16; i++) {
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
               ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
    }
    for (i = 16; i < 80; i++) w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3]; e = s->h[4];
    for (i = 0; i < 80; i++) {
        uint32_t f, k, t;
        if (i < 20) {
            f = (b & c) | ((~b) & d);
            k = 0x5a827999;
        } else if (i < 40) {
            f = b ^ c ^ d;
            k = 0x6ed9eba1;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8f1bbcdc;
        } else {
            f = b ^ c ^ d;
            k = 0xca62c1d6;
        }
        t = rotl32(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = rotl32(b, 30);
        b = a;
        a = t;
    }
    s->h[0] += a;
    s->h[1] += b;
    s->h[2] += c;
    s->h[3] += d;
    s->h[4] += e;
}

static void sha1_update(sha1_t *s, const unsigned char *p, size_t n) {
    s->bits += (uint64_t)n * 8;
    while (n) {
        size_t room = 64 - s->used;
        size_t take = n < room ? n : room;
        memcpy(s->buf + s->used, p, take);
        s->used += take;
        p += take;
        n -= take;
        if (s->used == 64) {
            sha1_block(s, s->buf);
            s->used = 0;
        }
    }
}

static void sha1_final(sha1_t *s, unsigned char out[20]) {
    uint64_t bits = s->bits;
    int i;
    s->buf[s->used++] = 0x80;
    if (s->used > 56) {
        while (s->used < 64) s->buf[s->used++] = 0;
        sha1_block(s, s->buf);
        s->used = 0;
    }
    while (s->used < 56) s->buf[s->used++] = 0;
    for (i = 7; i >= 0; i--) s->buf[s->used++] = (unsigned char)(bits >> (i * 8));
    sha1_block(s, s->buf);
    for (i = 0; i < 5; i++) {
        out[i * 4] = (unsigned char)(s->h[i] >> 24);
        out[i * 4 + 1] = (unsigned char)(s->h[i] >> 16);
        out[i * 4 + 2] = (unsigned char)(s->h[i] >> 8);
        out[i * 4 + 3] = (unsigned char)s->h[i];
    }
}

typedef struct {
    uint64_t h[8];
    uint64_t bits;
    unsigned char buf[128];
    size_t used;
} sha512_t;

static uint64_t rotr64(uint64_t x, int n) { return (x >> n) | (x << (64 - n)); }

static void sha512_init(sha512_t *s) {
    static const uint64_t iv[8] = {
        0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
        0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL
    };
    memcpy(s->h, iv, sizeof(iv));
    s->bits = 0;
    s->used = 0;
}

static void sha512_block(sha512_t *s, const unsigned char *p) {
    static const uint64_t k[80] = {
        0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
        0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
        0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
        0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
        0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
        0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
        0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
        0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
        0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
        0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
        0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
        0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
        0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
        0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
        0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
        0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
        0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
        0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
        0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
        0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL
    };
    uint64_t w[80], a, b, c, d, e, f, g, h;
    int i;
    for (i = 0; i < 16; i++) {
        w[i] = ((uint64_t)p[i * 8] << 56) | ((uint64_t)p[i * 8 + 1] << 48) |
               ((uint64_t)p[i * 8 + 2] << 40) | ((uint64_t)p[i * 8 + 3] << 32) |
               ((uint64_t)p[i * 8 + 4] << 24) | ((uint64_t)p[i * 8 + 5] << 16) |
               ((uint64_t)p[i * 8 + 6] << 8) | (uint64_t)p[i * 8 + 7];
    }
    for (i = 16; i < 80; i++) {
        uint64_t s0 = rotr64(w[i - 15], 1) ^ rotr64(w[i - 15], 8) ^ (w[i - 15] >> 7);
        uint64_t s1 = rotr64(w[i - 2], 19) ^ rotr64(w[i - 2], 61) ^ (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3];
    e = s->h[4]; f = s->h[5]; g = s->h[6]; h = s->h[7];
    for (i = 0; i < 80; i++) {
        uint64_t S1 = rotr64(e, 14) ^ rotr64(e, 18) ^ rotr64(e, 41);
        uint64_t ch = (e & f) ^ ((~e) & g);
        uint64_t t1 = h + S1 + ch + k[i] + w[i];
        uint64_t S0 = rotr64(a, 28) ^ rotr64(a, 34) ^ rotr64(a, 39);
        uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint64_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d;
    s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}

static void sha512_update(sha512_t *s, const unsigned char *p, size_t n) {
    s->bits += (uint64_t)n * 8;
    while (n) {
        size_t room = 128 - s->used;
        size_t take = n < room ? n : room;
        memcpy(s->buf + s->used, p, take);
        s->used += take;
        p += take;
        n -= take;
        if (s->used == 128) {
            sha512_block(s, s->buf);
            s->used = 0;
        }
    }
}

static void sha512_final(sha512_t *s, unsigned char out[64]) {
    uint64_t bits = s->bits;
    int i;
    s->buf[s->used++] = 0x80;
    if (s->used > 112) {
        while (s->used < 128) s->buf[s->used++] = 0;
        sha512_block(s, s->buf);
        s->used = 0;
    }
    while (s->used < 112) s->buf[s->used++] = 0;
    while (s->used < 120) s->buf[s->used++] = 0;
    for (i = 7; i >= 0; i--) s->buf[s->used++] = (unsigned char)(bits >> (i * 8));
    sha512_block(s, s->buf);
    for (i = 0; i < 8; i++) {
        int j;
        for (j = 0; j < 8; j++) out[i * 8 + j] = (unsigned char)(s->h[i] >> (56 - j * 8));
    }
}

static int hash_print(lb_ctx_t *ctx, int argc, char **argv, int which) {
    int i, rc = 0;
    int count = argc < 2 ? 1 : argc - 1;
    for (i = 0; i < count; i++) {
        const char *name = argc < 2 ? NULL : argv[i + 1];
        size_t n = 0;
        char *data = name ? slurp_arg(ctx, name, &n) : slurp_fd(ctx->fd_in, &n);
        unsigned char out[64];
        int len = which == 1 ? 20 : 64;
        int k;
        char hex[140];
        if (!data) {
            rc = 1;
            continue;
        }
        if (which == 1) {
            sha1_t s;
            sha1_init(&s);
            sha1_update(&s, (unsigned char *)data, n);
            sha1_final(&s, out);
        } else {
            sha512_t s;
            sha512_init(&s);
            sha512_update(&s, (unsigned char *)data, n);
            sha512_final(&s, out);
        }
        free(data);
        for (k = 0; k < len; k++) snprintf(hex + k * 2, 3, "%02x", out[k]);
        lb_puts_fd(ctx->fd_out, hex);
        lb_puts_fd(ctx->fd_out, "  ");
        lb_puts_fd(ctx->fd_out, name ? name : "-");
        lb_puts_fd(ctx->fd_out, "\n");
    }
    return rc;
}

int lb_applet_sha1sum(lb_ctx_t *ctx, int argc, char **argv) {
    return hash_print(ctx, argc, argv, 1);
}

int lb_applet_sha512sum(lb_ctx_t *ctx, int argc, char **argv) {
    return hash_print(ctx, argc, argv, 2);
}

static const char b64tab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static const char b32tab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";

static int b64_val(int c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static int b32_val(int c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a';
    if (c >= '2' && c <= '7') return c - '2' + 26;
    return -1;
}

static void b64_encode(lb_ctx_t *ctx, const unsigned char *data, size_t n) {
    size_t i;
    int col = 0;
    for (i = 0; i < n; i += 3) {
        unsigned v = (unsigned)data[i] << 16;
        int left = (int)(n - i);
        char out[4];
        if (left > 1) v |= (unsigned)data[i + 1] << 8;
        if (left > 2) v |= data[i + 2];
        out[0] = b64tab[(v >> 18) & 63];
        out[1] = b64tab[(v >> 12) & 63];
        out[2] = left > 1 ? b64tab[(v >> 6) & 63] : '=';
        out[3] = left > 2 ? b64tab[v & 63] : '=';
        lb_write_all(ctx->fd_out, out, 4);
        col += 4;
        if (col >= 76) {
            lb_puts_fd(ctx->fd_out, "\n");
            col = 0;
        }
    }
    lb_puts_fd(ctx->fd_out, "\n");
}

static int b64_decode(lb_ctx_t *ctx, const unsigned char *data, size_t n) {
    unsigned val = 0;
    int bits = 0;
    size_t i;
    for (i = 0; i < n; i++) {
        int d;
        if (data[i] == '=' || isspace(data[i])) continue;
        d = b64_val(data[i]);
        if (d < 0) return 1;
        val = (val << 6) | (unsigned)d;
        bits += 6;
        if (bits >= 8) {
            unsigned char c;
            bits -= 8;
            c = (unsigned char)((val >> bits) & 0xff);
            lb_write_all(ctx->fd_out, &c, 1);
        }
    }
    return 0;
}

static void b32_encode(lb_ctx_t *ctx, const unsigned char *data, size_t n) {
    size_t i;
    for (i = 0; i < n; i += 5) {
        unsigned char block[5] = {0};
        int left = (int)(n - i);
        int j;
        char out[8];
        if (left > 5) left = 5;
        memcpy(block, data + i, (size_t)left);
        out[0] = b32tab[block[0] >> 3];
        out[1] = b32tab[((block[0] & 7) << 2) | (block[1] >> 6)];
        out[2] = b32tab[(block[1] >> 1) & 31];
        out[3] = b32tab[((block[1] & 1) << 4) | (block[2] >> 4)];
        out[4] = b32tab[((block[2] & 15) << 1) | (block[3] >> 7)];
        out[5] = b32tab[(block[3] >> 2) & 31];
        out[6] = b32tab[((block[3] & 3) << 3) | (block[4] >> 5)];
        out[7] = b32tab[block[4] & 31];
        if (left < 5) out[7] = '=';
        if (left < 4) out[5] = out[6] = '=';
        if (left < 3) out[4] = '=';
        if (left < 2) out[2] = out[3] = '=';
        for (j = 0; j < 8; j++) lb_write_all(ctx->fd_out, out + j, 1);
    }
    lb_puts_fd(ctx->fd_out, "\n");
}

static int b32_decode(lb_ctx_t *ctx, const unsigned char *data, size_t n) {
    int val = 0, bits = 0;
    size_t i;
    for (i = 0; i < n; i++) {
        int d;
        if (data[i] == '=' || isspace(data[i])) continue;
        d = b32_val(data[i]);
        if (d < 0) return 1;
        val = (val << 5) | d;
        bits += 5;
        if (bits >= 8) {
            unsigned char c;
            bits -= 8;
            c = (unsigned char)((val >> bits) & 0xff);
            lb_write_all(ctx->fd_out, &c, 1);
        }
    }
    return 0;
}

static int codec_run(lb_ctx_t *ctx, int argc, char **argv, int base32) {
    int decode = 0;
    const char *file = NULL;
    int i;
    size_t n = 0;
    char *data;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-d") == 0) decode = 1;
        else file = argv[i];
    }
    data = file ? slurp_arg(ctx, file, &n) : slurp_fd(ctx->fd_in, &n);
    if (!data) return 1;
    if (decode) {
        int rc = base32 ? b32_decode(ctx, (unsigned char *)data, n) : b64_decode(ctx, (unsigned char *)data, n);
        free(data);
        return rc;
    }
    if (base32) b32_encode(ctx, (unsigned char *)data, n);
    else b64_encode(ctx, (unsigned char *)data, n);
    free(data);
    return 0;
}

int lb_applet_base64(lb_ctx_t *ctx, int argc, char **argv) {
    return codec_run(ctx, argc, argv, 0);
}

int lb_applet_base32(lb_ctx_t *ctx, int argc, char **argv) {
    return codec_run(ctx, argc, argv, 1);
}

int lb_applet_uuencode(lb_ctx_t *ctx, int argc, char **argv) {
    const char *file = NULL;
    const char *name = NULL;
    size_t n = 0;
    char *data;
    size_t i;
    char line[80];
    if (argc >= 3) {
        file = argv[1];
        name = argv[2];
    } else if (argc >= 2) {
        name = argv[1];
    } else {
        return 1;
    }
    data = file ? slurp_arg(ctx, file, &n) : slurp_fd(ctx->fd_in, &n);
    if (!data) return 1;
    snprintf(line, sizeof(line), "begin 644 %s\n", name);
    lb_puts_fd(ctx->fd_out, line);
    for (i = 0; i < n; i += 45) {
        size_t chunk = n - i > 45 ? 45 : n - i;
        size_t j;
        char out[80];
        int pos = 0;
        out[pos++] = (char)((chunk & 63) + 32);
        for (j = 0; j < chunk; j += 3) {
            unsigned char a = (unsigned char)data[i + j];
            unsigned char b = j + 1 < chunk ? (unsigned char)data[i + j + 1] : 0;
            unsigned char c = j + 2 < chunk ? (unsigned char)data[i + j + 2] : 0;
            out[pos++] = (char)(((a >> 2) & 63) + 32);
            out[pos++] = (char)((((a << 4) | (b >> 4)) & 63) + 32);
            out[pos++] = (char)((((b << 2) | (c >> 6)) & 63) + 32);
            out[pos++] = (char)((c & 63) + 32);
        }
        out[pos++] = '\n';
        lb_write_all(ctx->fd_out, out, (size_t)pos);
    }
    lb_puts_fd(ctx->fd_out, " \nend\n");
    free(data);
    return 0;
}

int lb_applet_uudecode(lb_ctx_t *ctx, int argc, char **argv) {
    size_t n = 0;
    char *data = argc >= 2 ? slurp_arg(ctx, argv[1], &n) : slurp_fd(ctx->fd_in, &n);
    size_t i = 0;
    int started = 0;
    if (!data) return 1;
    while (i < n) {
        size_t start = i;
        size_t len;
        while (i < n && data[i] != '\n') i++;
        len = i - start;
        if (i < n) i++;
        if (!started) {
            if (len >= 6 && memcmp(data + start, "begin ", 6) == 0) started = 1;
            continue;
        }
        if (len >= 3 && memcmp(data + start, "end", 3) == 0) break;
        if (len == 0) continue;
        {
            int want = (data[start] - 32) & 63;
            size_t p = start + 1;
            int got = 0;
            if (want == 0) continue;
            while (got < want && p < start + len) {
                int c0 = p < start + len ? ((data[p++] - 32) & 63) : 0;
                int c1 = p < start + len ? ((data[p++] - 32) & 63) : 0;
                int c2 = p < start + len ? ((data[p++] - 32) & 63) : 0;
                int c3 = p < start + len ? ((data[p++] - 32) & 63) : 0;
                unsigned char b0 = (unsigned char)((c0 << 2) | (c1 >> 4));
                unsigned char b1 = (unsigned char)((c1 << 4) | (c2 >> 2));
                unsigned char b2 = (unsigned char)((c2 << 6) | c3);
                if (got < want) {
                    lb_write_all(ctx->fd_out, &b0, 1);
                    got++;
                }
                if (got < want) {
                    lb_write_all(ctx->fd_out, &b1, 1);
                    got++;
                }
                if (got < want) {
                    lb_write_all(ctx->fd_out, &b2, 1);
                    got++;
                }
            }
        }
    }
    free(data);
    return started ? 0 : 1;
}

static int nlconv(lb_ctx_t *ctx, int argc, char **argv, int to_dos) {
    int i;
    int start = argc < 2 ? 0 : 1;
    int count = argc < 2 ? 1 : argc - 1;
    for (i = 0; i < count; i++) {
        const char *name = start ? argv[i + 1] : NULL;
        size_t n = 0;
        char *data = name ? slurp_arg(ctx, name, &n) : slurp_fd(ctx->fd_in, &n);
        char *out;
        size_t used = 0, k;
        if (!data) return 1;
        out = malloc(n * 2 + 2);
        if (!out) {
            free(data);
            return 1;
        }
        for (k = 0; k < n; k++) {
            if (to_dos) {
                if (data[k] == '\n' && (k == 0 || data[k - 1] != '\r')) out[used++] = '\r';
                out[used++] = data[k];
            } else if (data[k] != '\r') {
                out[used++] = data[k];
            }
        }
        if (name) {
            if (write_path(ctx, name, out, used) != 0) {
                free(out);
                free(data);
                return 1;
            }
        } else {
            lb_write_all(ctx->fd_out, out, used);
        }
        free(out);
        free(data);
    }
    return 0;
}

int lb_applet_dos2unix(lb_ctx_t *ctx, int argc, char **argv) {
    return nlconv(ctx, argc, argv, 0);
}

int lb_applet_unix2dos(lb_ctx_t *ctx, int argc, char **argv) {
    return nlconv(ctx, argc, argv, 1);
}

int lb_applet_usleep(lb_ctx_t *ctx, int argc, char **argv) {
    unsigned long us;
    (void)ctx;
    if (argc < 2) return 1;
    us = strtoul(argv[1], NULL, 10);
    lb_sleep_us((unsigned)us);
    return 0;
}

int lb_applet_nproc(lb_ctx_t *ctx, int argc, char **argv) {
    char line[32];
    (void)argc;
    (void)argv;
    snprintf(line, sizeof(line), "%d\n", lb_nproc());
    lb_puts_fd(ctx->fd_out, line);
    return 0;
}

int lb_applet_arch(lb_ctx_t *ctx, int argc, char **argv) {
    char buf[128];
    (void)argc;
    (void)argv;
    if (lb_arch(buf, sizeof(buf)) != 0) return fail_cmd(ctx, "arch");
    lb_puts_fd(ctx->fd_out, buf);
    lb_puts_fd(ctx->fd_out, "\n");
    return 0;
}

int lb_applet_hostid(lb_ctx_t *ctx, int argc, char **argv) {
    char buf[32];
    (void)argc;
    (void)argv;
    if (lb_hostid(buf, sizeof(buf)) != 0) return fail_cmd(ctx, "hostid");
    lb_puts_fd(ctx->fd_out, buf);
    lb_puts_fd(ctx->fd_out, "\n");
    return 0;
}

int lb_applet_logname(lb_ctx_t *ctx, int argc, char **argv) {
    char user[128];
    (void)argc;
    (void)argv;
    if (lb_identity(NULL, NULL, NULL, NULL, user, sizeof(user)) != 0) return fail_cmd(ctx, "logname");
    lb_puts_fd(ctx->fd_out, user);
    lb_puts_fd(ctx->fd_out, "\n");
    return 0;
}

int lb_applet_clear(lb_ctx_t *ctx, int argc, char **argv) {
    (void)argc;
    (void)argv;
    lb_puts_fd(ctx->fd_out, "\033[H\033[J");
    return 0;
}

int lb_applet_getopt(lb_ctx_t *ctx, int argc, char **argv) {
    const char *opts;
    int i;
    int bad = 0;
    char **ops;
    char **args;
    int nop = 0, narg = 0;
    if (argc < 2) return 1;
    i = 1;
    if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
        opts = argv[i + 1];
        i += 2;
        if (i < argc && strcmp(argv[i], "--") == 0) i++;
    } else {
        opts = argv[i++];
    }
    ops = calloc((size_t)argc + 1, sizeof(char *));
    args = calloc((size_t)argc + 1, sizeof(char *));
    if (!ops || !args) {
        free(ops);
        free(args);
        return 1;
    }
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] == '-' && a[1] && strcmp(a, "--") != 0) {
            const char *p = a + 1;
            while (*p) {
                const char *spec = strchr(opts, *p);
                char *item;
                if (!spec) {
                    bad = 1;
                    p++;
                    continue;
                }
                if (spec[1] == ':') {
                    const char *val;
                    if (p[1]) val = p + 1;
                    else if (i + 1 < argc) val = argv[++i];
                    else {
                        bad = 1;
                        break;
                    }
                    item = malloc(strlen(val) + 4);
                    if (item) {
                        sprintf(item, "-%c", *p);
                        ops[nop++] = item;
                        ops[nop++] = strdup(val);
                    }
                    break;
                }
                item = malloc(3);
                if (item) {
                    sprintf(item, "-%c", *p);
                    ops[nop++] = item;
                }
                p++;
            }
        } else if (strcmp(a, "--") == 0) {
            i++;
            for (; i < argc; i++) args[narg++] = argv[i];
            break;
        } else {
            args[narg++] = argv[i];
        }
    }
    for (i = 0; i < nop; i++) {
        if (i) lb_puts_fd(ctx->fd_out, " ");
        lb_puts_fd(ctx->fd_out, ops[i]);
    }
    if (nop) lb_puts_fd(ctx->fd_out, " ");
    lb_puts_fd(ctx->fd_out, "--");
    for (i = 0; i < narg; i++) {
        lb_puts_fd(ctx->fd_out, " ");
        lb_puts_fd(ctx->fd_out, args[i]);
    }
    lb_puts_fd(ctx->fd_out, "\n");
    for (i = 0; i < nop; i++) free(ops[i]);
    free(ops);
    free(args);
    return bad ? 1 : 0;
}
