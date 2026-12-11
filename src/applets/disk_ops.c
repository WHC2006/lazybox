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

static void put16(unsigned char *p, unsigned v) {
    p[0] = (unsigned char)(v & 255);
    p[1] = (unsigned char)((v >> 8) & 255);
}

static void put32(unsigned char *p, unsigned v) {
    p[0] = (unsigned char)(v & 255);
    p[1] = (unsigned char)((v >> 8) & 255);
    p[2] = (unsigned char)((v >> 16) & 255);
    p[3] = (unsigned char)((v >> 24) & 255);
}

static unsigned get16(const unsigned char *p) {
    return (unsigned)p[0] | ((unsigned)p[1] << 8);
}

static unsigned get32(const unsigned char *p) {
    return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

static int write_zeros(int fd, long long n) {
    char buf[4096];
    memset(buf, 0, sizeof(buf));
    while (n > 0) {
        size_t chunk = n > (long long)sizeof(buf) ? sizeof(buf) : (size_t)n;
        if (lb_write_all(fd, buf, chunk) != 0) return -1;
        n -= (long long)chunk;
    }
    return 0;
}

static int prepare_image(const char *path, long long want, int *created) {
    lb_stat_t st;
    int fd;
    if (lb_stat(path, &st) == 0) {
        if (created) *created = 0;
        if (st.size >= want) return 0;
        fd = lb_open(path, LB_O_RDWR, 0);
        if (fd < 0) return -1;
        if (lb_seek(fd, 0, 2) < 0 || write_zeros(fd, want - st.size) != 0) {
            lb_close(fd);
            return -1;
        }
        lb_close(fd);
        return 0;
    }
    fd = lb_open(path, LB_O_RDWR | LB_O_CREAT | LB_O_TRUNC, 0644);
    if (fd < 0) return -1;
    if (write_zeros(fd, want) != 0) {
        lb_close(fd);
        return -1;
    }
    lb_close(fd);
    if (created) *created = 1;
    return 0;
}

static int read_at(const char *path, long long off, void *buf, size_t n) {
    int fd = lb_open(path, LB_O_RDONLY, 0);
    int r;
    if (fd < 0) return -1;
    if (lb_seek(fd, off, 0) < 0) {
        lb_close(fd);
        return -1;
    }
    r = lb_read(fd, buf, n);
    lb_close(fd);
    return r;
}

static int write_at(const char *path, long long off, const void *buf, size_t n) {
    int fd = lb_open(path, LB_O_RDWR, 0);
    if (fd < 0) return -1;
    if (lb_seek(fd, off, 0) < 0) {
        lb_close(fd);
        return -1;
    }
    if (lb_write_all(fd, buf, n) != 0) {
        lb_close(fd);
        return -1;
    }
    lb_close(fd);
    return 0;
}

static const char *base_name(const char *path) {
    const char *s = path;
    const char *p;
    for (p = path; *p; p++) {
        if (*p == '/' || *p == '\\') s = p + 1;
    }
    return s;
}

static void sidecar_path(const char *path, char *out, size_t n) {
    const char *base = base_name(path);
    size_t dirlen = (size_t)(base - path);
    if (dirlen + strlen(base) + 10 > n) {
        snprintf(out, n, ".%s.lbattr", base);
        return;
    }
    memcpy(out, path, dirlen);
    out[dirlen] = 0;
    snprintf(out + dirlen, n - dirlen, ".%s.lbattr", base);
}

static unsigned flags_from_text(const char *s) {
    unsigned f = 0;
    for (; s && *s; s++) {
        if (*s == 'i') f |= 0x10;
        else if (*s == 'a') f |= 0x20;
    }
    return f;
}

static void text_from_flags(unsigned f, char *out, size_t n) {
    size_t i = 0;
    if (n == 0) return;
    if ((f & 0x10) && i + 1 < n) out[i++] = 'i';
    if ((f & 0x20) && i + 1 < n) out[i++] = 'a';
    out[i] = 0;
}

static int load_flags(const char *path, unsigned *flags) {
    char side[LB_PATH_MAX];
    char buf[64];
    int fd, r;
    sidecar_path(path, side, sizeof(side));
    fd = lb_open(side, LB_O_RDONLY, 0);
    if (fd < 0) {
        if (lb_file_flags(path, flags, 0) == 0) return 0;
        *flags = 0;
        return 0;
    }
    r = lb_read(fd, buf, sizeof(buf) - 1);
    lb_close(fd);
    if (r < 0) r = 0;
    buf[r] = 0;
    *flags = flags_from_text(buf);
    return 0;
}

static int save_flags(const char *path, unsigned flags) {
    char side[LB_PATH_MAX];
    char text[8];
    int fd;
    lb_file_flags(path, &flags, 1);
    sidecar_path(path, side, sizeof(side));
    text_from_flags(flags, text, sizeof(text));
    fd = lb_open(side, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0644);
    if (fd < 0) return -1;
    if (text[0]) lb_write_all(fd, text, strlen(text));
    lb_close(fd);
    return 0;
}

static void format_uuid(const unsigned char *u, char *out, size_t n) {
    snprintf(out, n,
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7],
             u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);
}

