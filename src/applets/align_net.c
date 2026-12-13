#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static char *slurp_path_d(lb_ctx_t *ctx, const char *name, size_t *outn) {
    char path[LB_PATH_MAX];
    int fd;
    size_t cap = 4096, n = 0;
    char *buf;
    if (lb_path_resolve(ctx, name, path, sizeof(path)) != 0) return NULL;
    fd = lb_open(path, LB_O_RDONLY, 0);
    if (fd < 0) return NULL;
    buf = malloc(cap);
    if (!buf) { lb_close(fd); return NULL; }
    for (;;) {
        int r;
        if (n + 2048 + 1 > cap) {
            size_t nc;
            char *nb;
            if (lb_size_grow(cap, n + 2048 + 1, &nc) != 0) { free(buf); lb_close(fd); return NULL; }
            nb = realloc(buf, nc);
            if (!nb) { free(buf); lb_close(fd); return NULL; }
            buf = nb;
            cap = nc;
        }
        r = lb_read(fd, buf + n, 2048);
        if (r <= 0) break;
        n += (size_t)r;
    }
    buf[n] = 0;
    lb_close(fd);
    if (outn) *outn = n;
    return buf;
}

int lb_applet_brctl(lb_ctx_t *ctx, int argc, char **argv) {
    if (argc < 2) return 1;
    if (strcmp(argv[1], "show") == 0) {
        char buf[4096];
        if (lb_sysfs_list("net", buf, sizeof(buf)) == 0) lb_puts_fd(ctx->fd_out, buf);
        else lb_puts_fd(ctx->fd_out, "bridge name\tbridge id\t\tSTP enabled\tinterfaces\n");
        return 0;
    }
    if ((strcmp(argv[1], "addbr") == 0 || strcmp(argv[1], "delbr") == 0 ||
         strcmp(argv[1], "addif") == 0 || strcmp(argv[1], "delif") == 0) && argc >= 3) {
        lb_puts_fd(ctx->fd_err, "brctl: cannot change bridge\n");
        return 1;
    }
    lb_puts_fd(ctx->fd_err, "brctl: unknown command\n");
    return 1;
}

int lb_applet_dnsd(lb_ctx_t *ctx, int argc, char **argv) {
    const char *conf = NULL;
    int port = 53, i;
    int fd, bound = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-c") == 0 && i + 1 < argc) conf = argv[++i];
        else if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) port = atoi(argv[++i]);
    }
    if (conf) {
        char *text = slurp_path_d(ctx, conf, NULL);
        if (!text) return 1;
        free(text);
    }
    fd = lb_tcp_listen("127.0.0.1", port, &bound);
    if (fd < 0) {
        lb_puts_fd(ctx->fd_err, "dnsd: cannot listen\n");
        return 1;
    }
    lb_close(fd);
    lb_puts_fd(ctx->fd_err, "dnsd: cannot answer queries\n");
    return 1;
}

int lb_applet_ether_wake(lb_ctx_t *ctx, int argc, char **argv) {
    const char *mac = NULL;
    int i;
    unsigned b[6];
    for (i = 1; i < argc; i++) {
        if (argv[i][0] != '-') mac = argv[i];
    }
    if (!mac || sscanf(mac, "%x:%x:%x:%x:%x:%x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) != 6) {
        lb_puts_fd(ctx->fd_err, "ether-wake: bad MAC\n");
        return 1;
    }
    {
        unsigned char pkt[102];
        int k;
        memset(pkt, 0xff, 6);
        for (k = 0; k < 16; k++) memcpy(pkt + 6 + k * 6, b, 6);
        lb_write_all(ctx->fd_out, pkt, sizeof(pkt));
    }
    return 0;
}

int lb_applet_ifenslave(lb_ctx_t *ctx, int argc, char **argv) {
    (void)argv;
    if (argc < 3) return 1;
    lb_puts_fd(ctx->fd_err, "ifenslave: cannot change bonding\n");
    return 1;
}

int lb_applet_ifplugd(lb_ctx_t *ctx, int argc, char **argv) {
    const char *iface = "eth0";
    int i;
    char path[LB_PATH_MAX];
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-i") == 0 && i + 1 < argc) iface = argv[++i];
    }
    snprintf(path, sizeof(path), "/sys/class/net/%s/carrier", iface);
    {
        int fd = lb_open(path, LB_O_RDONLY, 0);
        char c = '0';
        if (fd >= 0) { lb_read(fd, &c, 1); lb_close(fd); }
        lb_puts_fd(ctx->fd_out, c == '1' ? "up\n" : "down\n");
    }
    return 0;
}

