#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <strings.h>
#include <ctype.h>

static char *slurp_fd_a(int fd, size_t *outn) {
    size_t cap = 4096, n = 0;
    char *buf = malloc(cap);
    if (!buf) return NULL;
    for (;;) {
        int r;
        if (n + 4096 + 1 > cap) {
            size_t nc;
            char *nb;
            if (lb_size_grow(cap, n + 4096 + 1, &nc) != 0) { free(buf); return NULL; }
            nb = realloc(buf, nc);
            if (!nb) { free(buf); return NULL; }
            buf = nb;
            cap = nc;
        }
        r = lb_read(fd, buf + n, 4096);
        if (r < 0) { free(buf); return NULL; }
        if (r == 0) break;
        n += (size_t)r;
    }
    buf[n] = 0;
    if (outn) *outn = n;
    return buf;
}

static char *slurp_path_a(lb_ctx_t *ctx, const char *name, size_t *outn) {
    char path[LB_PATH_MAX];
    int fd;
    char *data;
    if (!name || strcmp(name, "-") == 0) return slurp_fd_a(ctx->fd_in, outn);
    if (lb_path_resolve(ctx, name, path, sizeof(path)) != 0) return NULL;
    fd = lb_open(path, LB_O_RDONLY, 0);
    if (fd < 0) return NULL;
    data = slurp_fd_a(fd, outn);
    lb_close(fd);
    return data;
}

static int write_path_a(lb_ctx_t *ctx, const char *name, const void *data, size_t n) {
    char path[LB_PATH_MAX];
    int fd, rc;
    if (lb_path_resolve(ctx, name, path, sizeof(path)) != 0) return -1;
    fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0666);
    if (fd < 0) return -1;
    rc = lb_write_all(fd, data, n);
    lb_close(fd);
    return rc;
}

static uint32_t crc32_bytes(const unsigned char *p, size_t n) {
    uint32_t c = 0xffffffffu;
    size_t i;
    int b;
    for (i = 0; i < n; i++) {
        c ^= p[i];
        for (b = 0; b < 8; b++) c = (c >> 1) ^ (0xedb88320u & (uint32_t)-(int)(c & 1));
    }
    return c ^ 0xffffffffu;
}

static int hash_inputs(lb_ctx_t *ctx, int argc, char **argv, int start,
                       void (*hashfn)(const unsigned char *, size_t, unsigned char *, int),
                       int digest_len, const char *label) {
    int i, files = 0, rc = 0, check = 0;
    for (i = start; i < argc; i++) {
        if (strcmp(argv[i], "-c") == 0) check = 1;
        else files++;
    }
    if (check) {
        const char *list = NULL;
        char *text;
        char *line;
        int bad = 0;
        for (i = start; i < argc; i++) if (argv[i][0] != '-') list = argv[i];
        text = slurp_path_a(ctx, list, NULL);
        if (!text) return 1;
        line = text;
        while (*line) {
            char *nl = strchr(line, '\n');
            char hex[160];
            char *name;
            unsigned char dig[64];
            char got[160];
            size_t n = 0, k;
            char *data;
            if (nl) *nl = 0;
            name = strchr(line, ' ');
            if (name) {
                while (*name == ' ' || *name == '*') name++;
                data = slurp_path_a(ctx, name, &n);
                if (!data) bad = 1;
                else {
                    hashfn((unsigned char *)data, n, dig, digest_len);
                    for (k = 0; k < (size_t)digest_len; k++) snprintf(got + k * 2, 3, "%02x", dig[k]);
                    got[digest_len * 2] = 0;
                    snprintf(hex, sizeof(hex), "%.*s", digest_len * 2, line);
                    if (strcmp(hex, got) != 0) bad = 1;
                    lb_puts_fd(ctx->fd_out, name);
                    lb_puts_fd(ctx->fd_out, strcmp(hex, got) == 0 ? ": OK\n" : ": FAILED\n");
                    free(data);
                }
            }
            if (!nl) break;
            line = nl + 1;
        }
        free(text);
        return bad;
    }
    if (!files) {
        size_t n = 0, k;
        char *data = slurp_fd_a(ctx->fd_in, &n);
        unsigned char dig[64];
        char line[180];
        if (!data) return 1;
        hashfn((unsigned char *)data, n, dig, digest_len);
        for (k = 0; k < (size_t)digest_len; k++) snprintf(line + k * 2, 3, "%02x", dig[k]);
        snprintf(line + digest_len * 2, sizeof(line) - (size_t)digest_len * 2, "  -\n");
        lb_puts_fd(ctx->fd_out, line);
        free(data);
        (void)label;
        return 0;
    }
    for (i = start; i < argc; i++) {
        size_t n = 0, k;
        char *data;
        unsigned char dig[64];
        char line[LB_PATH_MAX + 160];
        if (argv[i][0] == '-' && argv[i][1]) continue;
        data = slurp_path_a(ctx, argv[i], &n);
        if (!data) { rc = 1; continue; }
        hashfn((unsigned char *)data, n, dig, digest_len);
        for (k = 0; k < (size_t)digest_len; k++) snprintf(line + k * 2, 3, "%02x", dig[k]);
        snprintf(line + digest_len * 2, sizeof(line) - (size_t)digest_len * 2, "  %s\n", argv[i]);
        lb_puts_fd(ctx->fd_out, line);
        free(data);
    }
    return rc;
}