static int str_ieq(const char *a, const char *b) {
    while (*a && *b) {
        char ca = *a, cb = *b;
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
        if (ca != cb) return 0;
        a++;
        b++;
    }
    return *a == 0 && *b == 0;
}

int lb_applet_lsblk(lb_ctx_t *ctx, int argc, char **argv) {
    char buf[8192];
    int i;
    lb_puts_fd(ctx->fd_out, "NAME SIZE\n");
    if (argc > 1) {
        for (i = 1; i < argc; i++) {
            char path[LB_PATH_MAX];
            unsigned long long bytes = 0;
            char line[LB_PATH_MAX + 32];
            if (argv[i][0] == '-') continue;
            if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) continue;
            if (lb_block_bytes(path, &bytes) != 0) return fail_cmd(ctx, "lsblk");
            snprintf(line, sizeof(line), "%s %llu\n", argv[i], bytes);
            lb_puts_fd(ctx->fd_out, line);
        }
        return 0;
    }
    if (lb_list_blocks(buf, sizeof(buf)) != 0) return fail_cmd(ctx, "lsblk");
    if (buf[0]) lb_puts_fd(ctx->fd_out, buf);
    return 0;
}

int lb_applet_fdisk(lb_ctx_t *ctx, int argc, char **argv) {
    const char *file = NULL;
    char path[LB_PATH_MAX];
    unsigned char sec[512];
    int i, p;
    char line[160];
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-l") == 0) continue;
        if (argv[i][0] == '-') continue;
        file = argv[i];
    }
    if (!file) {
        char buf[8192];
        if (lb_list_blocks(buf, sizeof(buf)) != 0) return fail_cmd(ctx, "fdisk");
        lb_puts_fd(ctx->fd_out, buf[0] ? buf : "no disks\n");
        return 0;
    }
    if (lb_path_resolve(ctx, file, path, sizeof(path)) != 0) return 1;
    if (read_at(path, 0, sec, sizeof(sec)) < 512) return fail_cmd(ctx, "fdisk");
    snprintf(line, sizeof(line), "Disk %s\n", file);
    lb_puts_fd(ctx->fd_out, line);
    if (sec[510] != 0x55 || sec[511] != 0xaa) {
        lb_puts_fd(ctx->fd_out, "no partition table\n");
        return 0;
    }
    for (p = 0; p < 4; p++) {
        const unsigned char *e = sec + 446 + p * 16;
        unsigned type = e[4];
        unsigned start = get32(e + 8);
        unsigned count = get32(e + 12);
        if (!type && !count) continue;
        snprintf(line, sizeof(line), "%d type %u start %u sectors %u\n", p + 1, type, start, count);
        lb_puts_fd(ctx->fd_out, line);
    }
    return 0;
}

