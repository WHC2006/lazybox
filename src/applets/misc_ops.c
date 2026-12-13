#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <limits.h>
#include <time.h>
#if !defined(_WIN32)
#include <sys/utsname.h>
#endif

int lb_applet_true(lb_ctx_t *ctx, int argc, char **argv) {
    (void)ctx;
    (void)argc;
    (void)argv;
    return 0;
}

int lb_applet_false(lb_ctx_t *ctx, int argc, char **argv) {
    (void)ctx;
    (void)argc;
    (void)argv;
    return 1;
}

/* yes [STRING] — the endless stream of "y" scripts feed to a prompt. */
int lb_applet_yes(lb_ctx_t *ctx, int argc, char **argv) {
    const char *s = argc > 1 ? argv[1] : "y";
    for (;;) {
        if (lb_puts_fd(ctx->fd_out, s) != 0) return 1;
        if (lb_puts_fd(ctx->fd_out, "\n") != 0) return 1;
    }
}

#if defined(_WIN32)
#define LB_SYSNAME "Windows"
#else
#define LB_SYSNAME "Linux"
#endif

#if defined(__x86_64__) || defined(_M_X64)
#define LB_MACHINE "x86_64"
#elif defined(__aarch64__) || defined(_M_ARM64)
#define LB_MACHINE "aarch64"
#elif defined(__i386__) || defined(_M_IX86)
#define LB_MACHINE "i686"
#else
#define LB_MACHINE "unknown"
#endif

int lb_applet_uname(lb_ctx_t *ctx, int argc, char **argv) {
    int do_s = 0, do_n = 0, do_r = 0, do_v = 0, do_m = 0, do_o = 0, do_p = 0, do_i = 0, i;
    if (argc == 1) do_s = 1;
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) {
            lb_puts_fd(ctx->fd_err, "uname: usage: uname [-asnrvm]\n");
            return 1;
        }
        for (a++; *a; a++) {
            if (*a == 'a') do_s = do_n = do_r = do_v = do_m = 1;
            else if (*a == 's') do_s = 1;
            else if (*a == 'n') do_n = 1;
            else if (*a == 'r') do_r = 1;
            else if (*a == 'v') do_v = 1;
            else if (*a == 'm') do_m = 1;
            else if (*a == 'o') do_o = 1;
            else if (*a == 'p') do_p = 1;
            else if (*a == 'i') do_i = 1;
            else {
                lb_puts_fd(ctx->fd_err, "uname: invalid option\n");
                return 1;
            }
        }
    }
    {
        const char *host = NULL;
        int first = 1;
        char line[512];
        size_t n = 0;
        const char *sys = LB_SYSNAME;
        const char *rel = "";
        const char *ver = "";
        const char *mach = LB_MACHINE;
#if !defined(_WIN32)
        char relbuf[128], verbuf[256], sysbuf[64], machbuf[64], nodebuf[256];
        struct utsname u;
        if (uname(&u) == 0) {
            snprintf(sysbuf, sizeof(sysbuf), "%.*s", (int)sizeof(sysbuf) - 1, u.sysname);
            snprintf(relbuf, sizeof(relbuf), "%.*s", (int)sizeof(relbuf) - 1, u.release);
            snprintf(verbuf, sizeof(verbuf), "%.*s", (int)sizeof(verbuf) - 1, u.version);
            snprintf(machbuf, sizeof(machbuf), "%.*s", (int)sizeof(machbuf) - 1, u.machine);
            snprintf(nodebuf, sizeof(nodebuf), "%.*s", (int)sizeof(nodebuf) - 1, u.nodename);
            sys = sysbuf;
            rel = relbuf;
            ver = verbuf;
            mach = machbuf;
            host = nodebuf;
        }
#endif
        if (!host || !host[0]) {
            if (lb_ctx_env_get(ctx, "HOSTNAME", &host) != 0 || !host || !host[0])
                if (lb_ctx_env_get(ctx, "COMPUTERNAME", &host) != 0 || !host || !host[0])
                    host = "localhost";
        }
        if (!rel[0]) rel = "unknown";
        if (!ver[0]) ver = "unknown";
        line[0] = 0;
#define UNAME_PART(str)                                                    \
    do {                                                                   \
        n += (size_t)snprintf(line + n, sizeof(line) - n, "%s%s",          \
                              first ? "" : " ", (str));                    \
        first = 0;                                                         \
    } while (0)
        if (do_s) UNAME_PART(sys);
        if (do_n) UNAME_PART(host);
        if (do_r) UNAME_PART(rel);
        if (do_v) UNAME_PART(ver);
        if (do_m) UNAME_PART(mach);
        if (do_p) UNAME_PART(mach);
        if (do_i) UNAME_PART(mach);
        if (do_o) UNAME_PART(
#if defined(_WIN32)
            "Windows"
#else
            "GNU/Linux"
#endif
        );
        lb_puts_fd(ctx->fd_out, line);
        lb_puts_fd(ctx->fd_out, "\n");
    }
    return 0;
}

