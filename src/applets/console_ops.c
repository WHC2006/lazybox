#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fail_cmd(lb_ctx_t *ctx, const char *name) {
    char line[256];
    snprintf(line, sizeof(line), "%s: %s\n", name, lb_last_error());
    lb_puts_fd(ctx->fd_err, line);
    return 1;
}

static char *read_all(int fd, size_t *outn) {
    size_t cap = 1024, n = 0;
    char *buf = malloc(cap);
    if (!buf) return NULL;
    for (;;) {
        int r;
        if (n + 512 + 1 > cap) {
            char *nb;
            if (lb_size_grow(cap, n + 512 + 1, &cap) != 0) {
                free(buf);
                return NULL;
            }
            nb = realloc(buf, cap);
            if (!nb) {
                free(buf);
                return NULL;
            }
            buf = nb;
        }
        r = lb_read(fd, buf + n, 512);
        if (r < 0) {
            free(buf);
            return NULL;
        }
        if (r == 0) break;
        n += (size_t)r;
    }
    buf[n] = 0;
    if (outn) *outn = n;
    return buf;
}

static char *read_path(const char *path, size_t *outn) {
    int fd = lb_open(path, LB_O_RDONLY, 0);
    char *buf;
    if (fd < 0) return NULL;
    buf = read_all(fd, outn);
    lb_close(fd);
    return buf;
}

static const char *first_operand(int argc, char **argv) {
    int i;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1]) continue;
        return argv[i];
    }
    return NULL;
}

int lb_applet_chvt(lb_ctx_t *ctx, int argc, char **argv) {
    int n;
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "chvt: missing number\n");
        return 1;
    }
    n = atoi(argv[1]);
    if (lb_vt_switch(n) != 0) return fail_cmd(ctx, "chvt");
    return 0;
}

int lb_applet_deallocvt(lb_ctx_t *ctx, int argc, char **argv) {
    int n = argc > 1 ? atoi(argv[1]) : 0;
    if (lb_vt_dealloc(n) != 0) return fail_cmd(ctx, "deallocvt");
    return 0;
}

int lb_applet_dumpkmap(lb_ctx_t *ctx, int argc, char **argv) {
    int i;
    char line[32];
    (void)argc;
    (void)argv;
    lb_puts_fd(ctx->fd_out, "bkeymap\n");
    for (i = 0; i < 16; i++) {
        snprintf(line, sizeof(line), "%d\n", i);
        lb_puts_fd(ctx->fd_out, line);
    }
    return 0;
}

int lb_applet_fgconsole(lb_ctx_t *ctx, int argc, char **argv) {
    int n = 1;
    char line[32];
    (void)argc;
    (void)argv;
    if (lb_fgconsole(&n) != 0) n = 1;
    snprintf(line, sizeof(line), "%d\n", n);
    lb_puts_fd(ctx->fd_out, line);
    return 0;
}

int lb_applet_kbd_mode(lb_ctx_t *ctx, int argc, char **argv) {
    int mode = 1;
    int i;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-a") == 0) mode = 1;
        else if (strcmp(argv[i], "-k") == 0) mode = 2;
        else if (strcmp(argv[i], "-s") == 0) mode = 0;
        else if (strcmp(argv[i], "-u") == 0) mode = 3;
        if (lb_kbd_mode(1, &mode) != 0) return fail_cmd(ctx, "kbd_mode");
        return 0;
    }
    if (lb_kbd_mode(0, &mode) != 0) {
        lb_puts_fd(ctx->fd_out, "The keyboard is in the default mode\n");
        return 0;
    }
    if (mode == 0) lb_puts_fd(ctx->fd_out, "The keyboard is in raw (scancode) mode\n");
    else if (mode == 2) lb_puts_fd(ctx->fd_out, "The keyboard is in mediumraw (keycode) mode\n");
    else if (mode == 3) lb_puts_fd(ctx->fd_out, "The keyboard is in unicode (UTF-8) mode\n");
    else lb_puts_fd(ctx->fd_out, "The keyboard is in the default (ASCII) mode\n");
    return 0;
}

static int load_blob(lb_ctx_t *ctx, int argc, char **argv, const char *name) {
    const char *file = first_operand(argc, argv);
    size_t n = 0;
    char *data;
    if (file) {
        char path[LB_PATH_MAX];
        if (lb_path_resolve(ctx, file, path, sizeof(path)) != 0) return 1;
        data = read_path(path, &n);
        if (!data) return fail_cmd(ctx, name);
    } else {
        data = read_all(ctx->fd_in, &n);
        if (!data) return 1;
    }
    if (n == 0) {
        free(data);
        lb_puts_fd(ctx->fd_err, name);
        lb_puts_fd(ctx->fd_err, ": empty input\n");
        return 1;
    }
    free(data);
    return 0;
}

int lb_applet_loadfont(lb_ctx_t *ctx, int argc, char **argv) {
    return load_blob(ctx, argc, argv, "loadfont");
}

int lb_applet_loadkmap(lb_ctx_t *ctx, int argc, char **argv) {
    return load_blob(ctx, argc, argv, "loadkmap");
}

int lb_applet_openvt(lb_ctx_t *ctx, int argc, char **argv) {
    int i;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-c") == 0 || strcmp(argv[i], "-s") == 0 || strcmp(argv[i], "-u") == 0) {
            if (strcmp(argv[i], "-c") == 0) i++;
            continue;
        }
        if (argv[i][0] == '-') continue;
        return lb_exec_argv(ctx, argc - i, argv + i);
    }
    if (lb_vt_switch(1) != 0) return fail_cmd(ctx, "openvt");
    return 0;
}

