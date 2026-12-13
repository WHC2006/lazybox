#include "internal.h"
#include "cmdutil.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

int lb_applet_wget(lb_ctx_t *ctx, int argc, char **argv) {
    const char *url = NULL;
    const char *outname = NULL;
    const char *header = NULL;
    char *body = NULL;
    size_t len = 0;
    int i, cont = 0, timeout_ms = 0, quiet = 0;
    char path[LB_PATH_MAX];
    int fd;
    const char *base;
    long long offset = 0;

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-O") == 0 && i + 1 < argc) {
            outname = argv[++i];
        } else if (strcmp(a, "-q") == 0 || strcmp(a, "--quiet") == 0) {
            quiet = 1;
        } else if (strcmp(a, "-c") == 0) {
            cont = 1;
        } else if (strcmp(a, "-T") == 0 && i + 1 < argc) {
            timeout_ms = atoi(argv[++i]) * 1000;
        } else if (strcmp(a, "--header") == 0 && i + 1 < argc) {
            header = argv[++i];
        } else if (strncmp(a, "--header=", 9) == 0) {
            header = a + 9;
        } else if (strcmp(a, "--output-document") == 0 && i + 1 < argc) {
            outname = argv[++i];
        } else if (strncmp(a, "--output-document=", 18) == 0) {
            outname = a + 18;
        } else if (a[0] == '-' && a[1] && a[1] != '-') {
            /* clustered shorts: -qO -, -qO-, -qO file */
            const char *p;
            for (p = a + 1; *p; p++) {
                if (*p == 'q') {
                    quiet = 1;
                } else if (*p == 'c') {
                    cont = 1;
                } else if (*p == 'O') {
                    if (p[1]) {
                        outname = p + 1;
                        p += strlen(p) - 1;
                    } else if (i + 1 < argc) {
                        outname = argv[++i];
                    } else {
                        lb_puts_fd(ctx->fd_err, "wget: -O needs an argument\n");
                        return 1;
                    }
                } else if (*p == 'T') {
                    if (p[1]) {
                        timeout_ms = atoi(p + 1) * 1000;
                        p += strlen(p) - 1;
                    } else if (i + 1 < argc) {
                        timeout_ms = atoi(argv[++i]) * 1000;
                    }
                } else {
                    lb_puts_fd(ctx->fd_err, "wget: invalid option\n");
                    return 1;
                }
            }
        } else if (a[0] == '-') {
            /* ignore unknown long options used by installers */
        } else {
            url = a;
        }
    }
    (void)quiet;
    if (!url) {
        lb_puts_fd(ctx->fd_err, "wget: missing url\n");
        return 1;
    }
    if (!outname) {
        base = strrchr(url, '/');
        outname = (base && base[1]) ? base + 1 : "index.html";
    }
    if (cont && strcmp(outname, "-") != 0 && lb_path_resolve(ctx, outname, path, sizeof(path)) == 0) {
        lb_stat_t st;
        if (lb_stat(path, &st) == 0) offset = st.size;
    }
    if (strncmp(url, "https://", 8) == 0) {
        if (offset > 0) {
            lb_puts_fd(ctx->fd_err, "wget: -c not supported for https\n");
            return 1;
        }
        if (lb_tls_http_get(url, &body, &len, header, timeout_ms) != 0) {
            lb_puts_fd(ctx->fd_err, "wget: https request failed\n");
            return 1;
        }
    } else if (lb_http_get_opt(url, &body, &len, header, timeout_ms, offset) != 0) {
        return lb_fail_cmd(ctx, "wget");
    }
    if (strcmp(outname, "-") == 0) {
        lb_write_all(ctx->fd_out, body, len);
        free(body);
        return 0;
    }
    if (lb_path_resolve(ctx, outname, path, sizeof(path)) != 0) {
        free(body);
        return 1;
    }
    fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | (cont && offset > 0 ? LB_O_APPEND : LB_O_TRUNC), 0666);
    if (fd < 0) {
        free(body);
        return lb_fail_cmd(ctx, "wget");
    }
    lb_write_all(fd, body, len);
    lb_close(fd);
    free(body);
    return 0;
}