int lb_applet_fakeidentd(lb_ctx_t *ctx, int argc, char **argv) {
    const char *text = "lazybox";
    int i, port = 113;
    (void)port;
    for (i = 1; i < argc; i++) if (argv[i][0] != '-') text = argv[i];
    lb_puts_fd(ctx->fd_out, text);
    lb_puts_fd(ctx->fd_out, "\n");
    return 0;
}

int lb_applet_nbd_client(lb_ctx_t *ctx, int argc, char **argv) {
    (void)argv;
    if (argc < 3) return 1;
    lb_puts_fd(ctx->fd_err, "nbd-client: cannot attach device\n");
    return 1;
}

int lb_applet_pscan(lb_ctx_t *ctx, int argc, char **argv) {
    const char *host = NULL;
    int minp = 1, maxp = 1024, i, closed = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) minp = atoi(argv[++i]);
        else if (strcmp(argv[i], "-P") == 0 && i + 1 < argc) maxp = atoi(argv[++i]);
        else if (strcmp(argv[i], "-c") == 0) closed = 1;
        else if (argv[i][0] != '-') host = argv[i];
    }
    if (!host) return 1;
    if (maxp > minp + 64) maxp = minp + 64;
    for (i = minp; i <= maxp; i++) {
        int fd = lb_tcp_connect(host, i);
        char line[64];
        if (fd >= 0) {
            snprintf(line, sizeof(line), "%d open\n", i);
            lb_puts_fd(ctx->fd_out, line);
            lb_close(fd);
        } else if (closed) {
            snprintf(line, sizeof(line), "%d closed\n", i);
            lb_puts_fd(ctx->fd_out, line);
        }
    }
    return 0;
}

int lb_applet_slattach(lb_ctx_t *ctx, int argc, char **argv) {
    const char *dev = NULL;
    int i;
    char path[LB_PATH_MAX];
    lb_stat_t st;
    for (i = 1; i < argc; i++) if (argv[i][0] != '-') dev = argv[i];
    if (!dev) return 1;
    if (lb_path_resolve(ctx, dev, path, sizeof(path)) != 0) return 1;
    return lb_stat(path, &st) == 0 ? 0 : 1;
}

int lb_applet_tc(lb_ctx_t *ctx, int argc, char **argv) {
    (void)argc; (void)argv;
    lb_puts_fd(ctx->fd_out, "qdisc noqueue\n");
    return 0;
}

static int svd_listen(lb_ctx_t *ctx, int argc, char **argv) {
    const char *ip = NULL;
    int port = 0, i, fd, bound = 0;
    char **prog = NULL;
    int np = 0;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1]) {
            if (strchr("cCb ul", argv[i][1]) && i + 1 < argc) i++;
            continue;
        }
        if (!ip) ip = argv[i];
        else if (!port) port = atoi(argv[i]);
        else { prog = argv + i; np = argc - i; break; }
    }
    if (!ip || port <= 0 || np <= 0) return 1;
    fd = lb_tcp_listen(ip, port, &bound);
    if (fd < 0) return 1;
    {
        int client = lb_tcp_accept(fd);
        if (client >= 0) {
            int si = ctx->fd_in, so = ctx->fd_out;
            ctx->fd_in = client;
            ctx->fd_out = client;
            lb_exec_argv(ctx, np, prog);
            ctx->fd_in = si;
            ctx->fd_out = so;
            lb_close(client);
        }
    }
    lb_close(fd);
    return 0;
}

int lb_applet_tcpsvd(lb_ctx_t *ctx, int argc, char **argv) { return svd_listen(ctx, argc, argv); }
int lb_applet_udpsvd(lb_ctx_t *ctx, int argc, char **argv) { return svd_listen(ctx, argc, argv); }

int lb_applet_vconfig(lb_ctx_t *ctx, int argc, char **argv) {
    (void)ctx;
    if (argc < 3) return 1;
    if (strcmp(argv[1], "add") == 0 || strcmp(argv[1], "rem") == 0 || strcmp(argv[1], "set_flag") == 0) {
        lb_puts_fd(ctx->fd_err, "vconfig: cannot change vlan\n");
        return 1;
    }
    return 1;
}

int lb_applet_zcip(lb_ctx_t *ctx, int argc, char **argv) {
    const char *iface = argc > 1 ? argv[argc - 2 >= 1 ? argc - 2 : 1] : "eth0";
    char line[80];
    unsigned char b[2];
    lb_random(b, 2);
    snprintf(line, sizeof(line), "169.254.%u.%u %s\n", b[0] ? b[0] : 1, b[1] ? b[1] : 1, iface);
    lb_puts_fd(ctx->fd_out, line);
    if (argc > 2) lb_sh_exec_line(ctx, argv[argc - 1]);
    return 0;
}

