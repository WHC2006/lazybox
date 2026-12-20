#include "internal.h"
#include "lazybox.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

/* -c must return when the foreground list finishes. Background jobs are
 * in-process threads; waiting for them (or freeing the shell under them)
 * would hang `sleep 30 & echo started` and can double-free the AST. */
static int finish_now(int code) {
    fflush(NULL);
    _exit(code);
    return code;
}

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
    lb_puts_fd(1, "       lazybox --install dir\n");
    lb_puts_fd(1, "       lazybox --help\n");
    lb_puts_fd(1, "applets:\n");
    print_applets(1);
}

static int run_named_shell(int argc, char **argv, int login) {
    lb_shell_t *sh;
    char **av;
    int code = 0;
    int i;
    int n = argc + (login ? 1 : 0);
    av = calloc((size_t)n + 1, sizeof(char *));
    if (!av) return 1;
    av[0] = "sh";
    if (login) {
        av[1] = "-l";
        for (i = 1; i < argc; i++) av[i + 1] = argv[i];
        argc = n;
    } else {
        for (i = 1; i < argc; i++) av[i] = argv[i];
    }
    if (argc >= 2 && strcmp(argv[1], "-c") == 0 && argc < 3) {
        lb_puts_fd(2, "lazybox: sh -c needs a command\n");
        free(av);
        return 2;
    }
    sh = lb_shell_new(NULL);
    if (!sh) {
        free(av);
        return 1;
    }
    lb_shell_run_argv(sh, argc, av, &code);
    free(av);
    if (argc >= 2 && strcmp(argv[1], "-c") == 0)
        return finish_now(code);
    lb_shell_free(sh);
    return code;
}

static int install_links(const char *dir) {
    char self[LB_PATH_MAX];
    char dest[LB_PATH_MAX];
    int i, n;
    lb_stat_t st;
    if (lb_stat(dir, &st) != 0) {
        if (lb_mkdir(dir) != 0) {
            lb_puts_fd(2, "lazybox: cannot create install directory\n");
            return 1;
        }
    } else if (!st.is_dir) {
        lb_puts_fd(2, "lazybox: install path is not a directory\n");
        return 1;
    }
    if (lb_self_exe(self, sizeof(self)) != 0) {
        lb_puts_fd(2, "lazybox: cannot find executable\n");
        return 1;
    }
    n = lb_applet_count();
    for (i = -5; i < n; i++) {
        const char *name;
        int pass;
        if (i == -5) name = "sh";
        else if (i == -4) name = "bash";
        else if (i == -3) name = "ash";
        else if (i == -2) name = "hush";
        else if (i == -1) name = "init";
        else name = lb_applet_name(i);
        if (!name) continue;
        for (pass = 0; pass < 2; pass++) {
            if (pass == 0) snprintf(dest, sizeof(dest), "%s/%s", dir, name);
            else snprintf(dest, sizeof(dest), "%s/%s.exe", dir, name);
            lb_unlink(dest);
            if (lb_link(self, dest) != 0 && lb_symlink(self, dest) != 0) {
                lb_puts_fd(2, "lazybox: cannot install ");
                lb_puts_fd(2, name);
                lb_puts_fd(2, "\n");
                return 1;
            }
        }
    }
    return 0;
}

int lb_dispatch_main(int argc, char **argv) {
    const char *bn;
    char name[256];
    const char *shell_name;
    lb_pal_init();
    lb_pal_set_binary_stdio();
    bn = base_name(argc > 0 ? argv[0] : "lazybox");
    strip_exe(name, sizeof(name), bn);
    shell_name = name[0] == '-' ? name + 1 : name;
    if (strcmp(shell_name, "sh") == 0 || strcmp(shell_name, "ash") == 0 ||
        strcmp(shell_name, "bash") == 0 || strcmp(shell_name, "hush") == 0) {
        return run_named_shell(argc, argv, name[0] == '-');
    }
    if (strcmp(shell_name, "init") == 0) {
        return lb_applet_run("init", argc, argv, 0, 1, 2);
    }
    if (lb_applet_known(name) && strcmp(name, "lazybox") != 0 && strcmp(name, "busybox") != 0) {
        return lb_applet_run(name, argc, argv, 0, 1, 2);
    }
    if (argc >= 2 && strcmp(argv[1], "--install") == 0) {
        if (argc < 3) {
            lb_puts_fd(2, "lazybox: --install needs a directory\n");
            return 2;
        }
        return install_links(argv[2]);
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
        return finish_now(code);
    }
    if (argc >= 2 && lb_applet_known(argv[1])) {
        return lb_applet_run(argv[1], argc - 1, argv + 1, 0, 1, 2);
    }
    if (argc >= 2 && argv[1][0] != '-' && !lb_applet_known(argv[1]) &&
        strcmp(argv[1], "sh") != 0 && strcmp(argv[1], "ash") != 0 &&
        strcmp(argv[1], "bash") != 0 && strcmp(argv[1], "hush") != 0) {
        lb_stat_t missing;
        if (lb_stat(argv[1], &missing) != 0) {
            lb_puts_fd(2, argv[1]);
            lb_puts_fd(2, ": not found\n");
            return 127;
        }
    }
    if (argc >= 2 && (strcmp(argv[1], "sh") == 0 || strcmp(argv[1], "ash") == 0 ||
                      strcmp(argv[1], "bash") == 0 || strcmp(argv[1], "hush") == 0)) {
        lb_shell_t *sh;
        int code = 0;
        if (argc >= 3 && strcmp(argv[2], "-c") == 0 && argc < 4) {
            lb_puts_fd(2, "lazybox: sh -c needs a command\n");
            return 2;
        }
        sh = lb_shell_new(NULL);
        if (!sh) return 1;
        lb_shell_run_argv(sh, argc - 1, argv + 1, &code);
        if (argc >= 3 && strcmp(argv[2], "-c") == 0)
            return finish_now(code);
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