static int make_ext(lb_ctx_t *ctx, int argc, char **argv, const char *cmd) {
    const char *file = NULL;
    const char *label = "";
    long long blocks = 1024;
    int block_size = 1024;
    int i;
    char path[LB_PATH_MAX];
    unsigned char sb[1024];
    unsigned char uuid[16];
    lb_stat_t st;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-L") == 0 && i + 1 < argc) label = argv[++i];
        else if (strcmp(argv[i], "-b") == 0 && i + 1 < argc) block_size = atoi(argv[++i]);
        else if (strcmp(argv[i], "-F") == 0 || strcmp(argv[i], "-f") == 0 || strcmp(argv[i], "-n") == 0) continue;
        else if (argv[i][0] == '-') continue;
        else if (!file) file = argv[i];
        else blocks = atoll(argv[i]);
    }
    if (!file) return 1;
    if (block_size < 1024) block_size = 1024;
    if (blocks < 64) blocks = 64;
    if (lb_path_resolve(ctx, file, path, sizeof(path)) != 0) return 1;
    if (lb_stat(path, &st) == 0 && st.size > 2048 && argc > 0) {
        int saw_blocks = 0;
        int seen = 0;
        for (i = 1; i < argc; i++) {
            if (strcmp(argv[i], "-L") == 0 || strcmp(argv[i], "-b") == 0) {
                i++;
                continue;
            }
            if (argv[i][0] == '-') continue;
            if (seen) saw_blocks = 1;
            seen = 1;
        }
        if (!saw_blocks) blocks = st.size / block_size;
    }
    if (prepare_image(path, blocks * block_size, NULL) != 0) return fail_cmd(ctx, cmd);
    memset(sb, 0, sizeof(sb));
    put32(sb + 0, 128);
    put32(sb + 4, (unsigned)blocks);
    put32(sb + 20, block_size == 1024 ? 1 : 0);
    put32(sb + 24, block_size == 1024 ? 0 : 1);
    put32(sb + 32, (unsigned)blocks);
    put32(sb + 40, 128);
    put16(sb + 56, 0xEF53);
    put16(sb + 58, 1);
    put32(sb + 76, 1);
    put32(sb + 84, 11);
    put16(sb + 88, 128);
    uuid[0] = 0x6c;
    uuid[1] = 0x62;
    for (i = 2; i < 16; i++) uuid[i] = (unsigned char)(i * 17 + (label[0] ? (unsigned char)label[i % (int)strlen(label)] : 0));
    memcpy(sb + 104, uuid, 16);
    snprintf((char *)sb + 120, 16, "%s", label);
    if (write_at(path, 1024, sb, sizeof(sb)) != 0) return fail_cmd(ctx, cmd);
    return 0;
}

int lb_applet_mke2fs(lb_ctx_t *ctx, int argc, char **argv) {
    return make_ext(ctx, argc, argv, "mke2fs");
}

static int make_vfat(lb_ctx_t *ctx, int argc, char **argv, const char *cmd) {
    const char *file = NULL;
    const char *label = "NO NAME    ";
    char lab[12];
    int i;
    char path[LB_PATH_MAX];
    unsigned char sec[512];
    lb_stat_t st;
    long long size = 1024 * 1024;
    for (i = 1; i < argc; i++) {
        if ((strcmp(argv[i], "-n") == 0 || strcmp(argv[i], "-L") == 0) && i + 1 < argc) label = argv[++i];
        else if (argv[i][0] == '-') continue;
        else if (!file) file = argv[i];
    }
    if (!file) return 1;
    if (lb_path_resolve(ctx, file, path, sizeof(path)) != 0) return 1;
    if (lb_stat(path, &st) == 0 && st.size >= 512) size = st.size;
    if (prepare_image(path, size, NULL) != 0) return fail_cmd(ctx, cmd);
    memset(sec, 0, sizeof(sec));
    sec[0] = 0xeb;
    sec[1] = 0x3c;
    sec[2] = 0x90;
    memcpy(sec + 3, "LAZYBOX ", 8);
    put16(sec + 11, 512);
    sec[13] = 1;
    put16(sec + 14, 1);
    sec[16] = 2;
    put16(sec + 17, 512);
    put16(sec + 19, (unsigned)(size / 512));
    sec[21] = 0xf8;
    put16(sec + 22, 9);
    memset(lab, ' ', 11);
    lab[11] = 0;
    for (i = 0; i < 11 && label[i]; i++) lab[i] = label[i];
    memcpy(sec + 43, lab, 11);
    memcpy(sec + 54, "FAT16   ", 8);
    sec[510] = 0x55;
    sec[511] = 0xaa;
    if (write_at(path, 0, sec, sizeof(sec)) != 0) return fail_cmd(ctx, cmd);
    return 0;
}

