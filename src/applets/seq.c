#include "internal.h"
#include "textio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* seq [first [inc]] last — integers only, like the common case. */
int lb_applet_seq(lb_ctx_t *ctx, int argc, char **argv) {
    long long first = 1, inc = 1, last = 1;
    char line[64];
    const char *sep = "\n";
    int equal = 0;
    int nums[3];
    int nn = 0;
    int i;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-s") == 0 && i + 1 < argc) sep = argv[++i];
        else if (strcmp(argv[i], "-w") == 0) equal = 1;
        else if (nn < 3) nums[nn++] = (int)strtoll(argv[i], NULL, 10);
        else {
            lb_puts_fd(ctx->fd_err, "seq: usage: seq [first [inc]] last\n");
            return 1;
        }
    }
    if (nn == 1) last = nums[0];
    else if (nn == 2) { first = nums[0]; last = nums[1]; }
    else if (nn == 3) { first = nums[0]; inc = nums[1]; last = nums[2]; }
    else {
        lb_puts_fd(ctx->fd_err, "seq: usage: seq [first [inc]] last\n");
        return 1;
    }
    if (inc == 0) {
        lb_puts_fd(ctx->fd_err, "seq: increment must not be 0\n");
        return 1;
    }
    {
        int width = 1;
        long long t = last < 0 ? -last : last;
        long long f = first < 0 ? -first : first;
        if (f > t) t = f;
        while (t >= 10) {
            width++;
            t /= 10;
        }
        for (long long v = first; (inc > 0) ? v <= last : v >= last; v += inc) {
            int lastv = (inc > 0) ? (v + inc > last) : (v + inc < last);
            if (equal) snprintf(line, sizeof(line), "%0*lld", width, v);
            else snprintf(line, sizeof(line), "%lld", v);
            if (lb_puts_fd(ctx->fd_out, line) != 0) return 1;
            if (lb_puts_fd(ctx->fd_out, lastv ? "\n" : sep) != 0) return 1;
        }
    }
    return 0;
}
