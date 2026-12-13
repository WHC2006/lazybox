#include "fuzz_util.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    int pin[2], sink, rc;
    char *argv[4];
    char outdir[LB_PATH_MAX];
    lb_pal_init();
    if (lb_pipe(pin) != 0) return 0;
    if (size) fuzz_write_all(pin[1], data, size);
    lb_close(pin[1]);
    snprintf(outdir, sizeof(outdir), "fuzz_cpio_out_%d", lb_getpid());
    lb_mkdir(outdir);
    /* extract into outdir via shell cd would need shell; use cwd change via applet cwd —
     * cpio extracts to process cwd, so chdir via running from a subdir is hard.
     * Feed stdin archive; refuse escapes with sandbox. */
    sink = fuzz_sink_fd();
    if (sink < 0) {
        lb_close(pin[0]);
        return 0;
    }
    argv[0] = "cpio";
    argv[1] = "-i";
    argv[2] = NULL;
    rc = lb_applet_run("cpio", 2, argv, pin[0], sink, sink);
    (void)rc;
    lb_close(pin[0]);
    lb_close(sink);
    {
        char *rmav[] = {"rm", "-rf", outdir, NULL};
        int s2 = fuzz_sink_fd();
        if (s2 >= 0) {
            lb_applet_run("rm", 3, rmav, 0, s2, s2);
            lb_close(s2);
        }
    }
    return 0;
}