int lb_applet_mkfs_vfat(lb_ctx_t *ctx, int argc, char **argv) {
    return make_vfat(ctx, argc, argv, "mkfs.vfat");
}

int lb_applet_mkswap(lb_ctx_t *ctx, int argc, char **argv) {
    const char *file = NULL;
    const char *label = "";
    int i;
    char path[LB_PATH_MAX];
    unsigned char page[4096];
    lb_stat_t st;
    long long size = 64 * 1024;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-L") == 0 && i + 1 < argc) label = argv[++i];
        else if (argv[i][0] == '-') continue;
        else if (!file) file = argv[i];
    }
    if (!file) return 1;
    if (lb_path_resolve(ctx, file, path, sizeof(path)) != 0) return 1;
    if (lb_stat(path, &st) == 0 && st.size >= 4096) size = st.size;
    if (prepare_image(path, size < 4096 ? 4096 : size, NULL) != 0) return fail_cmd(ctx, "mkswap");
    memset(page, 0, sizeof(page));
    put32(page + 1024, 1);
    snprintf((char *)page + 1052, 16, "%s", label);
    memcpy(page + 4086, "SWAPSPACE2", 10);
    if (write_at(path, 0, page, sizeof(page)) != 0) return fail_cmd(ctx, "mkswap");
    return 0;
}

static int swap_cmd(lb_ctx_t *ctx, int argc, char **argv, int enable) {
    char path[LB_PATH_MAX];
    int i;
    const char *file = NULL;
    if (enable && argc < 2) {
        char buf[4096];
        if (lb_swap_list(buf, sizeof(buf)) != 0) return fail_cmd(ctx, "swapon");
        lb_puts_fd(ctx->fd_out, buf);
        return 0;
    }
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        file = argv[i];
    }
    if (!file) return 1;
    if (lb_path_resolve(ctx, file, path, sizeof(path)) != 0) return 1;
    if (lb_swapon(path, enable) != 0) return fail_cmd(ctx, enable ? "swapon" : "swapoff");
    return 0;
}

int lb_applet_swapon(lb_ctx_t *ctx, int argc, char **argv) {
    return swap_cmd(ctx, argc, argv, 1);
}

int lb_applet_swapoff(lb_ctx_t *ctx, int argc, char **argv) {
    return swap_cmd(ctx, argc, argv, 0);
}

static int is_ext(const unsigned char *sb, int n) {
    return n >= 58 && get16(sb + 56) == 0xEF53;
}

static int is_fat(const unsigned char *b, int n) {
    if (n < 90) return 0;
    return memcmp(b + 54, "FAT", 3) == 0 || memcmp(b + 82, "FAT", 3) == 0;
}

static int is_minix(const unsigned char *sb, int n) {
    unsigned mag;
    if (n < 18) return 0;
    mag = get16(sb + 16);
    return mag == 0x137F || mag == 0x138F || mag == 0x2468 || mag == 0x2478;
}

