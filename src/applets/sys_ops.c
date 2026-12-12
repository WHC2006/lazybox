#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

int lb_applet_env(lb_ctx_t *ctx, int argc, char **argv) {
    int i;
    int start = 1;
    int empty = 0;
    if (lb_vars_ensure(ctx) != 0) return 1;
    if (argc > 1 && strcmp(argv[1], "-i") == 0) {
        empty = 1;
        start = 2;
    }
    if (start < argc) {
        if (empty) {
            for (i = 0; i < ctx->var_n; i++) ctx->vars[i].exported = 0;
        }
        return lb_exec_argv(ctx, argc - start, argv + start);
    }
    (void)empty;
    for (i = 0; i < ctx->var_n; i++) {
        if (!ctx->vars[i].exported) continue;
        lb_puts_fd(ctx->fd_out, ctx->vars[i].name);
        lb_puts_fd(ctx->fd_out, "=");
        lb_puts_fd(ctx->fd_out, ctx->vars[i].value);
        lb_puts_fd(ctx->fd_out, "\n");
    }
    return 0;
}

static int has_slash(const char *s) {
    for (; *s; s++)
        if (*s == '/' || *s == '\\') return 1;
    return 0;
}

static int file_exists(const char *path) {
    lb_stat_t st;
    return lb_stat(path, &st) == 0 && !st.is_dir;
}

static int which_one(lb_ctx_t *ctx, const char *name, char *out, size_t n) {
    const char *path;
    const char *p;
    int use_semi = 0;
    if (lb_builtin_lookup(name) || lb_applet_lookup(name)) {
        snprintf(out, n, "%s", name);
        return 0;
    }
    if (has_slash(name)) {
        char resolved[LB_PATH_MAX];
        if (lb_path_resolve(ctx, name, resolved, sizeof(resolved)) != 0) return -1;
        if (file_exists(resolved)) {
            snprintf(out, n, "%s", resolved);
            return 0;
        }
        return -1;
    }
    if (lb_ctx_env_get(ctx, "PATH", &path) != 0) return -1;
    for (p = path; *p; p++)
        if (*p == ';') use_semi = 1;
    p = path;
    while (*p) {
        const char *end = p;
        size_t len;
        char cand[LB_PATH_MAX];
        while (*end && (use_semi ? *end != ';' : *end != ':')) end++;
        len = (size_t)(end - p);
        if (len > 0 && len + 1 + strlen(name) + 5 < sizeof(cand)) {
            memcpy(cand, p, len);
            cand[len] = '/';
            strcpy(cand + len + 1, name);
            if (file_exists(cand)) {
                snprintf(out, n, "%s", cand);
                return 0;
            }
            strcat(cand, ".exe");
            if (file_exists(cand)) {
                snprintf(out, n, "%s", cand);
                return 0;
            }
        }
        if (!*end) break;
        p = end + 1;
    }
    return -1;
}

int lb_applet_which(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0, start = 1, all = 0;
    if (argc > 1 && strcmp(argv[1], "-a") == 0) {
        all = 1;
        start = 2;
    }
    if (start >= argc) return 1;
    for (i = start; i < argc; i++) {
        char found[LB_PATH_MAX];
        if (all && lb_applet_lookup(argv[i])) {
            lb_puts_fd(ctx->fd_out, argv[i]);
            lb_puts_fd(ctx->fd_out, "\n");
        }
        if (which_one(ctx, argv[i], found, sizeof(found)) != 0) {
            rc = 1;
            continue;
        }
        lb_puts_fd(ctx->fd_out, found);
        lb_puts_fd(ctx->fd_out, "\n");
    }
    return rc;
}

int lb_applet_basename(lb_ctx_t *ctx, int argc, char **argv) {
    const char *s, *p, *base;
    size_t n;
    if (argc < 2) return 1;
    s = argv[1];
    n = strlen(s);
    while (n > 1 && (s[n - 1] == '/' || s[n - 1] == '\\')) n--;
    base = s;
    for (p = s; p < s + n; p++) {
        if (*p == '/' || *p == '\\') base = p + 1;
    }
    {
        size_t blen = (size_t)((s + n) - base);
        if (argc >= 3) {
            size_t sl = strlen(argv[2]);
            if (sl > 0 && sl < blen && memcmp(base + blen - sl, argv[2], sl) == 0) blen -= sl;
        }
        lb_write_all(ctx->fd_out, base, blen);
    }
    return lb_puts_fd(ctx->fd_out, "\n") == 0 ? 0 : 1;
}

int lb_applet_dirname(lb_ctx_t *ctx, int argc, char **argv) {
    char buf[LB_PATH_MAX];
    size_t n;
    if (argc < 2) return 1;
    snprintf(buf, sizeof(buf), "%s", argv[1]);
    n = strlen(buf);
    while (n > 1 && (buf[n - 1] == '/' || buf[n - 1] == '\\')) buf[--n] = 0;
    while (n > 0 && buf[n - 1] != '/' && buf[n - 1] != '\\') n--;
    if (n == 0) {
        lb_puts_fd(ctx->fd_out, ".\n");
        return 0;
    }
    while (n > 1 && (buf[n - 1] == '/' || buf[n - 1] == '\\')) n--;
    buf[n] = 0;
    lb_puts_fd(ctx->fd_out, buf);
    return lb_puts_fd(ctx->fd_out, "\n") == 0 ? 0 : 1;
}

