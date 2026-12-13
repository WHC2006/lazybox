#ifndef LB_PACKIO_H
#define LB_PACKIO_H

#include "internal.h"

#include <stddef.h>
#include <stdint.h>

/* Whole-file helpers and little/big-endian accessors shared by the pack
 * applets (zip, unzip, ar, patch, rpm, dpkg, ...). */
char *lb_pack_slurp_fd(int fd, size_t *outn);
/* name == NULL or "-" reads ctx->fd_in. Caller frees. */
char *lb_pack_slurp_path(lb_ctx_t *ctx, const char *name, size_t *outn);
int lb_pack_write_path(lb_ctx_t *ctx, const char *name, const void *data, size_t n);
/* Reject members that would escape the extract directory. */
int lb_pack_safe_name(const char *name);
void lb_pack_mkdir_parents(const char *path);

void lb_put_u32le(unsigned char *p, uint32_t v);
void lb_put_u16le(unsigned char *p, uint16_t v);
uint32_t lb_get_u32le(const unsigned char *p);
uint16_t lb_get_u16le(const unsigned char *p);
uint32_t lb_get_u32be(const unsigned char *p);

/* ar(1) member header fields (src/applets/ar.c, dpkg). */
void lb_ar_name(const char *raw, char *out, size_t n);
long lb_ar_size(const char *raw);

#endif
