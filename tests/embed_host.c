#include "lazybox.h"

#include <stdio.h>
#include <string.h>

static int fail(const char *msg, const char *detail) {
    fprintf(stderr, "embed host: %s [%s]\n", msg, detail ? detail : "");
    return 1;
}

int main(int argc, char **argv) {
    lb_shell_t *sh;
    lb_capture_result_t r;
    const char *dir;
    char cmd[512];
    if (argc < 2) return fail("missing directory", "");
    dir = argv[1];
    sh = lb_shell_new(NULL);
    if (!sh) return fail("shell", "");

    if (lb_shell_capture(sh, "pwd", dir, 0, &r) != 0) return fail("pwd run", "");
    if (!r.text || !strstr(r.text, dir)) return fail("pwd cwd", r.text);
    lb_capture_result_free(&r);

    if (lb_shell_capture(sh, "cd missing-dir-xyz", dir, 0, &r) != 0) return fail("stderr run", "");
    if (!r.text || !strstr(r.text, "cd:")) return fail("stderr merged", r.text);
    lb_capture_result_free(&r);

    if (lb_shell_capture(sh, "echo abcdefghijklmnop", dir, 4, &r) != 0) return fail("limit run", "");
    if (!r.truncated || r.len > 4) return fail("limit", r.text);
    lb_capture_result_free(&r);

    snprintf(cmd, sizeof(cmd), "cd sub");
    if (lb_shell_capture(sh, cmd, dir, 0, &r) != 0) return fail("cd run", "");
    lb_capture_result_free(&r);
    if (lb_shell_capture(sh, "pwd", dir, 0, &r) != 0) return fail("pwd again", "");
    if (!r.text || !strstr(r.text, dir) || strstr(r.text, "/sub")) return fail("cwd leak", r.text);
    lb_capture_result_free(&r);

    lb_shell_free(sh);
    return 0;
}