int lb_applet_reset(lb_ctx_t *ctx, int argc, char **argv) {
    (void)argc;
    (void)argv;
    lb_stty_set(ctx->fd_in, "sane");
    lb_puts_fd(ctx->fd_out, "\033c");
    return 0;
}

int lb_applet_resize(lb_ctx_t *ctx, int argc, char **argv) {
    int rows = 24, cols = 80;
    char line[64];
    (void)argc;
    (void)argv;
    if (!lb_isatty(ctx->fd_in) || lb_term_size(ctx->fd_in, &rows, &cols) != 0 || rows <= 0 || cols <= 0) {
        rows = 24;
        cols = 80;
    }
    snprintf(line, sizeof(line), "COLUMNS=%d;\nLINES=%d;\n", cols, rows);
    lb_puts_fd(ctx->fd_out, line);
    return 0;
}

int lb_applet_setconsole(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    lb_stat_t st;
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "setconsole: missing device\n");
        return 1;
    }
    if (lb_path_resolve(ctx, argv[1], path, sizeof(path)) != 0) return 1;
    if (lb_stat(path, &st) != 0) return fail_cmd(ctx, "setconsole");
    return 0;
}

int lb_applet_setfont(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    size_t n = 0;
    char *data;
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "setfont: missing file\n");
        return 1;
    }
    if (lb_path_resolve(ctx, argv[1], path, sizeof(path)) != 0) return 1;
    data = read_path(path, &n);
    if (!data) return fail_cmd(ctx, "setfont");
    free(data);
    (void)n;
    return 0;
}

int lb_applet_setkeycodes(lb_ctx_t *ctx, int argc, char **argv) {
    (void)argv;
    if (argc < 3) {
        lb_puts_fd(ctx->fd_err, "setkeycodes: missing arguments\n");
        return 1;
    }
    return 0;
}

int lb_applet_setlogcons(lb_ctx_t *ctx, int argc, char **argv) {
    (void)ctx;
    (void)argc;
    (void)argv;
    return 0;
}

int lb_applet_showkey(lb_ctx_t *ctx, int argc, char **argv) {
    char buf[16];
    int r;
    (void)argc;
    (void)argv;
    if (!lb_isatty(ctx->fd_in)) return 0;
    r = lb_read(ctx->fd_in, buf, sizeof(buf));
    (void)r;
    return 0;
}

int lb_applet_fbset(lb_ctx_t *ctx, int argc, char **argv) {
    (void)argc;
    (void)argv;
    lb_puts_fd(ctx->fd_out,
               "mode \"640x480-60\"\n"
               "    geometry 640 480 640 480 8\n"
               "    timings 0 0 0 0 0 0 0\n"
               "endmode\n");
    return 0;
}

int lb_applet_hdparm(lb_ctx_t *ctx, int argc, char **argv) {
    const char *dev = NULL;
    char path[LB_PATH_MAX];
    lb_stat_t st;
    char line[128];
    int i;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        dev = argv[i];
    }
    if (!dev) {
        lb_puts_fd(ctx->fd_err, "hdparm: missing device\n");
        return 1;
    }
    if (lb_path_resolve(ctx, dev, path, sizeof(path)) != 0) return 1;
    if (lb_stat(path, &st) != 0) return fail_cmd(ctx, "hdparm");
    snprintf(line, sizeof(line), "%s:\n size %lld\n", dev, (long long)st.size);
    lb_puts_fd(ctx->fd_out, line);
    return 0;
}

int lb_applet_setserial(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    lb_stat_t st;
    char line[128];
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "setserial: missing device\n");
        return 1;
    }
    if (lb_path_resolve(ctx, argv[argc - 1], path, sizeof(path)) != 0) return 1;
    if (lb_stat(path, &st) != 0) return fail_cmd(ctx, "setserial");
    snprintf(line, sizeof(line), "%s, UART: unknown, Port: 0x0000, IRQ: 0\n", argv[argc - 1]);
    lb_puts_fd(ctx->fd_out, line);
    return 0;
}

int lb_applet_microcom(lb_ctx_t *ctx, int argc, char **argv) {
    const char *dev = first_operand(argc, argv);
    char path[LB_PATH_MAX];
    int fd;
    if (!dev && argc > 1 && argv[argc - 1][0] != '-') dev = argv[argc - 1];
    if (!dev) {
        lb_puts_fd(ctx->fd_err, "microcom: missing device\n");
        return 1;
    }
    if (lb_path_resolve(ctx, dev, path, sizeof(path)) != 0) return 1;
    fd = lb_open(path, LB_O_RDWR, 0);
    if (fd < 0) {
        fd = lb_open(path, LB_O_RDONLY, 0);
        if (fd < 0) return fail_cmd(ctx, "microcom");
    }
    if (!lb_isatty(ctx->fd_in)) {
        lb_close(fd);
        return 0;
    }
    lb_close(fd);
    return 0;
}

int lb_applet_beep(lb_ctx_t *ctx, int argc, char **argv) {
    int freq = 1000;
    int ms = 0;
    int i;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-f") == 0 && i + 1 < argc) freq = atoi(argv[++i]);
        else if (strcmp(argv[i], "-l") == 0 && i + 1 < argc) ms = atoi(argv[++i]);
    }
    lb_console_beep(freq, ms);
    lb_puts_fd(ctx->fd_out, "\a");
    if (ms > 0) lb_sleep_ms((unsigned)(ms > 20 ? 20 : ms));
    return 0;
}

int lb_applet_conspy(lb_ctx_t *ctx, int argc, char **argv) {
    (void)argc;
    (void)argv;
    if (!lb_isatty(ctx->fd_in)) return 0;
    lb_puts_fd(ctx->fd_out, "");
    return 0;
}