/* Civil date parts from Unix seconds (UTC, like the rest of lazybox). */
static void civil_from_epoch(int64_t t, int *y, int *mo, int *d, int *hh, int *mi, int *ss,
                             int *wday, int *yday) {
    int64_t days, rem, z, era, doe, yoe, doy, mp;
    int64_t dd, mm, yy;
    if (t < 0) t = 0;
    days = t / 86400;
    rem = t % 86400;
    *hh = (int)(rem / 3600);
    *mi = (int)((rem % 3600) / 60);
    *ss = (int)(rem % 60);
    *wday = (int)((days + 4) % 7); /* 1970-01-01 was a Thursday */
    z = days + 719468;
    era = (z >= 0 ? z : z - 146096) / 146097;
    doe = z - era * 146097;
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    yy = yoe + era * 400;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    dd = doy - (153 * mp + 2) / 5 + 1;
    mm = mp + (mp < 10 ? 3 : -9);
    yy += (mm <= 2);
    *y = (int)yy;
    *mo = (int)mm;
    *d = (int)dd;
    *yday = (int)doy + 1;
}

static void date_format(const char *fmt, int64_t now, char *out, size_t n) {
    int y, mo, d, hh, mi, ss, wday, yday;
    static const char *const WD[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const char *const WDL[] = {"Sunday", "Monday", "Tuesday", "Wednesday",
                                      "Thursday", "Friday", "Saturday"};
    static const char *const MO[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                     "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    static const char *const MOL[] = {"January", "February", "March", "April", "May", "June",
                                      "July", "August", "September", "October", "November",
                                      "December"};
    size_t w = 0;
    civil_from_epoch(now, &y, &mo, &d, &hh, &mi, &ss, &wday, &yday);
    for (; *fmt && w + 1 < n; fmt++) {
        char tmp[32];
        int len = 0;
        if (*fmt != '%') {
            out[w++] = *fmt;
            continue;
        }
        fmt++;
        switch (*fmt) {
        case 'a': len = snprintf(tmp, sizeof(tmp), "%s", WD[wday]); break;
        case 'A': len = snprintf(tmp, sizeof(tmp), "%s", WDL[wday]); break;
        case 'b': len = snprintf(tmp, sizeof(tmp), "%s", MO[mo - 1]); break;
        case 'B': len = snprintf(tmp, sizeof(tmp), "%s", MOL[mo - 1]); break;
        case 'c': len = snprintf(tmp, sizeof(tmp), "%s %s %2d %02d:%02d:%02d UTC %d", WD[wday],
                                 MO[mo - 1], d, hh, mi, ss, y); break;
        case 'd': len = snprintf(tmp, sizeof(tmp), "%02d", d); break;
        case 'e': len = snprintf(tmp, sizeof(tmp), "%2d", d); break;
        case 'F': len = snprintf(tmp, sizeof(tmp), "%04d-%02d-%02d", y, mo, d); break;
        case 'H': len = snprintf(tmp, sizeof(tmp), "%02d", hh); break;
        case 'j': len = snprintf(tmp, sizeof(tmp), "%03d", yday); break;
        case 'm': len = snprintf(tmp, sizeof(tmp), "%02d", mo); break;
        case 'M': len = snprintf(tmp, sizeof(tmp), "%02d", mi); break;
        case 's': len = snprintf(tmp, sizeof(tmp), "%lld", (long long)now); break;
        case 'S': len = snprintf(tmp, sizeof(tmp), "%02d", ss); break;
        case 'T': len = snprintf(tmp, sizeof(tmp), "%02d:%02d:%02d", hh, mi, ss); break;
        case 'y': len = snprintf(tmp, sizeof(tmp), "%02d", y % 100); break;
        case 'Y': len = snprintf(tmp, sizeof(tmp), "%04d", y); break;
        case 'Z': len = snprintf(tmp, sizeof(tmp), "UTC"); break;
        case '%': len = snprintf(tmp, sizeof(tmp), "%%"); break;
        case 'n': len = snprintf(tmp, sizeof(tmp), "\n"); break;
        case 't': len = snprintf(tmp, sizeof(tmp), "\t"); break;
        case 0: tmp[0] = '%'; tmp[1] = 0; len = 1; fmt--; break;
        default: len = snprintf(tmp, sizeof(tmp), "%%%c", *fmt); break;
        }
        if (len < 0) break;
        if (w + (size_t)len + 1 > n) break;
        memcpy(out + w, tmp, (size_t)len);
        w += (size_t)len;
    }
    out[w] = 0;
}

/* date [-u] [+FORMAT] — UTC only; -u is accepted for compatibility. */
int lb_applet_date(lb_ctx_t *ctx, int argc, char **argv) {
    const char *fmt = "%a %b %e %H:%M:%S UTC %Y";
    char out[512];
    int i;
    int64_t when = lb_epoch_sec();
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-u") == 0 || strcmp(argv[i], "--utc") == 0) continue;
        if (strcmp(argv[i], "-R") == 0) {
            fmt = "%a, %d %b %Y %H:%M:%S +0000";
            continue;
        }
        if (strcmp(argv[i], "-I") == 0 || strncmp(argv[i], "-I", 2) == 0) {
            fmt = "%Y-%m-%d";
            continue;
        }
        if (strcmp(argv[i], "-d") == 0 && i + 1 < argc) {
            long long epoch = lb_date_parse(argv[++i]);
            if (epoch < 0) {
                lb_puts_fd(ctx->fd_err, "date: cannot parse time\n");
                return 1;
            }
            when = (int64_t)epoch;
            continue;
        }
        if (strcmp(argv[i], "-s") == 0 && i + 1 < argc) {
            long long epoch = lb_date_parse(argv[++i]);
            if (epoch < 0 || lb_set_epoch(epoch) != 0) {
                lb_puts_fd(ctx->fd_err, "date: cannot set time\n");
                return 1;
            }
            return 0;
        }
        if (argv[i][0] == '+') {
            fmt = argv[i] + 1;
            continue;
        }
        lb_puts_fd(ctx->fd_err, "date: usage: date [-u] [-s TIME] [+FORMAT]\n");
        return 1;
    }
    date_format(fmt, when, out, sizeof(out));
    if (lb_puts_fd(ctx->fd_out, out) != 0) return 1;
    return lb_puts_fd(ctx->fd_out, "\n") == 0 ? 0 : 1;
}

