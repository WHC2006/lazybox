#include "internal.h"
#include "cmdutil.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

int lb_applet_nc(lb_ctx_t *ctx, int argc, char **argv) {
    int listen_mode = 0;
    const char *host = NULL;
    int port = 0;
    int i, udp = 0, local_port = 0, timeout_ms = 0, probe = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-l") == 0) listen_mode = 1;
        else if (strcmp(argv[i], "-u") == 0) udp = 1;
        else if (strcmp(argv[i], "-z") == 0) probe = 1;
        else if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) local_port = atoi(argv[++i]);
        else if (strcmp(argv[i], "-w") == 0 && i + 1 < argc) timeout_ms = atoi(argv[++i]) * 1000;
        else if (!host && !listen_mode) host = argv[i];
        else port = atoi(argv[i]);
    }
    if (listen_mode && !port && host) port = atoi(host);
    if (listen_mode && local_port > 0 && !port) port = local_port;
    if (!port) {
        lb_puts_fd(ctx->fd_err, "nc: missing port\n");
        return 1;
    }
    if (udp || local_port || timeout_ms || probe) {
        if (lb_nc_relay(host, port, listen_mode, udp, local_port, timeout_ms, probe, ctx->fd_in, ctx->fd_out) != 0)
            return lb_fail_cmd(ctx, "nc");
        return 0;
    }
    if (lb_tcp_relay(host, port, listen_mode, ctx->fd_in, ctx->fd_out) != 0) return lb_fail_cmd(ctx, "nc");
    return 0;
}
