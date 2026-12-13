#include "internal.h"
#include "cmdutil.h"
#include "fsutil.h"
#include "packio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

int lb_applet_unzip(lb_ctx_t *ctx, int argc, char **argv) {
    int list = 0;
    const char *zipname = NULL;
    int i, rc = 0;
    size_t n = 0;
    unsigned char *data;
    size_t off = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-l") == 0) list = 1;
        else if (strcmp(argv[i], "-o") == 0) continue;
        else zipname = argv[i];
    }
    if (!zipname) return 1;
    data = (unsigned char *)lb_pack_slurp_path(ctx, zipname, &n);
    if (!data) return lb_fail_cmd(ctx, "unzip");
    while (off + 30 <= n) {
        uint16_t method, namelen, extralen;
        uint32_t comp, uncomp;
        char name[LB_PATH_MAX];
        if (data[off] != 'P' || data[off + 1] != 'K' || data[off + 2] != 3 || data[off + 3] != 4) break;
        method = lb_get_u16le(data + off + 8);
        comp = lb_get_u32le(data + off + 18);
        uncomp = lb_get_u32le(data + off + 22);
        namelen = lb_get_u16le(data + off + 26);
        extralen = lb_get_u16le(data + off + 28);
        if (off + 30 + namelen + extralen + comp > n || namelen >= sizeof(name)) {
            free(data);
            return 1;
        }
        memcpy(name, data + off + 30, namelen);
        name[namelen] = 0;
        if (!lb_pack_safe_name(name)) {
            rc = 1;
            off += 30 + namelen + extralen + comp;
            continue;
        }
        if (list) {
            lb_puts_fd(ctx->fd_out, name);
            lb_puts_fd(ctx->fd_out, "\n");
        } else {
            const unsigned char *payload = data + off + 30 + namelen + extralen;
            unsigned char *plain = NULL;
            size_t plain_n = 0;
            char path[LB_PATH_MAX];
            if (method == 0) {
                plain = malloc(comp ? comp : 1);
                if (plain && comp) memcpy(plain, payload, comp);
                plain_n = comp;
            } else if (method == 8) {
                if (lb_inflate_raw(payload, comp, &plain, &plain_n) != 0) {
                    rc = 1;
                    off += 30 + namelen + extralen + comp;
                    continue;
                }
            } else {
                rc = 1;
                off += 30 + namelen + extralen + comp;
                continue;
            }
            (void)uncomp;
            if (name[0] && name[strlen(name) - 1] == '/') {
                if (lb_path_resolve(ctx, name, path, sizeof(path)) == 0) {
                    lb_pack_mkdir_parents(path);
                    lb_mkdir(path);
                }
            } else if (lb_path_resolve(ctx, name, path, sizeof(path)) == 0) {
                int fd;
                lb_pack_mkdir_parents(path);
                fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0666);
                if (fd >= 0) {
                    lb_write_all(fd, plain, plain_n);
                    lb_close(fd);
                } else rc = 1;
            }
            free(plain);
        }
        off += 30 + namelen + extralen + comp;
    }
    free(data);
    return rc;
}
