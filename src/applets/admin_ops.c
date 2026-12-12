#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static int fail_cmd(lb_ctx_t *ctx, const char *name) {
    char line[256];
    snprintf(line, sizeof(line), "%s: %s\n", name, lb_last_error());
    lb_puts_fd(ctx->fd_err, line);
    return 1;
}

static int run_rest(lb_ctx_t *ctx, int argc, char **argv, int start) {
    if (start >= argc) return 1;
    return lb_exec_argv(ctx, argc - start, argv + start);
}

int lb_applet_stty(lb_ctx_t *ctx, int argc, char **argv) {
    char buf[256];
    int i;
    if (argc < 2) {
        if (lb_stty_show(ctx->fd_in, buf, sizeof(buf)) != 0) return fail_cmd(ctx, "stty");
        return lb_puts_fd(ctx->fd_out, buf) == 0 ? 0 : 1;
    }
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "rows") == 0 || strcmp(argv[i], "cols") == 0) {
            int rows = 0, cols = 0;
            char line[32];
            if (lb_term_size(ctx->fd_in, &rows, &cols) != 0) return fail_cmd(ctx, "stty");
            snprintf(line, sizeof(line), "%d\n", strcmp(argv[i], "rows") == 0 ? rows : cols);
            lb_puts_fd(ctx->fd_out, line);
        } else if (lb_stty_set(ctx->fd_in, argv[i]) != 0) {
            return fail_cmd(ctx, "stty");
        }
    }
    return 0;
}

int lb_applet_setsid(lb_ctx_t *ctx, int argc, char **argv) {
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "setsid: missing command\n");
        return 1;
    }
    if (lb_setsid() != 0) return fail_cmd(ctx, "setsid");
    return run_rest(ctx, argc, argv, 1);
}

int lb_applet_cttyhack(lb_ctx_t *ctx, int argc, char **argv) {
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "cttyhack: missing command\n");
        return 1;
    }
    lb_ctty_attach();
    return run_rest(ctx, argc, argv, 1);
}

int lb_applet_groups(lb_ctx_t *ctx, int argc, char **argv) {
    char buf[1024];
    (void)argc;
    (void)argv;
    if (lb_groups(buf, sizeof(buf)) != 0) return fail_cmd(ctx, "groups");
    return lb_puts_fd(ctx->fd_out, buf) == 0 ? 0 : 1;
}

int lb_applet_nohup(lb_ctx_t *ctx, int argc, char **argv) {
    int saved_out = ctx->fd_out;
    int saved_err = ctx->fd_err;
    int file = -1;
    int rc;
    char path[LB_PATH_MAX];
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "nohup: missing command\n");
        return 1;
    }
    lb_ignore_hup();
    if (lb_isatty(ctx->fd_out)) {
        if (lb_path_resolve(ctx, "nohup.out", path, sizeof(path)) == 0) {
            file = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_APPEND, 0600);
            if (file >= 0) {
                ctx->fd_out = file;
                if (lb_isatty(saved_err)) ctx->fd_err = file;
            }
        }
    }
    rc = run_rest(ctx, argc, argv, 1);
    ctx->fd_out = saved_out;
    ctx->fd_err = saved_err;
    if (file >= 0) lb_close(file);
    return rc;
}

int lb_applet_nice(lb_ctx_t *ctx, int argc, char **argv) {
    int inc = 10;
    int start = 1;
    if (argc >= 3 && strcmp(argv[1], "-n") == 0) {
        inc = atoi(argv[2]);
        start = 3;
    }
    if (start >= argc) {
        lb_puts_fd(ctx->fd_err, "nice: missing command\n");
        return 1;
    }
    lb_nice(inc);
    return run_rest(ctx, argc, argv, start);
}

static int spawn_command(lb_ctx_t *ctx, int argc, char **argv, lb_proc_t *proc) {
    lb_spawn_opts_t opt;
    char self[LB_PATH_MAX];
    const char **av;
    int i, n;
    int applet = lb_applet_lookup(argv[0]) != NULL;
    n = applet ? argc + 2 : argc;
    av = calloc((size_t)n + 1, sizeof(char *));
    if (!av) return -1;
    if (applet) {
        if (lb_self_exe(self, sizeof(self)) != 0) {
            free(av);
            return -1;
        }
        av[0] = self;
        av[1] = "--applet";
        for (i = 0; i < argc; i++) av[i + 2] = argv[i];
    } else {
        for (i = 0; i < argc; i++) av[i] = argv[i];
    }
    memset(&opt, 0, sizeof(opt));
    opt.argv = av;
    opt.cwd = ctx->cwd;
    opt.fd_in = ctx->fd_in;
    opt.fd_out = ctx->fd_out;
    opt.fd_err = ctx->fd_err;
    opt.inherit_in = ctx->fd_in;
    opt.inherit_out = ctx->fd_out;
    opt.inherit_err = ctx->fd_err;
    i = lb_spawn(&opt, proc);
    free(av);
    return i;
}

