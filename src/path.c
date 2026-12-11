#include "internal.h"

#include <string.h>

static int is_sep(char c) {
    return c == '/' || c == '\\';
}

static int is_abs(const char *p) {
    if (!p || !p[0]) return 0;
    if (is_sep(p[0])) return 1;
    if (((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) &&
        p[1] == ':' && (p[2] == '\0' || is_sep(p[2])))
        return 1;
    return 0;
}

int lb_path_join(const char *dir, const char *name, char *out, size_t n) {
    size_t dl, nl, need;
    if (!dir || !name || !out || n == 0) return -1;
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

int lb_path_resolve(const lb_ctx_t *ctx, const char *in, char *out, size_t n) {
    size_t i;
    if (!in || !out || n == 0) return -1;
    if (is_abs(in)) {
        if (strlen(in) + 1 > n) return -1;
        memcpy(out, in, strlen(in) + 1);
    } else {
        if (lb_path_join(ctx->cwd, in, out, n) != 0) return -1;
    }
    for (i = 0; out[i]; i++) {
        if (out[i] == '\\') out[i] = '/';
    }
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
    char *parts[256];
    int np = 0;
    size_t i = 0, o = 0;
    int abs = 0;
    char prefix[8] = {0};
    size_t plen = 0;
    if (!in || !out || n == 0) return -1;
    if (strlen(in) + 1 > sizeof(tmp)) return -1;
    strcpy(tmp, in);
    for (i = 0; tmp[i]; i++)
        if (tmp[i] == '\\') tmp[i] = '/';
    i = 0;
    if (((tmp[0] >= 'A' && tmp[0] <= 'Z') || (tmp[0] >= 'a' && tmp[0] <= 'z')) && tmp[1] == ':') {
        prefix[0] = tmp[0];
        prefix[1] = ':';
        plen = 2;
        i = 2;
        if (tmp[i] == '/') {
            abs = 1;
            i++;
        }
    } else if (tmp[0] == '/') {
        abs = 1;
        while (tmp[i] == '/') i++;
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
        if (plen + 1 >= n) return -1;
        memcpy(out, prefix, plen);
        o = plen;
        if (abs) out[o++] = '/';
    } else if (abs) {
        out[o++] = '/';
    }
    for (i = 0; i < (size_t)np; i++) {
        size_t ln = strlen(parts[i]);
        if (o && out[o - 1] != '/') {
            if (o + 1 >= n) return -1;
            out[o++] = '/';
        }
        if (o + ln + 1 > n) return -1;
        memcpy(out + o, parts[i], ln);
        o += ln;
    }
    if (o == 0) out[o++] = '.';
    if (o > 1 && out[o - 1] == '/') o--;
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
