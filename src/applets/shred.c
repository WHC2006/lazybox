#include "internal.h"
#include "cmdutil.h"
#include "fsutil.h"
#include "packio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

int lb_applet_shred(lb_ctx_t *ctx, int argc, char **argv) {
    int passes = 3;
    int remove_after = 0;
    int i, rc = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-n") == 0 && i + 1 < argc) passes = atoi(argv[++i]);
        else if (strcmp(argv[i], "-u") == 0) remove_after = 1;
    }
    if (passes < 1) passes = 1;
    for (i = 1; i < argc; i++) {
        char path[LB_PATH_MAX];
        lb_stat_t st;
        int fd, p;
        if (argv[i][0] == '-' && (strcmp(argv[i], "-u") == 0 || strcmp(argv[i], "-n") == 0 ||
                                  strncmp(argv[i], "-n", 2) == 0))
            continue;
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0 || lb_stat(path, &st) != 0) {
            rc = 1;
            continue;
        }
        fd = lb_open(path, LB_O_RDWR, 0);
        if (fd < 0) {
            rc = 1;
            continue;
        }
        for (p = 0; p < passes; p++) {
            long long left = st.size;
            unsigned char pat = (unsigned char)(p == 0 ? 0xff : (p == 1 ? 0x00 : 0xaa));
            char buf[4096];
            memset(buf, pat, sizeof(buf));
            /* rewrite from the start by closing and reopening after truncate is unnecessary;
             * sequential writes continue from the current offset, so reopen each pass. */
            lb_close(fd);
            fd = lb_open(path, LB_O_WRONLY, 0);
            if (fd < 0) {
                rc = 1;
                break;
            }
            while (left > 0) {
                size_t chunk = left > (long long)sizeof(buf) ? sizeof(buf) : (size_t)left;
                if (lb_write_all(fd, buf, chunk) != 0) {
                    rc = 1;
                    break;
                }
                left -= (long long)chunk;
            }
        }
        if (fd >= 0) lb_close(fd);
        if (remove_after && lb_unlink(path) != 0) rc = 1;
    }
    return rc;
}