int lb_applet_timeout(lb_ctx_t *ctx, int argc, char **argv) {
    int seconds;
    lb_proc_t proc;
    long long start;
    int status = 1;
    if (argc < 3) {
        lb_puts_fd(ctx->fd_err, "timeout: missing operand\n");
        return 1;
    }
    seconds = atoi(argv[1]);
    if (seconds < 0) seconds = 0;
    if (spawn_command(ctx, argc - 2, argv + 2, &proc) != 0) {
        return run_rest(ctx, argc, argv, 2);
    }
    start = lb_now_ms();
    for (;;) {
        int wr = lb_wait_pid(&proc, &status, 1);
        if (wr < 0) return 1;
        if (wr > 0) return status;
        if (lb_now_ms() - start >= (long long)seconds * 1000) {
            lb_kill(proc.id, 15);
            lb_wait(&proc, &status);
            return 124;
        }
        lb_sleep_ms(20);
    }
}

static int name_hit(const char *proc, const char *want) {
    return strstr(proc, want) != NULL || strcmp(proc, want) == 0;
}

int lb_applet_pgrep(lb_ctx_t *ctx, int argc, char **argv) {
    lb_ps_t *list = NULL;
    int n = 0, i, found = 0;
    if (argc < 2) return 1;
    if (lb_ps_list(&list, &n) != 0) return fail_cmd(ctx, "pgrep");
    for (i = 0; i < n; i++) {
        char line[32];
        if (!name_hit(list[i].name, argv[1])) continue;
        snprintf(line, sizeof(line), "%d\n", list[i].pid);
        lb_puts_fd(ctx->fd_out, line);
        found = 1;
    }
    lb_ps_free(list);
    return found ? 0 : 1;
}

int lb_applet_pkill(lb_ctx_t *ctx, int argc, char **argv) {
    lb_ps_t *list = NULL;
    int n = 0, i, found = 0;
    if (argc < 2) return 1;
    if (lb_ps_list(&list, &n) != 0) return fail_cmd(ctx, "pkill");
    for (i = 0; i < n; i++) {
        if (!name_hit(list[i].name, argv[1])) continue;
        if (list[i].pid == lb_getpid()) continue;
        lb_kill(list[i].pid, 15);
        found = 1;
    }
    lb_ps_free(list);
    return found ? 0 : 1;
}

int lb_applet_lsmod(lb_ctx_t *ctx, int argc, char **argv) {
    char *buf = malloc(64 * 1024);
    (void)argc;
    (void)argv;
    if (!buf) return 1;
    if (lb_lsmod(buf, 64 * 1024) != 0) {
        free(buf);
        return fail_cmd(ctx, "lsmod");
    }
    lb_puts_fd(ctx->fd_out, buf);
    free(buf);
    return 0;
}

static unsigned long du_walk(const char *path) {
    lb_stat_t st;
    unsigned long total = 0;
    if (lb_lstat(path, &st) != 0) return 0;
    total += (unsigned long)((st.size + 1023) / 1024);
    if (st.is_dir && !st.is_lnk) {
        lb_dir_t *dir = lb_opendir(path);
        lb_dirent_t ent;
        if (!dir) return total;
        while (lb_readdir(dir, &ent) == 1) {
            char child[LB_PATH_MAX];
            if (lb_path_join(path, ent.name, child, sizeof(child)) != 0) continue;
            total += du_walk(child);
        }
        lb_closedir(dir);
    }
    return total;
}

static int du_mib;

static void du_print(lb_ctx_t *ctx, unsigned long n, const char *name, int human) {
    char line[LB_PATH_MAX + 48];
    if (du_mib) n = (n + 1023) / 1024;
    if (human) {
        if (n >= 1024UL * 1024UL) snprintf(line, sizeof(line), "%.1fG\t%s\n", (double)n / (1024.0 * 1024.0), name);
        else if (n >= 1024UL) snprintf(line, sizeof(line), "%.1fM\t%s\n", (double)n / 1024.0, name);
        else snprintf(line, sizeof(line), "%lu\t%s\n", n, name);
    } else {
        snprintf(line, sizeof(line), "%lu\t%s\n", n, name);
    }
    lb_puts_fd(ctx->fd_out, line);
}

static void du_files(lb_ctx_t *ctx, const char *path, const char *shown, int human) {
    lb_stat_t st;
    lb_dir_t *dir;
    lb_dirent_t ent;
    if (lb_lstat(path, &st) != 0) return;
    if (!st.is_dir || st.is_lnk) {
        du_print(ctx, (unsigned long)st.size, shown, human);
        return;
    }
    dir = lb_opendir(path);
    if (!dir) return;
    while (lb_readdir(dir, &ent) == 1) {
        char child[LB_PATH_MAX];
        char shown_child[LB_PATH_MAX];
        if (lb_path_join(path, ent.name, child, sizeof(child)) != 0) continue;
        snprintf(shown_child, sizeof(shown_child), "%s/%s", shown, ent.name);
        du_files(ctx, child, shown_child, human);
    }
    lb_closedir(dir);
    du_print(ctx, du_walk(path), shown, human);
}

