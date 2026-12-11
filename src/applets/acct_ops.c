#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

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

void lb_pw_hash(const char *pw, char *out, size_t n) {
    sha256_t s;
    unsigned char dig[32];
    static const char hex[] = "0123456789abcdef";
    size_t i;
    sha256_init(&s);
    sha256_update(&s, (const unsigned char *)(pw ? pw : ""), pw ? strlen(pw) : 0);
    sha256_final(&s, dig);
    if (n < 5) {
        if (n) out[0] = 0;
        return;
    }
    memcpy(out, "$lb$", 4);
    for (i = 0; i < 32 && 4 + i * 2 + 2 < n; i++) {
        out[4 + i * 2] = hex[dig[i] >> 4];
        out[5 + i * 2] = hex[dig[i] & 15];
    }
    out[4 + 64 < n ? 68 : n - 1] = 0;
}

static int resolve_rel(lb_ctx_t *ctx, const char *rel, char *out, size_t n) {
    return lb_path_resolve(ctx, rel, out, n);
}

static void ensure_dir(lb_ctx_t *ctx, const char *rel) {
    char path[LB_PATH_MAX];
    if (resolve_rel(ctx, rel, path, sizeof(path)) == 0) lb_mkdir(path);
}

static char *read_file(lb_ctx_t *ctx, const char *rel, size_t *outn) {
    char path[LB_PATH_MAX];
    int fd;
    size_t cap = 1024, n = 0;
    char *buf;
    if (resolve_rel(ctx, rel, path, sizeof(path)) != 0) return NULL;
    fd = lb_open(path, LB_O_RDONLY, 0);
    if (fd < 0) return NULL;
    buf = malloc(cap);
    if (!buf) {
        lb_close(fd);
        return NULL;
    }
    for (;;) {
        int r;
        if (n + 512 + 1 > cap) {
            char *nb;
            if (lb_size_grow(cap, n + 512 + 1, &cap) != 0) {
                free(buf);
                lb_close(fd);
                return NULL;
            }
            nb = realloc(buf, cap);
            if (!nb) {
                free(buf);
                lb_close(fd);
                return NULL;
            }
            buf = nb;
        }
        r = lb_read(fd, buf + n, 512);
        if (r < 0) {
            free(buf);
            lb_close(fd);
            return NULL;
        }
        if (r == 0) break;
        n += (size_t)r;
    }
    lb_close(fd);
    buf[n] = 0;
    if (outn) *outn = n;
    return buf;
}

static int write_file(lb_ctx_t *ctx, const char *rel, const char *data, size_t n) {
    char path[LB_PATH_MAX];
    int fd, rc;
    if (resolve_rel(ctx, rel, path, sizeof(path)) != 0) return -1;
    fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0644);
    if (fd < 0) return -1;
    rc = lb_write_all(fd, data, n);
    lb_close(fd);
    return rc;
}

static int append_file(lb_ctx_t *ctx, const char *rel, const char *data) {
    char path[LB_PATH_MAX];
    int fd, rc;
    if (resolve_rel(ctx, rel, path, sizeof(path)) != 0) return -1;
    fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_APPEND, 0644);
    if (fd < 0) return -1;
    rc = lb_write_all(fd, data, strlen(data));
    lb_close(fd);
    return rc;
}

static int read_line(int fd, char *buf, size_t n) {
    size_t i = 0;
    if (n == 0) return -1;
    for (;;) {
        char c;
        int r = lb_read(fd, &c, 1);
        if (r < 0) return -1;
        if (r == 0) {
            buf[i] = 0;
            return i ? (int)i : -1;
        }
        if (c == '\n') break;
        if (c == '\r') continue;
        if (i + 1 < n) buf[i++] = c;
    }
    buf[i] = 0;
    return (int)i;
}

static int field_name_eq(const char *line, const char *name) {
    size_t n = strlen(name);
    return strncmp(line, name, n) == 0 && line[n] == ':';
}

static int next_id(const char *text, int field_index, int start) {
    int max = start - 1;
    const char *p = text ? text : "";
    while (*p) {
        const char *line = p;
        const char *nl = strchr(p, '\n');
        int col = 0;
        const char *q = line;
        while (*q && (!nl || q < nl)) {
            if (*q == ':') {
                col++;
                if (col == field_index) {
                    int v = atoi(q + 1);
                    if (v > max) max = v;
                    break;
                }
            }
            q++;
        }
        if (!nl) break;
        p = nl + 1;
    }
    return max + 1;
}

