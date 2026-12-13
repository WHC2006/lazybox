#include "internal.h"
#include "packio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

char *lb_pack_slurp_fd(int fd, size_t *outn) {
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

char *lb_pack_slurp_path(lb_ctx_t *ctx, const char *name, size_t *outn) {
    char path[LB_PATH_MAX];
    int fd;
    char *data;
    if (!name || strcmp(name, "-") == 0) return lb_pack_slurp_fd(ctx->fd_in, outn);
    if (lb_path_resolve(ctx, name, path, sizeof(path)) != 0) return NULL;
    fd = lb_open(path, LB_O_RDONLY, 0);
    if (fd < 0) return NULL;
    data = lb_pack_slurp_fd(fd, outn);
    lb_close(fd);
    return data;
}

int lb_pack_write_path(lb_ctx_t *ctx, const char *name, const void *data, size_t n) {
    char path[LB_PATH_MAX];
    int fd, rc;
    if (lb_path_resolve(ctx, name, path, sizeof(path)) != 0) return -1;
    fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0666);
    if (fd < 0) return -1;
    rc = lb_write_all(fd, data, n);
    lb_close(fd);
    return rc;
}

static int has_dotdot(const char *name) {
    const char *p = name;
    while (*p) {
        if ((p == name || p[-1] == '/' || p[-1] == '\\') && p[0] == '.' && p[1] == '.' &&
            (p[2] == 0 || p[2] == '/' || p[2] == '\\'))
            return 1;
        p++;
    }
    return 0;
}

/* Reject members that would escape the extract directory (align with tar_safe_name). */
int lb_pack_safe_name(const char *name) {
    if (!name || !name[0]) return 0;
    if (name[0] == '/' || name[0] == '\\') return 0;
    if (name[1] == ':' && ((name[0] >= 'a' && name[0] <= 'z') || (name[0] >= 'A' && name[0] <= 'Z')))
        return 0;
    if (name[0] == '/' && name[1] == '/') return 0;
    return !has_dotdot(name);
}

void lb_pack_mkdir_parents(const char *path) {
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
}

static int path_is_sep(char c) {
    return c == '/' || c == '\\';
}

static void path_trim_trailing_sep(char *p) {
    size_t n;
    if (!p || !p[0]) return;
    n = strlen(p);
    while (n > 1 && path_is_sep(p[n - 1])) {
        p[--n] = 0;
    }
}

int lb_pack_path_under(const char *root, const char *path) {
    char rn[LB_PATH_MAX], pn[LB_PATH_MAX];
    size_t rl;
    if (!root || !path) return 0;
    if (lb_path_normalize(root, rn, sizeof(rn)) != 0) return 0;
    if (lb_path_normalize(path, pn, sizeof(pn)) != 0) return 0;
    path_trim_trailing_sep(rn);
    path_trim_trailing_sep(pn);
    rl = strlen(rn);
    if (strcmp(rn, pn) == 0) return 1;
    if (rl == 0) return 0;
    if (strncmp(pn, rn, rl) != 0) return 0;
    return path_is_sep(pn[rl]);
}

int lb_pack_under_root(const char *root, const char *name, char *out, size_t outn) {
    char joined[LB_PATH_MAX], norm[LB_PATH_MAX], rnorm[LB_PATH_MAX];
    if (!root || !name || !out || outn == 0) return -1;
    if (!lb_pack_safe_name(name)) return -1;
    if (lb_path_normalize(root, rnorm, sizeof(rnorm)) != 0) return -1;
    path_trim_trailing_sep(rnorm);
    if (lb_path_join(rnorm, name, joined, sizeof(joined)) != 0) return -1;
    if (lb_path_normalize(joined, norm, sizeof(norm)) != 0) return -1;
    path_trim_trailing_sep(norm);
    if (!lb_pack_path_under(rnorm, norm)) return -1;
    if (strlen(norm) + 1 > outn) return -1;
    memcpy(out, norm, strlen(norm) + 1);
    return 0;
}

/* Resolve a symlink target relative to parent_dir; require result under root. */
static int symlink_stays_under(const char *root, const char *parent, const char *target) {
    char joined[LB_PATH_MAX], resolved[LB_PATH_MAX];
    if (!target || !target[0]) return 0;
    if (target[0] == '/' || target[0] == '\\') return 0;
    if (target[1] == ':' && ((target[0] >= 'a' && target[0] <= 'z') ||
                             (target[0] >= 'A' && target[0] <= 'Z')))
        return 0;
    if (lb_path_join(parent, target, joined, sizeof(joined)) != 0) return 0;
    if (lb_path_normalize(joined, resolved, sizeof(resolved)) != 0) return 0;
    return lb_pack_path_under(root, resolved);
}