int lb_applet_rmdir(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0, parents = 0, first = 1;
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "rmdir: usage: rmdir [-p] DIR...\n");
        return 1;
    }
    for (i = 1; i < argc; i++) {
        if (first && strcmp(argv[i], "-p") == 0) {
            parents = 1;
            continue;
        }
        first = 0;
        {
            char path[LB_PATH_MAX];
            if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) {
                rc = 1;
                continue;
            }
            for (;;) {
                char line[LB_PATH_MAX + 64];
                size_t n = strlen(path);
                if (lb_rmdir(path) != 0) {
                    snprintf(line, sizeof(line), "rmdir: %s: %s\n", argv[i], lb_last_error());
                    lb_puts_fd(ctx->fd_err, line);
                    rc = 1;
                    break;
                }
                if (!parents) break;
                while (n > 1 && (path[n - 1] == '/' || path[n - 1] == '\\')) path[--n] = 0;
                while (n > 0 && path[n - 1] != '/' && path[n - 1] != '\\') n--;
                while (n > 1 && (path[n - 1] == '/' || path[n - 1] == '\\')) n--;
                if (n == 0) break;
                path[n] = 0;
                /* Stop at the working directory and at top-level directories:
                 * going further would break the caller's tree (GNU walks to /). */
                {
                    char cwd[LB_PATH_MAX];
                    int slashes = 0;
                    const char *q;
                    if (lb_getcwd(cwd, sizeof(cwd)) == 0 && strcmp(cwd, path) == 0) break;
                    for (q = path; *q; q++)
                        if (*q == '/' || *q == '\\') slashes++;
                    if (slashes <= 1) break;
                }
            }
        }
    }
    return rc;
}

