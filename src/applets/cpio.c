#include "internal.h"
#include "cmdutil.h"
#include "packio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static unsigned hex8(const char *s) {
    unsigned v = 0;
    int i;
    for (i = 0; i < 8; i++) {
        char c = s[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
    }
    return v;
}

static int read_exact(int fd, void *buf, size_t n) {
    char *p = buf;
    size_t left = n;
    while (left) {
        int r = lb_read(fd, p, left);
        if (r <= 0) return -1;
        p += r;
        left -= (size_t)r;
    }
    return 0;
}

static int pad4(size_t n) {
    return (int)((4 - (n % 4)) % 4);
}

static void hex_field(char *dst, unsigned v) {
    static const char *hex = "0123456789ABCDEF";
    int i;
    for (i = 7; i >= 0; i--) {
        dst[i] = hex[v & 15];
        v >>= 4;
    }
}

static int cpio_write_one(lb_ctx_t *ctx, const char *name) {
    char path[LB_PATH_MAX];
    char hdr[110];
    lb_stat_t st;
    unsigned namesize = (unsigned)strlen(name) + 1;
    unsigned filesize = 0;
    unsigned mode = 0100644;
    char *data = NULL;
    int fd;
    if (lb_path_resolve(ctx, name, path, sizeof(path)) != 0) return -1;
    if (lb_lstat(path, &st) != 0) return -1;
    mode = st.mode & 0177777;
    if (st.is_reg) filesize = (unsigned)st.size;
    memcpy(hdr, "070701", 6);
    hex_field(hdr + 6, 0);
    hex_field(hdr + 14, mode);
    hex_field(hdr + 22, (unsigned)st.uid);
    hex_field(hdr + 30, (unsigned)st.gid);
    hex_field(hdr + 38, (unsigned)(st.nlink ? st.nlink : 1));
    hex_field(hdr + 46, (unsigned)st.mtime);
    hex_field(hdr + 54, filesize);
    hex_field(hdr + 62, 0);
    hex_field(hdr + 70, 0);
    hex_field(hdr + 78, 0);
    hex_field(hdr + 86, 0);
    hex_field(hdr + 94, namesize);
    hex_field(hdr + 102, 0);
    if (lb_write_all(ctx->fd_out, hdr, 110) != 0) return -1;
    if (lb_write_all(ctx->fd_out, name, namesize) != 0) return -1;
    {
        int pad = pad4(110 + namesize);
        char z[4] = {0};
        if (pad && lb_write_all(ctx->fd_out, z, (size_t)pad) != 0) return -1;
    }
    if (filesize) {
        data = malloc(filesize);
        if (!data) return -1;
        fd = lb_open(path, LB_O_RDONLY, 0);
        if (fd < 0 || read_exact(fd, data, filesize) != 0) {
            if (fd >= 0) lb_close(fd);
            free(data);
            return -1;
        }
        lb_close(fd);
        if (lb_write_all(ctx->fd_out, data, filesize) != 0) {
            free(data);
            return -1;
        }
        free(data);
        {
            int pad = pad4(filesize);
            char z[4] = {0};
            if (pad && lb_write_all(ctx->fd_out, z, (size_t)pad) != 0) return -1;
        }
    }
    return 0;
}

static int cpio_trailer(lb_ctx_t *ctx) {
    char hdr[110];
    const char *name = "TRAILER!!!";
    unsigned namesize = 11;
    memset(hdr, '0', sizeof(hdr));
    memcpy(hdr, "070701", 6);
    hex_field(hdr + 6, 0);
    hex_field(hdr + 14, 0);
    hex_field(hdr + 22, 0);
    hex_field(hdr + 30, 0);
    hex_field(hdr + 38, 1);
    hex_field(hdr + 46, 0);
    hex_field(hdr + 54, 0);
    hex_field(hdr + 62, 0);
    hex_field(hdr + 70, 0);
    hex_field(hdr + 78, 0);
    hex_field(hdr + 86, 0);
    hex_field(hdr + 94, namesize);
    hex_field(hdr + 102, 0);
    if (lb_write_all(ctx->fd_out, hdr, 110) != 0) return -1;
    if (lb_write_all(ctx->fd_out, name, namesize) != 0) return -1;
    {
        int pad = pad4(110 + namesize);
        char z[4] = {0};
        if (pad && lb_write_all(ctx->fd_out, z, (size_t)pad) != 0) return -1;
    }
    return 0;
}

static int read_line_fd(int fd, char *buf, size_t n) {
    size_t len = 0;
    while (len + 1 < n) {
        char c;
        int r = lb_read(fd, &c, 1);
        if (r <= 0) break;
        if (c == '\n') break;
        if (c != '\r') buf[len++] = c;
    }
    buf[len] = 0;
    return len ? 1 : 0;
}

