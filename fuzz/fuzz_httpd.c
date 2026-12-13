#include "fuzz_util.h"

/* Exercise httpd-like request path: listen, connect, send fuzz bytes, accept+parse. */
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    int listen_fd, client, bound = 0, sink;
    char root[LB_PATH_MAX], idx[LB_PATH_MAX], path[LB_PATH_MAX];
    int ifd;
    char req[4096];
    size_t n;
    char *sp, *end;
    lb_pal_init();

    snprintf(root, sizeof(root), "fuzz_httpd_root_%d", lb_getpid());
    lb_mkdir(root);
    snprintf(idx, sizeof(idx), "%s/index.html", root);
    ifd = lb_open(idx, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0644);
    if (ifd >= 0) {
        fuzz_write_all(ifd, "ok\n", 3);
        lb_close(ifd);
    }

    listen_fd = lb_tcp_listen("127.0.0.1", 0, &bound);
    if (listen_fd < 0) {
        char *rmav[] = {"rm", "-rf", root, NULL};
        sink = fuzz_sink_fd();
        if (sink >= 0) {
            lb_applet_run("rm", 3, rmav, 0, sink, sink);
            lb_close(sink);
        }
        return 0;
    }

    client = lb_tcp_connect("127.0.0.1", bound);
    if (client >= 0) {
        n = size;
        if (n > sizeof(req) - 1) n = sizeof(req) - 1;
        memcpy(req, data, n);
        req[n] = 0;
        if (n == 0) {
            const char *def = "GET /index.html HTTP/1.0\r\n\r\n";
            n = strlen(def);
            memcpy(req, def, n + 1);
        }
        fuzz_write_all(client, req, n);
        lb_close(client);
    }

    {
        int acc = lb_tcp_accept(listen_fd);
        if (acc >= 0) {
            char buf[2048];
            int r = lb_read(acc, buf, sizeof(buf) - 1);
            if (r > 0) {
                buf[r] = 0;
                sp = strchr(buf, ' ');
                if (sp) {
                    end = strchr(sp + 1, ' ');
                    if (end) *end = 0;
                    if (!strstr(sp + 1, "..")) {
                        char rel[LB_PATH_MAX];
                        const char *p = sp + 1;
                        size_t i = 0;
                        if (*p == '/') p++;
                        while (*p && *p != '?' && i + 1 < sizeof(rel)) rel[i++] = *p++;
                        rel[i] = 0;
                        if (!rel[0]) snprintf(rel, sizeof(rel), "index.html");
                        if (strlen(root) + 1 + strlen(rel) + 1 <= sizeof(path)) {
                            snprintf(path, sizeof(path), "%s/%s", root, rel);
                            ifd = lb_open(path, LB_O_RDONLY, 0);
                            if (ifd >= 0) lb_close(ifd);
                        }
                    }
                }
            }
            lb_close(acc);
        }
    }

    lb_close(listen_fd);
    {
        char *rmav[] = {"rm", "-rf", root, NULL};
        sink = fuzz_sink_fd();
        if (sink >= 0) {
            lb_applet_run("rm", 3, rmav, 0, sink, sink);
            lb_close(sink);
        }
    }
    return 0;
}