/* MD5 (RFC 1321), kept here like sha256sum: no dependency for one checksum. */

typedef struct {
    uint32_t h[4];
    uint64_t bits;
    unsigned char buf[64];
    size_t used;
} md5_t;

static uint32_t rol32(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }

static void md5_init(md5_t *m) {
    m->h[0] = 0x67452301;
    m->h[1] = 0xefcdab89;
    m->h[2] = 0x98badcfe;
    m->h[3] = 0x10325476;
    m->bits = 0;
    m->used = 0;
}

static void md5_block(md5_t *m, const unsigned char *p) {
    static const uint32_t k[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613,
        0xfd469501, 0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193,
        0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d,
        0x02441453, 0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed,
        0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a, 0xfffa3942, 0x8771f681, 0x6d9d6122,
        0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa,
        0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665, 0xf4292244,
        0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb,
        0xeb86d391};
    static const int s[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                              5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
                              4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                              6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
    uint32_t w[16], a = m->h[0], b = m->h[1], c = m->h[2], d = m->h[3];
    int i;
    for (i = 0; i < 16; i++)
        w[i] = (uint32_t)p[i * 4] | ((uint32_t)p[i * 4 + 1] << 8) |
               ((uint32_t)p[i * 4 + 2] << 16) | ((uint32_t)p[i * 4 + 3] << 24);
    for (i = 0; i < 64; i++) {
        uint32_t f, t;
        int g;
        if (i < 16) {
            f = (b & c) | (~b & d);
            g = i;
        } else if (i < 32) {
            f = (d & b) | (~d & c);
            g = (5 * i + 1) % 16;
        } else if (i < 48) {
            f = b ^ c ^ d;
            g = (3 * i + 5) % 16;
        } else {
            f = c ^ (b | ~d);
            g = (7 * i) % 16;
        }
        t = d;
        d = c;
        c = b;
        b = b + rol32(a + f + k[i] + w[g], s[i]);
        a = t;
    }
    m->h[0] += a;
    m->h[1] += b;
    m->h[2] += c;
    m->h[3] += d;
}

static void md5_update(md5_t *m, const unsigned char *p, size_t n) {
    m->bits += (uint64_t)n * 8u;
    while (n > 0) {
        size_t take = 64 - m->used;
        if (take > n) take = n;
        memcpy(m->buf + m->used, p, take);
        m->used += take;
        p += take;
        n -= take;
        if (m->used == 64) {
            md5_block(m, m->buf);
            m->used = 0;
        }
    }
}

static void md5_final(md5_t *m, unsigned char out[16]) {
    unsigned char pad[72];
    size_t padlen;
    uint64_t bits = m->bits;
    memset(pad, 0, sizeof(pad));
    pad[0] = 0x80;
    padlen = (m->used < 56) ? (56 - m->used) : (120 - m->used);
    md5_update(m, pad, padlen);
    {
        unsigned char len[8];
        int i;
        for (i = 0; i < 8; i++) len[i] = (unsigned char)((bits >> (8 * i)) & 0xff);
        md5_update(m, len, 8);
    }
    {
        int i, j;
        for (i = 0; i < 4; i++)
            for (j = 0; j < 4; j++) out[i * 4 + j] = (unsigned char)((m->h[i] >> (8 * j)) & 0xff);
    }
}

static int md5_fd(int fd, unsigned char out[16]) {
    md5_t m;
    unsigned char buf[8192];
    md5_init(&m);
    for (;;) {
        int r = lb_read(fd, buf, sizeof(buf));
        if (r < 0) return -1;
        if (r == 0) break;
        md5_update(&m, buf, (size_t)r);
    }
    md5_final(&m, out);
    return 0;
}

static void print_md5(lb_ctx_t *ctx, unsigned char hash[16], const char *name) {
    char hex[48];
    int i;
    for (i = 0; i < 16; i++) snprintf(hex + i * 2, 3, "%02x", hash[i]);
    lb_puts_fd(ctx->fd_out, hex);
    lb_puts_fd(ctx->fd_out, "  ");
    lb_puts_fd(ctx->fd_out, name);
    lb_puts_fd(ctx->fd_out, "\n");
}

int lb_applet_md5sum(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0;
    unsigned char hash[16];
    if (argc < 2) {
        if (md5_fd(ctx->fd_in, hash) != 0) return 1;
        print_md5(ctx, hash, "-");
        return 0;
    }
    for (i = 1; i < argc; i++) {
        char path[LB_PATH_MAX];
        int fd;
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) {
            rc = 1;
            continue;
        }
        fd = lb_open(path, LB_O_RDONLY, 0);
        if (fd < 0) {
            char line[LB_PATH_MAX + 64];
            snprintf(line, sizeof(line), "md5sum: %s: %s\n", argv[i], lb_last_error());
            lb_puts_fd(ctx->fd_err, line);
            rc = 1;
            continue;
        }
        if (md5_fd(fd, hash) != 0) rc = 1;
        else print_md5(ctx, hash, argv[i]);
        lb_close(fd);
    }
    return rc;
}
/* expr — integer/string expressions: | & comparisons + - * / % and length.
 * Missing on purpose: the ":" regex operator and pattern matching. */

