#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
    PATH_REL = 0,
    PATH_ROOT,      /* /foo or \foo (root-absolute, no drive) */
    PATH_DRIVE_ABS, /* X:/foo */
    PATH_DRIVE_REL, /* X:foo or X: */
    PATH_UNC        /* //server/share, //?/..., //./... */
} path_kind_t;

static int is_sep(char c) {
    return c == '/' || c == '\\';
}

static int is_drive_letter(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static char drive_upper(char c) {
    if (c >= 'a' && c <= 'z') return (char)(c - 'a' + 'A');
    return c;
}

static int drive_index(char c) {
    char u = drive_upper(c);
    if (u < 'A' || u > 'Z') return -1;
    return u - 'A';
}

static void slashify(char *s) {
    size_t i;
    for (i = 0; s[i]; i++) {
        if (s[i] == '\\') s[i] = '/';
    }
}

/* Classify after slashify. ///foo collapses to PATH_ROOT; exactly // is UNC. */
static path_kind_t classify_slashified(const char *p) {
    if (!p || !p[0]) return PATH_REL;
    if (p[0] == '/' && p[1] == '/' && p[2] == '/') return PATH_ROOT;
    if (p[0] == '/' && p[1] == '/') return PATH_UNC;
    if (p[0] == '/') return PATH_ROOT;
    if (is_drive_letter(p[0]) && p[1] == ':') {
        if (p[2] == '\0') return PATH_DRIVE_REL;
        if (p[2] == '/') return PATH_DRIVE_ABS;
        return PATH_DRIVE_REL;
    }
    return PATH_REL;
}

static path_kind_t classify_path(const char *p) {
    char tmp[LB_PATH_MAX];
    if (!p || !p[0]) return PATH_REL;
    if (strlen(p) + 1 > sizeof(tmp)) return PATH_REL;
    memcpy(tmp, p, strlen(p) + 1);
    slashify(tmp);
    return classify_slashified(tmp);
}

static int is_abs(const char *p) {
    path_kind_t k = classify_path(p);
    return k == PATH_ROOT || k == PATH_DRIVE_ABS || k == PATH_UNC;
}

/* True if UNC-style prefix has non-empty server+share, or is //?/X: / //./dev. */
static int unc_prefix_complete(const char *prefix, size_t plen) {
    size_t i, slash;
    if (plen < 3 || prefix[0] != '/' || prefix[1] != '/') return 0;
    if (prefix[2] == '?' && plen >= 4 && prefix[3] == '/') {
        if (plen >= 8 &&
            (prefix[4] == 'U' || prefix[4] == 'u') &&
            (prefix[5] == 'N' || prefix[5] == 'n') &&
            (prefix[6] == 'C' || prefix[6] == 'c') &&
            prefix[7] == '/') {
            slash = 0;
            for (i = 8; i < plen; i++) {
                if (prefix[i] == '/') {
                    slash = i;
                    break;
                }
            }
            return slash > 8 && slash + 1 < plen && prefix[slash + 1] != 0;
        }
        /* //?/C:/... — need drive letter */
        if (plen >= 6 && is_drive_letter(prefix[4]) && prefix[5] == ':') return 1;
        return 0;
    }
    if (prefix[2] == '.' && plen >= 4 && prefix[3] == '/') {
        /* //./name */
        return plen > 4;
    }
    /* //server/share — both components non-empty */
    slash = 0;
    for (i = 2; i < plen; i++) {
        if (prefix[i] == '/') {
            slash = i;
            break;
        }
    }
    return slash > 2 && slash + 1 < plen && prefix[slash + 1] != 0;
}

/* Capture UNC / long-path / device prefix into prefix; return start index of remainder.
 * Returns (size_t)-1 on buffer overflow. */
static size_t capture_prefix(const char *tmp, char *prefix, size_t pref_n, size_t *plen_out, int *abs_out) {
    size_t i = 0;
    size_t plen = 0;
    *abs_out = 0;
    *plen_out = 0;
    prefix[0] = 0;

    if (is_drive_letter(tmp[0]) && tmp[1] == ':') {
        if (plen + 3 >= pref_n) return (size_t)-1;
        prefix[plen++] = drive_upper(tmp[0]);
        prefix[plen++] = ':';
        i = 2;
        if (tmp[i] == '/') {
            *abs_out = 1;
            prefix[plen++] = '/';
            i++;
        }
        prefix[plen] = 0;
        *plen_out = plen;
        return i;
    }

    if (tmp[0] == '/' && tmp[1] == '/' && tmp[2] != '/') {
        /* //?/C:/... or //?/UNC/server/share/... or //./... or //server/share/... */
        int parts = 0;
        *abs_out = 1;
        if (tmp[2] == '?' && tmp[3] == '/') {
            i = 4;
            if ((tmp[i] == 'U' || tmp[i] == 'u') &&
                (tmp[i + 1] == 'N' || tmp[i + 1] == 'n') &&
                (tmp[i + 2] == 'C' || tmp[i + 2] == 'c') &&
                tmp[i + 3] == '/') {
                parts = 0;
                i += 4;
                plen = 0;
                if (plen + 8 >= pref_n) return (size_t)-1;
                memcpy(prefix, "//?/UNC/", 8);
                plen = 8;
                while (tmp[i] && parts < 2) {
                    if (tmp[i] == '/') {
                        if (parts == 0) {
                            if (plen + 1 >= pref_n) return (size_t)-1;
                            prefix[plen++] = '/';
                            parts++;
                            i++;
                            continue;
                        }
                        break;
                    }
                    if (plen + 1 >= pref_n) return (size_t)-1;
                    prefix[plen++] = tmp[i++];
                }
                prefix[plen] = 0;
                *plen_out = plen;
                return i;
            }
            plen = 0;
            if (plen + 4 >= pref_n) return (size_t)-1;
            memcpy(prefix, "//?/", 4);
            plen = 4;
            while (tmp[i] && tmp[i] != '/') {
                if (plen + 1 >= pref_n) return (size_t)-1;
                prefix[plen++] = tmp[i++];
            }
            if (tmp[i] == '/') {
                if (plen + 1 >= pref_n) return (size_t)-1;
                prefix[plen++] = '/';
                i++;
            }
            prefix[plen] = 0;
            *plen_out = plen;
            return i;
        }
        if (tmp[2] == '.' && tmp[3] == '/') {
            plen = 0;
            if (plen + 4 >= pref_n) return (size_t)-1;
            memcpy(prefix, "//./", 4);
            plen = 4;
            i = 4;
            while (tmp[i] && tmp[i] != '/') {
                if (plen + 1 >= pref_n) return (size_t)-1;
                prefix[plen++] = tmp[i++];
            }
            prefix[plen] = 0;
            *plen_out = plen;
            return i;
        }
        /* //server/share */
        plen = 0;
        if (plen + 2 >= pref_n) return (size_t)-1;
        prefix[plen++] = '/';
        prefix[plen++] = '/';
        i = 2;
        parts = 0;
        while (tmp[i] && parts < 2) {
            if (tmp[i] == '/') {
                if (parts == 0) {
                    if (plen + 1 >= pref_n) return (size_t)-1;
                    prefix[plen++] = '/';
                    parts++;
                    i++;
                    continue;
                }
                break;
            }
            if (plen + 1 >= pref_n) return (size_t)-1;
            prefix[plen++] = tmp[i++];
        }
        prefix[plen] = 0;
        *plen_out = plen;
        return i;
    }

    if (tmp[0] == '/') {
        *abs_out = 1;
        if (plen + 2 >= pref_n) return (size_t)-1;
        prefix[plen++] = '/';
        prefix[plen] = 0;
        *plen_out = plen;
        i = 1;
        while (tmp[i] == '/') i++;
        return i;
    }

    return 0;
}

int lb_path_join(const char *dir, const char *name, char *out, size_t n) {
    size_t dl, nl, need;
    if (!dir || !name || !out || n == 0) return -1;
    if (is_abs(name) || classify_path(name) == PATH_DRIVE_REL) {
        if (strlen(name) + 1 > n) return -1;
        memcpy(out, name, strlen(name) + 1);
        return 0;
    }
    dl = strlen(dir);
    nl = strlen(name);
    if (dl > (size_t)-1 - nl - 2) return -1;
    need = dl + 1 + nl + 1;
    if (need > n) return -1;
    memcpy(out, dir, dl);
    if (dl == 0 || !is_sep(dir[dl - 1])) out[dl++] = '/';
    memcpy(out + dl, name, nl + 1);
    return 0;
}

static const char *drive_cwd_get(const lb_ctx_t *ctx, char drive) {
    int idx = drive_index(drive);
    if (!ctx || idx < 0) return NULL;
    if (ctx->drive_cwd[idx] && ctx->drive_cwd[idx][0]) return ctx->drive_cwd[idx];
    return NULL;
}

int lb_drive_cwd_set(lb_ctx_t *ctx, const char *path) {
    int idx;
    char *copy;
    char norm[LB_PATH_MAX];
    size_t n;
    path_kind_t kind;
    if (!ctx || !path || !path[0]) return -1;
    if (lb_path_normalize(path, norm, sizeof(norm)) != 0) return -1;
    kind = classify_path(norm);
    if (kind != PATH_DRIVE_ABS) return -1;
    idx = drive_index(norm[0]);
    if (idx < 0) return -1;
    norm[0] = drive_upper(norm[0]);
    n = strlen(norm);
    copy = malloc(n + 1);
    if (!copy) return -1;
    memcpy(copy, norm, n + 1);
    free(ctx->drive_cwd[idx]);
    ctx->drive_cwd[idx] = copy;
    return 0;
}

void lb_drive_cwd_clear(lb_ctx_t *ctx) {
    int i;
    if (!ctx) return;
    for (i = 0; i < 26; i++) {
        free(ctx->drive_cwd[i]);
        ctx->drive_cwd[i] = NULL;
    }
}

int lb_drive_cwd_save(const lb_ctx_t *ctx, char *slots[26]) {
    int i;
    if (!ctx || !slots) return -1;
    for (i = 0; i < 26; i++) {
        slots[i] = NULL;
        if (ctx->drive_cwd[i] && ctx->drive_cwd[i][0]) {
            size_t n = strlen(ctx->drive_cwd[i]);
            slots[i] = malloc(n + 1);
            if (!slots[i]) {
                int j;
                for (j = 0; j < i; j++) {
                    free(slots[j]);
                    slots[j] = NULL;
                }
                return -1;
            }
            memcpy(slots[i], ctx->drive_cwd[i], n + 1);
        }
    }
    return 0;
}

void lb_drive_cwd_restore(lb_ctx_t *ctx, char *slots[26]) {
    int i;
    if (!ctx || !slots) return;
    for (i = 0; i < 26; i++) {
        free(ctx->drive_cwd[i]);
        ctx->drive_cwd[i] = slots[i];
        slots[i] = NULL;
    }
}

void lb_drive_cwd_save_free(char *slots[26]) {
    int i;
    if (!slots) return;
    for (i = 0; i < 26; i++) {
        free(slots[i]);
        slots[i] = NULL;
    }
}

int lb_ctx_set_cwd(lb_ctx_t *ctx, const char *path) {
    char resolved[LB_PATH_MAX];
    char norm[LB_PATH_MAX];
    if (!ctx || !path) return -1;
    if (lb_path_resolve(ctx, path, resolved, sizeof(resolved)) != 0) return -1;
    if (lb_path_normalize(resolved, norm, sizeof(norm)) != 0) return -1;
    snprintf(ctx->cwd, sizeof(ctx->cwd), "%s", norm);
    (void)lb_drive_cwd_set(ctx, norm);
    lb_var_set(ctx, "PWD", ctx->cwd, 1);
    return 0;
}

int lb_ctx_set_cwd_abs(lb_ctx_t *ctx, const char *abs) {
    char norm[LB_PATH_MAX];
    if (!ctx || !abs || !abs[0]) return -1;
    if (lb_path_normalize(abs, norm, sizeof(norm)) != 0) {
        snprintf(ctx->cwd, sizeof(ctx->cwd), "%s", abs);
        slashify(ctx->cwd);
    } else {
        snprintf(ctx->cwd, sizeof(ctx->cwd), "%s", norm);
    }
    (void)lb_drive_cwd_set(ctx, ctx->cwd);
    lb_var_set(ctx, "PWD", ctx->cwd, 1);
    return 0;
}

int lb_path_resolve(const lb_ctx_t *ctx, const char *in, char *out, size_t n) {
    path_kind_t kind;
    char tmp[LB_PATH_MAX];
    char built[LB_PATH_MAX];
    char slash[LB_PATH_MAX];
    if (!ctx || !in || !out || n == 0) return -1;
    if (strlen(in) + 1 > sizeof(slash)) return -1;
    memcpy(slash, in, strlen(in) + 1);
    slashify(slash);
    kind = classify_slashified(slash);

#if defined(_WIN32)
    if (kind == PATH_ROOT) {
        char drive = 0;
        const char *rest = slash;
        size_t rlen;
        while (rest[0] == '/') rest++;
        rlen = strlen(rest);
        if (is_drive_letter(ctx->cwd[0]) && ctx->cwd[1] == ':') drive = ctx->cwd[0];
        if (!drive) {
            if (1 + rlen + 1 > sizeof(built)) return -1;
            built[0] = '/';
            memcpy(built + 1, rest, rlen + 1);
        } else {
            if (3 + rlen + 1 > sizeof(built)) return -1;
            built[0] = drive;
            built[1] = ':';
            built[2] = '/';
            memcpy(built + 3, rest, rlen + 1);
        }
    } else if (kind == PATH_DRIVE_REL) {
        const char *base = drive_cwd_get(ctx, slash[0]);
        char fallback[8];
        const char *rel = slash + 2;
        if (!base) {
            snprintf(fallback, sizeof(fallback), "%c:/", drive_upper(slash[0]));
            base = fallback;
        }
        if (!rel[0]) {
            if (strlen(base) + 1 > sizeof(built)) return -1;
            memcpy(built, base, strlen(base) + 1);
        } else if (lb_path_join(base, rel, built, sizeof(built)) != 0) {
            return -1;
        }
    } else if (kind == PATH_DRIVE_ABS || kind == PATH_UNC) {
        if (strlen(slash) + 1 > sizeof(built)) return -1;
        memcpy(built, slash, strlen(slash) + 1);
    } else {
        if (lb_path_join(ctx->cwd, slash, built, sizeof(built)) != 0) return -1;
    }
#else
    (void)drive_cwd_get;
    if (kind == PATH_DRIVE_REL) {
        if (lb_path_join(ctx->cwd, slash, built, sizeof(built)) != 0) return -1;
    } else if (kind == PATH_DRIVE_ABS || kind == PATH_UNC || kind == PATH_ROOT) {
        /* Collapse ///foo to /foo on POSIX too. */
        if (kind == PATH_ROOT) {
            const char *rest = slash;
            size_t rlen;
            while (rest[0] == '/') rest++;
            rlen = strlen(rest);
            /* '/' + rest + NUL must fit; avoid -Wformat-truncation under -O1. */
            if (1 + rlen + 1 > sizeof(built)) return -1;
            built[0] = '/';
            memcpy(built + 1, rest, rlen + 1);
        } else {
            if (strlen(slash) + 1 > sizeof(built)) return -1;
            memcpy(built, slash, strlen(slash) + 1);
        }
    } else {
        if (lb_path_join(ctx->cwd, slash, built, sizeof(built)) != 0) return -1;
    }
#endif

    if (lb_path_normalize(built, tmp, sizeof(tmp)) != 0) return -1;
    if (strlen(tmp) + 1 > n) return -1;
    memcpy(out, tmp, strlen(tmp) + 1);
    return 0;
}

int lb_ctx_env_get(const lb_ctx_t *ctx, const char *key, const char **val) {
    int i;
    if (!ctx || !key || !val) return -1;
    if (lb_vars_ensure((lb_ctx_t *)ctx) != 0) return -1;
    for (i = 0; i < ctx->var_n; i++) {
        if (strcmp(ctx->vars[i].name, key) == 0) {
            *val = ctx->vars[i].value;
            return 0;
        }
    }
    return -1;
}

int lb_path_normalize(const char *in, char *out, size_t n) {
    char tmp[LB_PATH_MAX];
    char prefix[LB_PATH_MAX];
    char *parts[256];
    int np = 0;
    size_t i = 0, o = 0;
    int abs = 0;
    size_t plen = 0;
    int drive_root = 0;
    int unc_prefix = 0;
    if (!in || !out || n == 0) return -1;
    if (strlen(in) + 1 > sizeof(tmp)) return -1;
    strcpy(tmp, in);
    slashify(tmp);
    /* Collapse ///+ leading to single / so capture treats as root. */
    if (tmp[0] == '/' && tmp[1] == '/' && tmp[2] == '/') {
        size_t r = 0, w = 0;
        while (tmp[r] == '/') r++;
        tmp[w++] = '/';
        while (tmp[r]) tmp[w++] = tmp[r++];
        tmp[w] = 0;
    }
    i = capture_prefix(tmp, prefix, sizeof(prefix), &plen, &abs);
    if (i == (size_t)-1) return -1;
    if (plen >= 2 && is_drive_letter(prefix[0]) && prefix[1] == ':' && abs)
        drive_root = 1;
    if (plen >= 2 && prefix[0] == '/' && prefix[1] == '/') {
        unc_prefix = 1;
        if (!unc_prefix_complete(prefix, plen)) return -1;
    }

    while (tmp[i]) {
        char *start;
        while (tmp[i] == '/') i++;
        if (!tmp[i]) break;
        start = tmp + i;
        while (tmp[i] && tmp[i] != '/') i++;
        if (tmp[i]) tmp[i++] = 0;
        if (strcmp(start, ".") == 0) continue;
        if (strcmp(start, "..") == 0) {
            if (np > 0 && strcmp(parts[np - 1], "..") != 0) np--;
            else if (!abs) {
                if (np >= 256) return -1;
                parts[np++] = start;
            }
            continue;
        }
        if (np >= 256) return -1;
        parts[np++] = start;
    }

    if (plen) {
        if (plen + 1 > n) return -1;
        memcpy(out, prefix, plen);
        o = plen;
    } else if (abs) {
        if (1 >= n) return -1;
        out[o++] = '/';
    }

    for (i = 0; i < (size_t)np; i++) {
        size_t ln = strlen(parts[i]);
        /* Drive-relative X:foo must stay X:foo, not X:/foo. */
        if (o && out[o - 1] != '/') {
            int drive_rel_first = !abs && plen == 2 && i == 0 &&
                                 is_drive_letter(out[0]) && out[1] == ':';
            if (!drive_rel_first) {
                if (o + 1 >= n) return -1;
                out[o++] = '/';
            }
        }
        if (o + ln + 1 > n) return -1;
        memcpy(out + o, parts[i], ln);
        o += ln;
    }
    if (o == 0) out[o++] = '.';
    /* Keep Unix root "/" and Windows drive root "X:/". Keep UNC prefixes intact. */
    if (o > 1 && out[o - 1] == '/') {
        int keep = 0;
        if (o == 1 && out[0] == '/') keep = 1;
        if (drive_root && o == 3 && is_drive_letter(out[0]) && out[1] == ':' && out[2] == '/') keep = 1;
        if (unc_prefix && np == 0) keep = 1;
        if (!keep) o--;
    }
    /* Drive-absolute with no components must remain X:/ */
    if (drive_root && np == 0 && o == 2 && is_drive_letter(out[0]) && out[1] == ':') {
        if (o + 1 >= n) return -1;
        out[o++] = '/';
    }
    out[o] = 0;
    return 0;
}

int lb_size_grow(size_t cap, size_t need, size_t *out) {
    size_t nc = cap;
    if (!out) return -1;
    if (need < cap) need = cap;
    if (nc == 0) nc = 64;
    while (nc < need) {
        if (nc > (size_t)-1 / 2) return -1;
        nc *= 2;
    }
    *out = nc;
    return 0;
}

int lb_write_all(int fd, const void *buf, size_t n) {
    const char *p = buf;
    size_t left = n;
    while (left) {
        int w = lb_write(fd, p, left);
        if (w <= 0) return -1;
        p += w;
        left -= (size_t)w;
    }
    return 0;
}

int lb_puts_fd(int fd, const char *s) {
    return lb_write_all(fd, s, strlen(s));
}
