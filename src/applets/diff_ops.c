#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A file as an array of lines (no trailing newline stored). */
typedef struct {
    char **v;
    int n;
    int cap;
} lines_t;

static void lines_free(lines_t *l) {
    int i;
    for (i = 0; i < l->n; i++) free(l->v[i]);
    free(l->v);
    l->v = NULL;
    l->n = l->cap = 0;
}

static int lines_push(lines_t *l, const char *s, size_t n) {
    char *copy;
    if (l->n == l->cap) {
        int nc = l->cap ? l->cap * 2 : 128;
        char **nv = realloc(l->v, (size_t)nc * sizeof(char *));
        if (!nv) return -1;
        l->v = nv;
        l->cap = nc;
    }
    copy = malloc(n + 1);
    if (!copy) return -1;
    memcpy(copy, s, n);
    copy[n] = 0;
    l->v[l->n++] = copy;
    return 0;
}

static int lines_read(int fd, lines_t *l) {
    char chunk[16384];
    char *buf = NULL;
    size_t len = 0, cap = 0, start = 0;
    int i;
    for (;;) {
        int r = lb_read(fd, chunk, sizeof(chunk));
        if (r < 0) {
            free(buf);
            return -1;
        }
        if (r == 0) break;
        if (len + (size_t)r + 1 > cap) {
            size_t nc = cap ? cap * 2 : 65536;
            char *nb;
            while (nc < len + (size_t)r + 1) nc *= 2;
            nb = realloc(buf, nc);
            if (!nb) {
                free(buf);
                return -1;
            }
            buf = nb;
            cap = nc;
        }
        memcpy(buf + len, chunk, (size_t)r);
        len += (size_t)r;
    }
    if (!buf) return 0;
    for (i = 0; i < (int)len; i++) {
        if (buf[i] == '\n') {
            size_t end = (size_t)i;
            if (end > start && buf[end - 1] == '\r') end--;
            if (lines_push(l, buf + start, end - start) != 0) {
                free(buf);
                return -1;
            }
            start = (size_t)i + 1;
        }
    }
    if (start < len) {
        if (lines_push(l, buf + start, len - start) != 0) {
            free(buf);
            return -1;
        }
    }
    free(buf);
    return 0;
}

/* Edit script: 0 = keep, 1 = delete from A, 2 = insert from B. */
static int diff_icase, diff_nows, diff_blank;

static int line_blank(const char *s) {
    while (*s == ' ' || *s == '\t' || *s == '\r') s++;
    return *s == 0;
}

static int line_eq(const char *a, const char *b) {
    if (diff_blank && line_blank(a) && line_blank(b)) return 1;
    if (!diff_icase && !diff_nows) return strcmp(a, b) == 0;
    while (*a || *b) {
        unsigned char ca, cb;
        if (diff_nows) {
            while (*a == ' ' || *a == '\t') a++;
            while (*b == ' ' || *b == '\t') b++;
        }
        ca = (unsigned char)*a;
        cb = (unsigned char)*b;
        if (diff_icase) {
            if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca - 'A' + 'a');
            if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb - 'A' + 'a');
        }
        if (ca != cb) return 0;
        if (*a) a++;
        if (*b) b++;
    }
    return 1;
}

static int *diff_script(const char **a, int n, const char **b, int m, int *len) {
    int *ops = NULL;
    int nops = 0;
    if ((long long)(n + 1) * (m + 1) <= 4000000LL) {
        int *dp = calloc((size_t)(n + 1) * (size_t)(m + 1), sizeof(int));
        int i, j;
        if (!dp) goto fallback;
        for (i = n - 1; i >= 0; i--) {
            for (j = m - 1; j >= 0; j--) {
                if (line_eq(a[i], b[j])) dp[(size_t)i * (m + 1) + j] = dp[(size_t)(i + 1) * (m + 1) + j + 1] + 1;
                else {
                    int x = dp[(size_t)(i + 1) * (m + 1) + j];
                    int y = dp[(size_t)i * (m + 1) + j + 1];
                    dp[(size_t)i * (m + 1) + j] = x > y ? x : y;
                }
            }
        }
        ops = malloc((size_t)(n + m + 1) * sizeof(int));
        if (!ops) {
            free(dp);
            goto fallback;
        }
        i = j = 0;
        while (i < n && j < m) {
            if (line_eq(a[i], b[j])) {
                ops[nops++] = 0;
                i++;
                j++;
            } else if (dp[(size_t)(i + 1) * (m + 1) + j] >= dp[(size_t)i * (m + 1) + j + 1]) {
                ops[nops++] = 1;
                i++;
            } else {
                ops[nops++] = 2;
                j++;
            }
        }
        while (i < n) {
            ops[nops++] = 1;
            i++;
        }
        while (j < m) {
            ops[nops++] = 2;
            j++;
        }
        free(dp);
        *len = nops;
        return ops;
    }
fallback:
    /* Too big for a table: treat it as one replace (better than no output). */
    ops = malloc((size_t)(n + m + 1) * sizeof(int));
    if (!ops) return NULL;
    for (int i = 0; i < n; i++) ops[nops++] = 1;
    for (int j = 0; j < m; j++) ops[nops++] = 2;
    *len = nops;
    return ops;
}

