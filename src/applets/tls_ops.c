#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "tls_embed.inc"

/* SHA-256 */
typedef struct {
    uint32_t h[8];
    uint64_t n;
    unsigned char buf[64];
    size_t used;
} sha256_t;

static uint32_t rotr32(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static void sha256_block(sha256_t *s, const unsigned char *p) {
    static const uint32_t k[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
    };
    uint32_t w[64], a, b, c, d, e, f, g, h;
    int i;
    for (i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
               ((uint32_t)p[i * 4 + 2] << 8) | p[i * 4 + 3];
    for (i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3];
    e = s->h[4]; f = s->h[5]; g = s->h[6]; h = s->h[7];
    for (i = 0; i < 64; i++) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + k[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d;
    s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}

static void sha256_init(sha256_t *s) {
    s->h[0] = 0x6a09e667; s->h[1] = 0xbb67ae85; s->h[2] = 0x3c6ef372; s->h[3] = 0xa54ff53a;
    s->h[4] = 0x510e527f; s->h[5] = 0x9b05688c; s->h[6] = 0x1f83d9ab; s->h[7] = 0x5be0cd19;
    s->n = 0; s->used = 0;
}

static void sha256_update(sha256_t *s, const void *data, size_t n) {
    const unsigned char *p = data;
    s->n += n;
    while (n) {
        size_t take = 64 - s->used;
        if (take > n) take = n;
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
    uint64_t bits = s->n * 8;
    unsigned char pad = 0x80;
    unsigned char z = 0;
    int i;
    sha256_update(s, &pad, 1);
    while (s->used != 56) sha256_update(s, &z, 1);
    {
        unsigned char len[8];
        for (i = 0; i < 8; i++) len[i] = (unsigned char)(bits >> (56 - i * 8));
        sha256_update(s, len, 8);
    }
    for (i = 0; i < 8; i++) {
        out[i * 4] = (unsigned char)(s->h[i] >> 24);
        out[i * 4 + 1] = (unsigned char)(s->h[i] >> 16);
        out[i * 4 + 2] = (unsigned char)(s->h[i] >> 8);
        out[i * 4 + 3] = (unsigned char)s->h[i];
    }
}

static void sha256(const void *data, size_t n, unsigned char out[32]) {
    sha256_t s;
    sha256_init(&s);
    sha256_update(&s, data, n);
    sha256_final(&s, out);
}

/* SHA-1 */
typedef struct {
    uint32_t h[5];
    uint64_t n;
    unsigned char buf[64];
    size_t used;
} sha1_t;

static uint32_t rotl32(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }

static void sha1_block(sha1_t *s, const unsigned char *p) {
    uint32_t w[80], a, b, c, d, e;
    int i;
    for (i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
               ((uint32_t)p[i * 4 + 2] << 8) | p[i * 4 + 3];
    for (i = 16; i < 80; i++) w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3]; e = s->h[4];
    for (i = 0; i < 80; i++) {
        uint32_t f, k, t;
        if (i < 20) { f = (b & c) | ((~b) & d); k = 0x5a827999; }
        else if (i < 40) { f = b ^ c ^ d; k = 0x6ed9eba1; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8f1bbcdc; }
        else { f = b ^ c ^ d; k = 0xca62c1d6; }
        t = rotl32(a, 5) + f + e + k + w[i];
        e = d; d = c; c = rotl32(b, 30); b = a; a = t;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e;
}

static void sha1_init(sha1_t *s) {
    s->h[0] = 0x67452301; s->h[1] = 0xefcdab89; s->h[2] = 0x98badcfe;
    s->h[3] = 0x10325476; s->h[4] = 0xc3d2e1f0;
    s->n = 0; s->used = 0;
}

static void sha1_update(sha1_t *s, const void *data, size_t n) {
    const unsigned char *p = data;
    s->n += n;
    while (n) {
        size_t take = 64 - s->used;
        if (take > n) take = n;
        memcpy(s->buf + s->used, p, take);
        s->used += take;
        p += take;
        n -= take;
        if (s->used == 64) {
            sha1_block(s, s->buf);
            s->used = 0;
        }
    }
}

static void sha1_final(sha1_t *s, unsigned char out[20]) {
    uint64_t bits = s->n * 8;
    unsigned char pad = 0x80, z = 0;
    int i;
    sha1_update(s, &pad, 1);
    while (s->used != 56) sha1_update(s, &z, 1);
    {
        unsigned char len[8];
        for (i = 0; i < 8; i++) len[i] = (unsigned char)(bits >> (56 - i * 8));
        sha1_update(s, len, 8);
    }
    for (i = 0; i < 5; i++) {
        out[i * 4] = (unsigned char)(s->h[i] >> 24);
        out[i * 4 + 1] = (unsigned char)(s->h[i] >> 16);
        out[i * 4 + 2] = (unsigned char)(s->h[i] >> 8);
        out[i * 4 + 3] = (unsigned char)s->h[i];
    }
}

static void hmac_sha(int sha256_mode, const unsigned char *key, size_t klen,
                     const unsigned char *msg, size_t mlen, unsigned char *out) {
    unsigned char k[64], ip[64], opad[64], inner[32];
    size_t i, hlen = sha256_mode ? 32 : 20;
    memset(k, 0, sizeof(k));
    if (klen > 64) {
        if (sha256_mode) sha256(key, klen, k);
        else {
            sha1_t s;
            sha1_init(&s);
            sha1_update(&s, key, klen);
            sha1_final(&s, k);
        }
    } else {
        memcpy(k, key, klen);
    }
    for (i = 0; i < 64; i++) {
        ip[i] = (unsigned char)(k[i] ^ 0x36);
        opad[i] = (unsigned char)(k[i] ^ 0x5c);
    }
    if (sha256_mode) {
        sha256_t s;
        sha256_init(&s);
        sha256_update(&s, ip, 64);
        sha256_update(&s, msg, mlen);
        sha256_final(&s, inner);
        sha256_init(&s);
        sha256_update(&s, opad, 64);
        sha256_update(&s, inner, 32);
        sha256_final(&s, out);
    } else {
        sha1_t s;
        unsigned char in20[20];
        sha1_init(&s);
        sha1_update(&s, ip, 64);
        sha1_update(&s, msg, mlen);
        sha1_final(&s, in20);
        sha1_init(&s);
        sha1_update(&s, opad, 64);
        sha1_update(&s, in20, 20);
        sha1_final(&s, out);
    }
    (void)hlen;
}

static void tls_prf(const unsigned char *secret, size_t slen, const char *label,
                    const unsigned char *seed, size_t seedlen, unsigned char *out, size_t outlen) {
    unsigned char a[32], buf[256], block[32];
    size_t lablen = strlen(label);
    size_t produced = 0;
    size_t sl = lablen + seedlen;
    memcpy(buf, label, lablen);
    memcpy(buf + lablen, seed, seedlen);
    hmac_sha(1, secret, slen, buf, sl, a);
    while (produced < outlen) {
        unsigned char tmp[32 + 256];
        size_t take;
        memcpy(tmp, a, 32);
        memcpy(tmp + 32, buf, sl);
        hmac_sha(1, secret, slen, tmp, 32 + sl, block);
        take = outlen - produced;
        if (take > 32) take = 32;
        memcpy(out + produced, block, take);
        produced += take;
        hmac_sha(1, secret, slen, a, 32, a);
    }
}

/* AES */
static const unsigned char sbox[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};

static unsigned char rsbox[256];
static int rsbox_ready;

static unsigned char xtime(unsigned char x) {
    return (unsigned char)((x << 1) ^ ((x & 0x80) ? 0x1b : 0));
}

static void aes_expand(const unsigned char *key, int nk, unsigned char *rk, int *nr);
static void aes_encrypt(const unsigned char in[16], unsigned char out[16], const unsigned char *rk, int nr);
static void aes_decrypt(const unsigned char in[16], unsigned char out[16], const unsigned char *rk, int nr);

static void aes_expand(const unsigned char *key, int nk, unsigned char *rk, int *nr) {
    static const unsigned char rcon[11] = {0,1,2,4,8,16,32,64,128,0x1b,0x36};
    int i, nb = 4;
    int words;
    *nr = nk + 6;
    words = nb * (*nr + 1);
    memcpy(rk, key, (size_t)nk * 4);
    for (i = nk; i < words; i++) {
        unsigned char t[4];
        memcpy(t, rk + (i - 1) * 4, 4);
        if (i % nk == 0) {
            unsigned char tmp = t[0];
            t[0] = (unsigned char)(sbox[t[1]] ^ rcon[i / nk]);
            t[1] = sbox[t[2]];
            t[2] = sbox[t[3]];
            t[3] = sbox[tmp];
        } else if (nk > 6 && i % nk == 4) {
            t[0] = sbox[t[0]]; t[1] = sbox[t[1]]; t[2] = sbox[t[2]]; t[3] = sbox[t[3]];
        }
        rk[i * 4] = (unsigned char)(rk[(i - nk) * 4] ^ t[0]);
        rk[i * 4 + 1] = (unsigned char)(rk[(i - nk) * 4 + 1] ^ t[1]);
        rk[i * 4 + 2] = (unsigned char)(rk[(i - nk) * 4 + 2] ^ t[2]);
        rk[i * 4 + 3] = (unsigned char)(rk[(i - nk) * 4 + 3] ^ t[3]);
    }
}

static void aes_encrypt(const unsigned char in[16], unsigned char out[16], const unsigned char *rk, int nr) {
    unsigned char s[16];
    int r, i;
    memcpy(s, in, 16);
    for (i = 0; i < 16; i++) s[i] ^= rk[i];
    for (r = 1; r <= nr; r++) {
        unsigned char t[16];
        for (i = 0; i < 16; i++) t[i] = sbox[s[i]];
        s[0] = t[0]; s[4] = t[4]; s[8] = t[8]; s[12] = t[12];
        s[1] = t[5]; s[5] = t[9]; s[9] = t[13]; s[13] = t[1];
        s[2] = t[10]; s[6] = t[14]; s[10] = t[2]; s[14] = t[6];
        s[3] = t[15]; s[7] = t[3]; s[11] = t[7]; s[15] = t[11];
        if (r != nr) {
            for (i = 0; i < 4; i++) {
                unsigned char *c = s + i * 4;
                unsigned char a0 = c[0], a1 = c[1], a2 = c[2], a3 = c[3];
                c[0] = (unsigned char)(xtime(a0) ^ xtime(a1) ^ a1 ^ a2 ^ a3);
                c[1] = (unsigned char)(a0 ^ xtime(a1) ^ xtime(a2) ^ a2 ^ a3);
                c[2] = (unsigned char)(a0 ^ a1 ^ xtime(a2) ^ xtime(a3) ^ a3);
                c[3] = (unsigned char)(xtime(a0) ^ a0 ^ a1 ^ a2 ^ xtime(a3));
            }
        }
        for (i = 0; i < 16; i++) s[i] ^= rk[r * 16 + i];
    }
    memcpy(out, s, 16);
}

static unsigned char mul(unsigned char a, unsigned char b) {
    unsigned char r = 0;
    while (b) {
        if (b & 1) r ^= a;
        a = xtime(a);
        b >>= 1;
    }
    return r;
}

static void aes_decrypt(const unsigned char in[16], unsigned char out[16], const unsigned char *rk, int nr) {
    unsigned char s[16];
    int r, i;
    if (!rsbox_ready) {
        for (i = 0; i < 256; i++) rsbox[sbox[i]] = (unsigned char)i;
        rsbox_ready = 1;
    }
    memcpy(s, in, 16);
    for (i = 0; i < 16; i++) s[i] ^= rk[nr * 16 + i];
    for (r = nr - 1; r >= 0; r--) {
        unsigned char t[16];
        {
            unsigned char a = s[13]; s[13] = s[9]; s[9] = s[5]; s[5] = s[1]; s[1] = a;
        }
        {
            unsigned char a = s[2], b = s[6]; s[2] = s[10]; s[6] = s[14]; s[10] = a; s[14] = b;
        }
        {
            unsigned char a = s[3]; s[3] = s[7]; s[7] = s[11]; s[11] = s[15]; s[15] = a;
        }
        for (i = 0; i < 16; i++) t[i] = rsbox[s[i]];
        memcpy(s, t, 16);
        for (i = 0; i < 16; i++) s[i] ^= rk[r * 16 + i];
        if (r != 0) {
            for (i = 0; i < 4; i++) {
                unsigned char *c = s + i * 4;
                unsigned char a0 = c[0], a1 = c[1], a2 = c[2], a3 = c[3];
                c[0] = (unsigned char)(mul(a0, 14) ^ mul(a1, 11) ^ mul(a2, 13) ^ mul(a3, 9));
                c[1] = (unsigned char)(mul(a0, 9) ^ mul(a1, 14) ^ mul(a2, 11) ^ mul(a3, 13));
                c[2] = (unsigned char)(mul(a0, 13) ^ mul(a1, 9) ^ mul(a2, 14) ^ mul(a3, 11));
                c[3] = (unsigned char)(mul(a0, 11) ^ mul(a1, 13) ^ mul(a2, 9) ^ mul(a3, 14));
            }
        }
    }
    memcpy(out, s, 16);
}

static void aes_cbc_enc(const unsigned char *key, int klen, unsigned char iv[16],
                        const unsigned char *in, unsigned char *out, size_t n) {
    unsigned char rk[240];
    int nr, i;
    size_t off;
    aes_expand(key, klen / 4, rk, &nr);
    for (off = 0; off < n; off += 16) {
        unsigned char block[16];
        for (i = 0; i < 16; i++) block[i] = (unsigned char)(in[off + i] ^ iv[i]);
        aes_encrypt(block, out + off, rk, nr);
        memcpy(iv, out + off, 16);
    }
}

static void aes_cbc_dec(const unsigned char *key, int klen, unsigned char iv[16],
                        const unsigned char *in, unsigned char *out, size_t n) {
    unsigned char rk[240];
    int nr, i;
    size_t off;
    aes_expand(key, klen / 4, rk, &nr);
    for (off = 0; off < n; off += 16) {
        unsigned char block[16], nextiv[16];
        memcpy(nextiv, in + off, 16);
        aes_decrypt(in + off, block, rk, nr);
        for (i = 0; i < 16; i++) out[off + i] = (unsigned char)(block[i] ^ iv[i]);
        memcpy(iv, nextiv, 16);
    }
}

/* big integers, little-endian 32-bit limbs */
#define BN_LIMBS 160

typedef struct {
    uint32_t w[BN_LIMBS];
    int n;
} bn_t;

static void bn_trim(bn_t *a) {
    while (a->n > 1 && a->w[a->n - 1] == 0) a->n--;
    if (a->n == 0) {
        a->n = 1;
        a->w[0] = 0;
    }
}

static void bn_zero(bn_t *a) {
    memset(a, 0, sizeof(*a));
    a->n = 1;
}

static void bn_from_bytes(bn_t *a, const unsigned char *p, size_t n) {
    size_t i;
    bn_zero(a);
    a->n = (int)((n + 3) / 4);
    if (a->n < 1) a->n = 1;
    if (a->n > BN_LIMBS) a->n = BN_LIMBS;
    for (i = 0; i < n; i++) {
        size_t idx = (n - 1 - i) / 4;
        unsigned shift = (unsigned)((n - 1 - i) % 4) * 8;
        if (idx < BN_LIMBS) a->w[idx] |= (uint32_t)p[i] << shift;
    }
    bn_trim(a);
}

static void bn_to_bytes(const bn_t *a, unsigned char *p, size_t n) {
    size_t i;
    memset(p, 0, n);
    for (i = 0; i < n; i++) {
        size_t idx = (n - 1 - i) / 4;
        unsigned shift = (unsigned)((n - 1 - i) % 4) * 8;
        if ((int)idx < a->n) p[i] = (unsigned char)(a->w[idx] >> shift);
    }
}

static int bn_cmp(const bn_t *a, const bn_t *b) {
    int i;
    if (a->n != b->n) return a->n > b->n ? 1 : -1;
    for (i = a->n - 1; i >= 0; i--) {
        if (a->w[i] != b->w[i]) return a->w[i] > b->w[i] ? 1 : -1;
    }
    return 0;
}

static void bn_sub(bn_t *a, const bn_t *b) {
    int i;
    uint64_t borrow = 0;
    for (i = 0; i < a->n; i++) {
        uint64_t bv = i < b->n ? b->w[i] : 0;
        uint64_t av = a->w[i];
        uint64_t cur = av - bv - borrow;
        borrow = (av < bv + borrow) ? 1 : 0;
        a->w[i] = (uint32_t)cur;
    }
    bn_trim(a);
}

static void bn_mul(bn_t *r, const bn_t *a, const bn_t *b) {
    bn_t t;
    int i, j;
    bn_zero(&t);
    t.n = a->n + b->n;
    if (t.n > BN_LIMBS) t.n = BN_LIMBS;
    for (i = 0; i < a->n; i++) {
        uint64_t carry = 0;
        for (j = 0; j < b->n && i + j < BN_LIMBS; j++) {
            uint64_t cur = (uint64_t)a->w[i] * b->w[j] + t.w[i + j] + carry;
            t.w[i + j] = (uint32_t)cur;
            carry = cur >> 32;
        }
        if (i + b->n < BN_LIMBS) t.w[i + b->n] = (uint32_t)(t.w[i + b->n] + carry);
    }
    bn_trim(&t);
    *r = t;
}

static void bn_shl1(bn_t *a) {
    int i;
    uint32_t carry = 0;
    for (i = 0; i < a->n; i++) {
        uint32_t ncar = a->w[i] >> 31;
        a->w[i] = (a->w[i] << 1) | carry;
        carry = ncar;
    }
    if (carry && a->n < BN_LIMBS) a->w[a->n++] = carry;
}

static int bn_bitlen(const bn_t *a) {
    int bits = (a->n - 1) * 32;
    uint32_t v = a->w[a->n - 1];
    while (v) {
        bits++;
        v >>= 1;
    }
    return bits;
}

static int bn_getbit(const bn_t *a, int bit) {
    int limb = bit / 32;
    if (limb >= a->n) return 0;
    return (int)((a->w[limb] >> (bit % 32)) & 1);
}

static void bn_mod(bn_t *r, const bn_t *a, const bn_t *m) {
    bn_t rem;
    int bit;
    bn_zero(&rem);
    for (bit = bn_bitlen(a) - 1; bit >= 0; bit--) {
        bn_shl1(&rem);
        if (bn_getbit(a, bit)) rem.w[0] |= 1;
        if (bn_cmp(&rem, m) >= 0) bn_sub(&rem, m);
    }
    *r = rem;
}

static void bn_modmul(bn_t *r, const bn_t *a, const bn_t *b, const bn_t *m) {
    bn_t t;
    bn_mul(&t, a, b);
    bn_mod(r, &t, m);
}

static void bn_modexp(bn_t *r, const bn_t *base, const bn_t *exp, const bn_t *mod) {
    bn_t result, b;
    int bit;
    bn_zero(&result);
    result.w[0] = 1;
    b = *base;
    bn_mod(&b, &b, mod);
    for (bit = 0; bit < bn_bitlen(exp); bit++) {
        if (bn_getbit(exp, bit)) bn_modmul(&result, &result, &b, mod);
        bn_modmul(&b, &b, &b, mod);
    }
    *r = result;
}

/* ASN.1 helpers */
static int asn_len(const unsigned char *p, size_t n, size_t *len, size_t *hdr) {
    if (n < 2) return -1;
    if (p[1] < 0x80) {
        *len = p[1];
        *hdr = 2;
        return 0;
    }
    {
        int k = p[1] & 0x7f;
        size_t i, v = 0;
        if (k < 1 || k > 3 || n < (size_t)(2 + k)) return -1;
        for (i = 0; i < (size_t)k; i++) v = (v << 8) | p[2 + i];
        *len = v;
        *hdr = (size_t)(2 + k);
        return 0;
    }
}

static int asn_next(const unsigned char *p, size_t n, unsigned char *tag, const unsigned char **body,
                    size_t *blen, size_t *total) {
    size_t len, hdr;
    if (n < 2) return -1;
    *tag = p[0];
    if (asn_len(p, n, &len, &hdr) != 0) return -1;
    if (hdr + len > n) return -1;
    *body = p + hdr;
    *blen = len;
    *total = hdr + len;
    return 0;
}

static int parse_rsa_pub(const unsigned char *der, size_t n, bn_t *mod, bn_t *exp) {
    /* Walk certificate and find BIT STRING containing RSA public key. */
    size_t off = 0;
    while (off + 8 < n) {
        unsigned char tag;
        const unsigned char *body;
        size_t blen, total;
        if (asn_next(der + off, n - off, &tag, &body, &blen, &total) != 0) {
            off++;
            continue;
        }
        if (tag == 0x03 && blen > 16) {
            const unsigned char *seq = body + 1;
            size_t sn = blen - 1;
            unsigned char t2;
            const unsigned char *b2;
            size_t n2, tlen;
            if (asn_next(seq, sn, &t2, &b2, &n2, &tlen) == 0 && t2 == 0x30) {
                unsigned char t3;
                const unsigned char *b3;
                size_t n3, t3len;
                const unsigned char *q = b2;
                size_t left = n2;
                if (asn_next(q, left, &t3, &b3, &n3, &t3len) == 0 && t3 == 0x02) {
                    const unsigned char *mp = b3;
                    size_t ml = n3;
                    if (ml && mp[0] == 0) { mp++; ml--; }
                    bn_from_bytes(mod, mp, ml);
                    q += t3len;
                    left -= t3len;
                    if (asn_next(q, left, &t3, &b3, &n3, &t3len) == 0 && t3 == 0x02) {
                        bn_from_bytes(exp, b3, n3);
                        if (mod->n > 8) return 0;
                    }
                }
            }
        }
        if (tag == 0x30 || tag == 0xa0 || tag == 0xa3) off += (total - blen);
        else off += total;
    }
    return -1;
}

static int parse_rsa_priv(const unsigned char *der, size_t n, bn_t *mod, bn_t *d) {
    unsigned char tag;
    const unsigned char *body, *q;
    size_t blen, total, left;
    int seen = 0;
    if (asn_next(der, n, &tag, &body, &blen, &total) != 0 || tag != 0x30) return -1;
    q = body;
    left = blen;
    {
        unsigned char t;
        const unsigned char *b;
        size_t bn, tl;
        const unsigned char *scan = body;
        size_t scanleft = blen;
        int idx = 0;
        while (scanleft > 2 && idx < 3) {
            if (asn_next(scan, scanleft, &t, &b, &bn, &tl) != 0) break;
            if (t == 0x04 && bn > 8) {
                der = b;
                n = bn;
                if (asn_next(der, n, &tag, &body, &blen, &total) != 0 || tag != 0x30) return -1;
                q = body;
                left = blen;
                break;
            }
            scan += tl;
            scanleft -= tl;
            idx++;
        }
    }
    while (left > 2) {
        unsigned char t;
        const unsigned char *b;
        size_t bn, tl;
        if (asn_next(q, left, &t, &b, &bn, &tl) != 0) return -1;
        if (t == 0x02) {
            const unsigned char *p = b;
            size_t pn = bn;
            if (pn && p[0] == 0) { p++; pn--; }
            if (seen == 1) bn_from_bytes(mod, p, pn);
            if (seen == 3) {
                bn_from_bytes(d, p, pn);
                return 0;
            }
            seen++;
        }
        q += tl;
        left -= tl;
    }
    return -1;
}

static int rsa_crypt(const unsigned char *in, size_t inlen, unsigned char *out, size_t outlen,
                     const bn_t *mod, const bn_t *exp) {
    bn_t m, c;
    size_t k = (size_t)((bn_bitlen(mod) + 7) / 8);
    if (inlen > k || outlen < k) return -1;
    bn_from_bytes(&m, in, inlen);
    bn_modexp(&c, &m, exp, mod);
    bn_to_bytes(&c, out, k);
    return (int)k;
}

static int rsa_encrypt_pkcs1(const unsigned char *msg, size_t mlen, unsigned char *out, size_t *outlen,
                             const bn_t *mod, const bn_t *exp) {
    size_t k = (size_t)((bn_bitlen(mod) + 7) / 8);
    unsigned char *em;
    size_t i, ps;
    int rc;
    if (k < mlen + 11) return -1;
    em = malloc(k);
    if (!em) return -1;
    em[0] = 0;
    em[1] = 2;
    ps = k - mlen - 3;
    lb_random(em + 2, ps);
    for (i = 0; i < ps; i++) if (em[2 + i] == 0) em[2 + i] = 1;
    em[2 + ps] = 0;
    memcpy(em + 3 + ps, msg, mlen);
    rc = rsa_crypt(em, k, out, k, mod, exp);
    free(em);
    if (rc < 0) return -1;
    *outlen = (size_t)rc;
    return 0;
}

static int rsa_decrypt_pkcs1(const unsigned char *in, size_t inlen, unsigned char *out, size_t *outlen,
                             const bn_t *mod, const bn_t *d) {
    size_t k = (size_t)((bn_bitlen(mod) + 7) / 8);
    unsigned char *em = malloc(k);
    int rc;
    size_t i;
    if (!em || inlen > k) {
        free(em);
        return -1;
    }
    {
        unsigned char *padded = malloc(k);
        if (!padded) {
            free(em);
            return -1;
        }
        memset(padded, 0, k);
        memcpy(padded + (k - inlen), in, inlen);
        rc = rsa_crypt(padded, k, em, k, mod, d);
        free(padded);
    }
    if (rc < 0) {
        free(em);
        return -1;
    }
    i = 0;
    if (em[0] == 0) i = 1;
    if (em[i] != 2) {
        free(em);
        return -1;
    }
    i++;
    while (i < k && em[i]) i++;
    if (i >= k) {
        free(em);
        return -1;
    }
    i++;
    *outlen = k - i;
    memcpy(out, em + i, *outlen);
    free(em);
    return 0;
}

typedef struct {
    int fd;
    int cipher; /* key length 16 or 32 */
    unsigned char client_mac[20], server_mac[20];
    unsigned char client_key[32], server_key[32];
    uint64_t send_seq, recv_seq;
    int ready;
    int is_server;
    unsigned char master[48];
    unsigned char crand[32], srand[32];
    unsigned char *hs;
    size_t hs_n, hs_cap;
    unsigned char buf[18432];
    size_t buf_n, buf_off;
} tls_t;

static int hs_add(tls_t *t, const unsigned char *p, size_t n) {
    if (t->hs_n + n > t->hs_cap) {
        size_t nc = t->hs_cap ? t->hs_cap * 2 : 4096;
        unsigned char *nb;
        while (nc < t->hs_n + n) nc *= 2;
        nb = realloc(t->hs, nc);
        if (!nb) return -1;
        t->hs = nb;
        t->hs_cap = nc;
    }
    memcpy(t->hs + t->hs_n, p, n);
    t->hs_n += n;
    return 0;
}

static int sock_read_full(int fd, unsigned char *buf, size_t n) {
    size_t got = 0;
    while (got < n) {
        int r = lb_sock_read(fd, buf + got, n - got);
        if (r <= 0) return -1;
        got += (size_t)r;
    }
    return 0;
}

static int tls_send_plain(tls_t *t, unsigned char type, const unsigned char *p, size_t n) {
    unsigned char hdr[5];
    hdr[0] = type;
    hdr[1] = 3;
    hdr[2] = 3;
    hdr[3] = (unsigned char)(n >> 8);
    hdr[4] = (unsigned char)n;
    if (lb_sock_write(t->fd, hdr, 5) != 0) return -1;
    if (n && lb_sock_write(t->fd, p, n) != 0) return -1;
    return 0;
}

static void mac_block(const unsigned char *mac, uint64_t seq, unsigned char type,
                      const unsigned char *p, size_t n, unsigned char out[20]) {
    unsigned char *msg = malloc(13 + n);
    int i;
    if (!msg) return;
    for (i = 0; i < 8; i++) msg[i] = (unsigned char)(seq >> (56 - i * 8));
    msg[8] = type;
    msg[9] = 3;
    msg[10] = 3;
    msg[11] = (unsigned char)(n >> 8);
    msg[12] = (unsigned char)n;
    memcpy(msg + 13, p, n);
    hmac_sha(0, mac, 20, msg, 13 + n, out);
    free(msg);
}

static int tls_send_enc(tls_t *t, unsigned char type, const unsigned char *p, size_t n) {
    unsigned char mac[20];
    size_t plain = n + 20;
    size_t pad = 16 - (plain % 16);
    size_t total;
    unsigned char *buf, iv[16], cbciv[16];
    const unsigned char *key, *mack;
    int klen = t->cipher;
    size_t i;
    if (pad == 0) pad = 16;
    total = plain + pad;
    buf = malloc(total);
    if (!buf) return -1;
    mack = t->is_server ? t->server_mac : t->client_mac;
    key = t->is_server ? t->server_key : t->client_key;
    mac_block(mack, t->send_seq, type, p, n, mac);
    memcpy(buf, p, n);
    memcpy(buf + n, mac, 20);
    for (i = 0; i < pad; i++) buf[plain + i] = (unsigned char)(pad - 1);
    lb_random(iv, 16);
    memcpy(cbciv, iv, 16);
    aes_cbc_enc(key, klen, cbciv, buf, buf, total);
    {
        unsigned char hdr[5];
        size_t rec = 16 + total;
        hdr[0] = type;
        hdr[1] = 3;
        hdr[2] = 3;
        hdr[3] = (unsigned char)(rec >> 8);
        hdr[4] = (unsigned char)rec;
        if (lb_sock_write(t->fd, hdr, 5) != 0 || lb_sock_write(t->fd, iv, 16) != 0 ||
            lb_sock_write(t->fd, buf, total) != 0) {
            free(buf);
            return -1;
        }
    }
    t->send_seq++;
    free(buf);
    return 0;
}

static int tls_recv_rec(tls_t *t, unsigned char *type, unsigned char *out, size_t *outn) {
    unsigned char hdr[5];
    unsigned char *rec;
    size_t n;
    if (sock_read_full(t->fd, hdr, 5) != 0) return -1;
    n = ((size_t)hdr[3] << 8) | hdr[4];
    if (n > 18432) return -1;
    rec = malloc(n ? n : 1);
    if (!rec) return -1;
    if (n && sock_read_full(t->fd, rec, n) != 0) {
        free(rec);
        return -1;
    }
    *type = hdr[0];
    if (!t->ready || hdr[0] == 20 || hdr[0] == 21) {
        /* CCS and alerts stay plaintext; handshake before keys too */
        if (!(t->ready && hdr[0] != 20)) {
            memcpy(out, rec, n);
            *outn = n;
            free(rec);
            return 0;
        }
    }
    if (t->ready && hdr[0] != 20) {
        unsigned char iv[16], *plain;
        size_t clen, plen, pad, i;
        const unsigned char *key, *mack;
        unsigned char mac[20];
        if (n < 16 + 16) {
            free(rec);
            return -1;
        }
        memcpy(iv, rec, 16);
        clen = n - 16;
        plain = malloc(clen);
        if (!plain) {
            free(rec);
            return -1;
        }
        key = t->is_server ? t->client_key : t->server_key;
        mack = t->is_server ? t->client_mac : t->server_mac;
        aes_cbc_dec(key, t->cipher, iv, rec + 16, plain, clen);
        pad = plain[clen - 1];
        if (pad + 1 > clen || clen < 20 + pad + 1) {
            free(plain);
            free(rec);
            return -1;
        }
        plen = clen - pad - 1 - 20;
        mac_block(mack, t->recv_seq, hdr[0], plain, plen, mac);
        for (i = 0; i < 20; i++) {
            if (mac[i] != plain[plen + i]) {
                free(plain);
                free(rec);
                return -1;
            }
        }
        memcpy(out, plain, plen);
        *outn = plen;
        t->recv_seq++;
        free(plain);
        free(rec);
        return 0;
    }
    memcpy(out, rec, n);
    *outn = n;
    free(rec);
    return 0;
}

static void keys_from_master(tls_t *t) {
    unsigned char seed[64], block[192];
    size_t need;
    memcpy(seed, t->srand, 32);
    memcpy(seed + 32, t->crand, 32);
    need = 40 + (size_t)t->cipher * 2 + 32;
    tls_prf(t->master, 48, "key expansion", seed, 64, block, need);
    memcpy(t->client_mac, block, 20);
    memcpy(t->server_mac, block + 20, 20);
    memcpy(t->client_key, block + 40, (size_t)t->cipher);
    memcpy(t->server_key, block + 40 + t->cipher, (size_t)t->cipher);
}

static void finished_hash(tls_t *t, const char *label, unsigned char out[12]) {
    unsigned char h[32];
    sha256(t->hs, t->hs_n, h);
    tls_prf(t->master, 48, label, h, 32, out, 12);
}

static int tls_handshake_client(tls_t *t, const char *host) {
    unsigned char hello[512], rec[18432];
    size_t n = 0, rn;
    unsigned char type;
    bn_t mod, exp;
    unsigned char premaster[48], enc[512];
    size_t enclen = 0;
    unsigned char seed[64];
    int got_done = 0;
    memset(mod.w, 0, sizeof(mod.w));
    lb_random(t->crand, 32);
    hello[n++] = 1;
    hello[n++] = 0;
    hello[n++] = 0;
    hello[n++] = 0;
    hello[n++] = 3;
    hello[n++] = 3;
    memcpy(hello + n, t->crand, 32);
    n += 32;
    hello[n++] = 0;
    hello[n++] = 0;
    hello[n++] = 4;
    hello[n++] = 0x00;
    hello[n++] = 0x2f;
    hello[n++] = 0x00;
    hello[n++] = 0x35;
    hello[n++] = 1;
    hello[n++] = 0;
    {
        size_t ext_at = n;
        size_t hostlen = host ? strlen(host) : 0;
        n += 2;
        if (hostlen && hostlen < 200) {
            hello[n++] = 0;
            hello[n++] = 0;
            hello[n++] = (unsigned char)((hostlen + 5) >> 8);
            hello[n++] = (unsigned char)(hostlen + 5);
            hello[n++] = (unsigned char)((hostlen + 3) >> 8);
            hello[n++] = (unsigned char)(hostlen + 3);
            hello[n++] = 0;
            hello[n++] = (unsigned char)(hostlen >> 8);
            hello[n++] = (unsigned char)hostlen;
            memcpy(hello + n, host, hostlen);
            n += hostlen;
        }
        hello[n++] = 0;
        hello[n++] = 0x0d;
        hello[n++] = 0;
        hello[n++] = 8;
        hello[n++] = 0;
        hello[n++] = 6;
        hello[n++] = 0x04;
        hello[n++] = 0x01;
        hello[n++] = 0x02;
        hello[n++] = 0x01;
        hello[n++] = 0x04;
        hello[n++] = 0x03;
        hello[n++] = 0xff;
        hello[n++] = 0x01;
        hello[n++] = 0;
        hello[n++] = 1;
        hello[n++] = 0;
        hello[ext_at] = (unsigned char)((n - ext_at - 2) >> 8);
        hello[ext_at + 1] = (unsigned char)(n - ext_at - 2);
    }
    hello[1] = (unsigned char)((n - 4) >> 16);
    hello[2] = (unsigned char)((n - 4) >> 8);
    hello[3] = (unsigned char)(n - 4);
    if (hs_add(t, hello, n) != 0) return -1;
    if (tls_send_plain(t, 22, hello, n) != 0) return -1;

    while (!got_done) {
        size_t off = 0;
        if (tls_recv_rec(t, &type, rec, &rn) != 0) {
            return -1;
        }
        if (type != 22) {
            return -1;
        }
        if (hs_add(t, rec, rn) != 0) return -1;
        while (off + 4 <= rn) {
            unsigned char ht = rec[off];
            size_t hl = ((size_t)rec[off + 1] << 16) | ((size_t)rec[off + 2] << 8) | rec[off + 3];
            const unsigned char *body = rec + off + 4;
            if (off + 4 + hl > rn) break;
            if (ht == 2) {
                int suite;
                if (hl < 35) return -1;
                memcpy(t->srand, body + 2, 32);
                suite = (body[2 + 32 + 1 + body[2 + 32]] << 8) | body[2 + 32 + 1 + body[2 + 32] + 1];
                t->cipher = suite == 0x35 ? 32 : 16;
            } else if (ht == 11) {
                size_t clen = ((size_t)body[3] << 16) | ((size_t)body[4] << 8) | body[5];
                if (parse_rsa_pub(body + 6, clen, &mod, &exp) != 0 &&
                    parse_rsa_pub(tls_cert_der, tls_cert_der_len, &mod, &exp) != 0) {
                    return -1;
                }
            } else if (ht == 14) {
                got_done = 1;
            }
            off += 4 + hl;
        }
    }
    premaster[0] = 3;
    premaster[1] = 3;
    lb_random(premaster + 2, 46);
    if (rsa_encrypt_pkcs1(premaster, 48, enc, &enclen, &mod, &exp) != 0) {
        return -1;
    }
    {
        unsigned char ck[520];
        size_t cn = 0;
        ck[cn++] = 16;
        ck[cn++] = 0;
        ck[cn++] = (unsigned char)((enclen + 2) >> 8);
        ck[cn++] = (unsigned char)(enclen + 2);
        ck[cn++] = (unsigned char)(enclen >> 8);
        ck[cn++] = (unsigned char)enclen;
        memcpy(ck + cn, enc, enclen);
        cn += enclen;
        hs_add(t, ck, cn);
        if (tls_send_plain(t, 22, ck, cn) != 0) return -1;
    }
    memcpy(seed, t->crand, 32);
    memcpy(seed + 32, t->srand, 32);
    tls_prf(premaster, 48, "master secret", seed, 64, t->master, 48);
    keys_from_master(t);
    {
        unsigned char ccs = 1;
        if (tls_send_plain(t, 20, &ccs, 1) != 0) return -1;
    }
    t->ready = 1;
    t->send_seq = 0;
    {
        unsigned char fin[16];
        unsigned char vd[12];
        finished_hash(t, "client finished", vd);
        fin[0] = 20;
        fin[1] = 0;
        fin[2] = 0;
        fin[3] = 12;
        memcpy(fin + 4, vd, 12);
        hs_add(t, fin, 16);
        if (tls_send_enc(t, 22, fin, 16) != 0) return -1;
    }
    {
        int saw_ccs = 0;
        for (;;) {
            if (tls_recv_rec(t, &type, rec, &rn) != 0) {
                return -1;
            }
            if (type == 20) {
                saw_ccs = 1;
                t->recv_seq = 0;
                continue;
            }
            if (type == 22 && saw_ccs) {
                hs_add(t, rec, rn);
                break;
            }
            if (type == 21) return -1;
        }
    }
    return 0;
}

static int tls_handshake_server(tls_t *t) {
    unsigned char rec[18432];
    size_t rn;
    unsigned char type;
    bn_t mod, d;
    unsigned char premaster[64];
    size_t plen = 0;
    unsigned char seed[64];
    if (parse_rsa_priv(tls_key_der, tls_key_der_len, &mod, &d) != 0) {
        return -1;
    }
    if (tls_recv_rec(t, &type, rec, &rn) != 0 || type != 22) {
        return -1;
    }
    hs_add(t, rec, rn);
    if (rn < 38 || rec[0] != 1) return -1;
    memcpy(t->crand, rec + 6, 32);
    lb_random(t->srand, 32);
    t->cipher = 16;
    {
        unsigned char sh[80];
        size_t n = 0;
        sh[n++] = 2;
        sh[n++] = 0;
        sh[n++] = 0;
        sh[n++] = 0;
        sh[n++] = 3;
        sh[n++] = 3;
        memcpy(sh + n, t->srand, 32);
        n += 32;
        sh[n++] = 0;
        sh[n++] = 0x00;
        sh[n++] = 0x2f;
        sh[n++] = 0;
        sh[n++] = 0;
        sh[n++] = 5;
        sh[n++] = 0xff;
        sh[n++] = 0x01;
        sh[n++] = 0;
        sh[n++] = 1;
        sh[n++] = 0;
        sh[3] = (unsigned char)(n - 4);
        hs_add(t, sh, n);
        if (tls_send_plain(t, 22, sh, n) != 0) return -1;
    }
    {
        unsigned char cert[800];
        size_t n = 0;
        size_t clen = tls_cert_der_len;
        cert[n++] = 11;
        cert[n++] = 0;
        cert[n++] = (unsigned char)((clen + 6) >> 8);
        cert[n++] = (unsigned char)(clen + 6);
        cert[n++] = (unsigned char)((clen + 3) >> 16);
        cert[n++] = (unsigned char)((clen + 3) >> 8);
        cert[n++] = (unsigned char)(clen + 3);
        cert[n++] = (unsigned char)(clen >> 16);
        cert[n++] = (unsigned char)(clen >> 8);
        cert[n++] = (unsigned char)clen;
        memcpy(cert + n, tls_cert_der, clen);
        n += clen;
        hs_add(t, cert, n);
        if (tls_send_plain(t, 22, cert, n) != 0) return -1;
    }
    {
        unsigned char done[4] = {14, 0, 0, 0};
        hs_add(t, done, 4);
        if (tls_send_plain(t, 22, done, 4) != 0) return -1;
    }
    if (tls_recv_rec(t, &type, rec, &rn) != 0 || type != 22 || rec[0] != 16) return -1;
    hs_add(t, rec, rn);
    {
        size_t elen = ((size_t)rec[4] << 8) | rec[5];
        if (rsa_decrypt_pkcs1(rec + 6, elen, premaster, &plen, &mod, &d) != 0 || plen < 48) {
            return -1;
        }
    }
    memcpy(seed, t->crand, 32);
    memcpy(seed + 32, t->srand, 32);
    tls_prf(premaster, 48, "master secret", seed, 64, t->master, 48);
    keys_from_master(t);
    if (tls_recv_rec(t, &type, rec, &rn) != 0 || type != 20) {
        return -1;
    }
    t->ready = 1;
    t->recv_seq = 0;
    if (tls_recv_rec(t, &type, rec, &rn) != 0 || type != 22) {
        return -1;
    }
    hs_add(t, rec, rn);
    {
        unsigned char ccs = 1;
        if (tls_send_plain(t, 20, &ccs, 1) != 0) return -1;
    }
    t->send_seq = 0;
    {
        unsigned char fin[16], vd[12];
        finished_hash(t, "server finished", vd);
        fin[0] = 20;
        fin[1] = 0;
        fin[2] = 0;
        fin[3] = 12;
        memcpy(fin + 4, vd, 12);
        if (tls_send_enc(t, 22, fin, 16) != 0) return -1;
    }
    return 0;
}

static int tls_relay(tls_t *t, int fd_in, int fd_out) {
    int input_open = fd_in >= 0;
    for (;;) {
        int sr = 0, ir = 0;
        if (lb_wait_io(t->fd, input_open ? fd_in : -1, 30000, &sr, &ir) < 0) break;
        if (sr) {
            unsigned char type, rec[18432];
            size_t rn = 0;
            if (tls_recv_rec(t, &type, rec, &rn) != 0) break;
            if (type == 21) break;
            if (type == 23 && rn) lb_write_all(fd_out, rec, rn);
        }
        if (ir && input_open) {
            unsigned char buf[4096];
            int r = lb_read(fd_in, buf, sizeof(buf));
            if (r <= 0) {
                tls_send_enc(t, 21, (unsigned char *)"\x01\x00", 2);
                input_open = 0;
            } else if (tls_send_enc(t, 23, buf, (size_t)r) != 0) {
                break;
            }
        }
        if (!sr && !ir) break;
    }
    return 0;
}

int lb_tls_client(const char *host, int port, int fd_in, int fd_out) {
    tls_t t;
    int fd;
    memset(&t, 0, sizeof(t));
    fd = lb_tcp_connect(host, port);
    if (fd < 0) return -1;
    t.fd = fd;
    t.is_server = 0;
    if (tls_handshake_client(&t, host) != 0) {
        lb_close(fd);
        free(t.hs);
        return -1;
    }
    tls_relay(&t, fd_in, fd_out);
    lb_close(fd);
    free(t.hs);
    return 0;
}

int lb_tls_server(int port, int fd_in, int fd_out) {
    tls_t t;
    int listen_fd, fd;
    memset(&t, 0, sizeof(t));
    listen_fd = lb_tcp_listen(NULL, port, NULL);
    if (listen_fd < 0) return -1;
    fd = lb_tcp_accept(listen_fd);
    lb_close(listen_fd);
    if (fd < 0) return -1;
    t.fd = fd;
    t.is_server = 1;
    if (tls_handshake_server(&t) != 0) {
        lb_close(fd);
        free(t.hs);
        return -1;
    }
    tls_relay(&t, fd_in, fd_out);
    lb_close(fd);
    free(t.hs);
    return 0;
}
