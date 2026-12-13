#include "internal.h"
#include "textio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
    lb_lines_t ls;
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
    if (lb_load_lines(ctx, argc, argv, g.optind, &ls) != 0) {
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
