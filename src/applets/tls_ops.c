#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/error.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"

/* TLS via vendored mbedTLS 2.28. Homegrown stack removed. */

typedef struct {
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context ctr_drbg;
    mbedtls_x509_crt cacert;
    mbedtls_net_context net;
    int inited;
} lb_ssl_t;

static void lb_ssl_free(lb_ssl_t *s) {
    if (!s || !s->inited) return;
    mbedtls_ssl_free(&s->ssl);
    mbedtls_ssl_config_free(&s->conf);
    mbedtls_ctr_drbg_free(&s->ctr_drbg);
    mbedtls_entropy_free(&s->entropy);
    mbedtls_x509_crt_free(&s->cacert);
    mbedtls_net_free(&s->net);
    s->inited = 0;
}

static int load_system_cas(mbedtls_x509_crt *cacert) {
    const char *paths[] = {
        NULL, /* filled from SSL_CERT_FILE */
        "/etc/ssl/certs/ca-certificates.crt",
        "/etc/pki/tls/certs/ca-bundle.crt",
        "/etc/ssl/cert.pem",
        "/etc/ssl/ca-bundle.pem",
    };
    const char *env = getenv("SSL_CERT_FILE");
    size_t i;
    paths[0] = env && env[0] ? env : NULL;
    for (i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        if (!paths[i]) continue;
        if (mbedtls_x509_crt_parse_file(cacert, paths[i]) == 0) return 0;
    }
    /* Continue without verify if no bundle (compat with older lazybox soft-fail). */
    return -1;
}

