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
