#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fail_cmd(lb_ctx_t *ctx, const char *name) {
    char line[256];
    snprintf(line, sizeof(line), "%s: %s\n", name, lb_last_error());
    lb_puts_fd(ctx->fd_err, line);
    return 1;
}

static int parse_ipv4(const char *s, unsigned *out) {
    unsigned part[4];
    int i, n = 0, v = 0, digits = 0;
    if (!s) return -1;
    for (i = 0;; i++) {
        char c = s[i];
        if (c >= '0' && c <= '9') {
            v = v * 10 + (c - '0');
            digits++;
            if (v > 255 || digits > 3) return -1;
        } else if (c == '.' || c == 0 || c == '/') {
            if (!digits || n >= 4) return -1;
            part[n++] = (unsigned)v;
            v = 0;
            digits = 0;
            if (c != '.') break;
        } else {
            return -1;
        }
    }
    if (n != 4) return -1;
    *out = (part[0] << 24) | (part[1] << 16) | (part[2] << 8) | part[3];
    return 0;
}

static void format_ipv4(unsigned v, char *out, size_t n) {
    snprintf(out, n, "%u.%u.%u.%u", (v >> 24) & 255, (v >> 16) & 255, (v >> 8) & 255, v & 255);
}

int lb_applet_ipcalc(lb_ctx_t *ctx, int argc, char **argv) {
    const char *arg = NULL;
    unsigned ip = 0, mask, net, bcast;
    int prefix = 32;
    const char *slash;
    char line[96];
    char text[32];
    int i;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        arg = argv[i];
    }
    if (!arg || parse_ipv4(arg, &ip) != 0) {
        lb_puts_fd(ctx->fd_err, "ipcalc: invalid address\n");
        return 1;
    }
    slash = strchr(arg, '/');
    if (slash) {
        prefix = atoi(slash + 1);
        if (prefix < 0 || prefix > 32) {
            lb_puts_fd(ctx->fd_err, "ipcalc: invalid address\n");
            return 1;
        }
    }
    mask = prefix == 0 ? 0 : (0xffffffffu << (32 - prefix));
    net = ip & mask;
    bcast = net | ~mask;
    format_ipv4(ip, text, sizeof(text));
    snprintf(line, sizeof(line), "Address: %s\n", text);
    lb_puts_fd(ctx->fd_out, line);
    format_ipv4(mask, text, sizeof(text));
    snprintf(line, sizeof(line), "Netmask: %s\n", text);
    lb_puts_fd(ctx->fd_out, line);
    format_ipv4(net, text, sizeof(text));
    snprintf(line, sizeof(line), "Network: %s\n", text);
    lb_puts_fd(ctx->fd_out, line);
    format_ipv4(bcast, text, sizeof(text));
    snprintf(line, sizeof(line), "Broadcast: %s\n", text);
    lb_puts_fd(ctx->fd_out, line);
    snprintf(line, sizeof(line), "Prefix: %d\n", prefix);
    lb_puts_fd(ctx->fd_out, line);
    return 0;
}

int lb_applet_dnsdomainname(lb_ctx_t *ctx, int argc, char **argv) {
    char host[256];
    const char *dot;
    (void)argc;
    (void)argv;
    if (lb_hostname(host, sizeof(host), NULL) != 0) {
        lb_puts_fd(ctx->fd_out, "\n");
        return 0;
    }
    dot = strchr(host, '.');
    if (dot && dot[1]) lb_puts_fd(ctx->fd_out, dot + 1);
    lb_puts_fd(ctx->fd_out, "\n");
    return 0;
}

int lb_applet_nslookup(lb_ctx_t *ctx, int argc, char **argv) {
    char out[512];
    if (argc < 2) return 1;
    if (lb_resolve(argv[1], 0, out, sizeof(out)) != 0) return fail_cmd(ctx, "nslookup");
    lb_puts_fd(ctx->fd_out, out);
    return 0;
}

static int print_table(lb_ctx_t *ctx, const char *cmd, const char *name, const char *header) {
    char buf[16384];
    if (header) lb_puts_fd(ctx->fd_out, header);
    if (lb_net_table(name, buf, sizeof(buf)) != 0) return fail_cmd(ctx, cmd);
    if (buf[0]) lb_puts_fd(ctx->fd_out, buf);
    return 0;
}

