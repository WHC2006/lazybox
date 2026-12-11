#include "internal.h"
#include "lazybox.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *base_name(const char *path) {
    const char *s = path;
    const char *p;
    if (!path) return "";
    for (p = path; *p; p++) {
        if (*p == '/' || *p == '\\') s = p + 1;
    }
    return s;
}

static int ends_with_exe(const char *s) {
    size_t n = strlen(s);
    if (n > 4 && (strcmp(s + n - 4, ".exe") == 0 || strcmp(s + n - 4, ".EXE") == 0)) return 1;
    return 0;
}

static void strip_exe(char *dst, size_t n, const char *s) {
    size_t len = strlen(s);
    snprintf(dst, n, "%s", s);
    if (ends_with_exe(dst) && len >= 4) dst[strlen(dst) - 4] = 0;
}

static void print_applets(int fd) {
    int i;
    int n = lb_applet_count();
    for (i = 0; i < n; i++) {
        const char *name = lb_applet_name(i);
        if (!name) continue;
        lb_puts_fd(fd, name);
        lb_puts_fd(fd, "\n");
    }
}

static void print_help(void) {
    lb_puts_fd(1, "usage: lazybox -c command\n");
    lb_puts_fd(1, "       lazybox --applet name [args...]\n");
    lb_puts_fd(1, "       lazybox name [args...]\n");
    lb_puts_fd(1, "       lazybox sh\n");
    lb_puts_fd(1, "       lazybox sh -c command [name [args...]]\n");
    lb_puts_fd(1, "       lazybox sh -s [args...]\n");
    lb_puts_fd(1, "       lazybox sh file [args...]\n");
    lb_puts_fd(1, "       lazybox file\n");
    lb_puts_fd(1, "       lazybox --list\n");
    lb_puts_fd(1, "       lazybox --help\n");
    lb_puts_fd(1, "applets:\n");
    print_applets(1);
}

int main(int argc, char **argv) {
    const char *bn;
    char name[256];
    lb_pal_init();
    lb_pal_set_binary_stdio();
    bn = base_name(argc > 0 ? argv[0] : "lazybox");
    strip_exe(name, sizeof(name), bn);
    if (lb_applet_known(name) && strcmp(name, "lazybox") != 0 && strcmp(name, "busybox") != 0) {
        return lb_applet_run(name, argc, argv, 0, 1, 2);
    }
    if (argc >= 2 && strcmp(argv[1], "--applet") == 0) {
        if (argc < 3) {
            lb_puts_fd(2, "lazybox: --applet needs a name\n");
            return 2;
        }
        return lb_applet_run(argv[2], argc - 2, argv + 2, 0, 1, 2);
    }
    if (argc >= 2 && strcmp(argv[1], "-c") == 0) {
        lb_shell_t *sh;
        int code = 0;
        if (argc < 3) {
            lb_puts_fd(2, "lazybox: -c needs a command\n");
            return 2;
        }
        sh = lb_shell_new(NULL);
        if (!sh) return 1;
        lb_shell_run_fds(sh, argv[2], 0, 1, 2, &code);
        lb_shell_free(sh);
        return code;
    }
    if (argc >= 2 && lb_applet_known(argv[1])) {
        return lb_applet_run(argv[1], argc - 1, argv + 1, 0, 1, 2);
    }
    if (argc >= 2 && strcmp(argv[1], "sh") == 0) {
        lb_shell_t *sh;
        int code = 0;
        if (argc >= 3 && strcmp(argv[2], "-c") == 0 && argc < 4) {
            lb_puts_fd(2, "lazybox: sh -c needs a command\n");
            return 2;
        }
        sh = lb_shell_new(NULL);
        if (!sh) return 1;
        lb_shell_run_argv(sh, argc - 1, argv + 1, &code);
        lb_shell_free(sh);
        return code;
    }
    if (argc >= 2 && argv[1][0] != '-') {
        lb_stat_t st;
        if (lb_stat(argv[1], &st) == 0 && !st.is_dir) {
            lb_shell_t *sh;
            int code = 0;
            sh = lb_shell_new(NULL);
            if (!sh) return 1;
            lb_shell_run_file(sh, argv[1], &code);
            lb_shell_free(sh);
            return code;
        }
    }
    if (argc >= 2 && strcmp(argv[1], "--list") == 0) {
        print_applets(1);
        return 0;
    }
    if (argc >= 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
        print_help();
        return 0;
    }
    lb_puts_fd(2, "usage: lazybox --help\n");
    return 2;
}