static int lookup_gid(lb_ctx_t *ctx, const char *group) {
    char *text;
    char *line;
    if (!group) return -1;
    if (group[0] >= '0' && group[0] <= '9') return atoi(group);
    text = read_file(ctx, "etc/group", NULL);
    if (!text) return -1;
    line = text;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        if (field_name_eq(line, group)) {
            char *c1 = strchr(line, ':');
            char *c2 = c1 ? strchr(c1 + 1, ':') : NULL;
            int gid = c2 ? atoi(c2 + 1) : -1;
            free(text);
            return gid;
        }
        line = nl ? nl + 1 : NULL;
    }
    free(text);
    return -1;
}

static int shadow_hash(lb_ctx_t *ctx, const char *user, char *out, size_t n) {
    char *text = read_file(ctx, "etc/shadow", NULL);
    char *line;
    if (!text) {
        if (n) out[0] = 0;
        return -1;
    }
    line = text;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        if (field_name_eq(line, user)) {
            char *c1 = strchr(line, ':');
            char *c2;
            size_t len;
            if (!c1) break;
            c2 = strchr(c1 + 1, ':');
            len = c2 ? (size_t)(c2 - c1 - 1) : strlen(c1 + 1);
            if (len >= n) len = n - 1;
            memcpy(out, c1 + 1, len);
            out[len] = 0;
            free(text);
            return 0;
        }
        line = nl ? nl + 1 : NULL;
    }
    free(text);
    if (n) out[0] = 0;
    return -1;
}

int lb_pw_empty(lb_ctx_t *ctx, const char *user) {
    char hash[128];
    if (shadow_hash(ctx, user, hash, sizeof(hash)) != 0) return 1;
    return hash[0] == 0 || strcmp(hash, "!") == 0 || strcmp(hash, "*") == 0 || strcmp(hash, "x") == 0;
}

int lb_pw_check(lb_ctx_t *ctx, const char *user, const char *pw) {
    char hash[128];
    char got[128];
    if (lb_pw_empty(ctx, user)) return 0;
    if (shadow_hash(ctx, user, hash, sizeof(hash)) != 0) return -1;
    lb_pw_hash(pw, got, sizeof(got));
    return strcmp(hash, got) == 0 ? 0 : -1;
}

static int user_ids(lb_ctx_t *ctx, const char *user, int *uid, int *gid) {
    char *text = read_file(ctx, "etc/passwd", NULL);
    char *line;
    if (!text) return -1;
    line = text;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        if (field_name_eq(line, user)) {
            char *c1 = strchr(line, ':');
            char *c2 = c1 ? strchr(c1 + 1, ':') : NULL;
            char *c3 = c2 ? strchr(c2 + 1, ':') : NULL;
            if (uid && c2) *uid = atoi(c2 + 1);
            if (gid && c3) *gid = atoi(c3 + 1);
            free(text);
            return 0;
        }
        line = nl ? nl + 1 : NULL;
    }
    free(text);
    return -1;
}

static void apply_ids(lb_ctx_t *ctx, const char *user) {
    int uid = -1, gid = -1;
    if (user_ids(ctx, user, &uid, &gid) != 0) return;
    if (gid >= 0) lb_setgid(gid);
    if (uid >= 0) lb_setuid(uid);
}

static int set_shadow(lb_ctx_t *ctx, const char *user, const char *hash) {
    char *text = read_file(ctx, "etc/shadow", NULL);
    char *out;
    size_t cap, used = 0;
    char *line;
    int found = 0;
    if (!text) return -1;
    cap = strlen(text) + strlen(hash) + 64;
    out = malloc(cap);
    if (!out) {
        free(text);
        return -1;
    }
    out[0] = 0;
    line = text;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        char row[512];
        if (nl) *nl = 0;
        if (field_name_eq(line, user)) {
            snprintf(row, sizeof(row), "%s:%s:0:0:99999:7:::\n", user, hash);
            found = 1;
        } else {
            snprintf(row, sizeof(row), "%s\n", line);
        }
        if (used + strlen(row) + 1 > cap) {
            char *nb;
            cap = used + strlen(row) + 64;
            nb = realloc(out, cap);
            if (!nb) {
                free(out);
                free(text);
                return -1;
            }
            out = nb;
        }
        memcpy(out + used, row, strlen(row));
        used += strlen(row);
        out[used] = 0;
        line = nl ? nl + 1 : NULL;
    }
    free(text);
    if (!found) {
        free(out);
        return -1;
    }
    {
        int rc = write_file(ctx, "etc/shadow", out, used);
        free(out);
        return rc;
    }
}