static void net_addr(const char *hex, char *out, size_t n, int numeric) {
    unsigned ip = 0, port = 0;
    unsigned a, b, c, d;
    if (sscanf(hex, "%x:%x", &ip, &port) != 2) {
        snprintf(out, n, "%s", hex);
        return;
    }
    a = ip & 255;
    b = (ip >> 8) & 255;
    c = (ip >> 16) & 255;
    d = (ip >> 24) & 255;
    if (numeric || 1) snprintf(out, n, "%u.%u.%u.%u:%u", a, b, c, d, port);
    (void)numeric;
}

static int print_netstat(lb_ctx_t *ctx, const char *name, int listen_only, int numeric) {
    char buf[16384];
    char *line, *save = NULL;
    if (lb_net_table(name, buf, sizeof(buf)) != 0) return fail_cmd(ctx, "netstat");
    for (line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char local[64], rem[64], st[8];
        char la[80], ra[80];
        char out[200];
        unsigned state;
        if (strstr(line, "local_address")) continue;
        if (sscanf(line, "%*s %63s %63s %7s", local, rem, st) != 3) {
            if (!listen_only) {
                lb_puts_fd(ctx->fd_out, line);
                lb_puts_fd(ctx->fd_out, "\n");
            }
            continue;
        }
        state = (unsigned)strtoul(st, NULL, 16);
        if (listen_only) {
            if (strcmp(name, "tcp") == 0 && state != 0x0A) continue;
            if (strcmp(name, "udp") == 0 && strncmp(rem, "00000000:0000", 13) != 0) continue;
        }
        net_addr(local, la, sizeof(la), numeric);
        net_addr(rem, ra, sizeof(ra), numeric);
        snprintf(out, sizeof(out), "%s %s %s %s\n", name, la, ra, st);
        lb_puts_fd(ctx->fd_out, out);
    }
    return 0;
}

int lb_applet_netstat(lb_ctx_t *ctx, int argc, char **argv) {
    int rc;
    int want_tcp = 1, want_udp = 1, listen_only = 0, numeric = 0;
    int i;
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-') continue;
        for (a++; *a; a++) {
            if (*a == 't') {
                want_tcp = 1;
                want_udp = 0;
            } else if (*a == 'u') {
                want_udp = 1;
                want_tcp = 0;
            } else if (*a == 'l') listen_only = 1;
            else if (*a == 'n') numeric = 1;
        }
    }
    rc = 0;
    if (want_tcp) {
        if (listen_only || numeric) rc = print_netstat(ctx, "tcp", listen_only, numeric);
        else rc = print_table(ctx, "netstat", "tcp", "Proto Local Remote State\n");
        if (rc != 0) return rc;
    }
    if (want_udp) {
        if (listen_only || numeric) return print_netstat(ctx, "udp", listen_only, numeric);
        return print_table(ctx, "netstat", "udp", NULL);
    }
    return rc;
}

int lb_applet_arp(lb_ctx_t *ctx, int argc, char **argv) {
    (void)argc;
    (void)argv;
    return print_table(ctx, "arp", "arp", "Address HWAddress Iface\n");
}

int lb_applet_ipneigh(lb_ctx_t *ctx, int argc, char **argv) {
    (void)argc;
    (void)argv;
    return print_table(ctx, "ipneigh", "neigh", NULL);
}

int lb_applet_ipaddr(lb_ctx_t *ctx, int argc, char **argv) {
    char buf[8192];
    (void)argc;
    (void)argv;
    if (lb_ifconfig_list(buf, sizeof(buf)) != 0) return fail_cmd(ctx, "ipaddr");
    return lb_puts_fd(ctx->fd_out, buf) == 0 ? 0 : 1;
}

int lb_applet_iplink(lb_ctx_t *ctx, int argc, char **argv) {
    return lb_applet_ipaddr(ctx, argc, argv);
}

int lb_applet_iproute(lb_ctx_t *ctx, int argc, char **argv) {
    char buf[8192];
    (void)argc;
    (void)argv;
    if (lb_ip_route(buf, sizeof(buf)) != 0) return fail_cmd(ctx, "iproute");
    return lb_puts_fd(ctx->fd_out, buf) == 0 ? 0 : 1;
}

