#include "internal.h"
#include "compress.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <zlib.h>

/* ------------------------------------------------------------------ CRC32 / zlib */

#include <zlib.h>

uint32_t lb_crc32_buf(const unsigned char *p, size_t n) {
    return (uint32_t)crc32(0L, p, (uInt)n);
}

/* -------------------------------------------------------------- byte buffers */

/* lb_mbuf_t declared in compress.h */

int lb_mbuf_put(lb_mbuf_t *b, const void *data, size_t n) {
    if (b->n + n > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 65536;
        unsigned char *np;
        while (nc < b->n + n) nc *= 2;
        np = realloc(b->p, nc);
        if (!np) return -1;
        b->p = np;
        b->cap = nc;
    }
    if (n) memcpy(b->p + b->n, data, n);
    b->n += n;
    return 0;
}

int lb_mbuf_byte(lb_mbuf_t *b, unsigned char c) { return lb_mbuf_put(b, &c, 1); }

/* ---------------------------------------------------------------- deflate/inflate via zlib */

int lb_deflate_raw(const unsigned char *in, size_t n, lb_mbuf_t *out, int level) {
    z_stream zs;
    unsigned char chunk[16384];
    int rc;
    memset(&zs, 0, sizeof(zs));
    if (level < 1) level = 1;
    if (level > 9) level = 9;
    if (deflateInit2(&zs, level, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
        return -1;
    zs.next_in = (Bytef *)(void *)in;
    zs.avail_in = (uInt)n;
    do {
        zs.next_out = chunk;
        zs.avail_out = sizeof(chunk);
        rc = deflate(&zs, Z_FINISH);
        if (rc != Z_OK && rc != Z_STREAM_END) {
            deflateEnd(&zs);
            return -1;
        }
        if (lb_mbuf_put(out, chunk, sizeof(chunk) - zs.avail_out) != 0) {
            deflateEnd(&zs);
            return -1;
        }
    } while (rc != Z_STREAM_END);
    deflateEnd(&zs);
    return 0;
}

int lb_inflate_zlib_raw(const unsigned char *in, size_t n, lb_mbuf_t *out) {
    return lb_inflate_zlib_raw_ex(in, n, out, NULL);
}

int lb_inflate_zlib_raw_ex(const unsigned char *in, size_t n, lb_mbuf_t *out, size_t *consumed) {
    z_stream zs;
    unsigned char chunk[16384];
    int rc;
    memset(&zs, 0, sizeof(zs));
    if (consumed) *consumed = 0;
    if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) return -1;
    zs.next_in = (Bytef *)(void *)in;
    zs.avail_in = (uInt)n;
    do {
        zs.next_out = chunk;
        zs.avail_out = sizeof(chunk);
        rc = inflate(&zs, Z_NO_FLUSH);
        if (rc != Z_OK && rc != Z_STREAM_END) {
            inflateEnd(&zs);
            return -1;
        }
        if (lb_mbuf_put(out, chunk, sizeof(chunk) - zs.avail_out) != 0) {
            inflateEnd(&zs);
            return -1;
        }
    } while (rc != Z_STREAM_END);
    if (consumed) *consumed = (size_t)zs.total_in;
    inflateEnd(&zs);
    return 0;
}

int lb_read_all_fd(int fd, lb_mbuf_t *b) {
    char chunk[32768];
    for (;;) {
        int r = lb_read(fd, chunk, sizeof(chunk));
        if (r < 0) return -1;
        if (r == 0) return 0;
        if (lb_mbuf_put(b, chunk, (size_t)r) != 0) return -1;
    }
}

int lb_write_all_fd(int fd, const void *p, size_t n) { return lb_write_all(fd, p, n); }

void lb_put_u32le_c(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)(v & 0xff);
    p[1] = (unsigned char)((v >> 8) & 0xff);
    p[2] = (unsigned char)((v >> 16) & 0xff);
    p[3] = (unsigned char)((v >> 24) & 0xff);
}

