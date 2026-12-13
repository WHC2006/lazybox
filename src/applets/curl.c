#include "internal.h"
#include "cmdutil.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static int curl_join_url(const char *base, const char *loc, char *out, size_t n) {
    if (!loc || !loc[0] || !out || n < 8) return -1;
    if (strncmp(loc, "http://", 7) == 0 || strncmp(loc, "https://", 8) == 0) {
        snprintf(out, n, "%s", loc);
        return 0;
    }
    if (loc[0] == '/') {
        const char *p = base;
        size_t i = 0;
        if (strncmp(base, "https://", 8) == 0) p = base + 8;
        else if (strncmp(base, "http://", 7) == 0) p = base + 7;
        else return -1;
        while (p[i] && p[i] != '/') i++;
        if (strncmp(base, "https://", 8) == 0)
            snprintf(out, n, "https://%.*s%s", (int)i, p, loc);
        else
            snprintf(out, n, "http://%.*s%s", (int)i, p, loc);
        return 0;
    }
    /* relative path: append after last slash of base */
    {
        const char *slash = strrchr(base, '/');
        size_t bl, ll = strlen(loc);
        if (!slash || slash < base + 8) {
            bl = strlen(base);
        } else {
            bl = (size_t)(slash - base);
        }
        if (bl + 1 + ll + 1 > n) return -1;
        memcpy(out, base, bl);
        out[bl] = '/';
        memcpy(out + bl + 1, loc, ll + 1);
    }
    return 0;
}