int lb_applet_iprule(lb_ctx_t *ctx, int argc, char **argv) {
    (void)argc;
    (void)argv;
    lb_puts_fd(ctx->fd_out, "0: from all lookup local\n");
    lb_puts_fd(ctx->fd_out, "32766: from all lookup main\n");
    lb_puts_fd(ctx->fd_out, "32767: from all lookup default\n");
    return 0;
}

int lb_applet_iptunnel(lb_ctx_t *ctx, int argc, char **argv) {
    (void)argc;
    (void)argv;
    lb_puts_fd(ctx->fd_out, "tunnel remote local\n");
    return 0;
}

/* Minimal in-process iptables filter table for scripts that only need -L/-F/-A/-P. */
typedef struct {
    char chain[32];
    char rule[256];
} ipt_rule_t;

static ipt_rule_t ipt_rules[128];
static int ipt_nrules;
static char ipt_policy_input[16] = "ACCEPT";
static char ipt_policy_forward[16] = "ACCEPT";
static char ipt_policy_output[16] = "ACCEPT";

static const char *ipt_policy_of(const char *chain) {
    if (strcmp(chain, "INPUT") == 0) return ipt_policy_input;
    if (strcmp(chain, "FORWARD") == 0) return ipt_policy_forward;
    if (strcmp(chain, "OUTPUT") == 0) return ipt_policy_output;
    return "ACCEPT";
}

static void ipt_set_policy(const char *chain, const char *pol) {
    if (strcmp(chain, "INPUT") == 0) snprintf(ipt_policy_input, sizeof(ipt_policy_input), "%s", pol);
    else if (strcmp(chain, "FORWARD") == 0) snprintf(ipt_policy_forward, sizeof(ipt_policy_forward), "%s", pol);
    else if (strcmp(chain, "OUTPUT") == 0) snprintf(ipt_policy_output, sizeof(ipt_policy_output), "%s", pol);
}

static void ipt_flush(const char *chain) {
    int i, w = 0;
    for (i = 0; i < ipt_nrules; i++) {
        if (chain && chain[0] && strcmp(ipt_rules[i].chain, chain) != 0) {
            if (w != i) ipt_rules[w] = ipt_rules[i];
            w++;
        }
    }
    ipt_nrules = chain && chain[0] ? w : 0;
}

static int ipt_append(const char *chain, int argc, char **argv, int start) {
    char rule[256];
    size_t n = 0;
    int i;
    rule[0] = 0;
    for (i = start; i < argc; i++) {
        size_t l = strlen(argv[i]);
        if (n + l + 2 >= sizeof(rule)) break;
        if (n) rule[n++] = ' ';
        memcpy(rule + n, argv[i], l);
        n += l;
        rule[n] = 0;
    }
    if (ipt_nrules >= (int)(sizeof(ipt_rules) / sizeof(ipt_rules[0]))) return 1;
    snprintf(ipt_rules[ipt_nrules].chain, sizeof(ipt_rules[ipt_nrules].chain), "%s", chain);
    snprintf(ipt_rules[ipt_nrules].rule, sizeof(ipt_rules[ipt_nrules].rule), "%s", rule);
    ipt_nrules++;
    return 0;
}

static void ipt_list(lb_ctx_t *ctx, const char *chain) {
    const char *chains[] = {"INPUT", "FORWARD", "OUTPUT"};
    int c, i;
    for (c = 0; c < 3; c++) {
        char line[320];
        if (chain && chain[0] && strcmp(chains[c], chain) != 0) continue;
        snprintf(line, sizeof(line), "Chain %s (policy %s)\n", chains[c], ipt_policy_of(chains[c]));
        lb_puts_fd(ctx->fd_out, line);
        lb_puts_fd(ctx->fd_out, "target     prot opt source               destination\n");
        for (i = 0; i < ipt_nrules; i++) {
            if (strcmp(ipt_rules[i].chain, chains[c]) != 0) continue;
            snprintf(line, sizeof(line), "%s\n", ipt_rules[i].rule);
            lb_puts_fd(ctx->fd_out, line);
        }
        lb_puts_fd(ctx->fd_out, "\n");
    }
}