/* normal format: a 1-based line number; a count of 1 stays implicit */
static void norm_range(char *out, size_t n, int start1, int count) {
    if (count <= 1) snprintf(out, n, "%d", start1);
    else snprintf(out, n, "%d,%d", start1, count);
}

/* unified format: the start is 1-based for a non-empty range, and the line
 * before the range (0-based) when it is empty, as GNU prints it */
static void uni_range(char *out, size_t n, int pos0, int count) {
    int start = count ? pos0 + 1 : pos0;
    if (count == 1) snprintf(out, n, "%d", start);
    else snprintf(out, n, "%d,%d", start, count);
}

/* --- normal (default) format --- */

static int print_normal(lb_ctx_t *ctx, const char **a, const char **b, const int *ops, int nops) {
    int i = 0, ai = 0, bi = 0;
    while (i < nops) {
        int dstart = i, adel = 0, badd = 0;
        while (i < nops && ops[i] != 0) {
            if (ops[i] == 1) adel++;
            else badd++;
            i++;
        }
        if (i == dstart) {
            ai++;
            bi++;
            i++;
            continue;
        }
        {
            char ra[64], rb[64], line[160];
            if (adel && badd) {
                norm_range(ra, sizeof(ra), ai + 1, adel);
                norm_range(rb, sizeof(rb), bi + 1, badd);
                snprintf(line, sizeof(line), "%sc%s\n", ra, rb);
            } else if (adel) {
                norm_range(ra, sizeof(ra), ai + 1, adel);
                norm_range(rb, sizeof(rb), bi, 1);
                snprintf(line, sizeof(line), "%sd%s\n", ra, rb);
            } else {
                norm_range(ra, sizeof(ra), ai, 1);
                norm_range(rb, sizeof(rb), bi + 1, badd);
                snprintf(line, sizeof(line), "%sa%s\n", ra, rb);
            }
            lb_puts_fd(ctx->fd_out, line);
        }
        {
            int k;
            for (k = dstart; k < i; k++) {
                if (ops[k] == 1) {
                    lb_puts_fd(ctx->fd_out, "< ");
                    lb_puts_fd(ctx->fd_out, a[ai++]);
                    lb_puts_fd(ctx->fd_out, "\n");
                }
            }
            if (adel && badd) lb_puts_fd(ctx->fd_out, "---\n");
            for (k = dstart; k < i; k++) {
                if (ops[k] == 2) {
                    lb_puts_fd(ctx->fd_out, "> ");
                    lb_puts_fd(ctx->fd_out, b[bi++]);
                    lb_puts_fd(ctx->fd_out, "\n");
                }
            }
        }
    }
    return 0;
}

/* --- unified format --- */

static void hunk_header(lb_ctx_t *ctx, int afrom, int acount, int bfrom, int bcount) {
    char line[256];
    char ra[64], rb[64];
    uni_range(ra, sizeof(ra), afrom, acount);
    uni_range(rb, sizeof(rb), bfrom, bcount);
    snprintf(line, sizeof(line), "@@ -%s +%s @@\n", ra, rb);
    lb_puts_fd(ctx->fd_out, line);
}