int lb_applet_du(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0, human = 0, summary = 0, all = 0, grand = 0;
    int paths = 0;
    unsigned long total = 0;
    du_mib = 0;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] != '-' || !argv[i][1]) {
            paths++;
            continue;
        }
        if (strchr(argv[i], 'h')) human = 1;
        if (strchr(argv[i], 's')) summary = 1;
        if (strchr(argv[i], 'a')) all = 1;
        if (strchr(argv[i], 'm')) du_mib = 1;
        if (strchr(argv[i], 'k')) du_mib = 0;
        if (strchr(argv[i], 'c')) grand = 1;
    }
    (void)summary;
    if (paths == 0) {
        char path[LB_PATH_MAX];
        unsigned long n;
        if (lb_path_resolve(ctx, ".", path, sizeof(path)) != 0) return 1;
        n = du_walk(path);
        if (all) du_files(ctx, path, ".", human);
        else du_print(ctx, n, ".", human);
        if (grand) du_print(ctx, n, "total", human);
        return 0;
    }
    for (i = 1; i < argc; i++) {
        char path[LB_PATH_MAX];
        unsigned long n;
        if (argv[i][0] == '-' && argv[i][1]) continue;
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) {
            rc = 1;
            continue;
        }
        n = du_walk(path);
        total += n;
        if (all) du_files(ctx, path, argv[i], human);
        else du_print(ctx, n, argv[i], human);
    }
    if (grand) du_print(ctx, total, "total", human);
    return rc;
}

static const char *fs_type(const unsigned char *b, size_t n) {
    if (n > 1082 && b[1080] == 0x53 && b[1081] == 0xef) return "ext";
    if (n > 90 && (memcmp(b + 54, "FAT", 3) == 0 || memcmp(b + 82, "FAT", 3) == 0)) return "vfat";
    if (n > 8 && memcmp(b + 3, "NTFS", 4) == 0) return "ntfs";
    if (n > 32774 && memcmp(b + 32769, "CD001", 5) == 0) return "iso9660";
    if (n > 4 && b[0] == 'h' && b[1] == 's' && b[2] == 'q' && b[3] == 's') return "squashfs";
    return NULL;
}

static int blkid_one(lb_ctx_t *ctx, const char *shown, const char *path) {
    int fd = lb_open(path, LB_O_RDONLY, 0);
    unsigned char *buf;
    int r;
    const char *type;
    char line[LB_PATH_MAX + 64];
    if (fd < 0) return 0;
    buf = malloc(32774 + 8);
    if (!buf) {
        lb_close(fd);
        return 0;
    }
    memset(buf, 0, 32774 + 8);
    r = lb_read(fd, buf, 32774 + 8);
    lb_close(fd);
    if (r <= 0) {
        free(buf);
        return 0;
    }
    type = fs_type(buf, (size_t)r);
    free(buf);
    if (!type) return 0;
    snprintf(line, sizeof(line), "%s: TYPE=\"%s\"\n", shown, type);
    lb_puts_fd(ctx->fd_out, line);
    return 0;
}

int lb_applet_blkid(lb_ctx_t *ctx, int argc, char **argv) {
    int i;
    if (argc < 2) {
        lb_dir_t *dir = lb_opendir("/dev");
        lb_dirent_t ent;
        if (!dir) return 0;
        while (lb_readdir(dir, &ent) == 1) {
            char path[LB_PATH_MAX];
            if (lb_path_join("/dev", ent.name, path, sizeof(path)) != 0) continue;
            blkid_one(ctx, path, path);
        }
        lb_closedir(dir);
        return 0;
    }
    for (i = 1; i < argc; i++) {
        char path[LB_PATH_MAX];
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) continue;
        blkid_one(ctx, argv[i], path);
    }
    return 0;
}