int lb_applet_fsck(lb_ctx_t *ctx, int argc, char **argv) {
    const char *file = NULL;
    char path[LB_PATH_MAX];
    unsigned char buf[2048];
    int i, n;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-t") == 0 && i + 1 < argc) {
            i++;
            continue;
        }
        if (argv[i][0] == '-') continue;
        file = argv[i];
    }
    if (!file) return 1;
    if (lb_path_resolve(ctx, file, path, sizeof(path)) != 0) return 1;
    n = read_at(path, 0, buf, sizeof(buf));
    if (n < 0) return fail_cmd(ctx, "fsck");
    if (is_fat(buf, n)) return 0;
    if (n >= 2048 && is_ext(buf + 1024, n - 1024)) return 0;
    if (n >= 1042) {
        unsigned char sb[32];
        if (read_at(path, 1024, sb, sizeof(sb)) >= 18 && is_minix(sb, 18)) return 0;
    }
    if (n >= 512) {
        unsigned char page[4096];
        int m = read_at(path, 0, page, sizeof(page));
        if (m >= 4096 && memcmp(page + 4086, "SWAPSPACE2", 10) == 0) return 0;
    }
    lb_puts_fd(ctx->fd_err, "fsck: unknown filesystem\n");
    return 1;
}

int lb_applet_mkfs_minix(lb_ctx_t *ctx, int argc, char **argv) {
    const char *file = NULL;
    int i;
    char path[LB_PATH_MAX];
    unsigned char sb[1024];
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        if (!file) file = argv[i];
    }
    if (!file) return 1;
    if (lb_path_resolve(ctx, file, path, sizeof(path)) != 0) return 1;
    if (prepare_image(path, 64 * 1024, NULL) != 0) return fail_cmd(ctx, "mkfs.minix");
    memset(sb, 0, sizeof(sb));
    put16(sb + 0, 64);
    put16(sb + 2, 64);
    put16(sb + 16, 0x138F);
    if (write_at(path, 1024, sb, sizeof(sb)) != 0) return fail_cmd(ctx, "mkfs.minix");
    return 0;
}

int lb_applet_fsck_minix(lb_ctx_t *ctx, int argc, char **argv) {
    const char *file = NULL;
    int i;
    char path[LB_PATH_MAX];
    unsigned char sb[32];
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        file = argv[i];
    }
    if (!file) return 1;
    if (lb_path_resolve(ctx, file, path, sizeof(path)) != 0) return 1;
    if (read_at(path, 1024, sb, sizeof(sb)) < 18) return fail_cmd(ctx, "fsck.minix");
    if (!is_minix(sb, 18)) {
        lb_puts_fd(ctx->fd_err, "fsck.minix: bad magic\n");
        return 1;
    }
    return 0;
}

int lb_applet_blockdev(lb_ctx_t *ctx, int argc, char **argv) {
    const char *op = NULL;
    const char *file = NULL;
    char path[LB_PATH_MAX];
    unsigned long long bytes = 0;
    char line[64];
    int i;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && !op) op = argv[i];
        else if (argv[i][0] != '-') file = argv[i];
    }
    if (!op || !file) return 1;
    if (lb_path_resolve(ctx, file, path, sizeof(path)) != 0) return 1;
    if (lb_block_bytes(path, &bytes) != 0) return fail_cmd(ctx, "blockdev");
    if (strcmp(op, "--getsize64") == 0) snprintf(line, sizeof(line), "%llu\n", bytes);
    else if (strcmp(op, "--getsz") == 0) snprintf(line, sizeof(line), "%llu\n", bytes / 512ULL);
    else if (strcmp(op, "--getss") == 0) snprintf(line, sizeof(line), "512\n");
    else if (strcmp(op, "--getbsz") == 0) snprintf(line, sizeof(line), "1024\n");
    else return 1;
    lb_puts_fd(ctx->fd_out, line);
    return 0;
}

static int label_of(const char *path, char *label, size_t n, char *uuid, size_t un) {
    unsigned char sb[1024];
    unsigned char sec[512];
    int r;
    if (label && n) label[0] = 0;
    if (uuid && un) uuid[0] = 0;
    r = read_at(path, 1024, sb, sizeof(sb));
    if (r >= 136 && is_ext(sb, r)) {
        size_t k = 0;
        while (k + 1 < n && k < 16 && sb[120 + k]) {
            label[k] = (char)sb[120 + k];
            k++;
        }
        if (label && n) label[k] = 0;
        if (uuid && un && r >= 120) format_uuid(sb + 104, uuid, un);
        return 0;
    }
    r = read_at(path, 0, sec, sizeof(sec));
    if (r >= 90 && is_fat(sec, r)) {
        size_t k = 0;
        while (k + 1 < n && k < 11 && sec[43 + k] && sec[43 + k] != ' ') {
            label[k] = (char)sec[43 + k];
            k++;
        }
        if (label && n) label[k] = 0;
        return 0;
    }
    return -1;
}