uint32_t lb_get_u32le_c(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* ------------------------------------------------------------------ gzip */

static int lb_gz_compress_buf(const unsigned char *in, size_t n, lb_mbuf_t *out) {
    return lb_gz_compress(in, n, out, 6);
}

int lb_gz_compress(const unsigned char *in, size_t n, lb_mbuf_t *out, int level) {
    unsigned char hdr[10] = {0x1f, 0x8b, 8, 0, 0, 0, 0, 0, 0, 3};
    unsigned char tail[8];
    lb_mbuf_t body;
    if (level < 1) level = 1;
    if (level > 9) level = 9;
    hdr[8] = (unsigned char)(level <= 2 ? 4 : (level >= 8 ? 2 : 0));
    memset(&body, 0, sizeof(body));
    if (lb_mbuf_put(out, hdr, sizeof(hdr)) != 0) return -1;
    if (lb_deflate_raw(in, n, &body, level) != 0) return -1;
    if (lb_mbuf_put(out, body.p, body.n) != 0) {
        free(body.p);
        return -1;
    }
    free(body.p);
    lb_put_u32le_c(tail, lb_crc32_buf(in, n));
    lb_put_u32le_c(tail + 4, (uint32_t)(n & 0xffffffffu));
    return lb_mbuf_put(out, tail, sizeof(tail));
}

int lb_gz_decompress(const unsigned char *in, size_t n, lb_mbuf_t *out) {
    size_t pos = 0;
    int any = 0;
    while (pos + 18 <= n && in[pos] == 0x1f && in[pos + 1] == 0x8b && in[pos + 2] == 8) {
        size_t off = pos + 10;
        size_t raw_used = 0;
        size_t out_before = out->n;
        int flags = in[pos + 3];
        if (flags & 4) { /* FEXTRA */
            size_t xlen;
            if (off + 2 > n) return -1;
            xlen = (size_t)in[off] | ((size_t)in[off + 1] << 8);
            off += 2 + xlen;
        }
        if (flags & 8) { /* FNAME */
            while (off < n && in[off]) off++;
            off++;
        }
        if (flags & 16) { /* FCOMMENT */
            while (off < n && in[off]) off++;
            off++;
        }
        if (flags & 2) off += 2; /* FHCRC */
        if (off >= n) return -1;
        if (lb_inflate_zlib_raw_ex(in + off, n - off, out, &raw_used) != 0) return -1;
        if (off + raw_used + 8 > n) return -1;
        {
            size_t produced = out->n - out_before;
            uint32_t want_crc = lb_get_u32le_c(in + off + raw_used);
            uint32_t want_len = lb_get_u32le_c(in + off + raw_used + 4);
            if (want_crc != lb_crc32_buf(out->p + out_before, produced)) return -1;
            if (want_len != (uint32_t)(produced & 0xffffffffu)) return -1;
        }
        pos = off + raw_used + 8;
        any = 1;
    }
    return any ? 0 : -1;
}

int lb_inflate_raw(const unsigned char *in, size_t n, unsigned char **out, size_t *outn) {
    lb_mbuf_t b;
    memset(&b, 0, sizeof(b));
    if (lb_inflate_zlib_raw(in, n, &b) != 0) {
        free(b.p);
        return -1;
    }
    *out = b.p ? b.p : calloc(1, 1);
    *outn = b.n;
    return *out ? 0 : -1;
}

int lb_gunzip_mem(const unsigned char *in, size_t n, unsigned char **out, size_t *outn) {
    lb_mbuf_t b;
    memset(&b, 0, sizeof(b));
    if (lb_gz_decompress(in, n, &b) != 0) {
        free(b.p);
        return -1;
    }
    *out = b.p ? b.p : calloc(1, 1);
    *outn = b.n;
    return *out ? 0 : -1;
}