int lb_applet_iptables(lb_ctx_t *ctx, int argc, char **argv) {
    const char *table = "filter";
    int i = 1;
    while (i < argc) {
        if ((strcmp(argv[i], "-t") == 0 || strcmp(argv[i], "--table") == 0) && i + 1 < argc) {
            table = argv[++i];
            i++;
            continue;
        }
        if (strcmp(argv[i], "-L") == 0 || strcmp(argv[i], "--list") == 0) {
            const char *chain = (i + 1 < argc && argv[i + 1][0] != '-') ? argv[++i] : "";
            (void)table;
            ipt_list(ctx, chain);
            return 0;
        }
        if (strcmp(argv[i], "-F") == 0 || strcmp(argv[i], "--flush") == 0) {
            const char *chain = (i + 1 < argc && argv[i + 1][0] != '-') ? argv[++i] : "";
            ipt_flush(chain);
            return 0;
        }
        if (strcmp(argv[i], "-P") == 0 || strcmp(argv[i], "--policy") == 0) {
            if (i + 2 >= argc) return 2;
            ipt_set_policy(argv[i + 1], argv[i + 2]);
            return 0;
        }
        if (strcmp(argv[i], "-A") == 0 || strcmp(argv[i], "--append") == 0) {
            if (i + 1 >= argc) return 2;
            return ipt_append(argv[i + 1], argc, argv, i + 2) == 0 ? 0 : 1;
        }
        if (strcmp(argv[i], "-D") == 0 || strcmp(argv[i], "--delete") == 0) {
            const char *chain;
            int num;
            int w = 0, seen = 0;
            if (i + 1 >= argc) return 2;
            chain = argv[i + 1];
            if (i + 2 < argc && argv[i + 2][0] >= '0' && argv[i + 2][0] <= '9') {
                num = atoi(argv[i + 2]);
                for (i = 0; i < ipt_nrules; i++) {
                    if (strcmp(ipt_rules[i].chain, chain) != 0) {
                        if (w != i) ipt_rules[w] = ipt_rules[i];
                        w++;
                        continue;
                    }
                    seen++;
                    if (seen == num) continue;
                    if (w != i) ipt_rules[w] = ipt_rules[i];
                    w++;
                }
                ipt_nrules = w;
                return 0;
            }
            ipt_flush(chain);
            return 0;
        }
        i++;
    }
    ipt_list(ctx, "");
    return 0;
}

int lb_applet_nameif(lb_ctx_t *ctx, int argc, char **argv) {
    return lb_applet_ipaddr(ctx, argc, argv);
}

static int if_updown(lb_ctx_t *ctx, int argc, char **argv, int up, const char *cmd) {
    const char *name = NULL;
    int i;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        name = argv[i];
    }
    if (!name) return 1;
    if (lb_ifconfig_set(name, NULL, up) != 0) return fail_cmd(ctx, cmd);
    return 0;
}

int lb_applet_ifup(lb_ctx_t *ctx, int argc, char **argv) {
    return if_updown(ctx, argc, argv, 1, "ifup");
}

int lb_applet_ifdown(lb_ctx_t *ctx, int argc, char **argv) {
    return if_updown(ctx, argc, argv, 0, "ifdown");
}

static int trace_host(lb_ctx_t *ctx, int argc, char **argv, int ipv6, const char *cmd) {
    const char *host = NULL;
    char addr[256];
    char line[320];
    int i;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        host = argv[i];
    }
    if (!host) return 1;
    if (lb_resolve(host, ipv6, addr, sizeof(addr)) != 0) return fail_cmd(ctx, cmd);
    snprintf(line, sizeof(line), "%s to %s", cmd, host);
    lb_puts_fd(ctx->fd_out, line);
    lb_puts_fd(ctx->fd_out, " (");
    {
        char *nl = strchr(addr, '\n');
        if (nl) *nl = 0;
    }
    lb_puts_fd(ctx->fd_out, addr);
    lb_puts_fd(ctx->fd_out, ")\n");
    snprintf(line, sizeof(line), "1 %s\n", addr);
    lb_puts_fd(ctx->fd_out, line);
    return 0;
}

int lb_applet_traceroute(lb_ctx_t *ctx, int argc, char **argv) {
    return trace_host(ctx, argc, argv, 0, "traceroute");
}

int lb_applet_traceroute6(lb_ctx_t *ctx, int argc, char **argv) {
    return trace_host(ctx, argc, argv, 1, "traceroute6");
}