int lb_applet_findfs(lb_ctx_t *ctx, int argc, char **argv) {
    const char *spec;
    const char *want;
    int by_uuid = 0;
    lb_dir_t *d;
    lb_dirent_t ent;
    if (argc < 2) return 1;
    spec = argv[1];
    if (strncmp(spec, "LABEL=", 6) == 0) want = spec + 6;
    else if (strncmp(spec, "UUID=", 5) == 0) {
        want = spec + 5;
        by_uuid = 1;
    } else return 1;
    d = lb_opendir(ctx->cwd);
    if (!d) return fail_cmd(ctx, "findfs");
    while (lb_readdir(d, &ent) == 1) {
        char path[LB_PATH_MAX];
        lb_stat_t st;
        char label[32];
        char uuid[48];
        if (ent.name[0] == '.') continue;
        if (lb_path_join(ctx->cwd, ent.name, path, sizeof(path)) != 0) continue;
        if (lb_stat(path, &st) != 0 || !st.is_reg) continue;
        if (label_of(path, label, sizeof(label), uuid, sizeof(uuid)) != 0) continue;
        if ((!by_uuid && strcmp(label, want) == 0) || (by_uuid && str_ieq(uuid, want))) {
            lb_puts_fd(ctx->fd_out, ent.name);
            lb_puts_fd(ctx->fd_out, "\n");
            lb_closedir(d);
            return 0;
        }
    }
    lb_closedir(d);
    return 1;
}

int lb_applet_mountpoint(lb_ctx_t *ctx, int argc, char **argv) {
    const char *file = NULL;
    int quiet = 0;
    int i, r;
    char path[LB_PATH_MAX];
    char line[LB_PATH_MAX + 32];
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-q") == 0) quiet = 1;
        else if (argv[i][0] == '-') continue;
        else file = argv[i];
    }
    if (!file) return 1;
    if (lb_path_resolve(ctx, file, path, sizeof(path)) != 0) return 1;
    r = lb_is_mountpoint(path);
    if (r < 0) return fail_cmd(ctx, "mountpoint");
    if (!quiet) {
        snprintf(line, sizeof(line), "%s is %sa mountpoint\n", file, r ? "" : "not ");
        lb_puts_fd(ctx->fd_out, line);
    }
    return r ? 0 : 1;
}

int lb_applet_fstrim(lb_ctx_t *ctx, int argc, char **argv) {
    const char *file = NULL;
    int i;
    char path[LB_PATH_MAX];
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        file = argv[i];
    }
    if (!file) return 1;
    if (lb_path_resolve(ctx, file, path, sizeof(path)) != 0) return 1;
    if (lb_fstrim(path) != 0) return fail_cmd(ctx, "fstrim");
    return 0;
}

int lb_applet_blkdiscard(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    if (argc < 2) return 1;
    if (lb_path_resolve(ctx, argv[argc - 1], path, sizeof(path)) != 0) return 1;
    if (lb_blkdiscard(path) != 0) return fail_cmd(ctx, "blkdiscard");
    return 0;
}

