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
        if (strcmp(argv[i], "-O") == 0 && i + 1 < argc) outname = argv[++i];
        else if (strcmp(argv[i], "-q") == 0) quiet = 1;
        else if (strcmp(argv[i], "-c") == 0) cont = 1;
        else if (strcmp(argv[i], "-T") == 0 && i + 1 < argc) timeout_ms = atoi(argv[++i]) * 1000;
        else if (strcmp(argv[i], "--header") == 0 && i + 1 < argc) header = argv[++i];
        else if (strncmp(argv[i], "--header=", 9) == 0) header = argv[i] + 9;
        else url = argv[i];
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