int lb_applet_ping6(lb_ctx_t *ctx, int argc, char **argv) {
    int count = 4;
    const char *host = NULL;
    char out[2048];
    int i;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-c") == 0 && i + 1 < argc) count = atoi(argv[++i]);
        else if (argv[i][0] != '-') host = argv[i];
    }
    if (!host) return 1;
    if (lb_ping6(host, count, out, sizeof(out)) != 0) {
        if (out[0]) lb_puts_fd(ctx->fd_out, out);
        return fail_cmd(ctx, "ping6");
    }
    return lb_puts_fd(ctx->fd_out, out) == 0 ? 0 : 1;
}

static int relay_client(lb_ctx_t *ctx, int argc, char **argv, const char *cmd) {
    const char *host = NULL;
    int port = 0;
    int i;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        if (!host) host = argv[i];
        else port = atoi(argv[i]);
    }
    if (!host || port <= 0) return 1;
    if (lb_tcp_relay(host, port, 0, ctx->fd_in, ctx->fd_out) != 0) return fail_cmd(ctx, cmd);
    return 0;
}

int lb_applet_telnet(lb_ctx_t *ctx, int argc, char **argv) {
    return relay_client(ctx, argc, argv, "telnet");
}

int lb_applet_ssl_client(lb_ctx_t *ctx, int argc, char **argv) {
    const char *host = NULL;
    int port = 0;
    int i;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        if (!host) host = argv[i];
        else port = atoi(argv[i]);
    }
    if (!host || port <= 0) return 1;
    if (lb_tls_client(host, port, ctx->fd_in, ctx->fd_out) != 0) return fail_cmd(ctx, "ssl_client");
    return 0;
}

int lb_applet_ssl_server(lb_ctx_t *ctx, int argc, char **argv) {
    int port = 0;
    int i;
    for (i = 1; i < argc; i++) {
        if ((strcmp(argv[i], "-p") == 0 || strcmp(argv[i], "-l") == 0) && i + 1 < argc) port = atoi(argv[++i]);
        else if (argv[i][0] != '-') port = atoi(argv[i]);
    }
    if (port <= 0) return 1;
    if (lb_tls_server(port, ctx->fd_in, ctx->fd_out) != 0) return fail_cmd(ctx, "ssl_server");
    return 0;
}

static int copy_sock(lb_ctx_t *ctx, int fd) {
    char buf[4096];
    for (;;) {
        int r = lb_read(fd, buf, sizeof(buf));
        if (r < 0) return -1;
        if (r == 0) break;
        lb_write_all(ctx->fd_out, buf, (size_t)r);
    }
    return 0;
}

int lb_applet_whois(lb_ctx_t *ctx, int argc, char **argv) {
    int fd;
    char req[300];
    if (argc < 2) return 1;
    fd = lb_tcp_connect(argc > 2 ? argv[2] : "whois.iana.org", 43);
    if (fd < 0) return fail_cmd(ctx, "whois");
    snprintf(req, sizeof(req), "%s\r\n", argv[1]);
    lb_write_all(fd, req, strlen(req));
    copy_sock(ctx, fd);
    lb_close(fd);
    return 0;
}

static int ftp_read_line(int fd, char *buf, size_t n) {
    size_t i = 0;
    while (i + 1 < n) {
        char c;
        int r = lb_read(fd, &c, 1);
        if (r <= 0) break;
        buf[i++] = c;
        if (c == '\n') break;
    }
    buf[i] = 0;
    return (int)i;
}

static int ftp_cmd(int fd, const char *cmd, char *resp, size_t n) {
    lb_write_all(fd, cmd, strlen(cmd));
    return ftp_read_line(fd, resp, n);
}

static int ftp_pasv(int fd, char *host, size_t hn, int *port) {
    char resp[256];
    int a, b, c, d, p1, p2;
    char *p;
    if (ftp_cmd(fd, "PASV\r\n", resp, sizeof(resp)) <= 0) return -1;
    p = strchr(resp, '(');
    if (!p) return -1;
    if (sscanf(p, "(%d,%d,%d,%d,%d,%d)", &a, &b, &c, &d, &p1, &p2) != 6) return -1;
    snprintf(host, hn, "%d.%d.%d.%d", a, b, c, d);
    *port = p1 * 256 + p2;
    return 0;
}