typedef struct {
    char **tok;
    int n;
    int i;
    int err;
} ex_t;

static int ex_number(const char *s, long long *out) {
    char *end = NULL;
    long long v;
    if (!s || !s[0]) return 0;
    v = strtoll(s, &end, 10);
    if (!end || *end) return 0;
    *out = v;
    return 1;
}

static int ex_truth(const char *s) {
    long long v;
    if (!s || !s[0]) return 0;
    if (ex_number(s, &v)) return v != 0;
    return strcmp(s, "0") != 0;
}

static char *ex_eval(ex_t *e);

static char *ex_take(ex_t *e) {
    static const char *const EMPTY = "";
    if (e->i >= e->n) {
        e->err = 1;
        return (char *)EMPTY;
    }
    return e->tok[e->i++];
}

static char *ex_primary(ex_t *e) {
    char *t = ex_take(e);
    if (e->err) return NULL;
    if (strcmp(t, "(") == 0) {
        char *v = ex_eval(e);
        if (e->err) return v;
        if (e->i >= e->n || strcmp(e->tok[e->i], ")") != 0) {
            e->err = 1;
            return v;
        }
        e->i++;
        return v;
    }
    if (strcmp(t, "length") == 0) {
        char *v = ex_take(e);
        char *out;
        if (e->err) return NULL;
        out = malloc(32);
        if (out) snprintf(out, 32, "%d", (int)strlen(v));
        return out;
    }
    return strdup(t);
}

static char *ex_num_result(long long v) {
    char *out = malloc(32);
    if (out) snprintf(out, 32, "%lld", v);
    return out;
}

static char *ex_bool(int v) { return ex_num_result(v ? 1 : 0); }

static char *ex_mul(ex_t *e) {
    char *l = ex_primary(e);
    while (!e->err && e->i < e->n) {
        const char *op = e->tok[e->i];
        char *r;
        long long a, b, v;
        if (strcmp(op, "*") != 0 && strcmp(op, "/") != 0 && strcmp(op, "%") != 0) break;
        e->i++;
        r = ex_primary(e);
        if (e->err) {
            free(l);
            return r;
        }
        if (!ex_number(l, &a) || !ex_number(r, &b)) {
            lb_puts_fd(2, "expr: non-integer argument\n");
            free(l);
            free(r);
            e->err = 1;
            return NULL;
        }
        if ((op[0] == '/' || op[0] == '%') && b == 0) {
            lb_puts_fd(2, "expr: division by zero\n");
            free(l);
            free(r);
            e->err = 1;
            return NULL;
        }
        if (op[0] == '/' && a == LLONG_MIN && b == -1) {
            /* signed overflow is UB; wrap like two's-complement / bash $(( )) */
            v = LLONG_MIN;
        } else if (op[0] == '%' && a == LLONG_MIN && b == -1) {
            v = 0;
        } else {
            v = op[0] == '*' ? a * b : op[0] == '/' ? a / b : a % b;
        }
        free(l);
        free(r);
        l = ex_num_result(v);
    }
    return l;
}

static char *ex_add(ex_t *e) {
    char *l = ex_mul(e);
    while (!e->err && e->i < e->n) {
        const char *op = e->tok[e->i];
        char *r;
        long long a, b;
        if (strcmp(op, "+") != 0 && strcmp(op, "-") != 0) break;
        e->i++;
        r = ex_mul(e);
        if (e->err) {
            free(l);
            return r;
        }
        if (!ex_number(l, &a) || !ex_number(r, &b)) {
            lb_puts_fd(2, "expr: non-integer argument\n");
            free(l);
            free(r);
            e->err = 1;
            return NULL;
        }
        free(l);
        free(r);
        l = ex_num_result(op[0] == '+' ? a + b : a - b);
    }
    return l;
}

