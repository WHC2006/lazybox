#include "fuzz_util.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    char inpath[LB_PATH_MAX], outdir[LB_PATH_MAX];
    char *argv[8];
    int sink, rc;
    lb_pal_init();
    if (fuzz_write_temp(data, size, inpath, sizeof(inpath)) != 0) return 0;
    snprintf(outdir, sizeof(outdir), "fuzz_unzip_out_%d", lb_getpid());
    lb_mkdir(outdir);
    sink = fuzz_sink_fd();
    if (sink < 0) {
        lb_unlink(inpath);
        return 0;
    }
    argv[0] = "unzip";
    argv[1] = "-o";
    argv[2] = "-d";
    argv[3] = outdir;
    argv[4] = inpath;
    argv[5] = NULL;
    rc = lb_applet_run("unzip", 5, argv, 0, sink, sink);
    (void)rc;
    lb_close(sink);
    lb_unlink(inpath);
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
