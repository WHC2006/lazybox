#include "fuzz_util.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    char prog[2048];
    char *argv[6];
    int pin[2], sink;
    size_t n = size;
    lb_pal_init();
    if (n >= sizeof(prog)) n = sizeof(prog) - 1;
    memcpy(prog, data, n);
    prog[n] = 0;
    /* Ensure no embedded NULs dominate — keep as C string program text. */
    sink = fuzz_sink_fd();
    if (sink < 0) return 0;
    if (lb_pipe(pin) != 0) {
        lb_close(sink);
        return 0;
    }
    fuzz_write_all(pin[1], "a b c\n1 2 3\n", 12);
    lb_close(pin[1]);
    argv[0] = "awk";
    argv[1] = prog;
    argv[2] = NULL;
    lb_applet_run("awk", 2, argv, pin[0], sink, sink);
    lb_close(pin[0]);
    lb_close(sink);
    return 0;
}