static int print_unified(lb_ctx_t *ctx, const char *name_a, const char *name_b, const char **a,
                         const char **b, const int *ops, int nops, int ctx_lines) {
    int *apos = malloc((size_t)(nops + 1) * sizeof(int));
    int *bpos = malloc((size_t)(nops + 1) * sizeof(int));
    int i, ai = 0, bi = 0, any = 0;
    if (!apos || !bpos) {
        free(apos);
        free(bpos);
        return 1;
    }
    for (i = 0; i < nops; i++) {
        apos[i] = ai;
        bpos[i] = bi;
        if (ops[i] == 0) {
            ai++;
            bi++;
        } else if (ops[i] == 1) {
            ai++;
        } else {
            bi++;
        }
    }
    apos[nops] = ai;
    bpos[nops] = bi;
    for (i = 0; i < nops; i++)
        if (ops[i] != 0) any = 1;
    if (any) {
        lb_puts_fd(ctx->fd_out, "--- ");
        lb_puts_fd(ctx->fd_out, name_a);
        lb_puts_fd(ctx->fd_out, "\n+++ ");
        lb_puts_fd(ctx->fd_out, name_b);
        lb_puts_fd(ctx->fd_out, "\n");
    }
    i = 0;
    while (i < nops) {
        int s, e, k;
        if (ops[i] == 0) {
            i++;
            continue;
        }
        s = i - ctx_lines;
        if (s < 0) s = 0;
        e = i;
        /* extend over changes that are within two context windows */
        for (;;) {
            int j = e, gap = 0;
            while (j < nops && ops[j] == 0) {
                gap++;
                j++;
            }
            if (j >= nops || gap > 2 * ctx_lines) break;
            e = j;
            while (e < nops && ops[e] != 0) e++;
        }
        {
            int tail = 0;
            while (e < nops && ops[e] == 0 && tail < ctx_lines) {
                e++;
                tail++;
            }
        }
        hunk_header(ctx, apos[s], apos[e] - apos[s], bpos[s], bpos[e] - bpos[s]);
        for (k = s; k < e; k++) {
            if (ops[k] == 0) {
                lb_puts_fd(ctx->fd_out, " ");
                lb_puts_fd(ctx->fd_out, a[apos[k]]);
            } else if (ops[k] == 1) {
                lb_puts_fd(ctx->fd_out, "-");
                lb_puts_fd(ctx->fd_out, a[apos[k]]);
            } else {
                lb_puts_fd(ctx->fd_out, "+");
                lb_puts_fd(ctx->fd_out, b[bpos[k]]);
            }
            lb_puts_fd(ctx->fd_out, "\n");
        }
        i = e;
    }
    free(apos);
    free(bpos);
    return 0;
}