int lb_applet_crc32(lb_ctx_t *ctx, int argc, char **argv) {
    int i, files = 0, rc = 0;
    for (i = 1; i < argc; i++) if (argv[i][0] != '-') files++;
    if (!files) {
        size_t n = 0;
        char *data = slurp_fd_a(ctx->fd_in, &n);
        char line[32];
        if (!data) return 1;
        snprintf(line, sizeof(line), "%08x %zu\n", crc32_bytes((unsigned char *)data, n), n);
        lb_puts_fd(ctx->fd_out, line);
        free(data);
        return 0;
    }
    for (i = 1; i < argc; i++) {
        size_t n = 0;
        char *data;
        char line[LB_PATH_MAX + 32];
        if (argv[i][0] == '-') continue;
        data = slurp_path_a(ctx, argv[i], &n);
        if (!data) { rc = 1; continue; }
        snprintf(line, sizeof(line), "%08x %zu %s\n", crc32_bytes((unsigned char *)data, n), n, argv[i]);
        lb_puts_fd(ctx->fd_out, line);
        free(data);
    }
    return rc;
}

/* SHA-512 core used for SHA-384. */
static uint64_t rotr64(uint64_t x, int n) { return (x >> n) | (x << (64 - n)); }

static void sha512_raw(const unsigned char *msg, size_t n, uint64_t h[8]) {
    static const uint64_t K[80] = {
        0x428a2f98d728ae22ULL,0x7137449123ef65cdULL,0xb5c0fbcfec4d3b2fULL,0xe9b5dba58189dbbcULL,
        0x3956c25bf348b538ULL,0x59f111f1b605d019ULL,0x923f82a4af194f9bULL,0xab1c5ed5da6d8118ULL,
        0xd807aa98a3030242ULL,0x12835b0145706fbeULL,0x243185be4ee4b28cULL,0x550c7dc3d5ffb4e2ULL,
        0x72be5d74f27b896fULL,0x80deb1fe3b1696b1ULL,0x9bdc06a725c71235ULL,0xc19bf174cf692694ULL,
        0xe49b69c19ef14ad2ULL,0xefbe4786384f25e3ULL,0x0fc19dc68b8cd5b5ULL,0x240ca1cc77ac9c65ULL,
        0x2de92c6f592b0275ULL,0x4a7484aa6ea6e483ULL,0x5cb0a9dcbd41fbd4ULL,0x76f988da831153b5ULL,
        0x983e5152ee66dfabULL,0xa831c66d2db43210ULL,0xb00327c898fb213fULL,0xbf597fc7beef0ee4ULL,
        0xc6e00bf33da88fc2ULL,0xd5a79147930aa725ULL,0x06ca6351e003826fULL,0x142929670a0e6e70ULL,
        0x27b70a8546d22ffcULL,0x2e1b21385c26c926ULL,0x4d2c6dfc5ac42aedULL,0x53380d139d95b3dfULL,
        0x650a73548baf63deULL,0x766a0abb3c77b2a8ULL,0x81c2c92e47edaee6ULL,0x92722c851482353bULL,
        0xa2bfe8a14cf10364ULL,0xa81a664bbc423001ULL,0xc24b8b70d0f89791ULL,0xc76c51a30654be30ULL,
        0xd192e819d6ef5218ULL,0xd69906245565a910ULL,0xf40e35855771202aULL,0x106aa07032bbd1b8ULL,
        0x19a4c116b8d2d0c8ULL,0x1e376c085141ab53ULL,0x2748774cdf8eeb99ULL,0x34b0bcb5e19b48a8ULL,
        0x391c0cb3c5c95a63ULL,0x4ed8aa4ae3418acbULL,0x5b9cca4f7763e373ULL,0x682e6ff3d6b2b8a3ULL,
        0x748f82ee5defb2fcULL,0x78a5636f43172f60ULL,0x84c87814a1f0ab72ULL,0x8cc702081a6439ecULL,
        0x90befffa23631e28ULL,0xa4506cebde82bde9ULL,0xbef9a3f7b2c67915ULL,0xc67178f2e372532bULL,
        0xca273eceea26619cULL,0xd186b8c721c0c207ULL,0xeada7dd6cde0eb1eULL,0xf57d4f7fee6ed178ULL,
        0x06f067aa72176fbaULL,0x0a637dc5a2c898a6ULL,0x113f9804bef90daeULL,0x1b710b35131c471bULL,
        0x28db77f523047d84ULL,0x32caab7b40c72493ULL,0x3c9ebe0a15c9bebcULL,0x431d67c49c100d4cULL,
        0x4cc5d4becb3e42b6ULL,0x597f299cfc657e2aULL,0x5fcb6fab3ad6faecULL,0x6c44198c4a475817ULL
    };
    unsigned char block[128];
    size_t off = 0;
    uint64_t bitlen = (uint64_t)n * 8;
    int last = 0;
    while (!last) {
        size_t take = n - off;
        size_t i;
        uint64_t w[80], a, b, c, d, e, f, g, hh;
        if (take >= 128) take = 128;
        else last = 1;
        memset(block, 0, sizeof(block));
        if (take) memcpy(block, msg + off, take);
        off += take;
        if (last && take < 128) {
            block[take] = 0x80;
            if (take >= 112) {
                /* process this block, then a zero block with length */
                for (i = 0; i < 16; i++) {
                    w[i] = ((uint64_t)block[i * 8] << 56) | ((uint64_t)block[i * 8 + 1] << 48) |
                           ((uint64_t)block[i * 8 + 2] << 40) | ((uint64_t)block[i * 8 + 3] << 32) |
                           ((uint64_t)block[i * 8 + 4] << 24) | ((uint64_t)block[i * 8 + 5] << 16) |
                           ((uint64_t)block[i * 8 + 6] << 8) | block[i * 8 + 7];
                }
                for (i = 16; i < 80; i++) {
                    uint64_t s0 = rotr64(w[i - 15], 1) ^ rotr64(w[i - 15], 8) ^ (w[i - 15] >> 7);
                    uint64_t s1 = rotr64(w[i - 2], 19) ^ rotr64(w[i - 2], 61) ^ (w[i - 2] >> 6);
                    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
                }
                a = h[0]; b = h[1]; c = h[2]; d = h[3]; e = h[4]; f = h[5]; g = h[6]; hh = h[7];
                for (i = 0; i < 80; i++) {
                    uint64_t S1 = rotr64(e, 14) ^ rotr64(e, 18) ^ rotr64(e, 41);
                    uint64_t ch = (e & f) ^ ((~e) & g);
                    uint64_t t1 = hh + S1 + ch + K[i] + w[i];
                    uint64_t S0 = rotr64(a, 28) ^ rotr64(a, 34) ^ rotr64(a, 39);
                    uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
                    uint64_t t2 = S0 + maj;
                    hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
                }
                h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
                memset(block, 0, sizeof(block));
            }
            block[120] = (unsigned char)(bitlen >> 56);
            block[121] = (unsigned char)(bitlen >> 48);
            block[122] = (unsigned char)(bitlen >> 40);
            block[123] = (unsigned char)(bitlen >> 32);
            block[124] = (unsigned char)(bitlen >> 24);
            block[125] = (unsigned char)(bitlen >> 16);
            block[126] = (unsigned char)(bitlen >> 8);
            block[127] = (unsigned char)bitlen;
        } else if (!last) {
            /* full block */
        } else {
            block[120] = (unsigned char)(bitlen >> 56);
            block[121] = (unsigned char)(bitlen >> 48);
            block[122] = (unsigned char)(bitlen >> 40);
            block[123] = (unsigned char)(bitlen >> 32);
            block[124] = (unsigned char)(bitlen >> 24);
            block[125] = (unsigned char)(bitlen >> 16);
            block[126] = (unsigned char)(bitlen >> 8);
            block[127] = (unsigned char)bitlen;
        }
        for (i = 0; i < 16; i++) {
            w[i] = ((uint64_t)block[i * 8] << 56) | ((uint64_t)block[i * 8 + 1] << 48) |
                   ((uint64_t)block[i * 8 + 2] << 40) | ((uint64_t)block[i * 8 + 3] << 32) |
                   ((uint64_t)block[i * 8 + 4] << 24) | ((uint64_t)block[i * 8 + 5] << 16) |
                   ((uint64_t)block[i * 8 + 6] << 8) | block[i * 8 + 7];
        }
        for (i = 16; i < 80; i++) {
            uint64_t s0 = rotr64(w[i - 15], 1) ^ rotr64(w[i - 15], 8) ^ (w[i - 15] >> 7);
            uint64_t s1 = rotr64(w[i - 2], 19) ^ rotr64(w[i - 2], 61) ^ (w[i - 2] >> 6);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        a = h[0]; b = h[1]; c = h[2]; d = h[3]; e = h[4]; f = h[5]; g = h[6]; hh = h[7];
        for (i = 0; i < 80; i++) {
            uint64_t S1 = rotr64(e, 14) ^ rotr64(e, 18) ^ rotr64(e, 41);
            uint64_t ch = (e & f) ^ ((~e) & g);
            uint64_t t1 = hh + S1 + ch + K[i] + w[i];
            uint64_t S0 = rotr64(a, 28) ^ rotr64(a, 34) ^ rotr64(a, 39);
            uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint64_t t2 = S0 + maj;
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
        if (last && take == 128) {
            memset(block, 0, sizeof(block));
            block[0] = 0x80;
            block[120] = (unsigned char)(bitlen >> 56);
            block[121] = (unsigned char)(bitlen >> 48);
            block[122] = (unsigned char)(bitlen >> 40);
            block[123] = (unsigned char)(bitlen >> 32);
            block[124] = (unsigned char)(bitlen >> 24);
            block[125] = (unsigned char)(bitlen >> 16);
            block[126] = (unsigned char)(bitlen >> 8);
            block[127] = (unsigned char)bitlen;
            for (i = 0; i < 16; i++) {
                w[i] = ((uint64_t)block[i * 8] << 56) | ((uint64_t)block[i * 8 + 1] << 48) |
                       ((uint64_t)block[i * 8 + 2] << 40) | ((uint64_t)block[i * 8 + 3] << 32) |
                       ((uint64_t)block[i * 8 + 4] << 24) | ((uint64_t)block[i * 8 + 5] << 16) |
                       ((uint64_t)block[i * 8 + 6] << 8) | block[i * 8 + 7];
            }
            for (i = 16; i < 80; i++) {
                uint64_t s0 = rotr64(w[i - 15], 1) ^ rotr64(w[i - 15], 8) ^ (w[i - 15] >> 7);
                uint64_t s1 = rotr64(w[i - 2], 19) ^ rotr64(w[i - 2], 61) ^ (w[i - 2] >> 6);
                w[i] = w[i - 16] + s0 + w[i - 7] + s1;
            }
            a = h[0]; b = h[1]; c = h[2]; d = h[3]; e = h[4]; f = h[5]; g = h[6]; hh = h[7];
            for (i = 0; i < 80; i++) {
                uint64_t S1 = rotr64(e, 14) ^ rotr64(e, 18) ^ rotr64(e, 41);
                uint64_t ch = (e & f) ^ ((~e) & g);
                uint64_t t1 = hh + S1 + ch + K[i] + w[i];
                uint64_t S0 = rotr64(a, 28) ^ rotr64(a, 34) ^ rotr64(a, 39);
                uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
                uint64_t t2 = S0 + maj;
                hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
            }
            h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
        }
        if (!last) continue;
    }
}

static void sha384_hash(const unsigned char *msg, size_t n, unsigned char *out, int len) {
    uint64_t h[8] = {
        0xcbbb9d5dc1059ed8ULL, 0x629a292a367cd507ULL, 0x9159015a3070dd17ULL, 0x152fecd8f70e5939ULL,
        0x67332667ffc00b31ULL, 0x8eb44a8768581511ULL, 0xdb0c2e0d64f98fa7ULL, 0x47b5481dbefa4fa4ULL
    };
    int i;
    (void)len;
    sha512_raw(msg, n, h);
    for (i = 0; i < 6; i++) {
        out[i * 8] = (unsigned char)(h[i] >> 56);
        out[i * 8 + 1] = (unsigned char)(h[i] >> 48);
        out[i * 8 + 2] = (unsigned char)(h[i] >> 40);
        out[i * 8 + 3] = (unsigned char)(h[i] >> 32);
        out[i * 8 + 4] = (unsigned char)(h[i] >> 24);
        out[i * 8 + 5] = (unsigned char)(h[i] >> 16);
        out[i * 8 + 6] = (unsigned char)(h[i] >> 8);
        out[i * 8 + 7] = (unsigned char)h[i];
    }
}

int lb_applet_sha384sum(lb_ctx_t *ctx, int argc, char **argv) {
    return hash_inputs(ctx, argc, argv, 1, sha384_hash, 48, "sha384");
}

/* SHA3-256 */
static uint64_t rotl64(uint64_t x, int n) { return n ? ((x << n) | (x >> (64 - n))) : x; }

static void keccakf(uint64_t st[25]) {
    static const uint64_t rc[24] = {
        0x0000000000000001ULL,0x0000000000008082ULL,0x800000000000808aULL,0x8000000080008000ULL,
        0x000000000000808bULL,0x0000000080000001ULL,0x8000000080008081ULL,0x8000000000008009ULL,
        0x000000000000008aULL,0x0000000000000088ULL,0x0000000080008009ULL,0x000000008000000aULL,
        0x000000008000808bULL,0x800000000000008bULL,0x8000000000008089ULL,0x8000000000008003ULL,
        0x8000000000008002ULL,0x8000000000000080ULL,0x000000000000800aULL,0x800000008000000aULL,
        0x8000000080008081ULL,0x8000000000008080ULL,0x0000000080000001ULL,0x8000000080008008ULL
    };
    static const int rotc[24] = {1,3,6,10,15,21,28,36,45,55,2,14,27,41,56,8,25,43,62,18,39,61,20,44};
    static const int piln[24] = {10,7,11,17,18,3,5,16,8,21,24,4,15,23,19,13,12,2,20,14,22,9,6,1};
    int round, i, j;
    for (round = 0; round < 24; round++) {
        uint64_t bc[5], t;
        for (i = 0; i < 5; i++) bc[i] = st[i] ^ st[i + 5] ^ st[i + 10] ^ st[i + 15] ^ st[i + 20];
        for (i = 0; i < 5; i++) {
            t = bc[(i + 4) % 5] ^ rotl64(bc[(i + 1) % 5], 1);
            for (j = 0; j < 25; j += 5) st[j + i] ^= t;
        }
        t = st[1];
        for (i = 0; i < 24; i++) {
            j = piln[i];
            bc[0] = st[j];
            st[j] = rotl64(t, rotc[i]);
            t = bc[0];
        }
        for (j = 0; j < 25; j += 5) {
            for (i = 0; i < 5; i++) bc[i] = st[j + i];
            for (i = 0; i < 5; i++) st[j + i] ^= (~bc[(i + 1) % 5]) & bc[(i + 2) % 5];
        }
        st[0] ^= rc[round];
    }
}

static void sha3_256(const unsigned char *msg, size_t n, unsigned char *out, int len) {
    uint64_t st[25];
    unsigned char block[136];
    size_t off = 0;
    int rate = 136;
    memset(st, 0, sizeof(st));
    while (n - off >= (size_t)rate) {
        int i;
        for (i = 0; i < rate; i++) ((unsigned char *)st)[i] ^= msg[off + (size_t)i];
        keccakf(st);
        off += (size_t)rate;
    }
    memset(block, 0, sizeof(block));
    memcpy(block, msg + off, n - off);
    block[n - off] ^= 0x06;
    block[rate - 1] ^= 0x80;
    {
        int i;
        for (i = 0; i < rate; i++) ((unsigned char *)st)[i] ^= block[i];
    }
    keccakf(st);
    memcpy(out, st, 32);
    (void)len;
}

int lb_applet_sha3sum(lb_ctx_t *ctx, int argc, char **argv) {
    return hash_inputs(ctx, argc, argv, 1, sha3_256, 32, "sha3");
}

static int hexval(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int lb_applet_xxd(lb_ctx_t *ctx, int argc, char **argv) {
    int reverse = 0, plain = 0, group = 2, cols = 16;
    long long limit = -1, skip = 0;
    const char *file = NULL;
    const char *outfile = NULL;
    int i;
    size_t n = 0;
    char *data;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-r") == 0) reverse = 1;
        else if (strcmp(argv[i], "-p") == 0 || strcmp(argv[i], "-ps") == 0) plain = 1;
        else if (strcmp(argv[i], "-g") == 0 && i + 1 < argc) group = atoi(argv[++i]);
        else if (strcmp(argv[i], "-c") == 0 && i + 1 < argc) cols = atoi(argv[++i]);
        else if (strcmp(argv[i], "-l") == 0 && i + 1 < argc) limit = atoll(argv[++i]);
        else if (strcmp(argv[i], "-s") == 0 && i + 1 < argc) skip = atoll(argv[++i]);
        else if (argv[i][0] != '-') {
            if (!file) file = argv[i];
            else if (!outfile) outfile = argv[i];
        }
    }
    if (group <= 0) group = 2;
    if (cols <= 0) cols = 16;
    data = slurp_path_a(ctx, file, &n);
    if (!data) return 1;
    if (reverse) {
        unsigned char *out = malloc(n / 2 + 1);
        size_t on = 0, p = 0;
        int ofd = -1;
        if (!out) { free(data); return 1; }
        while (p < n) {
            int hi, lo;
            if (!plain) {
                /* classic xxd: skip address, parse hex until ASCII pane / EOL */
                while (p < n && data[p] != ':') p++;
                if (p < n && data[p] == ':') p++;
                while (p < n && (data[p] == ' ' || data[p] == '\t')) p++;
                while (p < n && data[p] != '\n' && data[p] != '\r') {
                    if (data[p] == ' ' || data[p] == '\t') {
                        /* two spaces often begin the ASCII column */
                        if (p + 1 < n && data[p + 1] == ' ') break;
                        p++;
                        continue;
                    }
                    hi = hexval((unsigned char)data[p++]);
                    if (p >= n) break;
                    lo = hexval((unsigned char)data[p++]);
                    if (hi >= 0 && lo >= 0) out[on++] = (unsigned char)((hi << 4) | lo);
                    else break;
                }
                while (p < n && data[p] != '\n') p++;
                if (p < n) p++;
                continue;
            }
            while (p < n && hexval((unsigned char)data[p]) < 0) p++;
            if (p >= n) break;
            hi = hexval((unsigned char)data[p++]);
            while (p < n && hexval((unsigned char)data[p]) < 0) p++;
            if (p >= n) break;
            lo = hexval((unsigned char)data[p++]);
            if (hi >= 0 && lo >= 0) out[on++] = (unsigned char)((hi << 4) | lo);
        }
        if (outfile) {
            char path[LB_PATH_MAX];
            if (lb_path_resolve(ctx, outfile, path, sizeof(path)) != 0) {
                free(out);
                free(data);
                return 1;
            }
            ofd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0666);
            if (ofd < 0) {
                free(out);
                free(data);
                return 1;
            }
            lb_write_all(ofd, out, on);
            lb_close(ofd);
        } else {
            lb_write_all(ctx->fd_out, out, on);
        }
        free(out);
        free(data);
        return 0;
    }
    if (skip > 0 && (size_t)skip < n) {
        memmove(data, data + skip, n - (size_t)skip);
        n -= (size_t)skip;
    } else if (skip > 0) n = 0;
    if (limit >= 0 && (size_t)limit < n) n = (size_t)limit;
    for (i = 0; i < (int)n; ) {
        char line[256];
        int j, used = 0;
        if (!plain) used += snprintf(line + used, sizeof(line) - (size_t)used, "%08x: ", (unsigned)(i + (skip > 0 ? skip : 0)));
        for (j = 0; j < cols && i + j < (int)n; j++) {
            used += snprintf(line + used, sizeof(line) - (size_t)used, "%02x", (unsigned char)data[i + j]);
            if (!plain && ((j + 1) % group) == 0) line[used++] = ' ';
        }
        if (!plain) {
            while (j < cols) {
                used += snprintf(line + used, sizeof(line) - (size_t)used, "  ");
                if (((j + 1) % group) == 0) line[used++] = ' ';
                j++;
            }
            line[used++] = ' ';
            for (j = 0; j < cols && i + j < (int)n; j++) {
                unsigned char c = (unsigned char)data[i + j];
                line[used++] = (c >= 32 && c < 127) ? (char)c : '.';
            }
        }
        line[used++] = '\n';
        line[used] = 0;
        lb_puts_fd(ctx->fd_out, line);
        i += cols;
    }
    free(data);
    return 0;
}

static const unsigned short cp1252_map[32] = {
    0x20ac,0x0081,0x201a,0x0192,0x201e,0x2026,0x2020,0x2021,
    0x02c6,0x2030,0x0160,0x2039,0x0152,0x008d,0x017d,0x008f,
    0x0090,0x2018,0x2019,0x201c,0x201d,0x2022,0x2013,0x2014,
    0x02dc,0x2122,0x0161,0x203a,0x0153,0x009d,0x017e,0x0178
};

static int utf8_put(char *out, size_t cap, size_t *n, unsigned cp) {
    if (cp < 0x80) {
        if (*n + 1 >= cap) return -1;
        out[(*n)++] = (char)cp;
    } else if (cp < 0x800) {
        if (*n + 2 >= cap) return -1;
        out[(*n)++] = (char)(0xc0 | (cp >> 6));
        out[(*n)++] = (char)(0x80 | (cp & 0x3f));
    } else {
        if (*n + 3 >= cap) return -1;
        out[(*n)++] = (char)(0xe0 | (cp >> 12));
        out[(*n)++] = (char)(0x80 | ((cp >> 6) & 0x3f));
        out[(*n)++] = (char)(0x80 | (cp & 0x3f));
    }
    return 0;
}

static int decode_to_utf32(const char *enc, const unsigned char *in, size_t n, unsigned **out, size_t *outn, int skipbad) {
    unsigned *u = malloc((n + 1) * sizeof(unsigned));
    size_t m = 0, i = 0;
    if (!u) return -1;
    if (!enc || strcasecmp(enc, "UTF-8") == 0 || strcasecmp(enc, "utf8") == 0) {
        while (i < n) {
            unsigned char c = in[i];
            if (c < 0x80) { u[m++] = c; i++; }
            else if ((c & 0xe0) == 0xc0 && i + 1 < n) { u[m++] = ((c & 0x1f) << 6) | (in[i + 1] & 0x3f); i += 2; }
            else if ((c & 0xf0) == 0xe0 && i + 2 < n) { u[m++] = ((c & 0x0f) << 12) | ((in[i + 1] & 0x3f) << 6) | (in[i + 2] & 0x3f); i += 3; }
            else if (skipbad) i++;
            else { free(u); return -1; }
        }
    } else if (strcasecmp(enc, "ASCII") == 0 || strcasecmp(enc, "US-ASCII") == 0) {
        for (i = 0; i < n; i++) {
            if (in[i] < 128) u[m++] = in[i];
            else if (skipbad) continue;
            else { free(u); return -1; }
        }
    } else if (strcasecmp(enc, "ISO-8859-1") == 0 || strcasecmp(enc, "LATIN1") == 0) {
        for (i = 0; i < n; i++) u[m++] = in[i];
    } else if (strcasecmp(enc, "CP1252") == 0 || strcasecmp(enc, "WINDOWS-1252") == 0) {
        for (i = 0; i < n; i++) {
            if (in[i] >= 0x80 && in[i] < 0xa0) u[m++] = cp1252_map[in[i] - 0x80];
            else u[m++] = in[i];
        }
    } else if (strncasecmp(enc, "UTF-16", 6) == 0 || strcasecmp(enc, "UTF16") == 0) {
        int be = strstr(enc, "BE") || strstr(enc, "be");
        if (n >= 2 && in[0] == 0xfe && in[1] == 0xff) { be = 1; i = 2; }
        else if (n >= 2 && in[0] == 0xff && in[1] == 0xfe) { be = 0; i = 2; }
        while (i + 1 < n) {
            unsigned v = be ? ((unsigned)in[i] << 8) | in[i + 1] : ((unsigned)in[i + 1] << 8) | in[i];
            u[m++] = v;
            i += 2;
        }
    } else if (strncasecmp(enc, "UTF-32", 6) == 0) {
        int be = strstr(enc, "BE") || strstr(enc, "be");
        if (n >= 4 && in[0] == 0 && in[1] == 0 && in[2] == 0xfe && in[3] == 0xff) { be = 1; i = 4; }
        else if (n >= 4 && in[0] == 0xff && in[1] == 0xfe && in[2] == 0 && in[3] == 0) { be = 0; i = 4; }
        while (i + 3 < n) {
            unsigned v = be ? ((unsigned)in[i] << 24) | ((unsigned)in[i + 1] << 16) | ((unsigned)in[i + 2] << 8) | in[i + 3]
                            : ((unsigned)in[i + 3] << 24) | ((unsigned)in[i + 2] << 16) | ((unsigned)in[i + 1] << 8) | in[i];
            u[m++] = v;
            i += 4;
        }
    } else {
        free(u);
        return -1;
    }
    *out = u;
    *outn = m;
    return 0;
}

static int encode_from_utf32(const char *enc, const unsigned *u, size_t n, char **out, size_t *outn, int skipbad) {
    char *buf = malloc(n * 4 + 8);
    size_t m = 0, i;
    if (!buf) return -1;
    if (!enc || strcasecmp(enc, "UTF-8") == 0 || strcasecmp(enc, "utf8") == 0) {
        for (i = 0; i < n; i++) utf8_put(buf, n * 4 + 8, &m, u[i]);
    } else if (strcasecmp(enc, "ASCII") == 0 || strcasecmp(enc, "US-ASCII") == 0) {
        for (i = 0; i < n; i++) {
            if (u[i] < 128) buf[m++] = (char)u[i];
            else if (!skipbad) { free(buf); return -1; }
        }
    } else if (strcasecmp(enc, "ISO-8859-1") == 0 || strcasecmp(enc, "LATIN1") == 0) {
        for (i = 0; i < n; i++) {
            if (u[i] < 256) buf[m++] = (char)u[i];
            else if (!skipbad) { free(buf); return -1; }
        }
    } else if (strcasecmp(enc, "CP1252") == 0 || strcasecmp(enc, "WINDOWS-1252") == 0) {
        for (i = 0; i < n; i++) {
            if (u[i] < 256) buf[m++] = (char)u[i];
            else if (!skipbad) { free(buf); return -1; }
        }
    } else if (strncasecmp(enc, "UTF-16", 6) == 0) {
        int be = strstr(enc, "BE") || strstr(enc, "be");
        for (i = 0; i < n; i++) {
            unsigned v = u[i] & 0xffff;
            if (be) { buf[m++] = (char)(v >> 8); buf[m++] = (char)v; }
            else { buf[m++] = (char)v; buf[m++] = (char)(v >> 8); }
        }
    } else if (strncasecmp(enc, "UTF-32", 6) == 0) {
        int be = strstr(enc, "BE") || strstr(enc, "be");
        for (i = 0; i < n; i++) {
            unsigned v = u[i];
            if (be) {
                buf[m++] = (char)(v >> 24); buf[m++] = (char)(v >> 16); buf[m++] = (char)(v >> 8); buf[m++] = (char)v;
            } else {
                buf[m++] = (char)v; buf[m++] = (char)(v >> 8); buf[m++] = (char)(v >> 16); buf[m++] = (char)(v >> 24);
            }
        }
    } else {
        free(buf);
        return -1;
    }
    *out = buf;
    *outn = m;
    return 0;
}

int lb_applet_iconv(lb_ctx_t *ctx, int argc, char **argv) {
    const char *from = "UTF-8", *to = "UTF-8", *outfile = NULL, *file = NULL;
    int list = 0, skipbad = 0, i, rc = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-l") == 0) list = 1;
        else if (strcmp(argv[i], "-c") == 0) skipbad = 1;
        else if (strcmp(argv[i], "-f") == 0 && i + 1 < argc) from = argv[++i];
        else if (strcmp(argv[i], "-t") == 0 && i + 1 < argc) to = argv[++i];
        else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) outfile = argv[++i];
        else if (argv[i][0] != '-') file = argv[i];
    }
    if (list) {
        lb_puts_fd(ctx->fd_out, "UTF-8\nUTF-16\nUTF-16BE\nUTF-16LE\nUTF-32\nUTF-32BE\nUTF-32LE\nASCII\nISO-8859-1\nCP1252\n");
        return 0;
    }
    {
        size_t n = 0, un = 0, on = 0;
        char *data = slurp_path_a(ctx, file, &n);
        unsigned *u = NULL;
        char *out = NULL;
        if (!data) return 1;
        if (decode_to_utf32(from, (unsigned char *)data, n, &u, &un, skipbad) != 0 ||
            encode_from_utf32(to, u, un, &out, &on, skipbad) != 0) {
            free(data); free(u); free(out);
            lb_puts_fd(ctx->fd_err, "iconv: conversion failed\n");
            return 1;
        }
        if (outfile) rc = write_path_a(ctx, outfile, out, on) == 0 ? 0 : 1;
        else lb_write_all(ctx->fd_out, out, on);
        free(data); free(u); free(out);
    }
    return rc;
}