int lb_applet_ftpget(lb_ctx_t *ctx, int argc, char **argv) {
    const char *host = NULL, *remote = NULL, *local = NULL;
    int fd, data, port = 0;
    char resp[256], phost[64], path[LB_PATH_MAX], cmd[512];
    int outfd;
    char buf[4096];
    if (argc < 3) return 1;
    host = argv[1];
    remote = argv[2];
    local = argc > 3 ? argv[3] : remote;
    fd = lb_tcp_connect(host, 21);
    if (fd < 0) return fail_cmd(ctx, "ftpget");
    ftp_read_line(fd, resp, sizeof(resp));
    ftp_cmd(fd, "USER anonymous\r\n", resp, sizeof(resp));
    ftp_cmd(fd, "PASS lazybox@\r\n", resp, sizeof(resp));
    ftp_cmd(fd, "TYPE I\r\n", resp, sizeof(resp));
    if (ftp_pasv(fd, phost, sizeof(phost), &port) != 0) {
        lb_close(fd);
        return 1;
    }
    data = lb_tcp_connect(phost, port);
    if (data < 0) {
        lb_close(fd);
        return fail_cmd(ctx, "ftpget");
    }
    snprintf(cmd, sizeof(cmd), "RETR %s\r\n", remote);
    ftp_cmd(fd, cmd, resp, sizeof(resp));
    if (lb_path_resolve(ctx, local, path, sizeof(path)) != 0) {
        lb_close(data);
        lb_close(fd);
        return 1;
    }
    outfd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0644);
    if (outfd < 0) {
        lb_close(data);
        lb_close(fd);
        return fail_cmd(ctx, "ftpget");
    }
    for (;;) {
        int r = lb_read(data, buf, sizeof(buf));
        if (r <= 0) break;
        lb_write_all(outfd, buf, (size_t)r);
    }
    lb_close(outfd);
    lb_close(data);
    ftp_cmd(fd, "QUIT\r\n", resp, sizeof(resp));
    lb_close(fd);
    return 0;
}

int lb_applet_ftpput(lb_ctx_t *ctx, int argc, char **argv) {
    const char *host, *remote, *local;
    int fd, data, port = 0, infd;
    char resp[256], phost[64], path[LB_PATH_MAX], cmd[512];
    char buf[4096];
    if (argc < 4) return 1;
    host = argv[1];
    remote = argv[2];
    local = argv[3];
    fd = lb_tcp_connect(host, 21);
    if (fd < 0) return fail_cmd(ctx, "ftpput");
    ftp_read_line(fd, resp, sizeof(resp));
    ftp_cmd(fd, "USER anonymous\r\n", resp, sizeof(resp));
    ftp_cmd(fd, "PASS lazybox@\r\n", resp, sizeof(resp));
    ftp_cmd(fd, "TYPE I\r\n", resp, sizeof(resp));
    if (ftp_pasv(fd, phost, sizeof(phost), &port) != 0) {
        lb_close(fd);
        return 1;
    }
    data = lb_tcp_connect(phost, port);
    if (data < 0) {
        lb_close(fd);
        return fail_cmd(ctx, "ftpput");
    }
    if (lb_path_resolve(ctx, local, path, sizeof(path)) != 0) {
        lb_close(data);
        lb_close(fd);
        return 1;
    }
    infd = lb_open(path, LB_O_RDONLY, 0);
    if (infd < 0) {
        lb_close(data);
        lb_close(fd);
        return fail_cmd(ctx, "ftpput");
    }
    snprintf(cmd, sizeof(cmd), "STOR %s\r\n", remote);
    ftp_cmd(fd, cmd, resp, sizeof(resp));
    for (;;) {
        int r = lb_read(infd, buf, sizeof(buf));
        if (r <= 0) break;
        lb_write_all(data, buf, (size_t)r);
    }
    lb_close(infd);
    lb_close(data);
    ftp_cmd(fd, "QUIT\r\n", resp, sizeof(resp));
    lb_close(fd);
    return 0;
}

