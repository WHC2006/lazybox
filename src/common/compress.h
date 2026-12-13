#ifndef LB_COMPRESS_H
#define LB_COMPRESS_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    unsigned char *p;
    size_t n;
    size_t cap;
} lb_mbuf_t;

int lb_mbuf_put(lb_mbuf_t *b, const void *data, size_t n);
int lb_mbuf_byte(lb_mbuf_t *b, unsigned char c);
uint32_t lb_crc32_buf(const unsigned char *p, size_t n);
int lb_deflate_raw(const unsigned char *in, size_t n, lb_mbuf_t *out, int level);
int lb_inflate_zlib_raw(const unsigned char *in, size_t n, lb_mbuf_t *out);
int lb_inflate_zlib_raw_ex(const unsigned char *in, size_t n, lb_mbuf_t *out, size_t *consumed);
int lb_gz_compress(const unsigned char *in, size_t n, lb_mbuf_t *out, int level);
int lb_gz_decompress(const unsigned char *in, size_t n, lb_mbuf_t *out);
int lb_read_all_fd(int fd, lb_mbuf_t *b);
int lb_write_all_fd(int fd, const void *p, size_t n);
void lb_put_u32le_c(unsigned char *p, uint32_t v);
uint32_t lb_get_u32le_c(const unsigned char *p);

#endif
