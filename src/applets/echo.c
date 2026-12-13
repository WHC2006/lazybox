#include "internal.h"
#include "textio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int lb_applet_echo(lb_ctx_t *ctx, int argc, char **argv) {
    int i = 1;
    int nl = 1;
    int escapes = 0;
    while (i < argc && argv[i][0] == '-' && argv[i][1] && argv[i][2] == 0) {
        if (strcmp(argv[i], "-n") == 0) nl = 0;
        else if (strcmp(argv[i], "-e") == 0) escapes = 1;
        else break;
        i++;
    }
    for (; i < argc; i++) {
        const char *p = argv[i];
        if (!escapes) {
            if (lb_puts_fd(ctx->fd_out, p) != 0) return 1;
        } else {
            while (*p) {
                const char *start;
                if (*p == '\\' && p[1]) {
                    char c = p[1];
                    if (c == 'n') c = '\n';
                    else if (c == 't') c = '\t';
                    else if (c == '\\') c = '\\';
                    if (lb_write_all(ctx->fd_out, &c, 1) != 0) return 1;
                    p += 2;
                    continue;
                }
                start = p;
                while (*p && !(*p == '\\' && p[1])) p++;
                if (lb_write_all(ctx->fd_out, start, (size_t)(p - start)) != 0) return 1;
            }
        }
        if (i + 1 < argc && lb_puts_fd(ctx->fd_out, " ") != 0) return 1;
    }
    if (nl && lb_puts_fd(ctx->fd_out, "\n") != 0) return 1;
    return 0;
}