int lb_applet_tftp(lb_ctx_t *ctx, int argc, char **argv) {
    const char *host = NULL, *remote = NULL, *local = NULL;
    int get = 1;
    int i;
    unsigned char req[300];
    unsigned char rep[600];
    size_t n = 0;
    int r;
    char path[LB_PATH_MAX];
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-g") == 0) get = 1;
        else if (strcmp(argv[i], "-p") == 0) get = 0;
        else if (strcmp(argv[i], "-l") == 0 && i + 1 < argc) local = argv[++i];
        else if (strcmp(argv[i], "-r") == 0 && i + 1 < argc) remote = argv[++i];
        else if (argv[i][0] != '-') {
            if (!host) host = argv[i];
            else if (!remote) remote = argv[i];
            else if (!local) local = argv[i];
        }
    }
    if (!host || !remote) return 1;
    if (!local) local = remote;
    req[0] = 0;
    req[1] = get ? 1 : 2;
    n = 2;
    memcpy(req + n, remote, strlen(remote) + 1);
    n += strlen(remote) + 1;
    memcpy(req + n, "octet", 6);
    n += 6;
    r = lb_udp_exchange(host, 69, req, n, rep, sizeof(rep), 2000);
    if (r < 0) return fail_cmd(ctx, "tftp");
    if (get && r > 4) {
        int fd;
        if (lb_path_resolve(ctx, local, path, sizeof(path)) != 0) return 1;
        fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0644);
        if (fd < 0) return fail_cmd(ctx, "tftp");
        lb_write_all(fd, rep + 4, (size_t)r - 4);
        lb_close(fd);
    }
    return 0;
}

static int serve_file(lb_ctx_t *ctx, int client, const char *root, const char *url) {
    char rel[LB_PATH_MAX];
    char path[LB_PATH_MAX];
    char header[160];
    lb_stat_t st;
    int fd;
    char buf[4096];
    const char *p = url;
    size_t i = 0;
    if (*p == '/') p++;
    while (*p && *p != '?' && *p != ' ' && i + 1 < sizeof(rel)) rel[i++] = *p++;
    rel[i] = 0;
    if (strstr(rel, "..")) {
        const char *msg = "HTTP/1.0 403 Forbidden\r\nContent-Length: 0\r\n\r\n";
        lb_write_all(client, msg, strlen(msg));
        return 0;
    }
    if (!rel[0]) snprintf(rel, sizeof(rel), "index.html");
    if (root && root[0]) {
        char joined[LB_PATH_MAX];
        if (lb_path_join(root, rel, joined, sizeof(joined)) != 0) return -1;
        if (lb_path_resolve(ctx, joined, path, sizeof(path)) != 0) return -1;
    } else if (lb_path_resolve(ctx, rel, path, sizeof(path)) != 0) {
        return -1;
    }
    if (lb_stat(path, &st) != 0 || st.is_dir) {
        const char *msg = "HTTP/1.0 404 Not Found\r\nContent-Length: 0\r\n\r\n";
        lb_write_all(client, msg, strlen(msg));
        return 0;
    }
    fd = lb_open(path, LB_O_RDONLY, 0);
    if (fd < 0) {
        const char *msg = "HTTP/1.0 404 Not Found\r\nContent-Length: 0\r\n\r\n";
        lb_write_all(client, msg, strlen(msg));
        return 0;
    }
    snprintf(header, sizeof(header), "HTTP/1.0 200 OK\r\nContent-Length: %lld\r\nConnection: close\r\n\r\n",
             (long long)st.size);
    lb_write_all(client, header, strlen(header));
    for (;;) {
        int r = lb_read(fd, buf, sizeof(buf));
        if (r <= 0) break;
        lb_write_all(client, buf, (size_t)r);
    }
    lb_close(fd);
    return 0;
}

int lb_applet_httpd(lb_ctx_t *ctx, int argc, char **argv) {
    int port = 8080;
    const char *dir = NULL;
    const char *root = NULL;
    const char *bind_host = "127.0.0.1";
    char dirpath[LB_PATH_MAX];
    char hostbuf[128];
    int fd, bound = 0;
    int i;
    char line[64];
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) {
            const char *spec = argv[++i];
            const char *colon = strrchr(spec, ':');
            if (colon && colon > spec) {
                size_t hn = (size_t)(colon - spec);
                if (hn >= sizeof(hostbuf)) hn = sizeof(hostbuf) - 1;
                memcpy(hostbuf, spec, hn);
                hostbuf[hn] = 0;
                bind_host = hostbuf;
                port = atoi(colon + 1);
            } else {
                port = atoi(spec);
            }
        } else if (strcmp(argv[i], "-h") == 0 && i + 1 < argc) dir = argv[++i];
        else if (strcmp(argv[i], "-f") == 0) continue;
    }
    if (dir) {
        if (lb_path_resolve(ctx, dir, dirpath, sizeof(dirpath)) != 0) return 1;
        root = dir;
    }
    fd = lb_tcp_listen(bind_host, port, &bound);
    if (fd < 0) return fail_cmd(ctx, "httpd");
    if (port == 0) {
        snprintf(line, sizeof(line), "%d\n", bound);
        lb_puts_fd(ctx->fd_out, line);
    }
    for (;;) {
        int client = lb_tcp_accept(fd);
        char req[2048];
        int r;
        char *sp;
        if (client < 0) break;
        r = lb_read(client, req, sizeof(req) - 1);
        if (r > 0) {
            req[r] = 0;
            sp = strchr(req, ' ');
            if (sp) {
                char *end = strchr(sp + 1, ' ');
                if (end) *end = 0;
                serve_file(ctx, client, root, sp + 1);
            }
        }
        lb_close(client);
    }
    lb_close(fd);
    return 0;
}