static unsigned hex8(const char *s) {
    unsigned v = 0;
    int i;
    for (i = 0; i < 8; i++) {
        char c = s[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
    }
    return v;
}

static int read_exact(int fd, void *buf, size_t n) {
    char *p = buf;
    size_t left = n;
    while (left) {
        int r = lb_read(fd, p, left);
        if (r <= 0) return -1;
        p += r;
        left -= (size_t)r;
    }
    return 0;
}

static int pad4(size_t n) {
    return (int)((4 - (n % 4)) % 4);
}

static void hex_field(char *dst, unsigned v) {
    static const char *hex = "0123456789ABCDEF";
    int i;
    for (i = 7; i >= 0; i--) {
        dst[i] = hex[v & 15];
        v >>= 4;
    }
}

static int cpio_write_one(lb_ctx_t *ctx, const char *name) {
    char path[LB_PATH_MAX];
    char hdr[110];
    lb_stat_t st;
    unsigned namesize = (unsigned)strlen(name) + 1;
    unsigned filesize = 0;
    unsigned mode = 0100644;
    char *data = NULL;
    int fd;
    if (lb_path_resolve(ctx, name, path, sizeof(path)) != 0) return -1;
    if (lb_lstat(path, &st) != 0) return -1;
    mode = st.mode & 0177777;
    if (st.is_reg) filesize = (unsigned)st.size;
    memcpy(hdr, "070701", 6);
    hex_field(hdr + 6, 0);
    hex_field(hdr + 14, mode);
    hex_field(hdr + 22, (unsigned)st.uid);
    hex_field(hdr + 30, (unsigned)st.gid);
    hex_field(hdr + 38, (unsigned)(st.nlink ? st.nlink : 1));
    hex_field(hdr + 46, (unsigned)st.mtime);
    hex_field(hdr + 54, filesize);
    hex_field(hdr + 62, 0);
    hex_field(hdr + 70, 0);
    hex_field(hdr + 78, 0);
    hex_field(hdr + 86, 0);
    hex_field(hdr + 94, namesize);
    hex_field(hdr + 102, 0);
    if (lb_write_all(ctx->fd_out, hdr, 110) != 0) return -1;
    if (lb_write_all(ctx->fd_out, name, namesize) != 0) return -1;
    {
        int pad = pad4(110 + namesize);
        char z[4] = {0};
        if (pad && lb_write_all(ctx->fd_out, z, (size_t)pad) != 0) return -1;
    }
    if (filesize) {
        data = malloc(filesize);
        if (!data) return -1;
        fd = lb_open(path, LB_O_RDONLY, 0);
        if (fd < 0 || read_exact(fd, data, filesize) != 0) {
            if (fd >= 0) lb_close(fd);
            free(data);
            return -1;
        }
        lb_close(fd);
        if (lb_write_all(ctx->fd_out, data, filesize) != 0) {
            free(data);
            return -1;
        }
        free(data);
        {
            int pad = pad4(filesize);
            char z[4] = {0};
            if (pad && lb_write_all(ctx->fd_out, z, (size_t)pad) != 0) return -1;
        }
    }
    return 0;
}

static int cpio_trailer(lb_ctx_t *ctx) {
    char hdr[110];
    const char *name = "TRAILER!!!";
    unsigned namesize = 11;
    memset(hdr, '0', sizeof(hdr));
    memcpy(hdr, "070701", 6);
    hex_field(hdr + 6, 0);
    hex_field(hdr + 14, 0);
    hex_field(hdr + 22, 0);
    hex_field(hdr + 30, 0);
    hex_field(hdr + 38, 1);
    hex_field(hdr + 46, 0);
    hex_field(hdr + 54, 0);
    hex_field(hdr + 62, 0);
    hex_field(hdr + 70, 0);
    hex_field(hdr + 78, 0);
    hex_field(hdr + 86, 0);
    hex_field(hdr + 94, namesize);
    hex_field(hdr + 102, 0);
    if (lb_write_all(ctx->fd_out, hdr, 110) != 0) return -1;
    if (lb_write_all(ctx->fd_out, name, namesize) != 0) return -1;
    {
        int pad = pad4(110 + namesize);
        char z[4] = {0};
        if (pad && lb_write_all(ctx->fd_out, z, (size_t)pad) != 0) return -1;
    }
    return 0;
}

static int read_line_fd(int fd, char *buf, size_t n) {
    size_t len = 0;
    while (len + 1 < n) {
        char c;
        int r = lb_read(fd, &c, 1);
        if (r <= 0) break;
        if (c == '\n') break;
        if (c != '\r') buf[len++] = c;
    }
    buf[len] = 0;
    return len ? 1 : 0;
}

static int ensure_parent(const char *path) {
    char parent[LB_PATH_MAX];
    size_t n = strlen(path);
    size_t i;
    if (n + 1 > sizeof(parent)) return -1;
    memcpy(parent, path, n + 1);
    i = n;
    while (i > 0 && parent[i - 1] != '/' && parent[i - 1] != '\\') i--;
    if (i > 1) {
        parent[i - 1] = 0;
        lb_mkdir(parent);
    }
    return 0;
}

static int cpio_read(lb_ctx_t *ctx, int list_only) {
    for (;;) {
        char hdr[110];
        unsigned namesize, filesize, mode;
        char *name;
        char path[LB_PATH_MAX];
        if (read_exact(ctx->fd_in, hdr, 110) != 0) return 1;
        if (memcmp(hdr, "070701", 6) != 0 && memcmp(hdr, "070702", 6) != 0) return 1;
        mode = hex8(hdr + 14);
        filesize = hex8(hdr + 54);
        namesize = hex8(hdr + 94);
        if (namesize == 0 || namesize > LB_PATH_MAX) return 1;
        name = malloc(namesize);
        if (!name) return 1;
        if (read_exact(ctx->fd_in, name, namesize) != 0) {
            free(name);
            return 1;
        }
        {
            int pad = pad4(110 + namesize);
            char z[4];
            if (pad && read_exact(ctx->fd_in, z, (size_t)pad) != 0) {
                free(name);
                return 1;
            }
        }
        if (strcmp(name, "TRAILER!!!") == 0) {
            free(name);
            return 0;
        }
        if (list_only) {
            lb_puts_fd(ctx->fd_out, name);
            lb_puts_fd(ctx->fd_out, "\n");
        } else if (lb_path_resolve(ctx, name, path, sizeof(path)) == 0) {
            ensure_parent(path);
            if ((mode & 0170000) == 0040000) {
                lb_mkdir(path);
            } else {
                int fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, mode & 0777);
                unsigned left = filesize;
                char buf[4096];
                while (left) {
                    unsigned chunk = left > sizeof(buf) ? (unsigned)sizeof(buf) : left;
                    if (read_exact(ctx->fd_in, buf, chunk) != 0) {
                        if (fd >= 0) lb_close(fd);
                        free(name);
                        return 1;
                    }
                    if (fd >= 0) lb_write_all(fd, buf, chunk);
                    left -= chunk;
                }
                if (fd >= 0) lb_close(fd);
                filesize = 0;
            }
        }
        if (filesize) {
            unsigned left = filesize;
            char buf[4096];
            while (left) {
                unsigned chunk = left > sizeof(buf) ? (unsigned)sizeof(buf) : left;
                if (read_exact(ctx->fd_in, buf, chunk) != 0) {
                    free(name);
                    return 1;
                }
                left -= chunk;
            }
        }
        {
            int pad = pad4(filesize ? filesize : hex8(hdr + 54));
            char z[4];
            unsigned orig = hex8(hdr + 54);
            pad = pad4(orig);
            if (pad && read_exact(ctx->fd_in, z, (size_t)pad) != 0) {
                free(name);
                return 1;
            }
        }
        free(name);
    }
}

