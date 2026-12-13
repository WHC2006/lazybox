#include "internal.h"
#include "cmdutil.h"
#include "fsutil.h"
#include "packio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

int lb_applet_fallocate(lb_ctx_t *ctx, int argc, char **argv) {
    long long size = -1;
    const char *file = NULL;
    int i;
    char path[LB_PATH_MAX];
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-l") == 0 && i + 1 < argc) size = strtoll(argv[++i], NULL, 10);
        else if (strncmp(argv[i], "-l", 2) == 0 && argv[i][2]) size = strtoll(argv[i] + 2, NULL, 10);
        else file = argv[i];
    }
    if (size < 0 || !file) return 1;
    if (lb_path_resolve(ctx, file, path, sizeof(path)) != 0) return 1;
    if (lb_fallocate(path, size) != 0) return lb_fail_cmd(ctx, "fallocate");
    return 0;
}
