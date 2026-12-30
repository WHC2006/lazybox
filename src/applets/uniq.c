#include "internal.h"
#include "textio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int lb_applet_uniq(lb_ctx_t *ctx, int argc, char **argv) {
    lb_getopt_t g;
    int opt, count = 0, onlydup = 0, onlyuniq = 0, i;
    int icase = 0, skip_fields = 0, skip_chars = 0, width = -1;
    lb_lines_t ls;
    memset(&ls, 0, sizeof(ls));
    lb_getopt_init(&g, argc, argv, "cduif:s:w:");
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'c') count = 1;
        else if (opt == 'd') onlydup = 1;
        else if (opt == 'u') onlyuniq = 1;
        else if (opt == 'i') icase = 1;
        else if (opt == 'f') skip_fields = atoi(g.optarg);
        else if (opt == 's') skip_chars = atoi(g.optarg);
        else if (opt == 'w') width = atoi(g.optarg);
        else {
            lb_puts_fd(ctx->fd_err, "uniq: invalid option\n");
            return 1;
        }
    }
    if (g.optind < argc) {
        char path[LB_PATH_MAX];
        int fd;
        if (lb_path_resolve(ctx, argv[g.optind], path, sizeof(path)) != 0) return 1;
        fd = lb_open(path, LB_O_RDONLY, 0);
        if (fd < 0) return 1;
        lb_read_lines(fd, lb_collect_line, ctx, &ls);
        lb_close(fd);
    } else {
        lb_read_lines(ctx->fd_in, lb_collect_line, ctx, &ls);
    }
    i = 0;
    while (i < ls.n) {
        int j = i + 1;
        char prefix[32];
        while (j < ls.n) {
            const char *a = ls.lines[i], *b = ls.lines[j];
            int f, k, same = 1;
            for (f = 0; f < skip_fields; f++) {
                while (*a == ' ' || *a == '\t') a++;
                while (*a && *a != ' ' && *a != '\t') a++;
                while (*b == ' ' || *b == '\t') b++;
                while (*b && *b != ' ' && *b != '\t') b++;
            }
            for (k = 0; k < skip_chars && *a; k++) a++;
            for (k = 0; k < skip_chars && *b; k++) b++;
            for (k = 0; width < 0 || k < width; k++) {
                char ca = a[k], cb = b[k];
                if (icase) {
                    if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
                    if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
                }
                if (ca != cb) {
                    same = 0;
                    break;
                }
                if (!ca) break;
            }
            if (!same) break;
            j++;
        }
        if (onlyuniq && j - i != 1) {
            i = j;
            continue;
        }
        if (!onlydup || j - i > 1) {
            if (count) {
                snprintf(prefix, sizeof(prefix), "%7d ", j - i);
                lb_puts_fd(ctx->fd_out, prefix);
            }
            lb_puts_fd(ctx->fd_out, ls.lines[i]);
            lb_puts_fd(ctx->fd_out, "\n");
        }
        i = j;
    }
    for (i = 0; i < ls.n; i++) free(ls.lines[i]);
    free(ls.lines);
    return 0;
}