static int lb_ssl_client_setup(lb_ssl_t *s, const char *host, int fd) {
    const char *pers = "lazybox";
    int ret, have_ca;
    memset(s, 0, sizeof(*s));
    mbedtls_ssl_init(&s->ssl);
    mbedtls_ssl_config_init(&s->conf);
    mbedtls_entropy_init(&s->entropy);
    mbedtls_ctr_drbg_init(&s->ctr_drbg);
    mbedtls_x509_crt_init(&s->cacert);
    mbedtls_net_init(&s->net);
    s->inited = 1;
    s->net.fd = fd;

    if ((ret = mbedtls_ctr_drbg_seed(&s->ctr_drbg, mbedtls_entropy_func, &s->entropy,
                                    (const unsigned char *)pers, strlen(pers))) != 0)
        return -1;
    have_ca = load_system_cas(&s->cacert) == 0;
    if ((ret = mbedtls_ssl_config_defaults(&s->conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                          MBEDTLS_SSL_PRESET_DEFAULT)) != 0)
        return -1;
    mbedtls_ssl_conf_rng(&s->conf, mbedtls_ctr_drbg_random, &s->ctr_drbg);
    if (have_ca) {
        mbedtls_ssl_conf_ca_chain(&s->conf, &s->cacert, NULL);
        mbedtls_ssl_conf_authmode(&s->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    } else {
        mbedtls_ssl_conf_authmode(&s->conf, MBEDTLS_SSL_VERIFY_NONE);
    }
    if ((ret = mbedtls_ssl_setup(&s->ssl, &s->conf)) != 0) return -1;
    if (host && (ret = mbedtls_ssl_set_hostname(&s->ssl, host)) != 0) return -1;
    mbedtls_ssl_set_bio(&s->ssl, &s->net, mbedtls_net_send, mbedtls_net_recv, NULL);
    while ((ret = mbedtls_ssl_handshake(&s->ssl)) != 0) {
        if (ret != MBEDTLS_ERR_SSL_WANT_READ && ret != MBEDTLS_ERR_SSL_WANT_WRITE) return -1;
    }
    return 0;
}

static void tls_relay(lb_ssl_t *s, int fd_in, int fd_out) {
    unsigned char buf[8192];
    for (;;) {
        int sr = 0, ir = 0;
        int n;
        if (lb_wait_io(s->net.fd, fd_in >= 0 ? fd_in : -1, 30000, &sr, &ir) < 0) break;
        if (sr) {
            n = mbedtls_ssl_read(&s->ssl, buf, sizeof(buf));
            if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
            if (n <= 0) break;
            if (fd_out >= 0 && lb_write_all(fd_out, buf, (size_t)n) != 0) break;
        }
        if (ir && fd_in >= 0) {
            n = lb_read(fd_in, buf, sizeof(buf));
            if (n < 0) break;
            if (n == 0) {
                mbedtls_ssl_close_notify(&s->ssl);
                break;
            }
            {
                const unsigned char *p = buf;
                size_t left = (size_t)n;
                while (left) {
                    int w = mbedtls_ssl_write(&s->ssl, p, left);
                    if (w == MBEDTLS_ERR_SSL_WANT_READ || w == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
                    if (w <= 0) return;
                    p += w;
                    left -= (size_t)w;
                }
            }
        }
        if (!sr && !ir) break;
    }
}

int lb_tls_client(const char *host, int port, int fd_in, int fd_out) {
    lb_ssl_t s;
    int fd = lb_tcp_connect(host, port);
    if (fd < 0) return -1;
    if (lb_ssl_client_setup(&s, host, fd) != 0) {
        lb_close(fd);
        lb_ssl_free(&s);
        return -1;
    }
    tls_relay(&s, fd_in, fd_out);
    mbedtls_ssl_close_notify(&s.ssl);
    lb_ssl_free(&s);
    return 0;
}

static void http_meta_from_raw(const char *data, int *status_out, char *location, size_t location_n) {
    const char *line, *end;
    if (status_out) *status_out = 0;
    if (location && location_n) location[0] = 0;
    if (!data) return;
    if (strncmp(data, "HTTP/", 5) == 0) {
        const char *sp = strchr(data, ' ');
        if (sp && status_out) *status_out = atoi(sp + 1);
    }
    if (!location || !location_n) return;
    line = data;
    while (line && *line && !(line[0] == '\r' && line[1] == '\n')) {
        end = strstr(line, "\r\n");
        if (!end) break;
        if ((end - line >= 10) && (strncmp(line, "Location:", 9) == 0 || strncmp(line, "location:", 9) == 0)) {
            const char *v = line + 9;
            size_t n;
            while (*v == ' ' || *v == '\t') v++;
            n = (size_t)(end - v);
            if (n >= location_n) n = location_n - 1;
            memcpy(location, v, n);
            location[n] = 0;
            break;
        }
        line = end + 2;
        if (line[0] == '\r' && line[1] == '\n') break;
    }
}

int lb_tls_http_get_ex(const char *url, char **body, size_t *len, const char *extra, int timeout_ms,
                       int *status_out, char *location, size_t location_n) {
    char host[256], path[1024], req[2048];
    int port = 443;
    const char *p;
    lb_ssl_t s;
    int fd;
    char *data = NULL;
    size_t used = 0, cap = 0;
    unsigned char rec[16384];
    (void)timeout_ms;
    if (status_out) *status_out = 0;
    if (location && location_n) location[0] = 0;
    if (!url || !body || !len) return -1;
    *body = NULL;
    *len = 0;
    if (strncmp(url, "https://", 8) != 0) return -1;
    p = url + 8;
    {
        size_t i = 0;
        while (*p && *p != '/' && *p != ':' && i + 1 < sizeof(host)) host[i++] = *p++;
        host[i] = 0;
        if (*p == ':') {
            port = atoi(p + 1);
            while (*p && *p != '/') p++;
        }
        snprintf(path, sizeof(path), "%s", *p ? p : "/");
    }
    fd = lb_tcp_connect(host, port);
    if (fd < 0) return -1;
    if (lb_ssl_client_setup(&s, host, fd) != 0) {
        lb_close(fd);
        lb_ssl_free(&s);
        return -1;
    }
    {
        int n = snprintf(req, sizeof(req),
                         "GET %s HTTP/1.0\r\nHost: %s\r\nConnection: close\r\nUser-Agent: lazybox-curl\r\n", path,
                         host);
        if (extra && extra[0]) n += snprintf(req + n, sizeof(req) - (size_t)n, "%s\r\n", extra);
        snprintf(req + n, sizeof(req) - (size_t)n, "\r\n");
    }
    {
        const unsigned char *rp = (const unsigned char *)req;
        size_t left = strlen(req);
        while (left) {
            int w = mbedtls_ssl_write(&s.ssl, rp, left);
            if (w == MBEDTLS_ERR_SSL_WANT_READ || w == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
            if (w <= 0) {
                lb_ssl_free(&s);
                return -1;
            }
            rp += w;
            left -= (size_t)w;
        }
    }
    for (;;) {
        int n = mbedtls_ssl_read(&s.ssl, rec, sizeof(rec));
        if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        if (n == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || n <= 0) break;
        if (used + (size_t)n + 1 > cap) {
            size_t nc = cap ? cap * 2 : 4096;
            char *nd;
            while (nc < used + (size_t)n + 1) nc *= 2;
            nd = realloc(data, nc);
            if (!nd) {
                free(data);
                lb_ssl_free(&s);
                return -1;
            }
            data = nd;
            cap = nc;
        }
        memcpy(data + used, rec, (size_t)n);
        used += (size_t)n;
    }
    mbedtls_ssl_close_notify(&s.ssl);
    lb_ssl_free(&s);
    if (!data) return -1;
    data[used] = 0;
    http_meta_from_raw(data, status_out, location, location_n);
    {
        char *sep = strstr(data, "\r\n\r\n");
        size_t off = sep ? (size_t)(sep - data) + 4 : 0;
        size_t bl = used > off ? used - off : 0;
        char *out = malloc(bl + 1);
        if (!out) {
            free(data);
            return -1;
        }
        memcpy(out, data + off, bl);
        out[bl] = 0;
        free(data);
        *body = out;
        *len = bl;
    }
    return 0;
}

int lb_tls_http_get(const char *url, char **body, size_t *len, const char *extra, int timeout_ms) {
    return lb_tls_http_get_ex(url, body, len, extra, timeout_ms, NULL, NULL, 0);
}

int lb_tls_server(int port, int fd_in, int fd_out) {
    /* Server side still needs certs; keep a clear failure rather than fake crypto. */
    (void)port;
    (void)fd_in;
    (void)fd_out;
    return -1;
}
