#include "internal.h"
#include "fsutil.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static long long touch_parse_t(const char *s) {
    char buf[32];
    int len = (int)strlen(s);
    int year, mon, day, hh, mm, ss = 0;
    long long days, y;
    int mdays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int i;
    snprintf(buf, sizeof(buf), "%s", s);
    if (len >= 3 && buf[len - 3] == '.') {
        ss = atoi(buf + len - 2);
        buf[len - 3] = 0;
        len -= 3;
    }
    if (len == 8) {
        year = 2000;
        mon = (buf[0] - '0') * 10 + buf[1] - '0';
        day = (buf[2] - '0') * 10 + buf[3] - '0';
        hh = (buf[4] - '0') * 10 + buf[5] - '0';
        mm = (buf[6] - '0') * 10 + buf[7] - '0';
    } else if (len == 10) {
        year = (buf[0] - '0') * 10 + buf[1] - '0';
        year += year < 69 ? 2000 : 1900;
        mon = (buf[2] - '0') * 10 + buf[3] - '0';
        day = (buf[4] - '0') * 10 + buf[5] - '0';
        hh = (buf[6] - '0') * 10 + buf[7] - '0';
        mm = (buf[8] - '0') * 10 + buf[9] - '0';
    } else if (len == 12) {
        year = ((buf[0] - '0') * 1000 + (buf[1] - '0') * 100 + (buf[2] - '0') * 10 + buf[3] - '0');
        mon = (buf[4] - '0') * 10 + buf[5] - '0';
        day = (buf[6] - '0') * 10 + buf[7] - '0';
        hh = (buf[8] - '0') * 10 + buf[9] - '0';
        mm = (buf[10] - '0') * 10 + buf[11] - '0';
    } else return -1;
    if (mon < 1 || mon > 12) return -1;
    days = 0;
    for (y = 1970; y < year; y++) days += ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0) ? 366 : 365;
    if ((year % 4 == 0 && year % 100 != 0) || year % 400 == 0) mdays[1] = 29;
    for (i = 0; i < mon - 1; i++) days += mdays[i];
    days += day - 1;
    return days * 86400 + hh * 3600 + mm * 60 + ss;
}

int lb_applet_touch(lb_ctx_t *ctx, int argc, char **argv) {
    lb_getopt_t g;
    int opt, i, rc = 0, nocreate = 0;
    int only_a = 0, only_m = 0;
    int have_time = 0;
    long long when = 0, ref_a = 0, ref_m = 0;
    const char *ref = NULL;
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "touch: missing operand\n");
        return 1;
    }
    lb_getopt_init(&g, argc, argv, "camr:t:d:");
    while ((opt = lb_getopt_next(&g)) != -1) {
        if (opt == 'c') nocreate = 1;
        else if (opt == 'a') only_a = 1;
        else if (opt == 'm') only_m = 1;
        else if (opt == 'r') ref = g.optarg;
        else if (opt == 't') {
            when = touch_parse_t(g.optarg ? g.optarg : "");
            have_time = 1;
        } else if (opt == 'd') {
            when = lb_date_parse(g.optarg ? g.optarg : "");
            have_time = 1;
        } else {
            lb_puts_fd(ctx->fd_err, "touch: invalid option\n");
            return 1;
        }
    }
    if (ref) {
        char rpath[LB_PATH_MAX];
        if (lb_path_resolve(ctx, ref, rpath, sizeof(rpath)) != 0 ||
            lb_file_times(rpath, &ref_a, &ref_m, NULL) != 0)
            return 1;
    }
    if (g.optind >= argc) {
        lb_puts_fd(ctx->fd_err, "touch: missing operand\n");
        return 1;
    }
    for (i = g.optind; i < argc; i++) {
        char path[LB_PATH_MAX];
        lb_stat_t st;
        long long atime = 0, mtime = 0, old_a = 0, old_m = 0;
        int existed;
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) {
            rc = 1;
            continue;
        }
        existed = lb_stat(path, &st) == 0;
        if (existed) lb_file_times(path, &old_a, &old_m, NULL);
        if (nocreate && !existed) continue;
        if (lb_touch(path) != 0) {
            char line[LB_PATH_MAX + 64];
            snprintf(line, sizeof(line), "touch: %s: %s\n", argv[i], lb_last_error());
            lb_puts_fd(ctx->fd_err, line);
            rc = 1;
            continue;
        }
        if (!only_a && !only_m && !have_time && !ref) continue;
        lb_file_times(path, &atime, &mtime, NULL);
        if (ref) {
            atime = ref_a;
            mtime = ref_m;
        } else if (have_time) {
            atime = when;
            mtime = when;
        } else {
            long long now = lb_epoch_sec();
            atime = now;
            mtime = now;
        }
        if (only_a && !only_m) mtime = existed ? old_m : mtime;
        else if (only_m && !only_a) atime = existed ? old_a : atime;
        if (lb_utime(path, atime, mtime) != 0) rc = 1;
    }
    return rc;
}
