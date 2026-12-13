#ifndef LB_FUZZ_UTIL_H
#define LB_FUZZ_UTIL_H

#include "lazybox.h"
#include "lb_pal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static inline int fuzz_write_all(int fd, const void *buf, size_t n) {
    const char *p = (const char *)buf;
    while (n) {
        int w = lb_write(fd, p, n);
        if (w <= 0) return -1;
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

static inline int fuzz_sink_fd(void) {
    char path[LB_PATH_MAX];
    int fd;
    snprintf(path, sizeof(path), "fuzz_sink_%d", lb_getpid());
    fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0600);
    if (fd >= 0) lb_unlink(path);
    return fd;
}

static inline int fuzz_write_temp(const uint8_t *data, size_t n, char *path, size_t pathn) {
    int fd;
    snprintf(path, pathn, "fuzz_in_%d", lb_getpid());
    fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0600);
    if (fd < 0) return -1;
    if (n && fuzz_write_all(fd, data, n) != 0) {
        lb_close(fd);
        lb_unlink(path);
        return -1;
    }
    lb_close(fd);
    return 0;
}

#endif