/* BusyBox-style curl: HTTP(S) GET; body to stdout by default. */
int lb_applet_curl(lb_ctx_t *ctx, int argc, char **argv) {
    const char *url_arg = NULL;
    const char *outname = "-";
    const char *write_fmt = NULL;
    int remote_name = 0;
    int silent = 0;
    int fail_http = 0;
    int follow = 0;
    int retries = 0;
    int timeout_ms = 0;
    char *extra = NULL;
    size_t extra_n = 0, extra_cap = 0;
    char *body = NULL;
    size_t len = 0;
    int i, rc = 0, status = 0;
    char path[LB_PATH_MAX];
    char cur_url[2048];
    char next_url[2048];
    char location[1024];
    int attempt, redir;

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--version") == 0) {
            lb_puts_fd(ctx->fd_out, "curl lazybox (HTTP/HTTPS GET)\n");
            return 0;
        } else if (strcmp(a, "-o") == 0 && i + 1 < argc) {
            outname = argv[++i];
            remote_name = 0;
        } else if (strcmp(a, "--output") == 0 && i + 1 < argc) {
            outname = argv[++i];
            remote_name = 0;
        } else if (strncmp(a, "--output=", 9) == 0) {
            outname = a + 9;
            remote_name = 0;
        } else if (strcmp(a, "-O") == 0) {
            remote_name = 1;
        } else if (strcmp(a, "-s") == 0 || strcmp(a, "--silent") == 0) {
            silent = 1;
        } else if (strcmp(a, "-S") == 0 || strcmp(a, "--show-error") == 0) {
            /* keep errors even with -s */
        } else if (strcmp(a, "-f") == 0 || strcmp(a, "--fail") == 0) {
            fail_http = 1;
        } else if (strcmp(a, "-k") == 0 || strcmp(a, "--insecure") == 0) {
            /* TLS stack does not verify CA yet; accepted */
        } else if (strcmp(a, "-L") == 0 || strcmp(a, "--location") == 0) {
            follow = 1;
        } else if (strcmp(a, "-w") == 0 || strcmp(a, "--write-out") == 0) {
            if (i + 1 < argc) write_fmt = argv[++i];
        } else if (strncmp(a, "--write-out=", 12) == 0) {
            write_fmt = a + 12;
        } else if (strcmp(a, "--retry") == 0 && i + 1 < argc) {
            retries = atoi(argv[++i]);
            if (retries < 0) retries = 0;
        } else if (strcmp(a, "--progress-bar") == 0 || strcmp(a, "-#") == 0) {
            /* no progress UI in scripts; accepted */
        } else if (strcmp(a, "--compressed") == 0) {
            /* accept but do not request/decode gzip (keeps installer bodies intact) */
        } else if (strcmp(a, "--proto") == 0 && i + 1 < argc) {
            i++;
        } else if (strncmp(a, "--proto=", 8) == 0) {
            /* ignored */
        } else if (strcmp(a, "--tlsv1.2") == 0 || strcmp(a, "--tlsv1.3") == 0 ||
                   strcmp(a, "--tlsv1.1") == 0 || strcmp(a, "--tlsv1.0") == 0 ||
                   strcmp(a, "--tlsv1") == 0) {
            /* ignored */
        } else if (strcmp(a, "--ciphers") == 0 && i + 1 < argc) {
            i++;
        } else if (strncmp(a, "--ciphers=", 10) == 0) {
            /* ignored */
        } else if ((strcmp(a, "-m") == 0 || strcmp(a, "--max-time") == 0) && i + 1 < argc) {
            timeout_ms = atoi(argv[++i]) * 1000;
        } else if (strcmp(a, "--connect-timeout") == 0 && i + 1 < argc) {
            timeout_ms = atoi(argv[++i]) * 1000;
        } else if ((strcmp(a, "-H") == 0 || strcmp(a, "--header") == 0) && i + 1 < argc) {
            const char *h = argv[++i];
            size_t hl = strlen(h);
            if (extra_n + hl + 3 > extra_cap) {
                size_t nc = extra_cap ? extra_cap * 2 : 256;
                char *ne;
                while (nc < extra_n + hl + 3) nc *= 2;
                ne = realloc(extra, nc);
                if (!ne) {
                    free(extra);
                    return 1;
                }
                extra = ne;
                extra_cap = nc;
            }
            if (extra_n) {
                extra[extra_n++] = '\r';
                extra[extra_n++] = '\n';
            }
            memcpy(extra + extra_n, h, hl);
            extra_n += hl;
            extra[extra_n] = 0;
        } else if ((strcmp(a, "-A") == 0 || strcmp(a, "--user-agent") == 0) && i + 1 < argc) {
            char ua[320];
            size_t hl;
            snprintf(ua, sizeof(ua), "User-Agent: %s", argv[++i]);
            hl = strlen(ua);
            if (extra_n + hl + 3 > extra_cap) {
                size_t nc = extra_cap ? extra_cap * 2 : 256;
                char *ne;
                while (nc < extra_n + hl + 3) nc *= 2;
                ne = realloc(extra, nc);
                if (!ne) {
                    free(extra);
                    return 1;
                }
                extra = ne;
                extra_cap = nc;
            }
            if (extra_n) {
                extra[extra_n++] = '\r';
                extra[extra_n++] = '\n';
            }
            memcpy(extra + extra_n, ua, hl);
            extra_n += hl;
            extra[extra_n] = 0;
        } else if (a[0] == '-' && a[1] && a[1] != '-') {
            /* short cluster: -fsSL → -f -s -S -L */
            const char *p;
            for (p = a + 1; *p; p++) {
                if (*p == 's') silent = 1;
                else if (*p == 'S') { /* show-error */ }
                else if (*p == 'f') fail_http = 1;
                else if (*p == 'k') { /* insecure */ }
                else if (*p == 'L') follow = 1;
                else if (*p == 'O') remote_name = 1;
                else if (*p == '#') { /* progress-bar */ }
                else if (*p == 'o' && i + 1 < argc) {
                    outname = argv[++i];
                    remote_name = 0;
                } else if ((*p == 'm' || *p == 'H' || *p == 'A' || *p == 'd' || *p == 'X' || *p == 'u' ||
                            *p == 'e') &&
                           i + 1 < argc) {
                    i++;
                }
            }
        } else if (a[0] == '-') {
            /* ignore unknown long flags */
        } else {
            url_arg = a;
        }
    }
    (void)silent;
    if (!url_arg) {
        lb_puts_fd(ctx->fd_err, "curl: no URL specified\n");
        free(extra);
        return 2;
    }
    if (strncmp(url_arg, "http://", 7) != 0 && strncmp(url_arg, "https://", 8) != 0 &&
        strchr(url_arg, '/') && url_arg[0] != '/') {
        /* host/path without scheme → https */
        snprintf(cur_url, sizeof(cur_url), "https://%s", url_arg);
    } else {
        snprintf(cur_url, sizeof(cur_url), "%s", url_arg);
    }
    if (remote_name) {
        const char *base = strrchr(cur_url, '/');
        outname = (base && base[1]) ? base + 1 : "index.html";
    }

    for (attempt = 0; attempt <= retries; attempt++) {
        int fetch_rc = -1;
        free(body);
        body = NULL;
        len = 0;
        status = 0;
        for (redir = 0; redir < (follow ? 16 : 1); redir++) {
            location[0] = 0;
            if (strncmp(cur_url, "https://", 8) == 0) {
                fetch_rc = lb_tls_http_get_ex(cur_url, &body, &len, extra, timeout_ms, &status, location,
                                              sizeof(location));
            } else if (strncmp(cur_url, "http://", 7) == 0) {
                fetch_rc = lb_http_get_ex(cur_url, &body, &len, extra, timeout_ms, 0, &status, location,
                                         sizeof(location));
            } else {
                free(extra);
                free(body);
                lb_puts_fd(ctx->fd_err, "curl: unsupported url\n");
                return 1;
            }
            if (fetch_rc != 0) {
                free(body);
                body = NULL;
                len = 0;
                break;
            }
            if (follow && status >= 300 && status < 400 && location[0]) {
                if (curl_join_url(cur_url, location, next_url, sizeof(next_url)) != 0) break;
                free(body);
                body = NULL;
                len = 0;
                snprintf(cur_url, sizeof(cur_url), "%s", next_url);
                continue;
            }
            break;
        }
        if (fetch_rc == 0) break;
        if (attempt < retries) lb_sleep_ms((unsigned)(200u << (attempt > 4 ? 4 : attempt)));
    }
    free(extra);
    if (!body) {
        lb_puts_fd(ctx->fd_err, "curl: request failed\n");
        return 1;
    }
    if (fail_http && (status < 200 || status >= 300)) {
        char line[64];
        snprintf(line, sizeof(line), "curl: HTTP error %d\n", status);
        lb_puts_fd(ctx->fd_err, line);
        free(body);
        return 22;
    }
    if (strcmp(outname, "-") == 0) {
        if (lb_write_all(ctx->fd_out, body, len) != 0) rc = 1;
    } else if (strcmp(outname, "/dev/null") == 0 || strcmp(outname, "NUL") == 0 ||
               strcmp(outname, "nul") == 0) {
        /* discard body */
    } else {
        if (lb_path_resolve(ctx, outname, path, sizeof(path)) != 0) {
            free(body);
            return 1;
        }
        {
            int fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0666);
            if (fd < 0) {
                free(body);
                return lb_fail_cmd(ctx, "curl");
            }
            if (lb_write_all(fd, body, len) != 0) rc = 1;
            lb_close(fd);
        }
    }
    if (write_fmt) {
        const char *p = write_fmt;
        while (*p) {
            if (p[0] == '%' && p[1] == '{') {
                const char *end = strchr(p + 2, '}');
                if (end) {
                    size_t kn = (size_t)(end - (p + 2));
                    char key[64];
                    char num[32];
                    if (kn >= sizeof(key)) kn = sizeof(key) - 1;
                    memcpy(key, p + 2, kn);
                    key[kn] = 0;
                    if (strcmp(key, "http_code") == 0) {
                        snprintf(num, sizeof(num), "%d", status);
                        lb_puts_fd(ctx->fd_out, num);
                    } else if (strcmp(key, "size_download") == 0) {
                        snprintf(num, sizeof(num), "%zu", len);
                        lb_puts_fd(ctx->fd_out, num);
                    } else if (strcmp(key, "url_effective") == 0) {
                        lb_puts_fd(ctx->fd_out, cur_url);
                    }
                    p = end + 1;
                    continue;
                }
            }
            if (p[0] == '\\' && p[1] == 'n') {
                lb_puts_fd(ctx->fd_out, "\n");
                p += 2;
                continue;
            }
            lb_write_all(ctx->fd_out, p, 1);
            p++;
        }
    }
    free(body);
    return rc;
}