/* Compact SHA-256, implemented here because Monocypher 4.0.2 has BLAKE2b and no SHA-256. */

typedef struct {
    uint32_t h[8];
    uint64_t bits;
    unsigned char buf[64];
    size_t used;
} sha256_t;

static uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static void sha256_init(sha256_t *s) {
    static const uint32_t iv[8] = {
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
        0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19
    };
    memcpy(s->h, iv, sizeof(iv));
    s->bits = 0;
    s->used = 0;
}

static void sha256_block(sha256_t *s, const unsigned char *p) {
    static const uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
    };
    uint32_t w[64], a, b, c, d, e, f, g, h;
    int i;
    for (i = 0; i < 16; i++) {
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
               ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
    }
    for (i = 16; i < 64; i++) {
        uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3];
    e = s->h[4]; f = s->h[5]; g = s->h[6]; h = s->h[7];
    for (i = 0; i < 64; i++) {
        uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + k[i] + w[i];
        uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d;
    s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}

static void sha256_update(sha256_t *s, const unsigned char *p, size_t n) {
    s->bits += (uint64_t)n * 8;
    while (n) {
        size_t room = 64 - s->used;
        size_t take = n < room ? n : room;
        memcpy(s->buf + s->used, p, take);
        s->used += take;
        p += take;
        n -= take;
        if (s->used == 64) {
            sha256_block(s, s->buf);
            s->used = 0;
        }
    }
}

static void sha256_final(sha256_t *s, unsigned char out[32]) {
    uint64_t bits = s->bits;
    int i;
    s->buf[s->used++] = 0x80;
    if (s->used > 56) {
        while (s->used < 64) s->buf[s->used++] = 0;
        sha256_block(s, s->buf);
        s->used = 0;
    }
    while (s->used < 56) s->buf[s->used++] = 0;
    for (i = 7; i >= 0; i--) s->buf[s->used++] = (unsigned char)(bits >> (i * 8));
    sha256_block(s, s->buf);
    for (i = 0; i < 8; i++) {
        out[i * 4] = (unsigned char)(s->h[i] >> 24);
        out[i * 4 + 1] = (unsigned char)(s->h[i] >> 16);
        out[i * 4 + 2] = (unsigned char)(s->h[i] >> 8);
        out[i * 4 + 3] = (unsigned char)s->h[i];
    }
}

static int hash_fd(int fd, unsigned char out[32]) {
    sha256_t s;
    unsigned char buf[4096];
    sha256_init(&s);
    for (;;) {
        int r = lb_read(fd, buf, sizeof(buf));
        if (r < 0) return -1;
        if (r == 0) break;
        sha256_update(&s, buf, (size_t)r);
    }
    sha256_final(&s, out);
    return 0;
}