int lb_applet_diff(lb_ctx_t *ctx, int argc, char **argv) {
    int unified = 0, brief = 0, recursive = 0, optind = 1, missing_empty = 0;
    diff_icase = diff_nows = diff_blank = 0;
    lines_t la, lb_;
    int fa, fb;
    char pa[LB_PATH_MAX], pb[LB_PATH_MAX];
    int *ops;
    int nops = 0, differs = 0, k;
    memset(&la, 0, sizeof(la));
    memset(&lb_, 0, sizeof(lb_));
    while (optind < argc && argv[optind][0] == '-' && argv[optind][1]) {
        const char *o = argv[optind];
        if (strcmp(o, "--") == 0) {
            optind++;
            break;
        }
        for (o++; *o; o++) {
            if (*o == 'u') unified = 1;
            else if (*o == 'q') brief = 1;
            else if (*o == 'r') recursive = 1;
            else if (*o == 'i') diff_icase = 1;
            else if (*o == 'w') diff_nows = 1;
            else if (*o == 'B') diff_blank = 1;
            else if (*o == 'N') missing_empty = 1;
            else {
                lb_puts_fd(ctx->fd_err, "diff: usage: diff [-u] [-q] FILE1 FILE2\n");
                return 2;
            }
        }
        optind++;
    }
    if (argc - optind != 2) {
        lb_puts_fd(ctx->fd_err, "diff: usage: diff [-u] [-q] FILE1 FILE2\n");
        return 2;
    }
    if (lb_path_resolve(ctx, argv[optind], pa, sizeof(pa)) != 0 ||
        lb_path_resolve(ctx, argv[optind + 1], pb, sizeof(pb)) != 0) {
        lb_puts_fd(ctx->fd_err, "diff: bad path\n");
        return 2;
    }
    if (recursive) {
        lb_stat_t sa, sb;
        if (lb_stat(pa, &sa) == 0 && lb_stat(pb, &sb) == 0 && sa.is_dir && sb.is_dir) {
            lb_dir_t *dir = lb_opendir(pa);
            lb_dirent_t ent;
            int differ = 0;
            if (!dir) return 2;
            while (lb_readdir(dir, &ent) == 1) {
                char ca[LB_PATH_MAX], cb[LB_PATH_MAX];
                size_t na = 0, nb = 0;
                char *da, *db;
                if (lb_path_join(pa, ent.name, ca, sizeof(ca)) != 0) continue;
                if (lb_path_join(pb, ent.name, cb, sizeof(cb)) != 0) continue;
                da = NULL;
                db = NULL;
                {
                    int fa2 = lb_open(ca, LB_O_RDONLY, 0);
                    int fb2 = lb_open(cb, LB_O_RDONLY, 0);
                    if (fa2 < 0 || fb2 < 0) {
                        differ = 1;
                        if (fa2 >= 0) lb_close(fa2);
                        if (fb2 >= 0) lb_close(fb2);
                        continue;
                    }
                    {
                        lines_t xa, xb;
                        memset(&xa, 0, sizeof(xa));
                        memset(&xb, 0, sizeof(xb));
                        if (lines_read(fa2, &xa) == 0 && lines_read(fb2, &xb) == 0) {
                            int nops2 = 0;
                            int *ops2 = diff_script((const char **)xa.v, xa.n, (const char **)xb.v, xb.n, &nops2);
                            int k2;
                            if (ops2) {
                                for (k2 = 0; k2 < nops2; k2++)
                                    if (ops2[k2] != 0) differ = 1;
                                free(ops2);
                            }
                        }
                        lines_free(&xa);
                        lines_free(&xb);
                    }
                    lb_close(fa2);
                    lb_close(fb2);
                }
                (void)na;
                (void)nb;
                (void)da;
                (void)db;
            }
            lb_closedir(dir);
            if (differ) lb_puts_fd(ctx->fd_out, "Files differ\n");
            return differ ? 1 : 0;
        }
    }
    fa = lb_open(pa, LB_O_RDONLY, 0);
    if (fa < 0 && missing_empty) {
        fa = -2;
    } else if (fa < 0) {
        char line[LB_PATH_MAX + 64];
        snprintf(line, sizeof(line), "diff: %s: %s\n", argv[optind], lb_last_error());
        lb_puts_fd(ctx->fd_err, line);
        return 2;
    }
    fb = lb_open(pb, LB_O_RDONLY, 0);
    if (fb < 0 && missing_empty) {
        fb = -2;
    } else if (fb < 0) {
        char line[LB_PATH_MAX + 64];
        snprintf(line, sizeof(line), "diff: %s: %s\n", argv[optind + 1], lb_last_error());
        lb_puts_fd(ctx->fd_err, line);
        lb_close(fa);
        return 2;
    }
    if ((fa >= 0 && lines_read(fa, &la) != 0) || (fb >= 0 && lines_read(fb, &lb_) != 0)) {
        lb_puts_fd(ctx->fd_err, "diff: read error\n");
        lb_close(fa);
        lb_close(fb);
        lines_free(&la);
        lines_free(&lb_);
        return 2;
    }
    if (fa >= 0) lb_close(fa);
    if (fb >= 0) lb_close(fb);
    ops = diff_script((const char **)la.v, la.n, (const char **)lb_.v, lb_.n, &nops);
    if (!ops) {
        lines_free(&la);
        lines_free(&lb_);
        return 2;
    }
    for (k = 0; k < nops; k++)
        if (ops[k] != 0) differs = 1;
    if (brief && differs)
        lb_puts_fd(ctx->fd_out, "Files differ\n");
    else if (differs && unified)
        print_unified(ctx, argv[optind], argv[optind + 1], (const char **)la.v, (const char **)lb_.v,
                      ops, nops, 3);
    else if (differs)
        print_normal(ctx, (const char **)la.v, (const char **)lb_.v, ops, nops);
    free(ops);
    lines_free(&la);
    lines_free(&lb_);
    return differs ? 1 : 0;
}