int lb_pack_symlink_under(const char *root, const char *link_name, const char *target) {
    char link_path[LB_PATH_MAX], parent[LB_PATH_MAX];
    size_t n, i;
    if (!root || !link_name || !target) return 0;
    if (!lb_pack_safe_name(link_name)) return 0;
    if (lb_pack_under_root(root, link_name, link_path, sizeof(link_path)) != 0) return 0;
    n = strlen(link_path);
    memcpy(parent, link_path, n + 1);
    i = n;
    while (i > 0 && !path_is_sep(parent[i - 1])) i--;
    if (i == 0) {
        snprintf(parent, sizeof(parent), "%s", root);
    } else {
        parent[i > 1 ? i - 1 : i] = 0;
        if (!parent[0]) snprintf(parent, sizeof(parent), "%s", root);
    }
    return symlink_stays_under(root, parent, target);
}

int lb_pack_open_under(const char *root, const char *name, int flags, int mode) {
    char rnorm[LB_PATH_MAX], cur[LB_PATH_MAX], final_path[LB_PATH_MAX];
    char namebuf[LB_PATH_MAX];
    char *seg, *save;
    size_t rn;
    lb_stat_t st;

    if (!root || !name) return -1;
    if (!lb_pack_safe_name(name)) return -1;
    if (lb_path_normalize(root, rnorm, sizeof(rnorm)) != 0) return -1;
    path_trim_trailing_sep(rnorm);
    if (lb_pack_under_root(rnorm, name, final_path, sizeof(final_path)) != 0) return -1;

    snprintf(namebuf, sizeof(namebuf), "%s", name);
    snprintf(cur, sizeof(cur), "%s", rnorm);
    rn = strlen(rnorm);

    /* Walk each path segment; refuse intermediate symlinks that escape root. */
    for (seg = strtok_r(namebuf, "/\\", &save); seg; seg = strtok_r(NULL, "/\\", &save)) {
        int last;
        char next[LB_PATH_MAX];
        char *peek = save;
        while (peek && (*peek == '/' || *peek == '\\')) peek++;
        last = !peek || !*peek;

        if (lb_path_join(cur, seg, next, sizeof(next)) != 0) return -1;
        if (lb_lstat(next, &st) == 0 && st.is_lnk) {
            char target[LB_PATH_MAX];
            if (lb_readlink(next, target, sizeof(target)) != 0) return -1;
            if (!symlink_stays_under(rnorm, cur, target)) return -1;
            /* Intermediate link that stays under root: follow into cur for next segs. */
            if (!last) {
                char dest[LB_PATH_MAX];
                if (lb_path_join(cur, target, dest, sizeof(dest)) != 0) return -1;
                if (lb_path_normalize(dest, cur, sizeof(cur)) != 0) return -1;
                path_trim_trailing_sep(cur);
                if (!lb_pack_path_under(rnorm, cur)) return -1;
                continue;
            }
            /* Final component is a symlink: refuse (open with NOFOLLOW instead). */
            return -1;
        }
        if (!last) {
            if (lb_lstat(next, &st) != 0) {
                if (lb_mkdir(next) != 0) {
                    /* race / already exists as dir is fine */
                    if (lb_lstat(next, &st) != 0 || !st.is_dir) return -1;
                }
            } else if (!st.is_dir) {
                return -1;
            }
            snprintf(cur, sizeof(cur), "%s", next);
            if (strncmp(cur, rnorm, rn) != 0) return -1;
        }
    }

    return lb_open(final_path, flags | LB_O_NOFOLLOW, mode);
}

void lb_put_u32le(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)(v & 0xff);
    p[1] = (unsigned char)((v >> 8) & 0xff);
    p[2] = (unsigned char)((v >> 16) & 0xff);
    p[3] = (unsigned char)((v >> 24) & 0xff);
}

void lb_put_u16le(unsigned char *p, uint16_t v) {
    p[0] = (unsigned char)(v & 0xff);
    p[1] = (unsigned char)((v >> 8) & 0xff);
}

uint32_t lb_get_u32le(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

uint16_t lb_get_u16le(const unsigned char *p) {
    return (uint16_t)(p[0] | (p[1] << 8));
}

uint32_t lb_get_u32be(const unsigned char *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

void lb_ar_name(const char *raw, char *out, size_t n) {
    size_t i = 0;
    while (i < 16 && raw[i] && raw[i] != '/' && raw[i] != ' ') {
        if (i + 1 < n) out[i] = raw[i];
        i++;
    }
    if (i < n) out[i] = 0;
    else if (n) out[n - 1] = 0;
}

long lb_ar_size(const char *raw) {
    char tmp[12];
    memcpy(tmp, raw, 10);
    tmp[10] = 0;
    return strtol(tmp, NULL, 10);
}
