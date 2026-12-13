#include "internal.h"
#include "cmdutil.h"
#include "fsutil.h"
#include "packio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

int lb_applet_ar(lb_ctx_t *ctx, int argc, char **argv) {
    const char *op = NULL;
    const char *archive = NULL;
    int i;
    if (argc < 3) return 1;
    op = argv[1];
    if (op[0] == '-') op++;
    archive = argv[2];
    if (strchr(op, 'r')) {
        size_t total = 8;
        unsigned char *buf;
        size_t used = 0;
        for (i = 3; i < argc; i++) {
            size_t n = 0;
            char *data = lb_pack_slurp_path(ctx, argv[i], &n);
            if (!data) return 1;
            total += 60 + n + (n & 1);
            free(data);
        }
        buf = malloc(total ? total : 1);
        if (!buf) return 1;
        memcpy(buf, "!<arch>\n", 8);
        used = 8;
        for (i = 3; i < argc; i++) {
            size_t n = 0;
            char *data = lb_pack_slurp_path(ctx, argv[i], &n);
            char hdr[60];
            const char *nm = lb_fs_base_name(argv[i]);
            if (!data) {
                free(buf);
                return 1;
            }
            memset(hdr, ' ', sizeof(hdr));
            {
                size_t nl = strlen(nm);
                if (nl > 15) nl = 15;
                memcpy(hdr, nm, nl);
                if (nl < 16) hdr[nl] = '/';
            }
            snprintf(hdr + 16, 13, "%-12ld", 0L);
            snprintf(hdr + 28, 7, "%-6d", 0);
            snprintf(hdr + 34, 7, "%-6d", 0);
            snprintf(hdr + 40, 9, "%-8o", 0644);
            snprintf(hdr + 48, 11, "%-10ld", (long)n);
            hdr[58] = '`';
            hdr[59] = '\n';
            memcpy(buf + used, hdr, 60);
            used += 60;
            memcpy(buf + used, data, n);
            used += n;
            if (n & 1) buf[used++] = '\n';
            free(data);
        }
        i = lb_pack_write_path(ctx, archive, buf, used) == 0 ? 0 : 1;
        free(buf);
        return i;
    }
    {
        size_t n = 0, off = 8;
        unsigned char *data = (unsigned char *)lb_pack_slurp_path(ctx, archive, &n);
        if (!data || n < 8 || memcmp(data, "!<arch>\n", 8) != 0) {
            free(data);
            return 1;
        }
        while (off + 60 <= n) {
            char name[32];
            long sz = lb_ar_size((char *)data + off + 48);
            if (sz < 0 || off + 60 + (size_t)sz > n) break;
            lb_ar_name((char *)data + off, name, sizeof(name));
            if (strchr(op, 't')) {
                lb_puts_fd(ctx->fd_out, name);
                lb_puts_fd(ctx->fd_out, "\n");
            } else if (strchr(op, 'x')) {
                if (lb_pack_safe_name(name)) lb_pack_write_path(ctx, name, data + off + 60, (size_t)sz);
            }
            off += 60 + (size_t)sz;
            if (sz & 1) off++;
        }
        free(data);
    }
    return 0;
}
