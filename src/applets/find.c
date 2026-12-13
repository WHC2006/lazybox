#include "internal.h"
#include "fsutil.h"

#include "regex.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int name_match(const char *pat, const char *name);

 

static int name_match_ci(const char *pat, const char *name, int icase) {
    char pbuf[LB_PATH_MAX];
    char nbuf[LB_PATH_MAX];
    size_t i;
    if (!icase) return name_match(pat, name);
    for (i = 0; pat[i] && i + 1 < sizeof(pbuf); i++) {
        char c = pat[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        pbuf[i] = c;
    }
    pbuf[i] = 0;
    for (i = 0; name[i] && i + 1 < sizeof(nbuf); i++) {
        char c = name[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        nbuf[i] = c;
    }
    nbuf[i] = 0;
    return name_match(pbuf, nbuf);
}

static int name_match(const char *pat, const char *name) {
    const char *star = NULL;
    const char *mark = NULL;
    while (*name) {
        if (*pat == '?') {
            pat++;
            name++;
            continue;
        }
        if (*pat == '*') {
            star = ++pat;
            mark = name;
            continue;
        }
        if (*pat && *pat == *name) {
            pat++;
            name++;
            continue;
        }
        if (star) {
            pat = star;
            name = ++mark;
            continue;
        }
        return 0;
    }
    while (*pat == '*') pat++;
    return *pat == 0;
}

enum {
    FP_NAME, FP_INAME, FP_PATH, FP_TYPE, FP_EMPTY, FP_MINDEPTH, FP_MAXDEPTH,
    FP_REGEX, FP_MTIME, FP_MMIN, FP_SIZE, FP_NEWER, FP_PERM,
    FP_USER, FP_GROUP, FP_XDEV,
    FP_PRUNE, FP_DELETE, FP_LS, FP_PRINT, FP_PRINT0, FP_EXEC, FP_EXEC_PLUS,
    FP_AND, FP_OR, FP_NOT, FP_LP, FP_RP
};

typedef struct {
    int kind;
    char *s;
    long n;
    int cmp;
    int type;
    long long ref_mtime;
    char **exec_argv;
    int exec_argc;
} find_tok_t;

typedef struct {
    const char *name_pat;
    const char *iname_pat;
    const char *path_pat;
    int type; /* 0 any, 1 file, 2 dir, 3 link */
    regex_t *re;
    const char *shown_root;
    int maxdepth;
    int mindepth;
    int print0;
    int empty;
    int depth;
    char **exec_argv;
    int exec_argc;
    find_tok_t *tok;
    int ntok;
    int prune;
    int want_delete;
    int has_action;
    const char *real;
    const char *shown;
    lb_stat_t st;
    int walk_depth;
    lb_ctx_t *ctx;
    int xdev;
    int64_t root_dev;
    int have_root_dev;
    int skip_action; /* short-circuit AND: evaluate but do not run side effects */
    char **plus_paths;
    int plus_n;
    int plus_cap;
    find_tok_t *plus_tok;
} find_opt_t;

static int find_exec_plus_flush(find_opt_t *opt) {
    char **av;
    char **owned;
    int i, j, base, total, rc = 0;
    int brace = -1;
    if (!opt->plus_tok || opt->plus_n == 0) return 1;
    for (i = 0; i < opt->plus_tok->exec_argc; i++) {
        if (strcmp(opt->plus_tok->exec_argv[i], "{}") == 0) brace = i;
    }
    if (brace < 0) brace = opt->plus_tok->exec_argc; /* append */
    base = opt->plus_tok->exec_argc - (brace >= 0 && brace < opt->plus_tok->exec_argc ? 1 : 0);
    total = base + opt->plus_n;
    av = calloc((size_t)total + 1, sizeof(char *));
    owned = calloc((size_t)total + 1, sizeof(char *));
    if (!av || !owned) {
        free(av);
        free(owned);
        return 0;
    }
    j = 0;
    for (i = 0; i < opt->plus_tok->exec_argc; i++) {
        if (i == brace) continue;
        av[j++] = opt->plus_tok->exec_argv[i];
    }
    for (i = 0; i < opt->plus_n; i++) av[j++] = opt->plus_paths[i];
    rc = lb_exec_argv(opt->ctx, total, av);
    for (i = 0; i < opt->plus_n; i++) free(opt->plus_paths[i]);
    opt->plus_n = 0;
    free(av);
    free(owned);
    return rc == 0;
}

static int find_empty(const char *real, const lb_stat_t *st) {
    if (st->is_dir && !st->is_lnk) {
        lb_dir_t *dir = lb_opendir(real);
        lb_dirent_t ent;
        int any = 0;
        if (!dir) return 0;
        if (lb_readdir(dir, &ent) == 1) any = 1;
        lb_closedir(dir);
        return !any;
    }
    return st->size == 0;
}

static int find_cmp_num(long long got, long long want, int cmp) {
    if (cmp > 0) return got > want;
    if (cmp < 0) return got < want;
    return got == want;
}

static long find_parse_num(const char *s, int *cmp, long *unit) {
    long v;
    *cmp = 0;
    if (unit) *unit = 1;
    if (!s) return 0;
    if (*s == '+') {
        *cmp = 1;
        s++;
    } else if (*s == '-') {
        *cmp = -1;
        s++;
    }
    v = atol(s);
    while (*s >= '0' && *s <= '9') s++;
    if (unit) {
        if (*s == 'c') *unit = 1;
        else if (*s == 'k') *unit = 1024;
        else if (*s == 'M') *unit = 1024 * 1024;
        else if (*s == 'G') *unit = 1024L * 1024L * 1024L;
        else *unit = 512;
    }
    return v;
}

static int find_or(find_opt_t *opt, int *ip);

static int find_pred(find_opt_t *opt, find_tok_t *t) {
    const char *base = lb_fs_base_name(opt->shown);
    switch (t->kind) {
    case FP_NAME: return name_match(t->s, base);
    case FP_INAME: return name_match_ci(t->s, base, 1);
    case FP_PATH: return name_match(t->s, opt->shown);
    case FP_TYPE:
        if (t->type == 1) return opt->st.is_reg;
        if (t->type == 2) return opt->st.is_dir;
        if (t->type == 3) return opt->st.is_lnk;
        return 0;
    case FP_EMPTY: return find_empty(opt->real, &opt->st);
    case FP_MINDEPTH: return opt->walk_depth >= t->n;
    case FP_MAXDEPTH: return opt->walk_depth <= t->n;
    case FP_REGEX: {
        regex_t re;
        int ok;
        if (regcomp(&re, t->s, REG_EXTENDED) != 0) return 0;
        ok = regexec(&re, opt->shown, 0, NULL, 0) == 0;
        regfree(&re);
        return ok;
    }
    case FP_MTIME: {
        long long mt = opt->st.mtime, at = 0, ct = 0;
        long long age;
        lb_file_times(opt->real, &at, &mt, &ct);
        age = lb_epoch_sec() - mt;
        return find_cmp_num(age / 86400, t->n, t->cmp);
    }
    case FP_MMIN: {
        long long mt = opt->st.mtime, at = 0, ct = 0;
        long long age;
        lb_file_times(opt->real, &at, &mt, &ct);
        age = lb_epoch_sec() - mt;
        return find_cmp_num(age / 60, t->n, t->cmp);
    }
    case FP_SIZE: {
        long long blocks;
        long unit = t->cmp == 99 ? 0 : 0;
        (void)unit;
        if (t->type == 'c') blocks = opt->st.size;
        else if (t->type == 'k') blocks = (opt->st.size + 1023) / 1024;
        else if (t->type == 'M') blocks = (opt->st.size + 1024 * 1024 - 1) / (1024 * 1024);
        else if (t->type == 'G') blocks = (opt->st.size + 1024LL * 1024 * 1024 - 1) / (1024LL * 1024 * 1024);
        else blocks = (opt->st.size + 511) / 512;
        return find_cmp_num(blocks, t->n, t->cmp);
    }
    case FP_NEWER: return opt->st.mtime > t->ref_mtime;
    case FP_USER: return opt->st.uid == (int)t->n;
    case FP_GROUP: return opt->st.gid == (int)t->n;
    case FP_XDEV: return 1;
    case FP_PERM: {
        unsigned mode = opt->st.mode & 07777;
        unsigned want = (unsigned)t->n;
        if (t->cmp == 1) return (mode & want) == want;
        if (t->cmp == 2) return (mode & want) != 0;
        return mode == want;
    }
    case FP_PRUNE:
        if (!opt->skip_action) opt->prune = 1;
        return 1;
    case FP_DELETE:
        if (!opt->skip_action) opt->want_delete = 1;
        return 1;
    case FP_LS: {
        if (!opt->skip_action) {
            char line[LB_PATH_MAX + 128];
            snprintf(line, sizeof(line), "%lld %o %d %d %lld %s\n",
                     (long long)opt->st.ino, opt->st.mode & 07777, opt->st.nlink,
                     opt->st.uid, (long long)opt->st.size, opt->shown);
            lb_puts_fd(opt->ctx->fd_out, line);
        }
        return 1;
    }
    case FP_PRINT:
        if (!opt->skip_action) {
            lb_puts_fd(opt->ctx->fd_out, opt->shown);
            lb_puts_fd(opt->ctx->fd_out, "\n");
        }
        return 1;
    case FP_PRINT0:
        if (!opt->skip_action) {
            lb_puts_fd(opt->ctx->fd_out, opt->shown);
            lb_write_all(opt->ctx->fd_out, "", 1);
        }
        return 1;
    case FP_EXEC_PLUS: {
        char *copy;
        if (opt->skip_action) return 1;
        opt->plus_tok = t;
        if (opt->plus_n == opt->plus_cap) {
            int nc = opt->plus_cap ? opt->plus_cap * 2 : 16;
            char **np = realloc(opt->plus_paths, (size_t)nc * sizeof(char *));
            if (!np) return 0;
            opt->plus_paths = np;
            opt->plus_cap = nc;
        }
        copy = malloc(strlen(opt->shown) + 1);
        if (!copy) return 0;
        strcpy(copy, opt->shown);
        opt->plus_paths[opt->plus_n++] = copy;
        if (opt->plus_n >= 32) find_exec_plus_flush(opt);
        return 1;
    }
    case FP_EXEC: {
        char **av;
        char **owned;
        int i, rc;
        if (opt->skip_action) return 1;
        av = calloc((size_t)t->exec_argc + 1, sizeof(char *));
        owned = calloc((size_t)t->exec_argc + 1, sizeof(char *));
        if (!av || !owned) {
            free(av);
            free(owned);
            return 0;
        }
        for (i = 0; i < t->exec_argc; i++) {
            const char *src = t->exec_argv[i];
            const char *hit = strstr(src, "{}");
            if (strcmp(src, "{}") == 0) {
                owned[i] = malloc(strlen(opt->shown) + 1);
                if (owned[i]) strcpy(owned[i], opt->shown);
                av[i] = owned[i];
            } else if (hit) {
                size_t pre = (size_t)(hit - src);
                size_t post = strlen(hit + 2);
                size_t need = pre + strlen(opt->shown) + post + 1;
                owned[i] = malloc(need);
                if (owned[i]) {
                    memcpy(owned[i], src, pre);
                    memcpy(owned[i] + pre, opt->shown, strlen(opt->shown));
                    memcpy(owned[i] + pre + strlen(opt->shown), hit + 2, post + 1);
                    av[i] = owned[i];
                } else {
                    av[i] = (char *)src;
                }
            } else {
                av[i] = (char *)src;
            }
        }
        rc = lb_exec_argv(opt->ctx, t->exec_argc, av);
        for (i = 0; i < t->exec_argc; i++) free(owned[i]);
        free(av);
        free(owned);
        return rc == 0;
    }
    default:
        return 1;
    }
}

static int find_primary(find_opt_t *opt, int *ip) {
    find_tok_t *t;
    if (*ip >= opt->ntok) return 1;
    t = &opt->tok[*ip];
    if (t->kind == FP_NOT) {
        (*ip)++;
        return !find_primary(opt, ip);
    }
    if (t->kind == FP_LP) {
        int v;
        (*ip)++;
        v = find_or(opt, ip);
        if (*ip < opt->ntok && opt->tok[*ip].kind == FP_RP) (*ip)++;
        return v;
    }
    (*ip)++;
    return find_pred(opt, t);
}

static int find_and(find_opt_t *opt, int *ip) {
    int v = find_primary(opt, ip);
    while (*ip < opt->ntok) {
        int k = opt->tok[*ip].kind;
        int r;
        if (k == FP_OR || k == FP_RP) break;
        if (k == FP_AND) (*ip)++;
        /* GNU find short-circuits: failed -name must not run -exec/-print */
        if (!v) {
            int saved = opt->skip_action;
            opt->skip_action = 1;
            (void)find_primary(opt, ip);
            opt->skip_action = saved;
            continue;
        }
        r = find_primary(opt, ip);
        v = v && r;
    }
    return v;
}

static int find_or(find_opt_t *opt, int *ip) {
    int v = find_and(opt, ip);
    while (*ip < opt->ntok && opt->tok[*ip].kind == FP_OR) {
        int r;
        (*ip)++;
        r = find_and(opt, ip);
        v = v || r;
    }
    return v;
}

static int find_walk(lb_ctx_t *ctx, const char *real, const char *shown, find_opt_t *opt, int depth) {
    lb_stat_t st;
    const char *base = lb_fs_base_name(shown);
    int match = 1;
    if (lb_lstat(real, &st) != 0) return 1;
    if (!opt->have_root_dev) {
        opt->root_dev = st.dev;
        opt->have_root_dev = 1;
    }
    if (opt->ntok > 0) {
        int ip = 0;
        opt->ctx = ctx;
        opt->real = real;
        opt->shown = shown;
        opt->st = st;
        opt->walk_depth = depth;
        opt->prune = 0;
        opt->want_delete = 0;
        match = find_or(opt, &ip);
        if (match && !opt->has_action) {
            lb_puts_fd(ctx->fd_out, shown);
            lb_puts_fd(ctx->fd_out, "\n");
        }
        if (st.is_dir && !st.is_lnk && !opt->prune && (opt->maxdepth < 0 || depth < opt->maxdepth)) {
            lb_dir_t *dir = lb_opendir(real);
            lb_dirent_t ent;
            if (!dir) return 1;
            while (lb_readdir(dir, &ent) == 1) {
                char child_real[LB_PATH_MAX];
                char child_shown[LB_PATH_MAX];
                lb_stat_t cst;
                if (lb_path_join(real, ent.name, child_real, sizeof(child_real)) != 0) continue;
                if (snprintf(child_shown, sizeof(child_shown), "%s/%s", shown, ent.name) >= (int)sizeof(child_shown))
                    continue;
                if (opt->xdev && lb_lstat(child_real, &cst) == 0 && cst.dev != opt->root_dev) continue;
                find_walk(ctx, child_real, child_shown, opt, depth + 1);
            }
            lb_closedir(dir);
        }
        if (opt->want_delete) {
            if (st.is_dir && !st.is_lnk) lb_rmdir(real);
            else lb_unlink(real);
        }
        return 0;
    }
    if (opt->name_pat && !name_match(opt->name_pat, base)) match = 0;
    if (opt->iname_pat && !name_match_ci(opt->iname_pat, base, 1)) match = 0;
    if (opt->path_pat && !name_match(opt->path_pat, shown)) match = 0;
    if (opt->type == 1 && !st.is_reg) match = 0;
    if (opt->type == 2 && !st.is_dir) match = 0;
    if (opt->type == 3 && !st.is_lnk) match = 0;
    if (opt->empty && !find_empty(real, &st)) match = 0;
    if (depth < opt->mindepth) match = 0;
    if (opt->re && regexec(opt->re, shown, 0, NULL, 0) != 0) match = 0;
    if (match) {
        if (opt->exec_argc > 0) {
            char **av = calloc((size_t)opt->exec_argc + 1, sizeof(char *));
            char **owned = calloc((size_t)opt->exec_argc + 1, sizeof(char *));
            int i;
            if (av && owned) {
                for (i = 0; i < opt->exec_argc; i++) {
                    const char *src = opt->exec_argv[i];
                    const char *hit = strstr(src, "{}");
                    if (strcmp(src, "{}") == 0) {
                        owned[i] = malloc(strlen(shown) + 1);
                        if (owned[i]) strcpy(owned[i], shown);
                        av[i] = owned[i];
                    } else if (hit) {
                        size_t pre = (size_t)(hit - src);
                        size_t post = strlen(hit + 2);
                        size_t need = pre + strlen(shown) + post + 1;
                        owned[i] = malloc(need);
                        if (owned[i]) {
                            memcpy(owned[i], src, pre);
                            memcpy(owned[i] + pre, shown, strlen(shown));
                            memcpy(owned[i] + pre + strlen(shown), hit + 2, post + 1);
                            av[i] = owned[i];
                        } else av[i] = (char *)src;
                    } else {
                        av[i] = (char *)src;
                    }
                }
                lb_exec_argv(ctx, opt->exec_argc, av);
                for (i = 0; i < opt->exec_argc; i++) free(owned[i]);
            }
            free(av);
            free(owned);
        } else {
            lb_puts_fd(ctx->fd_out, shown);
            if (opt->print0) lb_write_all(ctx->fd_out, "", 1);
            else lb_puts_fd(ctx->fd_out, "\n");
        }
    }
    if (st.is_dir && !st.is_lnk && (opt->maxdepth < 0 || depth < opt->maxdepth)) {
        lb_dir_t *dir = lb_opendir(real);
        lb_dirent_t ent;
        if (!dir) return 1;
        while (lb_readdir(dir, &ent) == 1) {
            char child_real[LB_PATH_MAX];
            char child_shown[LB_PATH_MAX];
            lb_stat_t cst;
            if (lb_path_join(real, ent.name, child_real, sizeof(child_real)) != 0) continue;
            if (snprintf(child_shown, sizeof(child_shown), "%s/%s", shown, ent.name) >= (int)sizeof(child_shown))
                continue;
            if (opt->xdev && lb_lstat(child_real, &cst) == 0 && cst.dev != opt->root_dev) continue;
            find_walk(ctx, child_real, child_shown, opt, depth + 1);
        }
        lb_closedir(dir);
    }
    return 0;
}

static int find_push(find_opt_t *opt, find_tok_t tok) {
    find_tok_t *nt = realloc(opt->tok, (size_t)(opt->ntok + 1) * sizeof(find_tok_t));
    if (!nt) return -1;
    opt->tok = nt;
    opt->tok[opt->ntok++] = tok;
    return 0;
}

int lb_applet_find(lb_ctx_t *ctx, int argc, char **argv) {
    const char *starts[32];
    int nstart = 0;
    int i = 1;
    find_opt_t opt;
    regex_t re;
    char real[LB_PATH_MAX];
    memset(&opt, 0, sizeof(opt));
    opt.maxdepth = -1;
    while (i < argc && argv[i][0] != '-' && strcmp(argv[i], "!") != 0 && strcmp(argv[i], "(") != 0 &&
           strcmp(argv[i], ")") != 0) {
        if (nstart < 32) starts[nstart++] = argv[i];
        i++;
    }
    if (nstart == 0) starts[nstart++] = ".";
    while (i < argc) {
        find_tok_t tok;
        memset(&tok, 0, sizeof(tok));
        if (strcmp(argv[i], "-a") == 0 || strcmp(argv[i], "-and") == 0) {
            tok.kind = FP_AND;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-o") == 0 || strcmp(argv[i], "-or") == 0) {
            tok.kind = FP_OR;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-not") == 0 || strcmp(argv[i], "!") == 0) {
            tok.kind = FP_NOT;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "(") == 0) {
            tok.kind = FP_LP;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], ")") == 0) {
            tok.kind = FP_RP;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-name") == 0 && i + 1 < argc) {
            tok.kind = FP_NAME;
            tok.s = argv[++i];
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-iname") == 0 && i + 1 < argc) {
            tok.kind = FP_INAME;
            tok.s = argv[++i];
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-path") == 0 && i + 1 < argc) {
            tok.kind = FP_PATH;
            tok.s = argv[++i];
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-mindepth") == 0 && i + 1 < argc) {
            tok.kind = FP_MINDEPTH;
            tok.n = atoi(argv[++i]);
            opt.mindepth = (int)tok.n;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-maxdepth") == 0 && i + 1 < argc) {
            tok.kind = FP_MAXDEPTH;
            tok.n = atoi(argv[++i]);
            opt.maxdepth = (int)tok.n;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-print") == 0) {
            tok.kind = FP_PRINT;
            opt.has_action = 1;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-print0") == 0) {
            tok.kind = FP_PRINT0;
            opt.has_action = 1;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-empty") == 0) {
            tok.kind = FP_EMPTY;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-xdev") == 0) {
            tok.kind = FP_XDEV;
            opt.xdev = 1;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-user") == 0 && i + 1 < argc) {
            int uid = 0, gid = 0;
            tok.kind = FP_USER;
            if (lb_lookup_user(argv[++i], &uid, &gid) != 0) {
                lb_puts_fd(ctx->fd_err, "find: unknown user\n");
                free(opt.tok);
                return 1;
            }
            tok.n = uid;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-group") == 0 && i + 1 < argc) {
            int gid = 0;
            tok.kind = FP_GROUP;
            if (lb_lookup_group(argv[++i], &gid) != 0) {
                lb_puts_fd(ctx->fd_err, "find: unknown group\n");
                free(opt.tok);
                return 1;
            }
            tok.n = gid;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-type") == 0 && i + 1 < argc) {
            tok.kind = FP_TYPE;
            i++;
            if (strcmp(argv[i], "f") == 0) tok.type = 1;
            else if (strcmp(argv[i], "d") == 0) tok.type = 2;
            else if (strcmp(argv[i], "l") == 0) tok.type = 3;
            else {
                lb_puts_fd(ctx->fd_err, "find: invalid type\n");
                free(opt.tok);
                return 1;
            }
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-regex") == 0 && i + 1 < argc) {
            tok.kind = FP_REGEX;
            tok.s = argv[++i];
            find_push(&opt, tok);
            i++;
            continue;
        }
        if ((strcmp(argv[i], "-mtime") == 0 || strcmp(argv[i], "-mmin") == 0 || strcmp(argv[i], "-size") == 0) &&
            i + 1 < argc) {
            const char *which = argv[i];
            const char *arg = argv[++i];
            int cmp = 0;
            long unit = 1;
            tok.n = find_parse_num(arg, &cmp, strcmp(which, "-size") == 0 ? &unit : NULL);
            tok.cmp = cmp;
            if (strcmp(which, "-mtime") == 0) tok.kind = FP_MTIME;
            else if (strcmp(which, "-mmin") == 0) tok.kind = FP_MMIN;
            else {
                const char *p = arg;
                tok.kind = FP_SIZE;
                if (*p == '+' || *p == '-') p++;
                while (*p >= '0' && *p <= '9') p++;
                tok.type = *p ? *p : 0;
                (void)unit;
            }
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-newer") == 0 && i + 1 < argc) {
            char path[LB_PATH_MAX];
            lb_stat_t st;
            tok.kind = FP_NEWER;
            if (lb_path_resolve(ctx, argv[++i], path, sizeof(path)) != 0 || lb_stat(path, &st) != 0) {
                lb_puts_fd(ctx->fd_err, "find: cannot stat -newer file\n");
                free(opt.tok);
                return 1;
            }
            tok.ref_mtime = st.mtime;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-perm") == 0 && i + 1 < argc) {
            const char *arg = argv[++i];
            tok.kind = FP_PERM;
            if (*arg == '-') {
                tok.cmp = 1;
                arg++;
            } else if (*arg == '/') {
                tok.cmp = 2;
                arg++;
            }
            tok.n = strtol(arg, NULL, 8);
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-prune") == 0) {
            tok.kind = FP_PRUNE;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-delete") == 0) {
            tok.kind = FP_DELETE;
            opt.has_action = 1;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-ls") == 0) {
            tok.kind = FP_LS;
            opt.has_action = 1;
            find_push(&opt, tok);
            i++;
            continue;
        }
        if (strcmp(argv[i], "-exec") == 0) {
            int start_exec = i + 1;
            int end_exec = start_exec;
            int plus = 0;
            while (end_exec < argc && strcmp(argv[end_exec], ";") != 0 && strcmp(argv[end_exec], "+") != 0)
                end_exec++;
            if (end_exec >= argc || end_exec == start_exec) {
                lb_puts_fd(ctx->fd_err, "find: -exec needs a command ending with ; or +\n");
                free(opt.tok);
                return 1;
            }
            plus = strcmp(argv[end_exec], "+") == 0;
            tok.kind = plus ? FP_EXEC_PLUS : FP_EXEC;
            tok.exec_argv = argv + start_exec;
            tok.exec_argc = end_exec - start_exec;
            opt.has_action = 1;
            find_push(&opt, tok);
            i = end_exec + 1;
            continue;
        }
        if (strcmp(argv[i], "-name") == 0 && i + 1 < argc) {
            opt.name_pat = argv[++i];
        } else if (strcmp(argv[i], "-iname") == 0 && i + 1 < argc) {
            opt.iname_pat = argv[++i];
        } else if (strcmp(argv[i], "-path") == 0 && i + 1 < argc) {
            opt.path_pat = argv[++i];
        } else if (strcmp(argv[i], "-mindepth") == 0 && i + 1 < argc) {
            opt.mindepth = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-print") == 0) {
            opt.print0 = 0;
        } else if (strcmp(argv[i], "-print0") == 0) {
            opt.print0 = 1;
        } else if (strcmp(argv[i], "-empty") == 0) {
            opt.empty = 1;
        } else if (strcmp(argv[i], "-maxdepth") == 0 && i + 1 < argc) {
            opt.maxdepth = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-exec") == 0) {
            int start_exec = i + 1;
            int end_exec = start_exec;
            while (end_exec < argc && strcmp(argv[end_exec], ";") != 0) end_exec++;
            if (end_exec >= argc || end_exec == start_exec) {
                lb_puts_fd(ctx->fd_err, "find: -exec needs a command ending with ;\n");
                if (opt.re) regfree(&re);
                return 1;
            }
            opt.exec_argv = argv + start_exec;
            opt.exec_argc = end_exec - start_exec;
            i = end_exec;
        } else if (strcmp(argv[i], "-type") == 0 && i + 1 < argc) {
            i++;
            if (strcmp(argv[i], "f") == 0) opt.type = 1;
            else if (strcmp(argv[i], "d") == 0) opt.type = 2;
            else if (strcmp(argv[i], "l") == 0) tok.type = 3;
            else {
                lb_puts_fd(ctx->fd_err, "find: invalid type\n");
                return 1;
            }
        } else if (strcmp(argv[i], "-regex") == 0 && i + 1 < argc) {
            if (regcomp(&re, argv[++i], REG_EXTENDED) != 0) {
                lb_puts_fd(ctx->fd_err, "find: invalid regex\n");
                return 1;
            }
            opt.re = &re;
        } else {
            lb_puts_fd(ctx->fd_err, "find: unknown predicate\n");
            if (opt.re) regfree(&re);
            free(opt.tok);
            return 1;
        }
        i++;
    }
    {
        int s;
        for (s = 0; s < nstart; s++) {
            if (lb_path_resolve(ctx, starts[s], real, sizeof(real)) != 0) {
                free(opt.tok);
                return 1;
            }
            find_walk(ctx, real, starts[s], &opt, 0);
        }
        if (opt.plus_n > 0) {
            opt.ctx = ctx;
            find_exec_plus_flush(&opt);
        }
    }
    free(opt.plus_paths);
    free(opt.tok);
    if (opt.re) regfree(&re);
    return 0;
}
