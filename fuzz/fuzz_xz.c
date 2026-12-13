#include "fuzz_util.h"

/* Feed bytes to unxz/unlzma decode paths via xz -d / unlzma applets. */
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    int pin[2], sink, rc;
    char *argv[4];
    lb_pal_init();
    if (lb_pipe(pin) != 0) return 0;
    if (size) fuzz_write_all(pin[1], data, size);
    lb_close(pin[1]);
    sink = fuzz_sink_fd();
    if (sink < 0) {
        lb_close(pin[0]);
        return 0;
    }
    argv[0] = "unxz";
    argv[1] = "-c";
    argv[2] = NULL;
    rc = lb_applet_run("unxz", 2, argv, pin[0], sink, sink);
    (void)rc;
    lb_close(pin[0]);
    /* Also poke lzma path with same bytes */
    if (lb_pipe(pin) == 0) {
        if (size) fuzz_write_all(pin[1], data, size);
        lb_close(pin[1]);
        argv[0] = "unlzma";
        argv[1] = "-c";
        argv[2] = NULL;
        lb_applet_run("unlzma", 2, argv, pin[0], sink, sink);
        lb_close(pin[0]);
    }
    lb_close(sink);
    return 0;
}