static int remove_named(lb_ctx_t *ctx, const char *rel, const char *name) {
    char *text = read_file(ctx, rel, NULL);
    char *out;
    size_t used = 0;
    char *line;
    if (!text) return -1;
    out = malloc(strlen(text) + 1);
    if (!out) {
        free(text);
        return -1;
    }
    out[0] = 0;
    line = text;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        if (!(field_name_eq(line, name) || strcmp(line, name) == 0)) {
            size_t len = strlen(line);
            memcpy(out + used, line, len);
            used += len;
            out[used++] = '\n';
            out[used] = 0;
        }
        line = nl ? nl + 1 : NULL;
    }
    free(text);
    {
        int rc = write_file(ctx, rel, out, used);
        free(out);
        return rc;
    }
}

int lb_applet_addgroup(lb_ctx_t *ctx, int argc, char **argv) {
    const char *name = NULL;
    char *text;
    char line[256];
    int gid;
    int i;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        name = argv[i];
    }
    if (!name) return 1;
    ensure_dir(ctx, "etc");
    text = read_file(ctx, "etc/group", NULL);
    gid = next_id(text, 2, 1000);
    free(text);
    snprintf(line, sizeof(line), "%s:x:%d:\n", name, gid);
    return append_file(ctx, "etc/group", line) == 0 ? 0 : 1;
}

int lb_applet_adduser(lb_ctx_t *ctx, int argc, char **argv) {
    const char *name = NULL;
    const char *home = NULL;
    const char *group = NULL;
    char homebuf[LB_PATH_MAX];
    char line[LB_PATH_MAX + 256];
    char *text;
    int uid, gid;
    int i;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 && i + 1 < argc) home = argv[++i];
        else if (strcmp(argv[i], "-g") == 0 && i + 1 < argc) group = argv[++i];
        else if (strcmp(argv[i], "-D") == 0) continue;
        else if (argv[i][0] == '-') continue;
        else name = argv[i];
    }
    if (!name) return 1;
    ensure_dir(ctx, "etc");
    ensure_dir(ctx, "home");
    text = read_file(ctx, "etc/passwd", NULL);
    uid = next_id(text, 2, 1000);
    free(text);
    gid = uid;
    if (group) {
        int g = lookup_gid(ctx, group);
        if (g >= 0) gid = g;
    }
    if (home) snprintf(homebuf, sizeof(homebuf), "%s", home);
    else snprintf(homebuf, sizeof(homebuf), "home/%s", name);
    {
        char path[LB_PATH_MAX];
        if (resolve_rel(ctx, homebuf, path, sizeof(path)) == 0) lb_mkdir(path);
    }
    snprintf(line, sizeof(line), "%s:x:%d:%d:%s:%s:/bin/sh\n", name, uid, gid, name, homebuf);
    if (append_file(ctx, "etc/passwd", line) != 0) return 1;
    snprintf(line, sizeof(line), "%s::0:0:99999:7:::\n", name);
    if (append_file(ctx, "etc/shadow", line) != 0) return 1;
    return 0;
}

int lb_applet_deluser(lb_ctx_t *ctx, int argc, char **argv) {
    const char *name = NULL;
    int i;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        name = argv[i];
    }
    if (!name) return 1;
    if (remove_named(ctx, "etc/passwd", name) != 0) return 1;
    remove_named(ctx, "etc/shadow", name);
    return 0;
}

int lb_applet_delgroup(lb_ctx_t *ctx, int argc, char **argv) {
    const char *name = NULL;
    int i;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        name = argv[i];
    }
    if (!name) return 1;
    return remove_named(ctx, "etc/group", name) == 0 ? 0 : 1;
}

