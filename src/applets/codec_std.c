#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static uint32_t crc32_ieee(const unsigned char *p, size_t n) {
    uint32_t c = 0xffffffffu;
    size_t i;
    int b;
    for (i = 0; i < n; i++) {
        c ^= p[i];
        for (b = 0; b < 8; b++) c = (c >> 1) ^ (0xedb88320u & (uint32_t)-(int)(c & 1));
    }
    return c ^ 0xffffffffu;
}

static uint32_t crc32_bz(const unsigned char *p, size_t n) {
    uint32_t c = 0xffffffffu;
    size_t i;
    int b;
    for (i = 0; i < n; i++) {
        c ^= (uint32_t)p[i] << 24;
        for (b = 0; b < 8; b++) c = (c & 0x80000000u) ? ((c << 1) ^ 0x04c11db7u) : (c << 1);
    }
    return ~c;
}

static uint32_t adler32_buf(const unsigned char *p, size_t n) {
    uint32_t a = 1, b = 0;
    size_t i;
    for (i = 0; i < n; i++) {
        a = (a + p[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}

typedef struct {
    unsigned char *p;
    size_t n, cap;
} buf_t;

static int buf_put(buf_t *b, const void *s, size_t n) {
    if (b->n + n > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 256;
        unsigned char *np;
        while (nc < b->n + n) nc *= 2;
        np = realloc(b->p, nc);
        if (!np) return -1;
        b->p = np;
        b->cap = nc;
    }
    if (n) memcpy(b->p + b->n, s, n);
    b->n += n;
    return 0;
}

static int buf_byte(buf_t *b, unsigned char c) { return buf_put(b, &c, 1); }

/* ---------------- bzip2 ---------------- */

typedef struct {
    buf_t out;
    uint32_t acc;
    int nbits;
} bzbw_t;

static int bz_bits(bzbw_t *w, unsigned v, int n) {
    int i;
    for (i = n - 1; i >= 0; i--) {
        w->acc = (w->acc << 1) | ((v >> i) & 1u);
        w->nbits++;
        if (w->nbits == 8) {
            if (buf_byte(&w->out, (unsigned char)w->acc) != 0) return -1;
            w->acc = 0;
            w->nbits = 0;
        }
    }
    return 0;
}

static int bz_flush(bzbw_t *w) {
    if (w->nbits) {
        w->acc <<= (8 - w->nbits);
        if (buf_byte(&w->out, (unsigned char)w->acc) != 0) return -1;
        w->nbits = 0;
        w->acc = 0;
    }
    return 0;
}

typedef struct {
    const unsigned char *p;
    size_t n, bit;
} bzbr_t;

static int bz_get(bzbr_t *r, int n, unsigned *out) {
    unsigned v = 0;
    int i;
    for (i = 0; i < n; i++) {
        if ((r->bit >> 3) >= r->n) return -1;
        v = (v << 1) | ((r->p[r->bit >> 3] >> (7 - (r->bit & 7))) & 1);
        r->bit++;
    }
    *out = v;
    return 0;
}

static int cmp_rot_n;
static const unsigned char *cmp_rot_s;

static int cmp_rot(const void *a, const void *b) {
    int ia = *(const int *)a, ib = *(const int *)b, k;
    for (k = 0; k < cmp_rot_n; k++) {
        unsigned char ca = cmp_rot_s[(ia + k) % cmp_rot_n];
        unsigned char cb = cmp_rot_s[(ib + k) % cmp_rot_n];
        if (ca != cb) return ca < cb ? -1 : 1;
    }
    return 0;
}

static int rle1_encode(const unsigned char *in, int n, unsigned char *out) {
    int i = 0, o = 0;
    while (i < n) {
        unsigned char c = in[i];
        int run = 1;
        while (i + run < n && in[i + run] == c && run < 259) run++;
        if (run >= 4) {
            out[o++] = c;
            out[o++] = c;
            out[o++] = c;
            out[o++] = c;
            out[o++] = (unsigned char)(run - 4);
            i += run;
        } else {
            while (run--) out[o++] = c, i++;
        }
    }
    return o;
}

static int bz_block_encode(bzbw_t *w, const unsigned char *raw, int raw_n, uint32_t *scrc) {
    unsigned char *rle = malloc((size_t)raw_n * 2 + 8);
    unsigned char *bwt;
    int *idx;
    int n, i, orig = 0;
    int used[256], nused = 0;
    unsigned char mtf[256];
    int *seq;
    int ns = 0;
    uint32_t crc;
    int alpha;
    if (!rle) return -1;
    crc = crc32_bz(raw, (size_t)raw_n);
    *scrc = ((*scrc << 1) | (*scrc >> 31)) ^ crc;
    n = rle1_encode(raw, raw_n, rle);
    if (n <= 0) {
        free(rle);
        return -1;
    }
    bwt = malloc((size_t)n);
    idx = malloc((size_t)n * sizeof(int));
    if (!bwt || !idx) {
        free(rle);
        free(bwt);
        free(idx);
        return -1;
    }
    for (i = 0; i < n; i++) idx[i] = i;
    cmp_rot_n = n;
    cmp_rot_s = rle;
    qsort(idx, (size_t)n, sizeof(int), cmp_rot);
    for (i = 0; i < n; i++) {
        bwt[i] = rle[(idx[i] + n - 1) % n];
        if (idx[i] == 0) orig = i;
    }
    memset(used, 0, sizeof(used));
    for (i = 0; i < n; i++) used[rle[i]] = 1;
    for (i = 0; i < 256; i++) nused += used[i];
    for (i = 0; i < 256; i++) mtf[i] = (unsigned char)i;
    /* compact mtf initial list to used bytes, in order */
    {
        int p = 0;
        for (i = 0; i < 256; i++) mtf[i] = 0;
        for (i = 0; i < 256; i++) if (used[i]) mtf[p++] = (unsigned char)i;
    }
    seq = malloc(((size_t)n * 2 + 16) * sizeof(int));
    if (!seq) {
        free(rle);
        free(bwt);
        free(idx);
        return -1;
    }
    {
        int run = 0;
        for (i = 0; i < n; i++) {
            int pos = 0;
            while (pos < nused && mtf[pos] != bwt[i]) pos++;
            if (pos == 0) run++;
            else {
                while (run > 0) {
                    run--;
                    seq[ns++] = run & 1;
                    run >>= 1;
                }
                seq[ns++] = pos + 1;
                {
                    unsigned char v = mtf[pos];
                    memmove(mtf + 1, mtf, (size_t)pos);
                    mtf[0] = v;
                }
            }
        }
        while (run > 0) {
            run--;
            seq[ns++] = run & 1;
            run >>= 1;
        }
    }
    alpha = nused + 2;
    seq[ns++] = alpha - 1;
    bz_bits(w, 0x314159, 24);
    bz_bits(w, 0x265359, 24);
    bz_bits(w, crc, 32);
    bz_bits(w, 0, 1);
    bz_bits(w, (unsigned)orig, 24);
    {
        unsigned map = 0;
        int g, k;
        for (g = 0; g < 16; g++) {
            for (k = 0; k < 16; k++) if (used[g * 16 + k]) map |= 1u << (15 - g);
        }
        bz_bits(w, map, 16);
        for (g = 0; g < 16; g++) {
            int any = 0;
            for (k = 0; k < 16; k++) if (used[g * 16 + k]) any = 1;
            if (any) {
                unsigned bits = 0;
                for (k = 0; k < 16; k++) if (used[g * 16 + k]) bits |= 1u << (15 - k);
                bz_bits(w, bits, 16);
            }
        }
    }
    bz_bits(w, 2, 3);
    {
        int nsel = (ns + 49) / 50;
        int s;
        bz_bits(w, (unsigned)nsel, 15);
        for (s = 0; s < nsel; s++) bz_bits(w, 0, 1);
    }
    {
        int t, s;
        for (t = 0; t < 2; t++) {
            bz_bits(w, 9, 5);
            for (s = 0; s < alpha; s++) bz_bits(w, 0, 1);
        }
    }
    for (i = 0; i < ns; i++) bz_bits(w, (unsigned)seq[i], 9);
    free(seq);
    free(rle);
    free(bwt);
    free(idx);
    return 0;
}

int lb_bz2_encode(const unsigned char *in, size_t n, unsigned char **out, size_t *outn) {
    bzbw_t w;
    uint32_t scrc = 0;
    size_t off = 0;
    memset(&w, 0, sizeof(w));
    bz_bits(&w, 'B', 8);
    bz_bits(&w, 'Z', 8);
    bz_bits(&w, 'h', 8);
    bz_bits(&w, '1', 8);
    while (off < n) {
        int chunk = (int)((n - off) > 8000 ? 8000 : (n - off));
        if (bz_block_encode(&w, in + off, chunk, &scrc) != 0) {
            free(w.out.p);
            return -1;
        }
        off += (size_t)chunk;
    }
    bz_bits(&w, 0x177245, 24);
    bz_bits(&w, 0x385090, 24);
    bz_bits(&w, scrc, 32);
    bz_flush(&w);
    *out = w.out.p ? w.out.p : calloc(1, 1);
    *outn = w.out.n;
    return *out ? 0 : -1;
}

static int bz_decode_sym(bzbr_t *r, const unsigned char *len, int alpha, int *sym) {
    int code = 0, first = 0, index = 0, L, i;
    int order[260];
    int no = 0;
    for (L = 1; L <= 20; L++)
        for (i = 0; i < alpha; i++)
            if (len[i] == L) order[no++] = i;
    for (L = 1; L <= 20; L++) {
        unsigned bit;
        int count = 0;
        if (bz_get(r, 1, &bit) != 0) return -1;
        code = (code << 1) | (int)bit;
        for (i = 0; i < alpha; i++) if (len[i] == L) count++;
        if (code - count < first) {
            int k = index + (code - first);
            if (k < 0 || k >= no) return -1;
            *sym = order[k];
            return 0;
        }
        index += count;
        first = (first + count) << 1;
    }
    return -1;
}

static int rle1_decode(const unsigned char *in, int n, buf_t *o) {
    int i = 0;
    while (i < n) {
        unsigned char c = in[i++];
        if (buf_byte(o, c) != 0) return -1;
        if (i < n && in[i] == c) {
            if (buf_byte(o, c) != 0) return -1;
            i++;
            if (i < n && in[i] == c) {
                if (buf_byte(o, c) != 0) return -1;
                i++;
                if (i < n && in[i] == c) {
                    int rep, k;
                    if (buf_byte(o, c) != 0) return -1;
                    i++;
                    if (i >= n) return -1;
                    rep = in[i++];
                    for (k = 0; k < rep; k++) if (buf_byte(o, c) != 0) return -1;
                }
            }
        }
    }
    return 0;
}

int lb_bz2_decode(const unsigned char *in, size_t n, unsigned char **out, size_t *outn) {
    bzbr_t r;
    buf_t o;
    unsigned hi, lo;
    if (n < 10 || in[0] != 'B' || in[1] != 'Z' || in[2] != 'h') return -1;
    memset(&r, 0, sizeof(r));
    memset(&o, 0, sizeof(o));
    r.p = in;
    r.n = n;
    r.bit = 32;
    for (;;) {
        unsigned crc, rnd, orig, map, v;
        int used[256], nused = 0, i, g, alpha, nGroups, nsel;
        unsigned char *sel;
        unsigned char lens[6][258];
        int groupNo = 0, groupPos = 0, group = 0;
        unsigned char mtf[256];
        unsigned char *block;
        int nb = 0, capb = 256000;
        int run = 0, runbit = 0;
        if (bz_get(&r, 24, &hi) != 0 || bz_get(&r, 24, &lo) != 0) {
            free(o.p);
            return -1;
        }
        if (hi == 0x177245 && lo == 0x385090) {
            unsigned scrc;
            size_t pos;
            if (bz_get(&r, 32, &scrc) != 0) {
                free(o.p);
                return -1;
            }
            (void)scrc;
            pos = (r.bit + 7) >> 3;
            if (pos + 4 <= n && in[pos] == 'B' && in[pos + 1] == 'Z' && in[pos + 2] == 'h') {
                r.bit = pos * 8 + 32; /* skip next BZhX header */
                continue;
            }
            break;
        }
        if (hi != 0x314159 || lo != 0x265359) {
            free(o.p);
            return -1;
        }
        if (bz_get(&r, 32, &crc) != 0 || bz_get(&r, 1, &rnd) != 0 || bz_get(&r, 24, &orig) != 0) {
            free(o.p);
            return -1;
        }
        (void)crc;
        memset(used, 0, sizeof(used));
        if (bz_get(&r, 16, &map) != 0) {
            free(o.p);
            return -1;
        }
        for (g = 0; g < 16; g++) {
            if (map & (1u << (15 - g))) {
                unsigned bits;
                if (bz_get(&r, 16, &bits) != 0) {
                    free(o.p);
                    return -1;
                }
                for (i = 0; i < 16; i++) if (bits & (1u << (15 - i))) used[g * 16 + i] = 1;
            }
        }
        for (i = 0; i < 256; i++) if (used[i]) nused++;
        alpha = nused + 2;
        if (bz_get(&r, 3, &v) != 0) {
            free(o.p);
            return -1;
        }
        nGroups = (int)v;
        if (nGroups < 2 || nGroups > 6) {
            free(o.p);
            return -1;
        }
        if (bz_get(&r, 15, &v) != 0) {
            free(o.p);
            return -1;
        }
        nsel = (int)v;
        sel = malloc((size_t)nsel + 1);
        if (!sel) {
            free(o.p);
            return -1;
        }
        {
            unsigned char pos[6];
            for (i = 0; i < nGroups; i++) pos[i] = (unsigned char)i;
            for (i = 0; i < nsel; i++) {
                int s = 0;
                unsigned bit;
                unsigned char tv;
                for (;;) {
                    if (bz_get(&r, 1, &bit) != 0) {
                        free(sel);
                        free(o.p);
                        return -1;
                    }
                    if (!bit) break;
                    s++;
                    if (s >= nGroups) {
                        free(sel);
                        free(o.p);
                        return -1;
                    }
                }
                sel[i] = pos[s];
                tv = pos[s];
                memmove(pos + 1, pos, (size_t)s);
                pos[0] = tv;
            }
        }
        for (g = 0; g < nGroups; g++) {
            unsigned curr;
            if (bz_get(&r, 5, &curr) != 0) {
                free(sel);
                free(o.p);
                return -1;
            }
            for (i = 0; i < alpha; i++) {
                for (;;) {
                    unsigned bit;
                    if (curr < 1 || curr > 20) {
                        free(sel);
                        free(o.p);
                        return -1;
                    }
                    if (bz_get(&r, 1, &bit) != 0) {
                        free(sel);
                        free(o.p);
                        return -1;
                    }
                    if (!bit) break;
                    if (bz_get(&r, 1, &bit) != 0) {
                        free(sel);
                        free(o.p);
                        return -1;
                    }
                    if (bit) curr--;
                    else curr++;
                }
                lens[g][i] = (unsigned char)curr;
            }
        }
        block = malloc((size_t)capb);
        if (!block) {
            free(sel);
            free(o.p);
            return -1;
        }
        {
            int p = 0;
            for (i = 0; i < 256; i++) if (used[i]) mtf[p++] = (unsigned char)i;
        }
        for (;;) {
            int sym = 0;
            if (groupPos == 0) {
                if (groupNo >= nsel) {
                    free(block);
                    free(sel);
                    free(o.p);
                    return -1;
                }
                group = sel[groupNo++];
                groupPos = 50;
            }
            groupPos--;
            if (bz_decode_sym(&r, lens[group], alpha, &sym) != 0) {
                free(block);
                free(sel);
                free(o.p);
                return -1;
            }
            if (sym == alpha - 1) break;
            if (sym <= 1) {
                run += (sym + 1) << runbit;
                runbit++;
                if (runbit > 30) {
                    free(block);
                    free(sel);
                    free(o.p);
                    return -1;
                }
            } else {
                while (run > 0 && nb < capb) {
                    block[nb++] = mtf[0];
                    run--;
                }
                runbit = 0;
                if (sym - 1 >= nused) {
                    free(block);
                    free(sel);
                    free(o.p);
                    return -1;
                }
                {
                    int at = sym - 1;
                    unsigned char ch = mtf[at];
                    memmove(mtf + 1, mtf, (size_t)at);
                    mtf[0] = ch;
                    if (nb < capb) block[nb++] = ch;
                }
            }
        }
        while (run > 0 && nb < capb) {
            block[nb++] = mtf[0];
            run--;
        }
        free(sel);
        if (nb <= 0 || orig >= (unsigned)nb) {
            free(block);
            free(o.p);
            return -1;
        }
        {
            int *next = malloc((size_t)nb * sizeof(int));
            int count[256];
            unsigned char *plain = malloc((size_t)nb);
            int t, sum = 0;
            if (!next || !plain) {
                free(next);
                free(plain);
                free(block);
                free(o.p);
                return -1;
            }
            memset(count, 0, sizeof(count));
            for (i = 0; i < nb; i++) count[block[i]]++;
            for (i = 0; i < 256; i++) {
                int c = count[i];
                count[i] = sum;
                sum += c;
            }
            for (i = 0; i < nb; i++) next[count[block[i]]++] = i;
            t = (int)orig;
            for (i = 0; i < nb; i++) {
                t = next[t];
                plain[i] = block[t];
            }
            if (rnd) {
                /* randomised blocks are unused by current bzip2 writers */
            }
            if (rle1_decode(plain, nb, &o) != 0) {
                free(next);
                free(plain);
                free(block);
                free(o.p);
                return -1;
            }
            free(next);
            free(plain);
        }
        free(block);
    }
    *out = o.p ? o.p : calloc(1, 1);
    *outn = o.n;
    return *out ? 0 : -1;
}

/* ---------------- LZMA ---------------- */

typedef struct {
    const unsigned char *p;
    size_t n, i;
    uint32_t range, code;
    int err;
} lzd_t;

static unsigned char lz_next(lzd_t *z) {
    if (z->i >= z->n) {
        z->err = 1;
        return 0;
    }
    return z->p[z->i++];
}

static void lz_norm(lzd_t *z) {
    while (z->range < 0x1000000u) {
        z->range <<= 8;
        z->code = (z->code << 8) | lz_next(z);
    }
}

static int lz_bit(lzd_t *z, uint16_t *prob) {
    uint32_t bound = (z->range >> 11) * (*prob);
    int bit;
    if (z->code < bound) {
        z->range = bound;
        *prob = (uint16_t)(*prob + ((2048 - *prob) >> 5));
        bit = 0;
    } else {
        z->range -= bound;
        z->code -= bound;
        *prob = (uint16_t)(*prob - (*prob >> 5));
        bit = 1;
    }
    lz_norm(z);
    return bit;
}

static unsigned lz_direct(lzd_t *z, int bits) {
    unsigned v = 0;
    while (bits-- > 0) {
        z->range >>= 1;
        z->code -= z->range;
        if (z->code & 0x80000000u) {
            z->code += z->range;
            v <<= 1;
        } else v = (v << 1) | 1;
        lz_norm(z);
    }
    return v;
}

static unsigned lz_tree(lzd_t *z, uint16_t *pr, int bits) {
    unsigned m = 1;
    int i;
    for (i = 0; i < bits; i++) m = (m << 1) | (unsigned)lz_bit(z, pr + m);
    return m - (1u << bits);
}

static unsigned lz_rtree(lzd_t *z, uint16_t *pr, int bits) {
    unsigned m = 1, v = 0;
    int i;
    for (i = 0; i < bits; i++) {
        int b = lz_bit(z, pr + m);
        m = (m << 1) | (unsigned)b;
        v |= (unsigned)b << i;
    }
    return v;
}

typedef struct {
    uint16_t *lit;
    size_t lit_n;
    unsigned lc, lp, pb;
    uint16_t isMatch[12][16];
    uint16_t isRep[12], isRepG0[12], isRepG1[12], isRepG2[12];
    uint16_t isRep0Long[12][16];
    uint16_t posSlot[4][64];
    uint16_t specPos[128];
    uint16_t alignPos[16];
    uint16_t lenChoice[2], lenLow[16][8], lenMid[16][8], lenHigh[256];
    uint16_t rChoice[2], rLow[16][8], rMid[16][8], rHigh[256];
    unsigned state, rep0, rep1, rep2, rep3;
    int ready;
} lzs_t;

static void lz_fill(uint16_t *p, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) p[i] = 1024;
}

static int lz_reset_probs(lzs_t *s) {
    size_t need = (size_t)0x300 << (s->lc + s->lp);
    free(s->lit);
    s->lit = malloc(need * sizeof(uint16_t));
    if (!s->lit) return -1;
    s->lit_n = need;
    lz_fill(s->lit, need);
    lz_fill(&s->isMatch[0][0], 12 * 16);
    lz_fill(s->isRep, 12);
    lz_fill(s->isRepG0, 12);
    lz_fill(s->isRepG1, 12);
    lz_fill(s->isRepG2, 12);
    lz_fill(&s->isRep0Long[0][0], 12 * 16);
    lz_fill(&s->posSlot[0][0], 4 * 64);
    lz_fill(s->specPos, 128);
    lz_fill(s->alignPos, 16);
    lz_fill(s->lenChoice, 2);
    lz_fill(&s->lenLow[0][0], 16 * 8);
    lz_fill(&s->lenMid[0][0], 16 * 8);
    lz_fill(s->lenHigh, 256);
    lz_fill(s->rChoice, 2);
    lz_fill(&s->rLow[0][0], 16 * 8);
    lz_fill(&s->rMid[0][0], 16 * 8);
    lz_fill(s->rHigh, 256);
    s->state = 0;
    s->rep0 = s->rep1 = s->rep2 = s->rep3 = 0;
    s->ready = 1;
    return 0;
}

static int lz_set_props(lzs_t *s, unsigned props) {
    if (props >= 9 * 5 * 5) return -1;
    s->lc = props % 9;
    s->lp = (props / 9) % 5;
    s->pb = props / (9 * 5);
    return lz_reset_probs(s);
}

static unsigned lz_len(lzd_t *z, uint16_t choice[2], uint16_t low[16][8], uint16_t mid[16][8],
                       uint16_t high[256], unsigned posState) {
    if (!lz_bit(z, &choice[0])) return lz_tree(z, low[posState], 3);
    if (!lz_bit(z, &choice[1])) return 8 + lz_tree(z, mid[posState], 3);
    return 16 + lz_tree(z, high, 8);
}

static int lz_decode_body(lzs_t *s, lzd_t *z, unsigned char *dict, size_t dict_cap, size_t *dn,
                          size_t want, int sized) {
    size_t produced = 0;
    while (!z->err) {
        unsigned posState;
        if (sized && produced >= want) break;
        if (*dn >= dict_cap) return -1;
        posState = (unsigned)(*dn) & ((1u << s->pb) - 1);
        {
            int ism = lz_bit(z, &s->isMatch[s->state][posState]);
            if (ism) goto as_match;
        }
        if (1) {
            unsigned prev = *dn ? dict[*dn - 1] : 0;
            unsigned litState = (((unsigned)*dn & ((1u << s->lp) - 1)) << s->lc) + (prev >> (8 - s->lc));
            uint16_t *pr = s->lit + litState * 0x300;
            unsigned sym = 1;
            if (s->state >= 7) {
                unsigned matchByte;
                unsigned offs = 0x100;
                if (s->rep0 >= *dn) return -1;
                matchByte = dict[*dn - s->rep0 - 1];
                do {
                    unsigned matchBit = (matchByte >> 7) & 1;
                    int bit;
                    matchByte <<= 1;
                    bit = lz_bit(z, pr + ((1 + matchBit) << 8) + sym);
                    sym = (sym << 1) | (unsigned)bit;
                    if (matchBit != (unsigned)bit) break;
                } while (sym < 0x100);
                while (sym < 0x100) sym = (sym << 1) | (unsigned)lz_bit(z, pr + sym);
                (void)offs;
            } else {
                while (sym < 0x100) {
                    int lb = lz_bit(z, pr + sym);
                    sym = (sym << 1) | (unsigned)lb;
                }
            }
            dict[(*dn)++] = (unsigned char)sym;
            produced++;
            s->state = s->state < 4 ? 0 : (s->state < 10 ? s->state - 3 : s->state - 6);
        } else {
            unsigned len, dist;
            as_match: ;
            {
                int isrep = lz_bit(z, &s->isRep[s->state]);
                if (!isrep) goto as_newmatch;
            }
            if (1) {
                if (!lz_bit(z, &s->isRepG0[s->state])) {
                    if (!lz_bit(z, &s->isRep0Long[s->state][posState])) {
                        s->state = s->state < 7 ? 9 : 11;
                        if (*dn == 0 || s->rep0 >= *dn) return -1;
                        dict[*dn] = dict[*dn - s->rep0 - 1];
                        (*dn)++;
                        produced++;
                        continue;
                    }
                } else {
                    unsigned d;
                    if (!lz_bit(z, &s->isRepG1[s->state])) d = s->rep1;
                    else {
                        if (!lz_bit(z, &s->isRepG2[s->state])) d = s->rep2;
                        else {
                            d = s->rep3;
                            s->rep3 = s->rep2;
                        }
                        s->rep2 = s->rep1;
                    }
                    s->rep1 = s->rep0;
                    s->rep0 = d;
                }
                len = lz_len(z, s->rChoice, s->rLow, s->rMid, s->rHigh, posState) + 2;
                s->state = s->state < 7 ? 8 : 11;
            } else {
                unsigned slot, lenState;
                as_newmatch: ;
                s->rep3 = s->rep2;
                s->rep2 = s->rep1;
                s->rep1 = s->rep0;
                len = lz_len(z, s->lenChoice, s->lenLow, s->lenMid, s->lenHigh, posState) + 2;
                s->state = s->state < 7 ? 7 : 10;
                lenState = len - 2;
                if (lenState > 3) lenState = 3;
                slot = lz_tree(z, s->posSlot[lenState], 6);
                if (slot < 4) dist = slot;
                else {
                    unsigned bits = (slot >> 1) - 1;
                    dist = (2 | (slot & 1)) << bits;
                    if (slot < 14) dist += lz_rtree(z, s->specPos + dist - slot, (int)bits);
                    else {
                        dist += lz_direct(z, (int)bits - 4) << 4;
                        dist += lz_rtree(z, s->alignPos, 4);
                    }
                }
                s->rep0 = dist;
                if (s->rep0 == 0xffffffffu) break;
            }
            while (len-- && !(sized && produced >= want)) {
                if (*dn >= dict_cap || s->rep0 >= *dn) return -1;
                dict[*dn] = dict[*dn - s->rep0 - 1];
                (*dn)++;
                produced++;
            }
        }
        if (!sized && produced > 64u * 1024u * 1024u) return -1;
    }
    return z->err ? -1 : 0;
}

int lb_lzma_decode(const unsigned char *in, size_t n, unsigned char **out, size_t *outn) {
    uint64_t usize = 0;
    int i, sized;
    lzs_t s;
    lzd_t z;
    unsigned char *dst;
    size_t dn = 0, cap;
    if (n < 13) return -1;
    for (i = 0; i < 8; i++) usize |= (uint64_t)in[5 + i] << (8 * i);
    sized = usize != ~0ULL;
    if (sized && usize > 64ULL * 1024 * 1024) return -1;
    cap = sized ? (size_t)usize + 1 : n * 16 + 65536;
    if (cap < 64) cap = 64;
    dst = malloc(cap);
    if (!dst) return -1;
    memset(&s, 0, sizeof(s));
    if (lz_set_props(&s, in[0]) != 0) {
        free(dst);
        return -1;
    }
    memset(&z, 0, sizeof(z));
    z.p = in + 13;
    z.n = n - 13;
    z.range = 0xffffffffu;
    for (i = 0; i < 5; i++) z.code = (z.code << 8) | lz_next(&z);
    if (lz_decode_body(&s, &z, dst, cap, &dn, (size_t)usize, sized) != 0) {
        free(s.lit);
        free(dst);
        return -1;
    }
    free(s.lit);
    *out = dst;
    *outn = dn;
    return 0;
}

typedef struct {
    buf_t out;
    uint64_t low;
    uint32_t range;
    unsigned cache;
    unsigned cache_size;
} lze_t;

static int lze_shift(lze_t *e) {
    if ((unsigned)(e->low >> 32) != 0 || (uint32_t)e->low < 0xff000000u) {
        unsigned temp = e->cache;
        do {
            if (buf_byte(&e->out, (unsigned char)(temp + (unsigned)(e->low >> 32))) != 0) return -1;
            temp = 0xff;
        } while (--e->cache_size);
        e->cache = (unsigned)((uint32_t)e->low >> 24);
    }
    e->cache_size++;
    e->low = (uint32_t)e->low << 8;
    return 0;
}

static int lze_bit(lze_t *e, uint16_t *prob, int bit) {
    uint32_t bound = (e->range >> 11) * (*prob);
    if (!bit) {
        e->range = bound;
        *prob = (uint16_t)(*prob + ((2048 - *prob) >> 5));
    } else {
        e->low += bound;
        e->range -= bound;
        *prob = (uint16_t)(*prob - (*prob >> 5));
    }
    while (e->range < 0x1000000u) {
        e->range <<= 8;
        if (lze_shift(e) != 0) return -1;
    }
    return 0;
}

int lb_lzma_encode(const unsigned char *in, size_t n, unsigned char **out, size_t *outn) {
    lze_t e;
    uint16_t isMatch[12 * 16];
    uint16_t *lit;
    size_t lit_n = (size_t)0x300 << 3;
    size_t i;
    int k;
    memset(&e, 0, sizeof(e));
    e.range = 0xffffffffu;
    e.cache_size = 1;
    for (k = 0; k < 12 * 16; k++) isMatch[k] = 1024;
    lit = malloc(lit_n * sizeof(uint16_t));
    if (!lit) return -1;
    for (i = 0; i < lit_n; i++) lit[i] = 1024;
    for (i = 0; i < n; i++) {
        unsigned posState = (unsigned)i & 3;
        unsigned prev = i ? in[i - 1] : 0;
        unsigned litState = prev >> 5;
        uint16_t *pr = lit + litState * 0x300;
        unsigned ctx = 1;
        int b;
        lze_bit(&e, &isMatch[posState], 0);
        for (b = 7; b >= 0; b--) {
            int bit = (in[i] >> b) & 1;
            lze_bit(&e, pr + ctx, bit);
            ctx = (ctx << 1) | (unsigned)bit;
        }
    }
    for (k = 0; k < 5; k++) lze_shift(&e);
    {
        unsigned char *buf = malloc(13 + e.out.n);
        if (!buf) {
            free(lit);
            free(e.out.p);
            return -1;
        }
        buf[0] = 0x5d;
        buf[1] = 0;
        buf[2] = 0x01;
        buf[3] = 0;
        buf[4] = 0;
        for (k = 0; k < 8; k++) buf[5 + k] = (unsigned char)((uint64_t)n >> (8 * k));
        if (e.out.n) memcpy(buf + 13, e.out.p, e.out.n);
        *out = buf;
        *outn = 13 + e.out.n;
    }
    free(lit);
    free(e.out.p);
    return 0;
}

/* ---------------- xz ---------------- */

static void put_u32le(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16);
    p[3] = (unsigned char)(v >> 24);
}

static uint32_t get_u32le(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int xz_varint(buf_t *b, uint64_t v) {
    unsigned char tmp[10];
    int n = 0;
    do {
        tmp[n] = (unsigned char)(v & 0x7f);
        v >>= 7;
        if (v) tmp[n] |= 0x80;
        n++;
    } while (v);
    return buf_put(b, tmp, (size_t)n);
}

static int xz_read_varint(const unsigned char *p, size_t n, size_t *off, uint64_t *v) {
    uint64_t x = 0;
    int shift = 0;
    while (*off < n && shift < 63) {
        unsigned char c = p[(*off)++];
        x |= (uint64_t)(c & 0x7f) << shift;
        if ((c & 0x80) == 0) {
            *v = x;
            return 0;
        }
        shift += 7;
    }
    return -1;
}

static int lzma2_decode(const unsigned char *in, size_t n, unsigned char **out, size_t *outn,
                        size_t *consumed) {
    size_t off = 0;
    buf_t o;
    lzs_t s;
    int have_props = 0;
    if (consumed) *consumed = 0;
    memset(&o, 0, sizeof(o));
    memset(&s, 0, sizeof(s));
    while (off < n) {
        unsigned char ctl = in[off++];
        if (ctl == 0) break;
        if (ctl == 1 || ctl == 2) {
            unsigned usize;
            if (off + 2 > n) goto fail;
            usize = ((unsigned)in[off] << 8) | in[off + 1];
            off += 2;
            usize += 1;
            if (off + usize > n) goto fail;
            if (buf_put(&o, in + off, usize) != 0) goto fail;
            off += usize;
            if (ctl == 1) {
                free(s.lit);
                memset(&s, 0, sizeof(s));
                have_props = 0;
            }
            continue;
        }
        if (ctl < 0x80) goto fail;
        {
            unsigned usize, csize, reset;
            size_t before = o.n;
            size_t dn;
            lzd_t z;
            int i;
            if (off + 4 > n) goto fail;
            usize = (((unsigned)(ctl & 0x1f)) << 16) | ((unsigned)in[off] << 8) | in[off + 1];
            off += 2;
            usize += 1;
            csize = ((unsigned)in[off] << 8) | in[off + 1];
            off += 2;
            csize += 1;
            reset = (ctl >> 5) & 3;
            if (reset >= 2) {
                if (off >= n) goto fail;
                if (lz_set_props(&s, in[off++]) != 0) goto fail;
                have_props = 1;
            } else if (reset == 1) {
                if (!have_props) goto fail;
                if (lz_reset_probs(&s) != 0) goto fail;
            } else if (!s.ready) goto fail;
            if (off + csize > n) goto fail;
            if (o.n + usize + 1 > o.cap) {
                size_t nc = o.cap ? o.cap * 2 : 4096;
                unsigned char *np;
                while (nc < o.n + usize + 1) nc *= 2;
                np = realloc(o.p, nc);
                if (!np) goto fail;
                o.p = np;
                o.cap = nc;
            }
            /* decode into a growing dictionary that is the whole output */
            {
                unsigned char *dict;
                size_t dict_n = o.n;
                dict = malloc(o.n + usize + 1);
                if (!dict) goto fail;
                if (o.n) memcpy(dict, o.p, o.n);
                memset(&z, 0, sizeof(z));
                z.p = in + off;
                z.n = csize;
                z.range = 0xffffffffu;
                for (i = 0; i < 5; i++) z.code = (z.code << 8) | lz_next(&z);
                dn = dict_n;
                if (reset == 0) {
                    /* keep state */
                }
                if (lz_decode_body(&s, &z, dict, dict_n + usize + 1, &dn, usize, 1) != 0 ||
                    dn != dict_n + usize) {
                    free(dict);
                    goto fail;
                }
                if (buf_put(&o, dict + dict_n, usize) != 0) {
                    free(dict);
                    goto fail;
                }
                free(dict);
            }
            (void)before;
            off += csize;
        }
    }
    free(s.lit);
    if (consumed) *consumed = off;
    *out = o.p ? o.p : calloc(1, 1);
    *outn = o.n;
    return *out ? 0 : -1;
fail:
    free(s.lit);
    free(o.p);
    return -1;
}

/* Read first Block Unpadded Size from Stream Index (footer-backed). */
static int xz_first_unpadded(const unsigned char *in, size_t n, uint64_t *unpadded) {
    uint32_t backward;
    size_t index_size, idx, end, p;
    uint64_t nrec, up, uc;
    if (!in || !unpadded || n < 24) return -1;
    if (in[n - 2] != 'Y' || in[n - 1] != 'Z') return -1;
    backward = get_u32le(in + n - 8);
    index_size = ((size_t)backward + 1u) * 4u;
    if (index_size < 8 || n < 12 + index_size) return -1;
    idx = n - 12 - index_size;
    if (in[idx] != 0) return -1;
    end = idx + index_size - 4; /* exclude Index CRC32 */
    p = idx + 1;
    if (xz_read_varint(in, end, &p, &nrec) != 0 || nrec < 1) return -1;
    if (xz_read_varint(in, end, &p, &up) != 0) return -1;
    if (xz_read_varint(in, end, &p, &uc) != 0) return -1;
    (void)uc;
    *unpadded = up;
    return 0;
}

static size_t xz_check_size(unsigned check) {
    if (check == 1) return 4;
    if (check == 4) return 8;
    if (check == 10) return 32;
    return 0;
}

int lb_xz_decode(const unsigned char *in, size_t n, unsigned char **out, size_t *outn) {
    size_t off;
    size_t stream_base = 0;
    buf_t o;
    if (n < 12 || in[0] != 0xfd || in[1] != '7' || in[2] != 'z' || in[3] != 'X' || in[4] != 'Z' || in[5] != 0)
        return -1;
    off = 12;
    memset(&o, 0, sizeof(o));
    while (off < n) {
        unsigned hsize, flags, nfilters;
        size_t hstart = off;
        uint64_t comp_size = 0, uncomp_size = 0;
        int have_c = 0, have_u = 0;
        unsigned filter_id = 0;
        size_t data_start, data_len, pad;
        unsigned check;
        if (in[off] == 0) {
            /* Index starts here; locate Stream Footer (... YZ) and continue if concatenated. */
            size_t p;
            int more = 0;
            for (p = off + 8; p + 2 <= n; p++) {
                if (in[p] == 'Y' && in[p + 1] == 'Z' && p >= 10) {
                    size_t foot = p - 10;
                    if (foot >= off && foot + 12 <= n) {
                        off = foot + 12;
                        if (off + 6 <= n && in[off] == 0xfd && in[off + 1] == '7' && in[off + 2] == 'z' &&
                            in[off + 3] == 'X' && in[off + 4] == 'Z' && in[off + 5] == 0) {
                            stream_base = off;
                            off += 12;
                            more = 1;
                        }
                        break;
                    }
                }
            }
            if (more) continue;
            break;
        }
        check = in[stream_base + 7] & 0x0f;
        hsize = ((unsigned)in[off] + 1) * 4;
        if (off + hsize > n || hsize < 8) {
            free(o.p);
            return -1;
        }
        flags = in[off + 1];
        nfilters = (flags & 3) + 1;
        {
            size_t p = off + 2;
            size_t hend = off + hsize - 4;
            if (flags & 0x40) {
                have_c = 1;
                if (xz_read_varint(in, hend, &p, &comp_size) != 0) {
                    free(o.p);
                    return -1;
                }
            }
            if (flags & 0x80) {
                have_u = 1;
                if (xz_read_varint(in, hend, &p, &uncomp_size) != 0) {
                    free(o.p);
                    return -1;
                }
            }
            if (nfilters != 1) {
                free(o.p);
                return -1;
            }
            {
                uint64_t fid, psz;
                if (xz_read_varint(in, hend, &p, &fid) != 0 || xz_read_varint(in, hend, &p, &psz) != 0) {
                    free(o.p);
                    return -1;
                }
                filter_id = (unsigned)fid;
                p += (size_t)psz;
            }
        }
        off += hsize;
        data_start = off;
        if (have_c) {
            data_len = (size_t)comp_size;
        } else if (filter_id == 0x21) {
            unsigned char *tmp = NULL;
            size_t tn = 0, consumed = 0;
            if (lzma2_decode(in + data_start, n - data_start, &tmp, &tn, &consumed) != 0) {
                free(o.p);
                return -1;
            }
            free(tmp);
            data_len = consumed;
        } else if (stream_base == 0) {
            /* System xz may omit Compressed Size; use Index Unpadded Size. */
            uint64_t unpadded = 0;
            size_t check_sz = xz_check_size(check);
            if (xz_first_unpadded(in, n, &unpadded) == 0 && unpadded > (uint64_t)hsize + check_sz) {
                data_len = (size_t)(unpadded - (uint64_t)hsize - check_sz);
            } else {
                free(o.p);
                return -1;
            }
        } else {
            free(o.p);
            return -1;
        }
        if (data_start + data_len > n) {
            free(o.p);
            return -1;
        }
        if (filter_id == 0x21) {
            unsigned char *plain = NULL;
            size_t pn = 0;
            if (lzma2_decode(in + data_start, data_len, &plain, &pn, NULL) != 0) {
                free(o.p);
                return -1;
            }
            if (have_u && pn != (size_t)uncomp_size) {
                free(plain);
                free(o.p);
                return -1;
            }
            if (check == 1 && data_start + data_len + ((4 - (data_len % 4)) % 4) + 4 <= n) {
                size_t cpos = data_start + data_len + ((4 - (data_len % 4)) % 4);
                if (get_u32le(in + cpos) != crc32_ieee(plain, pn)) {
                    free(plain);
                    free(o.p);
                    return -1;
                }
            }
            if (buf_put(&o, plain, pn) != 0) {
                free(plain);
                free(o.p);
                return -1;
            }
            free(plain);
        } else {
            free(o.p);
            return -1;
        }
        off = data_start + data_len;
        pad = (4 - (data_len % 4)) % 4;
        off += pad;
        if (check == 1) off += 4;
        else if (check == 4) off += 8;
        else if (check == 10) off += 32;
        (void)hstart;
    }
    *out = o.p ? o.p : calloc(1, 1);
    *outn = o.n;
    return *out ? 0 : -1;
}

int lb_xz_encode(const unsigned char *in, size_t n, unsigned char **out, size_t *outn) {
    buf_t all, block, index, hdr;
    unsigned char tmp[16];
    unsigned char bh[16];
    size_t bh_n;
    size_t data_n;
    size_t pad;
    uint32_t crc;
    memset(&all, 0, sizeof(all));
    memset(&block, 0, sizeof(block));
    memset(&index, 0, sizeof(index));
    memset(&hdr, 0, sizeof(hdr));

    /* LZMA2 uncompressed chunks */
    {
        size_t off = 0;
        int first = 1;
        if (n == 0) {
            buf_byte(&block, 0);
        }
        while (off < n) {
            size_t chunk = n - off;
            unsigned sz;
            if (chunk > 65536) chunk = 65536;
            sz = (unsigned)chunk - 1;
            buf_byte(&block, first ? 1 : 2);
            buf_byte(&block, (unsigned char)(sz >> 8));
            buf_byte(&block, (unsigned char)sz);
            buf_put(&block, in + off, chunk);
            off += chunk;
            first = 0;
        }
        if (n) buf_byte(&block, 0);
    }
    data_n = block.n;

    /* block header: size, flags, filter 0x21, props size 1, props 0x10? dict */
    memset(bh, 0, sizeof(bh));
    bh[1] = 0x40; /* compressed size present */
    {
        buf_t hs;
        memset(&hs, 0, sizeof(hs));
        buf_byte(&hs, 0);
        buf_byte(&hs, 0x40);
        xz_varint(&hs, data_n);
        xz_varint(&hs, 0x21);
        xz_varint(&hs, 1);
        buf_byte(&hs, 0x10);
        while ((hs.n + 4) % 4) buf_byte(&hs, 0);
        bh_n = hs.n + 4;
        hs.p[0] = (unsigned char)(bh_n / 4 - 1);
        crc = crc32_ieee(hs.p, hs.n);
        buf_put(&all, hs.p, hs.n);
        put_u32le(tmp, crc);
        buf_put(&all, tmp, 4);
        free(hs.p);
    }
    buf_put(&all, block.p, block.n);
    pad = (4 - (data_n % 4)) % 4;
    while (pad--) buf_byte(&all, 0);
    crc = crc32_ieee(in, n);
    put_u32le(tmp, crc);
    buf_put(&all, tmp, 4);

    buf_byte(&index, 0);
    xz_varint(&index, 1);
    xz_varint(&index, bh_n + data_n + 4);
    xz_varint(&index, n);
    while (index.n % 4) buf_byte(&index, 0);
    crc = crc32_ieee(index.p, index.n);
    put_u32le(tmp, crc);
    buf_put(&index, tmp, 4);

    {
        buf_t file;
        unsigned char flags[2] = {0, 1};
        size_t index_size = index.n;
        memset(&file, 0, sizeof(file));
        buf_put(&file, "\xfd\x37zXZ\x00", 6);
        buf_put(&file, flags, 2);
        crc = crc32_ieee(flags, 2);
        put_u32le(tmp, crc);
        buf_put(&file, tmp, 4);
        buf_put(&file, all.p, all.n);
        buf_put(&file, index.p, index.n);
        {
            unsigned char foot[6];
            put_u32le(foot, (uint32_t)(index_size / 4 - 1));
            foot[4] = 0;
            foot[5] = 1;
            crc = crc32_ieee(foot, 6);
            put_u32le(tmp, crc);
            buf_put(&file, tmp, 4);
            buf_put(&file, foot, 6);
            buf_put(&file, "YZ", 2);
        }
        *out = file.p;
        *outn = file.n;
    }
    free(all.p);
    free(block.p);
    free(index.p);
    free(hdr.p);
    return 0;
}

/* ---------------- LZO / lzop ---------------- */

static int lzo1x_decode(const unsigned char *in, size_t in_n, unsigned char *out, size_t out_cap, size_t *out_n) {
    size_t ip = 0, op = 0;
    unsigned state = 0;
    unsigned t;
    if (in_n == 0) {
        *out_n = 0;
        return 0;
    }
    t = in[ip];
    if (t >= 18 && t <= 21) {
        state = t - 17;
        ip++;
        while (state && ip < in_n && op < out_cap) {
            out[op++] = in[ip++];
            state--;
        }
        state = t - 17;
    } else if (t >= 22) {
        unsigned len = t - 17;
        ip++;
        while (len && ip < in_n && op < out_cap) {
            out[op++] = in[ip++];
            len--;
        }
        state = 4;
    }

    for (;;) {
        unsigned len, dist, trail;
        if (ip >= in_n) return -1;
        t = in[ip++];
        if (t < 16) {
            if (state == 0) {
                len = t;
                if (len == 0) {
                    unsigned zeros = 0;
                    while (ip < in_n && in[ip] == 0) {
                        zeros++;
                        ip++;
                    }
                    if (ip >= in_n) return -1;
                    len = 15 + zeros * 255 + in[ip++];
                }
                len += 3;
                state = 4;
                while (len--) {
                    if (ip >= in_n || op >= out_cap) return -1;
                    out[op++] = in[ip++];
                }
                continue;
            } else if (state < 4) {
                if (ip >= in_n) return -1;
                dist = ((unsigned)in[ip++] << 2) + (t >> 2) + 1;
                trail = t & 3;
                len = 2;
            } else {
                if (ip >= in_n) return -1;
                dist = ((unsigned)in[ip++] << 2) + (t >> 2) + 2049;
                trail = t & 3;
                len = 3;
            }
        } else if (t < 32) {
            unsigned le;
            len = t & 7;
            if (len == 0) {
                unsigned zeros = 0;
                while (ip < in_n && in[ip] == 0) {
                    zeros++;
                    ip++;
                }
                if (ip >= in_n) return -1;
                len = 7 + zeros * 255 + in[ip++];
            }
            len += 2;
            if (ip + 2 > in_n) return -1;
            le = (unsigned)in[ip] | ((unsigned)in[ip + 1] << 8);
            ip += 2;
            dist = 16384 + ((t & 8) << 11) + (le >> 2);
            trail = le & 3;
            if (dist == 16384) {
                *out_n = op;
                return 0;
            }
        } else if (t < 64) {
            unsigned le;
            len = t & 31;
            if (len == 0) {
                unsigned zeros = 0;
                while (ip < in_n && in[ip] == 0) {
                    zeros++;
                    ip++;
                }
                if (ip >= in_n) return -1;
                len = 31 + zeros * 255 + in[ip++];
            }
            len += 2;
            if (ip + 2 > in_n) return -1;
            le = (unsigned)in[ip] | ((unsigned)in[ip + 1] << 8);
            ip += 2;
            dist = (le >> 2) + 1;
            trail = le & 3;
        } else if (t < 128) {
            if (ip >= in_n) return -1;
            len = 3 + ((t >> 5) & 1);
            dist = ((unsigned)in[ip++] << 3) + ((t >> 2) & 7) + 1;
            trail = t & 3;
        } else {
            if (ip >= in_n) return -1;
            len = 5 + ((t >> 5) & 3);
            dist = ((unsigned)in[ip++] << 3) + ((t >> 2) & 7) + 1;
            trail = t & 3;
        }
        if (dist == 0 || dist > op || op + len > out_cap) return -1;
        while (len--) {
            out[op] = out[op - dist];
            op++;
        }
        state = trail;
        while (trail--) {
            if (ip >= in_n || op >= out_cap) return -1;
            out[op++] = in[ip++];
        }
    }
}

static void put_u32be(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}

static uint32_t get_u32be2(const unsigned char *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void put_u16be(unsigned char *p, unsigned v) {
    p[0] = (unsigned char)(v >> 8);
    p[1] = (unsigned char)v;
}

int lb_lzop_encode(const unsigned char *in, size_t n, unsigned char **out, size_t *outn) {
    buf_t b;
    unsigned char hdr[64];
    size_t hn = 0;
    uint32_t flags = 0x1;
    memset(&b, 0, sizeof(b));
    buf_put(&b, "\x89LZO\x00\x0d\x0a\x1a\x0a", 9);
    put_u16be(hdr + hn, 0x1030); hn += 2;
    put_u16be(hdr + hn, 0x20a0); hn += 2;
    put_u16be(hdr + hn, 0x0940); hn += 2;
    hdr[hn++] = 1;
    hdr[hn++] = 3;
    put_u32be(hdr + hn, flags); hn += 4;
    put_u32be(hdr + hn, 0644); hn += 4;
    put_u32be(hdr + hn, 0); hn += 4;
    put_u32be(hdr + hn, 0); hn += 4;
    hdr[hn++] = 0;
    buf_put(&b, hdr, hn);
    {
        unsigned char sum[4];
        put_u32be(sum, adler32_buf(hdr, hn));
        buf_put(&b, sum, 4);
    }
    {
        size_t off = 0;
        if (n == 0) {
            /* still write end marker */
        }
        while (off < n) {
            size_t chunk = n - off;
            unsigned char rec[12];
            if (chunk > 65536) chunk = 65536;
            put_u32be(rec, (uint32_t)chunk);
            put_u32be(rec + 4, (uint32_t)chunk);
            put_u32be(rec + 8, adler32_buf(in + off, chunk));
            buf_put(&b, rec, 12);
            buf_put(&b, in + off, chunk);
            off += chunk;
        }
        {
            unsigned char z[4] = {0, 0, 0, 0};
            buf_put(&b, z, 4);
        }
    }
    *out = b.p;
    *outn = b.n;
    return 0;
}

int lb_lzop_decode(const unsigned char *in, size_t n, unsigned char **out, size_t *outn) {
    size_t off = 9;
    unsigned version, flags;
    unsigned char *dst = NULL;
    size_t dn = 0, cap = 0;
    if (n < 9 || in[0] != 0x89 || in[1] != 'L' || in[2] != 'Z' || in[3] != 'O' || in[4] != 0) return -1;
    if (off + 2 > n) return -1;
    version = ((unsigned)in[off] << 8) | in[off + 1];
    off += 2;
    if (off + 2 > n) return -1;
    off += 2; /* lib version */
    if (version >= 0x0940) {
        if (off + 2 > n) return -1;
        off += 2;
    }
    if (off >= n) return -1;
    off += 1; /* method */
    if (version >= 0x0940) {
        if (off >= n) return -1;
        off += 1;
    }
    if (off + 4 > n) return -1;
    flags = get_u32be2(in + off);
    off += 4;
    if (flags & 0x800) {
        if (off + 4 > n) return -1;
        off += 4;
    }
    if (off + 4 > n) return -1;
    off += 4; /* mode */
    if (off + 4 > n) return -1;
    off += 4; /* mtime */
    if (version >= 0x0940) {
        if (off + 4 > n) return -1;
        off += 4;
    }
    if (off >= n) return -1;
    {
        unsigned namelen = in[off++];
        if (off + namelen + 4 > n) return -1;
        off += namelen + 4;
    }
    if (flags & 0x40) {
        uint32_t extra;
        if (off + 4 > n) return -1;
        extra = get_u32be2(in + off);
        off += 4 + extra + 4;
        if (off > n) return -1;
    }
    for (;;) {
        uint32_t usize, csize;
        const unsigned char *payload;
        if (off + 4 > n) {
            free(dst);
            return -1;
        }
        usize = get_u32be2(in + off);
        off += 4;
        if (usize == 0) break;
        if (off + 4 > n) {
            free(dst);
            return -1;
        }
        csize = get_u32be2(in + off);
        off += 4;
        if (flags & 0x1) off += 4;
        if (flags & 0x100) off += 4;
        if (csize != usize) {
            if (flags & 0x2) off += 4;
            if (flags & 0x200) off += 4;
        }
        if (off + csize > n || usize > 64u * 1024u * 1024u) {
            free(dst);
            return -1;
        }
        payload = in + off;
        off += csize;
        if (dn + usize + 1 > cap) {
            size_t nc = cap ? cap * 2 : 4096;
            unsigned char *np;
            while (nc < dn + usize + 1) nc *= 2;
            np = realloc(dst, nc);
            if (!np) {
                free(dst);
                return -1;
            }
            dst = np;
            cap = nc;
        }
        if (csize == usize) {
            memcpy(dst + dn, payload, usize);
        } else if (csize > usize) {
            memcpy(dst + dn, payload, usize);
        } else {
            size_t produced = 0;
            if (lzo1x_decode(payload, csize, dst + dn, usize, &produced) != 0 || produced != usize) {
                free(dst);
                return -1;
            }
        }
        dn += usize;
    }
    *out = dst ? dst : calloc(1, 1);
    *outn = dn;
    return *out ? 0 : -1;
}