int lb_applet_tune2fs(lb_ctx_t *ctx, int argc, char **argv) {
    const char *file = NULL;
    const char *label = NULL;
    int list = 0;
    int i;
    char path[LB_PATH_MAX];
    unsigned char sb[1024];
    char line[128];
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-l") == 0) list = 1;
        else if (strcmp(argv[i], "-L") == 0 && i + 1 < argc) label = argv[++i];
        else if (argv[i][0] == '-') continue;
        else file = argv[i];
    }
    if (!file) return 1;
    if (lb_path_resolve(ctx, file, path, sizeof(path)) != 0) return 1;
    if (read_at(path, 1024, sb, sizeof(sb)) < 136 || !is_ext(sb, 136)) {
        lb_puts_fd(ctx->fd_err, "tune2fs: not an ext filesystem\n");
        return 1;
    }
    if (label) {
        memset(sb + 120, 0, 16);
        snprintf((char *)sb + 120, 16, "%s", label);
        if (write_at(path, 1024, sb, sizeof(sb)) != 0) return fail_cmd(ctx, "tune2fs");
    }
    if (list || !label) {
        char name[17];
        memcpy(name, sb + 120, 16);
        name[16] = 0;
        snprintf(line, sizeof(line), "Filesystem volume name: %s\n", name);
        lb_puts_fd(ctx->fd_out, line);
        snprintf(line, sizeof(line), "Block size: %u\n", 1024u << get32(sb + 24));
        lb_puts_fd(ctx->fd_out, line);
        snprintf(line, sizeof(line), "Inode count: %u\n", get32(sb + 0));
        lb_puts_fd(ctx->fd_out, line);
    }
    return 0;
}

int lb_applet_chattr(lb_ctx_t *ctx, int argc, char **argv) {
    const char *mode = NULL;
    int i;
    int rc = 0;
    for (i = 1; i < argc; i++) {
        if (!mode && (argv[i][0] == '+' || argv[i][0] == '-' || argv[i][0] == '=')) {
            mode = argv[i];
            continue;
        }
        if (!mode || argv[i][0] == '-') continue;
        {
            char path[LB_PATH_MAX];
            unsigned flags = 0;
            unsigned bits = flags_from_text(mode + 1);
            if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) {
                rc = 1;
                continue;
            }
            if (load_flags(path, &flags) != 0) {
                rc = 1;
                continue;
            }
            if (mode[0] == '+') flags |= bits;
            else if (mode[0] == '-') flags &= ~bits;
            else flags = bits;
            if (save_flags(path, flags) != 0) rc = fail_cmd(ctx, "chattr");
        }
    }
    if (!mode) return 1;
    return rc;
}

int lb_applet_lsattr(lb_ctx_t *ctx, int argc, char **argv) {
    int i;
    int any = 0;
    int rc = 0;
    for (i = 1; i < argc; i++) {
        char path[LB_PATH_MAX];
        unsigned flags = 0;
        char line[LB_PATH_MAX + 32];
        if (argv[i][0] == '-') continue;
        any = 1;
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) {
            rc = 1;
            continue;
        }
        if (load_flags(path, &flags) != 0) {
            rc = 1;
            continue;
        }
        snprintf(line, sizeof(line), "%c%c------------- %s\n",
                 (flags & 0x10) ? 'i' : '-',
                 (flags & 0x20) ? 'a' : '-',
                 argv[i]);
        lb_puts_fd(ctx->fd_out, line);
    }
    if (!any) {
        char line[64];
        unsigned flags = 0;
        char path[LB_PATH_MAX];
        if (lb_path_resolve(ctx, ".", path, sizeof(path)) != 0) return 1;
        load_flags(path, &flags);
        snprintf(line, sizeof(line), "%c%c------------- .\n",
                 (flags & 0x10) ? 'i' : '-',
                 (flags & 0x20) ? 'a' : '-');
        lb_puts_fd(ctx->fd_out, line);
    }
    return rc;
}

int lb_applet_eject(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    const char *dev = argc > 1 ? argv[argc - 1] : NULL;
    if (dev && dev[0] == '-') dev = NULL;
    if (dev) {
        if (lb_path_resolve(ctx, dev, path, sizeof(path)) != 0) return 1;
        if (lb_eject(path) != 0) return fail_cmd(ctx, "eject");
        return 0;
    }
    if (lb_eject("/dev/cdrom") != 0) return fail_cmd(ctx, "eject");
    return 0;
}

int lb_applet_freeramdisk(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    if (argc < 2) return 1;
    if (lb_path_resolve(ctx, argv[1], path, sizeof(path)) != 0) return 1;
    if (lb_freeramdisk(path) != 0) return fail_cmd(ctx, "freeramdisk");
    return 0;
}
