#ifndef LB_TEXTIO_H
#define LB_TEXTIO_H

#include "internal.h"

#include <stddef.h>

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} lb_buf_t;

typedef int (*lb_line_fn)(lb_ctx_t *ctx, const char *line, int lineno, void *ud);

typedef struct {
    char **lines;
    int n;
    int cap;
} lb_lines_t;

int lb_buf_add(lb_buf_t *b, const char *s, size_t n);
int lb_read_lines(int fd, lb_line_fn fn, lb_ctx_t *ctx, void *ud);
int lb_foreach_input(lb_ctx_t *ctx, int argc, char **argv, int optind, lb_line_fn fn, void *ud,
                     int (*whole)(lb_ctx_t *, int, void *));
int lb_lines_add(lb_lines_t *ls, const char *line);
int lb_collect_line(lb_ctx_t *ctx, const char *line, int lineno, void *ud);
int lb_load_lines(lb_ctx_t *ctx, int argc, char **argv, int optind, lb_lines_t *ls);

/* head/tail shared option state and helpers. */
extern int lb_ht_bytes;
extern int lb_ht_quiet, lb_ht_verbose, lb_ht_follow;
/* lb_ht_from: tail -n +N / -c +N (start at N). lb_ht_neg: head -n -N / -c -N (all but last N). */
extern int lb_ht_from, lb_ht_neg;
int lb_ht_shorthand_n(const char *a);
void lb_ht_header(lb_ctx_t *ctx, const char *name, int files, int index);
int lb_ht_parse_n(lb_getopt_t *g, int argc, char **argv, const char *opts, int *n, int *optind_out);
int lb_ht_copy_bytes(lb_ctx_t *ctx, int argc, char **argv, int optind, int nbytes, int tail);

#endif