int lb_applet_cpio(lb_ctx_t *ctx, int argc, char **argv) {
    int mode = 0;
    int i;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0 || strcmp(argv[i], "-o") == 0) mode = 1;
        else if (strchr(argv[i], 'o') && argv[i][0] == '-') mode = 1;
        if (strcmp(argv[i], "-i") == 0 || (argv[i][0] == '-' && strchr(argv[i], 'i'))) mode = 2;
        if (strcmp(argv[i], "-t") == 0 || (argv[i][0] == '-' && strchr(argv[i], 't'))) mode = 3;
    }
    if (mode == 1) {
        char name[LB_PATH_MAX];
        while (read_line_fd(ctx->fd_in, name, sizeof(name))) {
            if (name[0] && cpio_write_one(ctx, name) != 0) return fail_cmd(ctx, "cpio");
        }
        return cpio_trailer(ctx) == 0 ? 0 : 1;
    }
    if (mode == 2) return cpio_read(ctx, 0);
    if (mode == 3) return cpio_read(ctx, 1);
    lb_puts_fd(ctx->fd_err, "cpio: need -i, -t, or -o\n");
    return 1;
}

static long long days_from_civil(int y, int m, int d) {
    int era;
    unsigned yoe, doy, doe;
    y -= m <= 2;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = (unsigned)(y - era * 400);
    doy = (unsigned)((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1);
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (long long)era * 146097 + (long long)doe - 719468;
}

int lb_applet_hwclock(lb_ctx_t *ctx, int argc, char **argv) {
    int op = 0;
    char buf[64];
    if (argc >= 2 && strcmp(argv[1], "-w") == 0) op = 1;
    else if (argc >= 2 && strcmp(argv[1], "-s") == 0) op = 2;
    if (lb_hwclock(op, buf, sizeof(buf)) != 0) return fail_cmd(ctx, "hwclock");
    if (op == 0) lb_puts_fd(ctx->fd_out, buf);
    return 0;
}

int lb_applet_logger(lb_ctx_t *ctx, int argc, char **argv) {
    char msg[1024];
    int i;
    msg[0] = 0;
    for (i = 1; i < argc; i++) {
        if (msg[0]) strncat(msg, " ", sizeof(msg) - strlen(msg) - 1);
        strncat(msg, argv[i], sizeof(msg) - strlen(msg) - 1);
    }
    if (lb_syslog(msg) != 0) return fail_cmd(ctx, "logger");
    return 0;
}

int lb_applet_route(lb_ctx_t *ctx, int argc, char **argv) {
    char buf[8192];
    if (argc >= 2 && strcmp(argv[1], "add") == 0) {
        const char *dest = "default";
        const char *gw = "";
        const char *dev = "";
        int i;
        if (argc >= 3) dest = argv[2];
        for (i = 3; i < argc; i++) {
            if (strcmp(argv[i], "gw") == 0 && i + 1 < argc) gw = argv[++i];
            else if (strcmp(argv[i], "dev") == 0 && i + 1 < argc) dev = argv[++i];
        }
        if (lb_route_add(dest, gw, dev) != 0) return fail_cmd(ctx, "route");
        return 0;
    }
    if (lb_ip_route(buf, sizeof(buf)) != 0) return fail_cmd(ctx, "route");
    return lb_puts_fd(ctx->fd_out, buf) == 0 ? 0 : 1;
}

int lb_applet_wget(lb_ctx_t *ctx, int argc, char **argv) {
    const char *url = NULL;
    const char *outname = NULL;
    const char *header = NULL;
    char *body = NULL;
    size_t len = 0;
    int i, cont = 0, timeout_ms = 0, quiet = 0;
    char path[LB_PATH_MAX];
    int fd;
    const char *base;
    long long offset = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-O") == 0 && i + 1 < argc) outname = argv[++i];
        else if (strcmp(argv[i], "-q") == 0) quiet = 1;
        else if (strcmp(argv[i], "-c") == 0) cont = 1;
        else if (strcmp(argv[i], "-T") == 0 && i + 1 < argc) timeout_ms = atoi(argv[++i]) * 1000;
        else if (strcmp(argv[i], "--header") == 0 && i + 1 < argc) header = argv[++i];
        else if (strncmp(argv[i], "--header=", 9) == 0) header = argv[i] + 9;
        else url = argv[i];
    }
    (void)quiet;
    if (!url) {
        lb_puts_fd(ctx->fd_err, "wget: missing url\n");
        return 1;
    }
    if (!outname) {
        base = strrchr(url, '/');
        outname = (base && base[1]) ? base + 1 : "index.html";
    }
    if (cont && strcmp(outname, "-") != 0 && lb_path_resolve(ctx, outname, path, sizeof(path)) == 0) {
        lb_stat_t st;
        if (lb_stat(path, &st) == 0) offset = st.size;
    }
    if (strncmp(url, "https://", 8) == 0) {
        if (offset > 0) {
            lb_puts_fd(ctx->fd_err, "wget: -c not supported for https\n");
            return 1;
        }
        if (lb_tls_http_get(url, &body, &len, header, timeout_ms) != 0) {
            lb_puts_fd(ctx->fd_err, "wget: https request failed\n");
            return 1;
        }
    } else if (lb_http_get_opt(url, &body, &len, header, timeout_ms, offset) != 0) {
        return fail_cmd(ctx, "wget");
    }
    if (strcmp(outname, "-") == 0) {
        lb_write_all(ctx->fd_out, body, len);
        free(body);
        return 0;
    }
    if (lb_path_resolve(ctx, outname, path, sizeof(path)) != 0) {
        free(body);
        return 1;
    }
    fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | (cont && offset > 0 ? LB_O_APPEND : LB_O_TRUNC), 0666);
    if (fd < 0) {
        free(body);
        return fail_cmd(ctx, "wget");
    }
    lb_write_all(fd, body, len);
    lb_close(fd);
    free(body);
    return 0;
}

