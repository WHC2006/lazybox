#include "fuzz_util.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    char expr[1024];
    char *argv[6];
    int pin[2], sink;
    size_t n = size;
    lb_pal_init();
    if (n >= sizeof(expr)) n = sizeof(expr) - 1;
    memcpy(expr, data, n);
    expr[n] = 0;
    sink = fuzz_sink_fd();
    if (sink < 0) return 0;
    if (lb_pipe(pin) != 0) {
        lb_close(sink);
        return 0;
    }
    fuzz_write_all(pin[1], "hello\nworld\n", 12);
    lb_close(pin[1]);
    argv[0] = "sed";
    argv[1] = expr;
    argv[2] = NULL;
    lb_applet_run("sed", 2, argv, pin[0], sink, sink);
    lb_close(pin[0]);
    lb_close(sink);
    return 0;
}