int lb_applet_passwd(lb_ctx_t *ctx, int argc, char **argv) {
    const char *name = NULL;
    char pw[256];
    char hash[128];
    int i;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        name = argv[i];
    }
    if (!name) return 1;
    if (read_line(ctx->fd_in, pw, sizeof(pw)) < 0) return 1;
    lb_pw_hash(pw, hash, sizeof(hash));
    return set_shadow(ctx, name, hash) == 0 ? 0 : 1;
}

int lb_applet_chpasswd(lb_ctx_t *ctx, int argc, char **argv) {
    char line[512];
    int rc = 0;
    (void)argc;
    (void)argv;
    while (read_line(ctx->fd_in, line, sizeof(line)) >= 0) {
        char *colon = strchr(line, ':');
        char hash[128];
        if (!colon) {
            rc = 1;
            continue;
        }
        *colon = 0;
        lb_pw_hash(colon + 1, hash, sizeof(hash));
        if (set_shadow(ctx, line, hash) != 0) rc = 1;
    }
    return rc;
}

static int print_hash(lb_ctx_t *ctx, int argc, char **argv) {
    const char *pw = NULL;
    char hash[128];
    int i;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-m") == 0 && i + 1 < argc) {
            i++;
            continue;
        }
        if (argv[i][0] == '-') continue;
        pw = argv[i];
    }
    if (!pw) return 1;
    lb_pw_hash(pw, hash, sizeof(hash));
    lb_puts_fd(ctx->fd_out, hash);
    lb_puts_fd(ctx->fd_out, "\n");
    return 0;
}

int lb_applet_cryptpw(lb_ctx_t *ctx, int argc, char **argv) {
    return print_hash(ctx, argc, argv);
}

int lb_applet_mkpasswd(lb_ctx_t *ctx, int argc, char **argv) {
    return print_hash(ctx, argc, argv);
}

static int run_dash_c(lb_ctx_t *ctx, int argc, char **argv, int start) {
    int i;
    for (i = start; i < argc; i++) {
        if (strcmp(argv[i], "-c") == 0 && i + 1 < argc) return lb_sh_exec_script(ctx, argv[i + 1]);
    }
    return 0;
}

int lb_applet_su(lb_ctx_t *ctx, int argc, char **argv) {
    const char *user = "root";
    int i;
    char pw[256];
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-c") == 0) break;
        if (argv[i][0] == '-') continue;
        user = argv[i];
        break;
    }
    if (!lb_pw_empty(ctx, user)) {
        if (read_line(ctx->fd_in, pw, sizeof(pw)) < 0) return 1;
        if (lb_pw_check(ctx, user, pw) != 0) {
            lb_puts_fd(ctx->fd_err, "su: authentication failed\n");
            return 1;
        }
    }
    apply_ids(ctx, user);
    return run_dash_c(ctx, argc, argv, 1);
}

int lb_applet_sulogin(lb_ctx_t *ctx, int argc, char **argv) {
    char pw[256];
    if (!lb_pw_empty(ctx, "root")) {
        if (read_line(ctx->fd_in, pw, sizeof(pw)) < 0) return 1;
        if (lb_pw_check(ctx, "root", pw) != 0) return 1;
    }
    apply_ids(ctx, "root");
    return run_dash_c(ctx, argc, argv, 1);
}

int lb_applet_vlock(lb_ctx_t *ctx, int argc, char **argv) {
    char a[256], b[256];
    (void)argc;
    (void)argv;
    if (read_line(ctx->fd_in, a, sizeof(a)) < 0) return 1;
    if (read_line(ctx->fd_in, b, sizeof(b)) < 0) return 1;
    return strcmp(a, b) == 0 ? 0 : 1;
}

int lb_applet_nologin(lb_ctx_t *ctx, int argc, char **argv) {
    (void)argc;
    (void)argv;
    lb_puts_fd(ctx->fd_out, "This account is not available.\n");
    return 1;
}

int lb_applet_add_shell(lb_ctx_t *ctx, int argc, char **argv) {
    char line[LB_PATH_MAX];
    if (argc < 2) return 1;
    ensure_dir(ctx, "etc");
    snprintf(line, sizeof(line), "%s\n", argv[1]);
    return append_file(ctx, "etc/shells", line) == 0 ? 0 : 1;
}

int lb_applet_remove_shell(lb_ctx_t *ctx, int argc, char **argv) {
    if (argc < 2) return 1;
    return remove_named(ctx, "etc/shells", argv[1]) == 0 ? 0 : 1;
}