static int curl_join_url(const char *base, const char *loc, char *out, size_t n) {
    if (!loc || !loc[0] || !out || n < 8) return -1;
    if (strncmp(loc, "http://", 7) == 0 || strncmp(loc, "https://", 8) == 0) {
        snprintf(out, n, "%s", loc);
        return 0;
    }
    if (loc[0] == '/') {
        const char *p = base;
        size_t i = 0;
        if (strncmp(base, "https://", 8) == 0) p = base + 8;
        else if (strncmp(base, "http://", 7) == 0) p = base + 7;
        else return -1;
        while (p[i] && p[i] != '/') i++;
        if (strncmp(base, "https://", 8) == 0)
            snprintf(out, n, "https://%.*s%s", (int)i, p, loc);
        else
            snprintf(out, n, "http://%.*s%s", (int)i, p, loc);
        return 0;
    }
    /* relative path: append after last slash of base */
    {
        const char *slash = strrchr(base, '/');
        if (!slash || slash < base + 8) snprintf(out, n, "%s/%s", base, loc);
        else snprintf(out, n, "%.*s/%s", (int)(slash - base), base, loc);
    }
    return 0;
}

/* BusyBox-style curl: HTTP(S) GET; body to stdout by default. */
int lb_applet_curl(lb_ctx_t *ctx, int argc, char **argv) {
    const char *url_arg = NULL;
    const char *outname = "-";
    const char *write_fmt = NULL;
    int remote_name = 0;
    int silent = 0;
    int fail_http = 0;
    int follow = 0;
    int retries = 0;
    int timeout_ms = 0;
    char *extra = NULL;
    size_t extra_n = 0, extra_cap = 0;
    char *body = NULL;
    size_t len = 0;
    int i, rc = 0, status = 0;
    char path[LB_PATH_MAX];
    char cur_url[2048];
    char next_url[2048];
    char location[1024];
    int attempt, redir;

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--version") == 0) {
            lb_puts_fd(ctx->fd_out, "curl lazybox (HTTP/HTTPS GET)\n");
            return 0;
        } else if (strcmp(a, "-o") == 0 && i + 1 < argc) {
            outname = argv[++i];
            remote_name = 0;
        } else if (strcmp(a, "-O") == 0) {
            remote_name = 1;
        } else if (strcmp(a, "-s") == 0 || strcmp(a, "--silent") == 0) {
            silent = 1;
        } else if (strcmp(a, "-S") == 0 || strcmp(a, "--show-error") == 0) {
            /* keep errors even with -s */
        } else if (strcmp(a, "-f") == 0 || strcmp(a, "--fail") == 0) {
            fail_http = 1;
        } else if (strcmp(a, "-k") == 0 || strcmp(a, "--insecure") == 0) {
            /* TLS stack does not verify CA yet; accepted */
        } else if (strcmp(a, "-L") == 0 || strcmp(a, "--location") == 0) {
            follow = 1;
        } else if (strcmp(a, "-w") == 0 || strcmp(a, "--write-out") == 0) {
            if (i + 1 < argc) write_fmt = argv[++i];
        } else if (strncmp(a, "--write-out=", 12) == 0) {
            write_fmt = a + 12;
        } else if (strcmp(a, "--retry") == 0 && i + 1 < argc) {
            retries = atoi(argv[++i]);
            if (retries < 0) retries = 0;
        } else if (strcmp(a, "--progress-bar") == 0 || strcmp(a, "-#") == 0) {
            /* no progress UI in scripts; accepted */
        } else if ((strcmp(a, "-m") == 0 || strcmp(a, "--max-time") == 0) && i + 1 < argc) {
            timeout_ms = atoi(argv[++i]) * 1000;
        } else if (strcmp(a, "--connect-timeout") == 0 && i + 1 < argc) {
            timeout_ms = atoi(argv[++i]) * 1000;
        } else if ((strcmp(a, "-H") == 0 || strcmp(a, "--header") == 0) && i + 1 < argc) {
            const char *h = argv[++i];
            size_t hl = strlen(h);
            if (extra_n + hl + 3 > extra_cap) {
                size_t nc = extra_cap ? extra_cap * 2 : 256;
                char *ne;
                while (nc < extra_n + hl + 3) nc *= 2;
                ne = realloc(extra, nc);
                if (!ne) {
                    free(extra);
                    return 1;
                }
                extra = ne;
                extra_cap = nc;
            }
            if (extra_n) {
                extra[extra_n++] = '\r';
                extra[extra_n++] = '\n';
            }
            memcpy(extra + extra_n, h, hl);
            extra_n += hl;
            extra[extra_n] = 0;
        } else if ((strcmp(a, "-A") == 0 || strcmp(a, "--user-agent") == 0) && i + 1 < argc) {
            char ua[320];
            size_t hl;
            snprintf(ua, sizeof(ua), "User-Agent: %s", argv[++i]);
            hl = strlen(ua);
            if (extra_n + hl + 3 > extra_cap) {
                size_t nc = extra_cap ? extra_cap * 2 : 256;
                char *ne;
                while (nc < extra_n + hl + 3) nc *= 2;
                ne = realloc(extra, nc);
                if (!ne) {
                    free(extra);
                    return 1;
                }
                extra = ne;
                extra_cap = nc;
            }
            if (extra_n) {
                extra[extra_n++] = '\r';
                extra[extra_n++] = '\n';
            }
            memcpy(extra + extra_n, ua, hl);
            extra_n += hl;
            extra[extra_n] = 0;
        } else if (a[0] == '-' && a[1] && a[1] != '-') {
            /* short cluster: -fsSL → -f -s -S -L */
            const char *p;
            for (p = a + 1; *p; p++) {
                if (*p == 's') silent = 1;
                else if (*p == 'S') { /* show-error */ }
                else if (*p == 'f') fail_http = 1;
                else if (*p == 'k') { /* insecure */ }
                else if (*p == 'L') follow = 1;
                else if (*p == 'O') remote_name = 1;
                else if (*p == '#') { /* progress-bar */ }
                else if (*p == 'o' && i + 1 < argc) {
                    outname = argv[++i];
                    remote_name = 0;
                } else if ((*p == 'm' || *p == 'H' || *p == 'A' || *p == 'd' || *p == 'X' || *p == 'u' ||
                            *p == 'e') &&
                           i + 1 < argc) {
                    i++;
                }
            }
        } else if (a[0] == '-') {
            /* ignore unknown long flags */
        } else {
            url_arg = a;
        }
    }
    (void)silent;
    if (!url_arg) {
        lb_puts_fd(ctx->fd_err, "curl: no URL specified\n");
        free(extra);
        return 2;
    }
    if (strncmp(url_arg, "http://", 7) != 0 && strncmp(url_arg, "https://", 8) != 0 &&
        strchr(url_arg, '/') && url_arg[0] != '/') {
        /* host/path without scheme → https */
        snprintf(cur_url, sizeof(cur_url), "https://%s", url_arg);
    } else {
        snprintf(cur_url, sizeof(cur_url), "%s", url_arg);
    }
    if (remote_name) {
        const char *base = strrchr(cur_url, '/');
        outname = (base && base[1]) ? base + 1 : "index.html";
    }

    for (attempt = 0; attempt <= retries; attempt++) {
        int fetch_rc = -1;
        free(body);
        body = NULL;
        len = 0;
        status = 0;
        for (redir = 0; redir < (follow ? 16 : 1); redir++) {
            location[0] = 0;
            if (strncmp(cur_url, "https://", 8) == 0) {
                fetch_rc = lb_tls_http_get_ex(cur_url, &body, &len, extra, timeout_ms, &status, location,
                                              sizeof(location));
            } else if (strncmp(cur_url, "http://", 7) == 0) {
                fetch_rc = lb_http_get_ex(cur_url, &body, &len, extra, timeout_ms, 0, &status, location,
                                         sizeof(location));
            } else {
                free(extra);
                free(body);
                lb_puts_fd(ctx->fd_err, "curl: unsupported url\n");
                return 1;
            }
            if (fetch_rc != 0) {
                free(body);
                body = NULL;
                len = 0;
                break;
            }
            if (follow && status >= 300 && status < 400 && location[0]) {
                if (curl_join_url(cur_url, location, next_url, sizeof(next_url)) != 0) break;
                free(body);
                body = NULL;
                len = 0;
                snprintf(cur_url, sizeof(cur_url), "%s", next_url);
                continue;
            }
            break;
        }
        if (fetch_rc == 0) break;
        if (attempt < retries) lb_sleep_ms((unsigned)(200u << (attempt > 4 ? 4 : attempt)));
    }
    free(extra);
    if (!body) {
        lb_puts_fd(ctx->fd_err, "curl: request failed\n");
        return 1;
    }
    if (fail_http && (status < 200 || status >= 300)) {
        char line[64];
        snprintf(line, sizeof(line), "curl: HTTP error %d\n", status);
        lb_puts_fd(ctx->fd_err, line);
        free(body);
        return 22;
    }
    if (strcmp(outname, "-") == 0) {
        if (lb_write_all(ctx->fd_out, body, len) != 0) rc = 1;
    } else if (strcmp(outname, "/dev/null") == 0 || strcmp(outname, "NUL") == 0 ||
               strcmp(outname, "nul") == 0) {
        /* discard body */
    } else {
        if (lb_path_resolve(ctx, outname, path, sizeof(path)) != 0) {
            free(body);
            return 1;
        }
        {
            int fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0666);
            if (fd < 0) {
                free(body);
                return fail_cmd(ctx, "curl");
            }
            if (lb_write_all(fd, body, len) != 0) rc = 1;
            lb_close(fd);
        }
    }
    if (write_fmt) {
        const char *p = write_fmt;
        while (*p) {
            if (p[0] == '%' && p[1] == '{') {
                const char *end = strchr(p + 2, '}');
                if (end) {
                    size_t kn = (size_t)(end - (p + 2));
                    char key[64];
                    char num[32];
                    if (kn >= sizeof(key)) kn = sizeof(key) - 1;
                    memcpy(key, p + 2, kn);
                    key[kn] = 0;
                    if (strcmp(key, "http_code") == 0) {
                        snprintf(num, sizeof(num), "%d", status);
                        lb_puts_fd(ctx->fd_out, num);
                    } else if (strcmp(key, "size_download") == 0) {
                        snprintf(num, sizeof(num), "%zu", len);
                        lb_puts_fd(ctx->fd_out, num);
                    } else if (strcmp(key, "url_effective") == 0) {
                        lb_puts_fd(ctx->fd_out, cur_url);
                    }
                    p = end + 1;
                    continue;
                }
            }
            if (p[0] == '\\' && p[1] == 'n') {
                lb_puts_fd(ctx->fd_out, "\n");
                p += 2;
                continue;
            }
            lb_write_all(ctx->fd_out, p, 1);
            p++;
        }
    }
    free(body);
    return rc;
}