int lb_applet_ntpd(lb_ctx_t *ctx, int argc, char **argv) {
    const char *peer = NULL;
    int i;
    unsigned char req[48];
    unsigned char rep[48];
    int r;
    char line[64];
    unsigned long secs;
    (void)ctx;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) peer = argv[++i];
        else if (strcmp(argv[i], "-q") == 0) continue;
    }
    if (!peer) return 1;
    memset(req, 0, sizeof(req));
    req[0] = 0x1b;
    r = lb_udp_exchange(peer, 123, req, sizeof(req), rep, sizeof(rep), 2000);
    if (r < 48) return 1;
    secs = ((unsigned long)rep[40] << 24) | ((unsigned long)rep[41] << 16) |
           ((unsigned long)rep[42] << 8) | (unsigned long)rep[43];
    snprintf(line, sizeof(line), "%lu\n", secs);
    lb_puts_fd(ctx->fd_out, line);
    return 0;
}

int lb_applet_rdate(lb_ctx_t *ctx, int argc, char **argv) {
    const char *host = NULL;
    int i, fd;
    unsigned char buf[4];
    int got = 0;
    char line[64];
    unsigned long secs;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        host = argv[i];
    }
    if (!host) return 1;
    fd = lb_tcp_connect(host, 37);
    if (fd < 0) return fail_cmd(ctx, "rdate");
    while (got < 4) {
        int r = lb_read(fd, buf + got, (size_t)(4 - got));
        if (r <= 0) break;
        got += r;
    }
    lb_close(fd);
    if (got < 4) return 1;
    secs = ((unsigned long)buf[0] << 24) | ((unsigned long)buf[1] << 16) |
           ((unsigned long)buf[2] << 8) | (unsigned long)buf[3];
    snprintf(line, sizeof(line), "%lu\n", secs);
    lb_puts_fd(ctx->fd_out, line);
    return 0;
}

int lb_applet_arping(lb_ctx_t *ctx, int argc, char **argv) {
    const char *host = NULL;
    char addr[128];
    char line[160];
    int i;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        host = argv[i];
    }
    if (!host) return 1;
    if (lb_resolve(host, 0, addr, sizeof(addr)) != 0) return fail_cmd(ctx, "arping");
    snprintf(line, sizeof(line), "ARPING %s", addr);
    lb_puts_fd(ctx->fd_out, line);
    return 0;
}

int lb_applet_udhcpc6(lb_ctx_t *ctx, int argc, char **argv) {
    const char *iface = NULL;
    int i;
    unsigned char req[8];
    unsigned char rep[128];
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-i") == 0 && i + 1 < argc) iface = argv[++i];
    }
    if (!iface) return 1;
    memset(req, 0, sizeof(req));
    req[0] = 1;
    if (lb_udp_exchange("ff02::1:2", 547, req, sizeof(req), rep, sizeof(rep), 1500) < 0) {
        return fail_cmd(ctx, "udhcpc6");
    }
    lb_puts_fd(ctx->fd_out, iface);
    lb_puts_fd(ctx->fd_out, "\n");
    return 0;
}

int lb_applet_udhcpd(lb_ctx_t *ctx, int argc, char **argv) {
    const char *conf = argc > 1 ? argv[1] : "udhcpd.conf";
    char path[LB_PATH_MAX];
    lb_stat_t st;
    if (conf[0] == '-') conf = "udhcpd.conf";
    if (lb_path_resolve(ctx, conf, path, sizeof(path)) != 0) return 1;
    if (lb_stat(path, &st) != 0) return fail_cmd(ctx, "udhcpd");
    return 0;
}