static void print_hash(lb_ctx_t *ctx, unsigned char hash[32], const char *name) {
    char hex[80];
    int i;
    for (i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", hash[i]);
    lb_puts_fd(ctx->fd_out, hex);
    lb_puts_fd(ctx->fd_out, "  ");
    lb_puts_fd(ctx->fd_out, name);
    lb_puts_fd(ctx->fd_out, "\n");
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int parse_sha256_hex(const char *s, unsigned char out[32]) {
    int i;
    for (i = 0; i < 32; i++) {
        int hi = hex_nibble(s[i * 2]);
        int lo = hex_nibble(s[i * 2 + 1]);
        if (hi < 0 || lo < 0) return -1;
        out[i] = (unsigned char)((hi << 4) | lo);
    }
    return 0;
}

static int sha256sum_check_line(lb_ctx_t *ctx, const char *line, int *ok_out) {
    unsigned char expect[32], got[32];
    char path[LB_PATH_MAX];
    const char *p = line;
    const char *name;
    int fd, binary = 0;
    size_t i;
    char shown[LB_PATH_MAX + 16];
    while (*p == ' ' || *p == '\t') p++;
    if (!*p || *p == '#') {
        *ok_out = 1;
        return 0;
    }
    if (parse_sha256_hex(p, expect) != 0) return -1;
    p += 64;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '*') {
        binary = 1;
        p++;
    } else if (*p == ' ') {
        p++;
    }
    (void)binary;
    name = p;
    while (*p && *p != '\n' && *p != '\r') p++;
    if (p == name) return -1;
    {
        size_t n = (size_t)(p - name);
        if (n >= sizeof(path)) n = sizeof(path) - 1;
        memcpy(path, name, n);
        path[n] = 0;
        /* trim trailing spaces */
        while (n > 0 && (path[n - 1] == ' ' || path[n - 1] == '\t')) path[--n] = 0;
    }
    if (strcmp(path, "-") == 0) fd = ctx->fd_in;
    else {
        char resolved[LB_PATH_MAX];
        if (lb_path_resolve(ctx, path, resolved, sizeof(resolved)) != 0) return -1;
        fd = lb_open(resolved, LB_O_RDONLY, 0);
        if (fd < 0) return -1;
    }
    if (hash_fd(fd, got) != 0) {
        if (strcmp(path, "-") != 0) lb_close(fd);
        return -1;
    }
    if (strcmp(path, "-") != 0) lb_close(fd);
    *ok_out = 1;
    for (i = 0; i < 32; i++) {
        if (got[i] != expect[i]) {
            *ok_out = 0;
            break;
        }
    }
    snprintf(shown, sizeof(shown), "%s: %s\n", path, *ok_out ? "OK" : "FAILED");
    lb_puts_fd(ctx->fd_out, shown);
    return 0;
}

int lb_applet_sha256sum(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0, check = 0;
    unsigned char hash[32];
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-c") == 0 || strcmp(argv[i], "--check") == 0) check = 1;
        else break;
    }
    if (check) {
        int any = 0;
        if (i >= argc) {
            /* check lines from stdin */
            char line[LB_PATH_MAX + 96];
            size_t n = 0;
            for (;;) {
                char ch;
                int r = lb_read(ctx->fd_in, &ch, 1);
                if (r <= 0) break;
                if (ch == '\n') {
                    int ok = 0;
                    line[n] = 0;
                    any = 1;
                    if (sha256sum_check_line(ctx, line, &ok) != 0 || !ok) rc = 1;
                    n = 0;
                } else if (n + 1 < sizeof(line)) {
                    line[n++] = ch;
                }
            }
            if (n) {
                int ok = 0;
                line[n] = 0;
                any = 1;
                if (sha256sum_check_line(ctx, line, &ok) != 0 || !ok) rc = 1;
            }
            return any ? rc : 1;
        }
        for (; i < argc; i++) {
            char path[LB_PATH_MAX];
            char *text = NULL;
            size_t tn = 0;
            int fd;
            char line[LB_PATH_MAX + 96];
            size_t n = 0, off;
            if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) {
                rc = 1;
                continue;
            }
            fd = lb_open(path, LB_O_RDONLY, 0);
            if (fd < 0) {
                lb_puts_fd(ctx->fd_err, "sha256sum: cannot open\n");
                rc = 1;
                continue;
            }
            /* read whole checklist */
            for (;;) {
                char buf[4096];
                int r = lb_read(fd, buf, sizeof(buf));
                char *nd;
                if (r < 0) {
                    rc = 1;
                    break;
                }
                if (r == 0) break;
                nd = realloc(text, tn + (size_t)r + 1);
                if (!nd) {
                    free(text);
                    text = NULL;
                    rc = 1;
                    break;
                }
                text = nd;
                memcpy(text + tn, buf, (size_t)r);
                tn += (size_t)r;
                text[tn] = 0;
            }
            lb_close(fd);
            if (!text) {
                rc = 1;
                continue;
            }
            off = 0;
            while (off <= tn) {
                int ok = 0;
                if (off == tn || text[off] == '\n') {
                    line[n] = 0;
                    if (n) {
                        any = 1;
                        if (sha256sum_check_line(ctx, line, &ok) != 0 || !ok) rc = 1;
                    }
                    n = 0;
                    if (off == tn) break;
                    off++;
                    continue;
                }
                if (text[off] != '\r' && n + 1 < sizeof(line)) line[n++] = text[off];
                off++;
            }
            free(text);
        }
        return any ? rc : 1;
    }
    if (argc < 2) {
        if (hash_fd(ctx->fd_in, hash) != 0) return 1;
        print_hash(ctx, hash, "-");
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
            lb_puts_fd(ctx->fd_err, "sha256sum: cannot open\n");
            rc = 1;
            continue;
        }
        if (hash_fd(fd, hash) != 0) rc = 1;
        else print_hash(ctx, hash, argv[i]);
        lb_close(fd);
    }
    return rc;
}

/* sleep SECONDS... — fractional values add up, like coreutils. */
int lb_applet_sleep(lb_ctx_t *ctx, int argc, char **argv) {
    double total = 0.0;
    int i;
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "sleep: usage: sleep seconds...\n");
        return 1;
    }
    for (i = 1; i < argc; i++) {
        char *end = NULL;
        double v = strtod(argv[i], &end);
        if (end == argv[i] || (end && *end)) {
            lb_puts_fd(ctx->fd_err, "sleep: not a number: ");
            lb_puts_fd(ctx->fd_err, argv[i]);
            lb_puts_fd(ctx->fd_err, "\n");
            return 1;
        }
        if (v > 0.0) total += v;
    }
    if (total > 0.0) lb_sleep_ms((unsigned)(total * 1000.0));
    return 0;
}