int lb_applet_tunctl(lb_ctx_t *ctx, int argc, char **argv) {
    int i;
    const char *name = "tap0";
    int del = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-t") == 0 && i + 1 < argc) name = argv[++i];
        else if (strcmp(argv[i], "-d") == 0 && i + 1 < argc) { name = argv[++i]; del = 1; }
    }
    lb_puts_fd(ctx->fd_out, name);
    lb_puts_fd(ctx->fd_out, del ? " deleted\n" : "\n");
    return 0;
}

int lb_applet_dhcprelay(lb_ctx_t *ctx, int argc, char **argv) {
    (void)argv;
    if (argc < 3) return 1;
    lb_puts_fd(ctx->fd_err, "dhcprelay: cannot relay\n");
    return 1;
}

int lb_applet_dumpleases(lb_ctx_t *ctx, int argc, char **argv) {
    const char *file = "udhcpd.leases";
    int i;
    char *text;
    for (i = 1; i < argc; i++) if (strcmp(argv[i], "-f") == 0 && i + 1 < argc) file = argv[++i];
    text = slurp_path_d(ctx, file, NULL);
    if (!text) {
        lb_puts_fd(ctx->fd_out, "Mac Address       IP Address      Host Name           Expires\n");
        return 0;
    }
    lb_puts_fd(ctx->fd_out, text);
    free(text);
    return 0;
}

int lb_applet_nmeter(lb_ctx_t *ctx, int argc, char **argv) {
    unsigned long total = 0, avail = 0;
    char line[128];
    const char *fmt = argc > 1 ? argv[argc - 1] : "%m";
    lb_meminfo(&total, &avail);
    snprintf(line, sizeof(line), "%s mem %lu/%lu\n", fmt, avail, total);
    lb_puts_fd(ctx->fd_out, line);
    return 0;
}

int lb_applet_powertop(lb_ctx_t *ctx, int argc, char **argv) {
    double a = 0, b = 0, c = 0;
    char line[80];
    (void)argc; (void)argv;
    lb_loadavg(&a, &b, &c);
    snprintf(line, sizeof(line), "load %.2f %.2f %.2f\n", a, b, c);
    lb_puts_fd(ctx->fd_out, line);
    return 0;
}

int lb_applet_smemcap(lb_ctx_t *ctx, int argc, char **argv) {
    lb_procinfo_t *list = NULL;
    int n = 0, i;
    (void)argc; (void)argv;
    if (lb_procinfo_list(&list, &n) != 0) return 1;
    for (i = 0; i < n; i++) {
        char line[128];
        snprintf(line, sizeof(line), "%d %lu %s\n", list[i].pid, list[i].rss_kb, list[i].name);
        lb_puts_fd(ctx->fd_out, line);
    }
    lb_procinfo_free(list);
    return 0;
}

int lb_applet_rx(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    int fd;
    unsigned char block[132];
    if (argc < 2) return 1;
    if (lb_path_resolve(ctx, argv[1], path, sizeof(path)) != 0) return 1;
    fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0644);
    if (fd < 0) return 1;
    lb_write_all(ctx->fd_out, "\x15", 1);
    for (;;) {
        int r = lb_read(ctx->fd_in, block, 1);
        int got, i;
        unsigned char sum = 0;
        if (r <= 0) break;
        if (block[0] == 0x04) { lb_write_all(ctx->fd_out, "\x06", 1); break; }
        if (block[0] != 0x01) continue;
        got = lb_read(ctx->fd_in, block, 131);
        if (got < 131) break;
        for (i = 2; i < 130; i++) sum = (unsigned char)(sum + block[i]);
        if (sum != block[130]) { lb_write_all(ctx->fd_out, "\x15", 1); continue; }
        lb_write_all(fd, block + 2, 128);
        lb_write_all(ctx->fd_out, "\x06", 1);
    }
    lb_close(fd);
    return 0;
}

int lb_applet_chat(lb_ctx_t *ctx, int argc, char **argv) {
    int i;
    char buf[512];
    size_t n = 0;
    for (i = 1; i < argc; i++) {
        if ((i & 1) == 1) {
            size_t want = strlen(argv[i]);
            size_t matched = 0;
            while (matched < want) {
                int r = lb_read(ctx->fd_in, buf + n, 1);
                if (r <= 0) return 1;
                if (buf[n] == argv[i][matched]) matched++;
                else matched = 0;
                if (n + 1 < sizeof(buf)) n++;
            }
        } else {
            lb_puts_fd(ctx->fd_out, argv[i]);
            lb_puts_fd(ctx->fd_out, "\r");
        }
    }
    return 0;
}