static int cpio_read(lb_ctx_t *ctx, int list_only) {
    char extract_root[LB_PATH_MAX];
    if (ctx && ctx->cwd[0])
        snprintf(extract_root, sizeof(extract_root), "%s", ctx->cwd);
    else if (lb_getcwd(extract_root, sizeof(extract_root)) != 0)
        return 1;
    for (;;) {
        char hdr[110];
        unsigned namesize, filesize, mode;
        char *name;
        char path[LB_PATH_MAX];
        if (read_exact(ctx->fd_in, hdr, 110) != 0) return 1;
        if (memcmp(hdr, "070701", 6) != 0 && memcmp(hdr, "070702", 6) != 0) return 1;
        mode = hex8(hdr + 14);
        filesize = hex8(hdr + 54);
        namesize = hex8(hdr + 94);
        if (namesize == 0 || namesize > LB_PATH_MAX) return 1;
        name = malloc(namesize);
        if (!name) return 1;
        if (read_exact(ctx->fd_in, name, namesize) != 0) {
            free(name);
            return 1;
        }
        /* newc namesize includes the trailing NUL; reject truncated/corrupt names */
        if (name[namesize - 1] != '\0') {
            free(name);
            return 1;
        }
        {
            int pad = pad4(110 + namesize);
            char z[4];
            if (pad && read_exact(ctx->fd_in, z, (size_t)pad) != 0) {
                free(name);
                return 1;
            }
        }
        if (strcmp(name, "TRAILER!!!") == 0) {
            free(name);
            return 0;
        }
        if (list_only) {
            lb_puts_fd(ctx->fd_out, name);
            lb_puts_fd(ctx->fd_out, "\n");
        } else if (!lb_pack_safe_name(name) ||
                   lb_pack_under_root(extract_root, name, path, sizeof(path)) != 0) {
            /* skip payload for unsafe names */
            unsigned left = filesize;
            char buf[4096];
            while (left) {
                unsigned chunk = left > sizeof(buf) ? (unsigned)sizeof(buf) : left;
                if (read_exact(ctx->fd_in, buf, chunk) != 0) {
                    free(name);
                    return 1;
                }
                left -= chunk;
            }
            filesize = 0;
            free(name);
            name = NULL;
            /* continue after padding below */
        } else if ((mode & 0170000) == 0040000) {
            lb_pack_mkdir_parents(path);
            lb_mkdir(path);
        } else {
            int fd = lb_pack_open_under(extract_root, name, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC,
                                        (int)(mode & 0777));
            unsigned left = filesize;
            char buf[4096];
            while (left) {
                unsigned chunk = left > sizeof(buf) ? (unsigned)sizeof(buf) : left;
                if (read_exact(ctx->fd_in, buf, chunk) != 0) {
                    if (fd >= 0) lb_close(fd);
                    free(name);
                    return 1;
                }
                if (fd >= 0) lb_write_all(fd, buf, chunk);
                left -= chunk;
            }
            if (fd >= 0) lb_close(fd);
            filesize = 0;
        }
        if (filesize) {
            unsigned left = filesize;
            char buf[4096];
            while (left) {
                unsigned chunk = left > sizeof(buf) ? (unsigned)sizeof(buf) : left;
                if (read_exact(ctx->fd_in, buf, chunk) != 0) {
                    free(name);
                    return 1;
                }
                left -= chunk;
            }
        }
        {
            int pad = pad4(filesize ? filesize : hex8(hdr + 54));
            char z[4];
            unsigned orig = hex8(hdr + 54);
            pad = pad4(orig);
            if (pad && read_exact(ctx->fd_in, z, (size_t)pad) != 0) {
                free(name);
                return 1;
            }
        }
        free(name);
    }
}

int lb_applet_cpio(lb_ctx_t *ctx, int argc, char **argv) {
    int mode = 0;
    int i;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0 || strcmp(argv[i], "-o") == 0) mode = 1;
        else if (strchr(argv[i], 'o') && argv[i][0] == '-') mode = 1;
        if (strcmp(argv[i], "-i") == 0 || (argv[i][0] == '-' && strchr(argv[i], 'i'))) mode = 2;
        if (strcmp(argv[i], "-t") == 0 || (argv[i][0] == '-' && strchr(argv[i], 't'))) mode = 3;
    }
    if (mode == 1) {
        char name[LB_PATH_MAX];
        while (read_line_fd(ctx->fd_in, name, sizeof(name))) {
            if (name[0] && cpio_write_one(ctx, name) != 0) return lb_fail_cmd(ctx, "cpio");
        }
        return cpio_trailer(ctx) == 0 ? 0 : 1;
    }
    if (mode == 2) return cpio_read(ctx, 0);
    if (mode == 3) return cpio_read(ctx, 1);
    lb_puts_fd(ctx->fd_err, "cpio: need -i, -t, or -o\n");
    return 1;
}