int lb_applet_nc(lb_ctx_t *ctx, int argc, char **argv) {
    int listen_mode = 0;
    const char *host = NULL;
    int port = 0;
    int i, udp = 0, local_port = 0, timeout_ms = 0, probe = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-l") == 0) listen_mode = 1;
        else if (strcmp(argv[i], "-u") == 0) udp = 1;
        else if (strcmp(argv[i], "-z") == 0) probe = 1;
        else if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) local_port = atoi(argv[++i]);
        else if (strcmp(argv[i], "-w") == 0 && i + 1 < argc) timeout_ms = atoi(argv[++i]) * 1000;
        else if (!host && !listen_mode) host = argv[i];
        else port = atoi(argv[i]);
    }
    if (listen_mode && !port && host) port = atoi(host);
    if (listen_mode && local_port > 0 && !port) port = local_port;
    if (!port) {
        lb_puts_fd(ctx->fd_err, "nc: missing port\n");
        return 1;
    }
    if (udp || local_port || timeout_ms || probe) {
        if (lb_nc_relay(host, port, listen_mode, udp, local_port, timeout_ms, probe, ctx->fd_in, ctx->fd_out) != 0)
            return fail_cmd(ctx, "nc");
        return 0;
    }
    if (lb_tcp_relay(host, port, listen_mode, ctx->fd_in, ctx->fd_out) != 0) return fail_cmd(ctx, "nc");
    return 0;
}

long long lb_date_parse(const char *s);
long long lb_date_parse(const char *s) {
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, se = 0;
    if (!s) return -1;
    if (s[0] == '@') return atoll(s + 1);
    if (sscanf(s, "%d-%d-%d %d:%d:%d", &y, &mo, &d, &h, &mi, &se) >= 3 ||
        sscanf(s, "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &se) >= 3) {
        return days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + se;
    }
    return -1;
}
