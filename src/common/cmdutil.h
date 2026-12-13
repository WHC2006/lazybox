#ifndef LB_CMDUTIL_H
#define LB_CMDUTIL_H

#include "internal.h"

/* Print "<name>: <lb_last_error()>\n" to ctx->fd_err and return 1. */
int lb_fail_cmd(lb_ctx_t *ctx, const char *name);

#endif
