#include "internal.h"
#include "cmdutil.h"
#include "fsutil.h"
#include "packio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static uint32_t zip_crc32(const unsigned char *p, size_t n) {
    static uint32_t table[256];
    static int init;
    uint32_t c = 0xffffffffu;
    size_t i;
    int j;
    if (!init) {
        for (i = 0; i < 256; i++) {
            uint32_t x = (uint32_t)i;
            for (j = 0; j < 8; j++) x = (x & 1) ? (0xedb88320u ^ (x >> 1)) : (x >> 1);
            table[i] = x;
        }
        init = 1;
    }
    for (i = 0; i < n; i++) c = table[(c ^ p[i]) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffffu;
}

/* Minimal zip: store method only (BusyBox-style enough for scripts). */
int lb_applet_zip(lb_ctx_t *ctx, int argc, char **argv) {
    const char *zipname = NULL;
    int i, first = 1;
    unsigned char *out = NULL;
    size_t outn = 0, outcap = 0;
    unsigned char *central = NULL;
    size_t cen_n = 0, cen_cap = 0;
    uint16_t entries = 0;
    size_t local_base = 0;
    if (argc < 3) {
        lb_puts_fd(ctx->fd_err, "zip: usage: zip ARCHIVE FILE...\n");
        return 1;
    }
    zipname = argv[1];
    for (i = 2; i < argc; i++) {
        char path[LB_PATH_MAX];
        char *data;
        size_t n = 0;
        const char *name = argv[i];
        const char *base = name;
        const char *p;
        uint32_t crc;
        unsigned char local[30];
        unsigned char cent[46];
        uint16_t namelen;
        size_t need;
        for (p = name; *p; p++) if (*p == '/' || *p == '\\') base = p + 1;
        namelen = (uint16_t)strlen(base);
        if (lb_path_resolve(ctx, name, path, sizeof(path)) != 0) return lb_fail_cmd(ctx, "zip");
        data = lb_pack_slurp_path(ctx, name, &n);
        if (!data) return lb_fail_cmd(ctx, "zip");
        crc = zip_crc32((unsigned char *)data, n);
        need = outn + 30 + namelen + n;
        if (need > outcap) {
            size_t nc = outcap ? outcap * 2 : 4096;
            unsigned char *nb;
            while (nc < need) nc *= 2;
            nb = realloc(out, nc);
            if (!nb) {
                free(data);
                free(out);
                free(central);
                return 1;
            }
            out = nb;
            outcap = nc;
        }
        local_base = outn;
        memset(local, 0, sizeof(local));
        local[0] = 'P';
        local[1] = 'K';
        local[2] = 3;
        local[3] = 4;
        local[8] = 0;
        local[9] = 0; /* method store */
        lb_put_u32le(local + 14, crc);
        lb_put_u32le(local + 18, (uint32_t)n);
        lb_put_u32le(local + 22, (uint32_t)n);
        lb_put_u16le(local + 26, namelen);
        memcpy(out + outn, local, 30);
        outn += 30;
        memcpy(out + outn, base, namelen);
        outn += namelen;
        if (n) memcpy(out + outn, data, n);
        outn += n;
        free(data);
        need = cen_n + 46 + namelen;
        if (need > cen_cap) {
            size_t nc = cen_cap ? cen_cap * 2 : 1024;
            unsigned char *nb;
            while (nc < need) nc *= 2;
            nb = realloc(central, nc);
            if (!nb) {
                free(out);
                free(central);
                return 1;
            }
            central = nb;
            cen_cap = nc;
        }
        memset(cent, 0, sizeof(cent));
        cent[0] = 'P';
        cent[1] = 'K';
        cent[2] = 1;
        cent[3] = 2;
        lb_put_u32le(cent + 16, crc);
        lb_put_u32le(cent + 20, (uint32_t)n);
        lb_put_u32le(cent + 24, (uint32_t)n);
        lb_put_u16le(cent + 28, namelen);
        lb_put_u32le(cent + 42, (uint32_t)local_base);
        memcpy(central + cen_n, cent, 46);
        cen_n += 46;
        memcpy(central + cen_n, base, namelen);
        cen_n += namelen;
        entries++;
        (void)first;
        first = 0;
    }
    {
        unsigned char end[22];
        char path[LB_PATH_MAX];
        int fd;
        size_t cen_off = outn;
        unsigned char *nb = realloc(out, outn + cen_n + 22);
        if (!nb) {
            free(out);
            free(central);
            return 1;
        }
        out = nb;
        memcpy(out + outn, central, cen_n);
        outn += cen_n;
        memset(end, 0, sizeof(end));
        end[0] = 'P';
        end[1] = 'K';
        end[2] = 5;
        end[3] = 6;
        lb_put_u16le(end + 8, entries);
        lb_put_u16le(end + 10, entries);
        lb_put_u32le(end + 12, (uint32_t)cen_n);
        lb_put_u32le(end + 16, (uint32_t)cen_off);
        memcpy(out + outn, end, 22);
        outn += 22;
        free(central);
        if (lb_path_resolve(ctx, zipname, path, sizeof(path)) != 0) {
            free(out);
            return 1;
        }
        fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0666);
        if (fd < 0) {
            free(out);
            return lb_fail_cmd(ctx, "zip");
        }
        lb_write_all(fd, out, outn);
        lb_close(fd);
        free(out);
    }
    return 0;
}