static char *ex_cmp(ex_t *e) {
    char *l = ex_add(e);
    if (e->err || e->i >= e->n) return l;
    {
        const char *op = e->tok[e->i];
        char *r;
        long long a, b;
        int la, lb, c;
        if (strcmp(op, "=") != 0 && strcmp(op, "==") != 0 && strcmp(op, "!=") != 0 &&
            strcmp(op, "<") != 0 && strcmp(op, "<=") != 0 && strcmp(op, ">") != 0 &&
            strcmp(op, ">=") != 0)
            return l;
        e->i++;
        r = ex_add(e);
        if (e->err) {
            free(l);
            return r;
        }
        la = ex_number(l, &a);
        lb = ex_number(r, &b);
        if (la && lb) c = a < b ? -1 : (a > b ? 1 : 0);
        else c = strcmp(l, r) < 0 ? -1 : (strcmp(l, r) > 0 ? 1 : 0);
        free(l);
        free(r);
        if (op[0] == '=' && op[1] == 0) return ex_bool(c == 0);
        if (op[0] == '=') return ex_bool(c == 0);
        if (op[0] == '!') return ex_bool(c != 0);
        if (op[0] == '<' && op[1] == '=') return ex_bool(c <= 0);
        if (op[0] == '<') return ex_bool(c < 0);
        if (op[0] == '>' && op[1] == '=') return ex_bool(c >= 0);
        return ex_bool(c > 0);
    }
}

static char *ex_and(ex_t *e) {
    char *l = ex_cmp(e);
    while (!e->err && e->i < e->n && strcmp(e->tok[e->i], "&") == 0) {
        char *r;
        e->i++;
        r = ex_cmp(e);
        if (e->err) {
            free(l);
            return r;
        }
        if (ex_truth(l)) {
            free(l);
            l = r;
        } else {
            free(r);
        }
    }
    return l;
}

static char *ex_eval(ex_t *e) {
    char *l = ex_and(e);
    while (!e->err && e->i < e->n && strcmp(e->tok[e->i], "|") == 0) {
        char *r;
        e->i++;
        r = ex_and(e);
        if (e->err) {
            free(l);
            return r;
        }
        if (ex_truth(l)) {
            free(r);
            return l;
        }
        free(l);
        l = r;
    }
    return l;
}

int lb_applet_expr(lb_ctx_t *ctx, int argc, char **argv) {
    ex_t e;
    char *v;
    int rc;
    (void)ctx;
    memset(&e, 0, sizeof(e));
    e.tok = argv + 1;
    e.n = argc - 1;
    if (e.n <= 0) {
        lb_puts_fd(ctx->fd_err, "expr: usage: expr EXPRESSION\n");
        return 2;
    }
    v = ex_eval(&e);
    if (!e.err && e.i != e.n) e.err = 1;
    if (e.err) {
        lb_puts_fd(ctx->fd_err, "expr: syntax error\n");
        free(v);
        return 2;
    }
    if (!v) return 1;
    lb_puts_fd(ctx->fd_out, v);
    lb_puts_fd(ctx->fd_out, "\n");
    rc = ex_truth(v) ? 0 : 1;
    free(v);
    return rc;
}

/* time CMD... — real seconds are measured, user/sys come from clock(). */
int lb_applet_time(lb_ctx_t *ctx, int argc, char **argv) {
    long long t0, t1;
    clock_t c0, c1;
    char line[128];
    int rc;
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "time: usage: time COMMAND [ARGS...]\n");
        return 1;
    }
    t0 = lb_now_ms();
    c0 = clock();
    rc = lb_exec_argv(ctx, argc - 1, argv + 1);
    t1 = lb_now_ms();
    c1 = clock();
    snprintf(line, sizeof(line), "real\t%.2fs\nuser\t%.2fs\nsys\t0.00s\n",
             (double)(t1 - t0) / 1000.0,
             c0 == (clock_t)-1 || c1 < c0 ? 0.0 : (double)(c1 - c0) / (double)CLOCKS_PER_SEC);
    lb_puts_fd(ctx->fd_err, line);
    return rc;
}
