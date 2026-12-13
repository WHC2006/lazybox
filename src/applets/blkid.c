#include "internal.h"
#include "cmdutil.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static const char *fs_type(const unsigned char *b, size_t n) {
    if (n > 1082 && b[1080] == 0x53 && b[1081] == 0xef) return "ext";
    if (n > 90 && (memcmp(b + 54, "FAT", 3) == 0 || memcmp(b + 82, "FAT", 3) == 0)) return "vfat";
    if (n > 8 && memcmp(b + 3, "NTFS", 4) == 0) return "ntfs";
    if (n > 32774 && memcmp(b + 32769, "CD001", 5) == 0) return "iso9660";
    if (n > 4 && b[0] == 'h' && b[1] == 's' && b[2] == 'q' && b[3] == 's') return "squashfs";
    return NULL;
}

static int blkid_one(lb_ctx_t *ctx, const char *shown, const char *path) {
    int fd = lb_open(path, LB_O_RDONLY, 0);
    unsigned char *buf;
    int r;
    const char *type;
    char line[LB_PATH_MAX + 64];
    if (fd < 0) return 0;
    buf = malloc(32774 + 8);
    if (!buf) {
        lb_close(fd);
        return 0;
    }
    memset(buf, 0, 32774 + 8);
    r = lb_read(fd, buf, 32774 + 8);
    lb_close(fd);
    if (r <= 0) {
        free(buf);
        return 0;
    }
    type = fs_type(buf, (size_t)r);
    free(buf);
    if (!type) return 0;
    snprintf(line, sizeof(line), "%s: TYPE=\"%s\"\n", shown, type);
    lb_puts_fd(ctx->fd_out, line);
    return 0;
}

int lb_applet_blkid(lb_ctx_t *ctx, int argc, char **argv) {
    int i;
    if (argc < 2) {
        lb_dir_t *dir = lb_opendir("/dev");
        lb_dirent_t ent;
        if (!dir) return 0;
        while (lb_readdir(dir, &ent) == 1) {
            char path[LB_PATH_MAX];
            if (lb_path_join("/dev", ent.name, path, sizeof(path)) != 0) continue;
            blkid_one(ctx, path, path);
        }
        lb_closedir(dir);
        return 0;
    }
    for (i = 1; i < argc; i++) {
        char path[LB_PATH_MAX];
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) continue;
        blkid_one(ctx, argv[i], path);
    }
    return 0;
}
