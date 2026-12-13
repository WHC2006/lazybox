#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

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

static int write_path(const char *path, const char *data, size_t n) {
    int fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0644);
    int rc;
    if (fd < 0) return -1;
    rc = lb_write_all(fd, data, n);
    lb_close(fd);
    return rc;
}

static int append_path(const char *path, const char *data, size_t n) {
    int fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_APPEND, 0644);
    int rc;
    if (fd < 0) return -1;
    rc = lb_write_all(fd, data, n);
    lb_close(fd);
    return rc;
}

static void mkdir_p3(lb_ctx_t *ctx, const char *a, const char *b, const char *c) {
    char path[LB_PATH_MAX];
    if (a && lb_path_resolve(ctx, a, path, sizeof(path)) == 0) lb_mkdir(path);
    if (b && lb_path_resolve(ctx, b, path, sizeof(path)) == 0) lb_mkdir(path);
    if (c && lb_path_resolve(ctx, c, path, sizeof(path)) == 0) lb_mkdir(path);
}

static const char *last_operand(int argc, char **argv) {
    int i;
    const char *found = NULL;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1]) {
            if (argv[i][1] && strchr("dDmnNsS", argv[i][1]) && argv[i][2] == 0 && i + 1 < argc) i++;
            continue;
        }
        found = argv[i];
    }
    return found;
}

static int copy_named(lb_ctx_t *ctx, const char *src, const char *dst) {
    char sp[LB_PATH_MAX], dp[LB_PATH_MAX];
    size_t n = 0;
    char *data;
    int rc;
    if (lb_path_resolve(ctx, src, sp, sizeof(sp)) != 0) return -1;
    if (lb_path_resolve(ctx, dst, dp, sizeof(dp)) != 0) return -1;
    data = read_path(sp, &n);
    if (!data) return -1;
    rc = write_path(dp, data, n);
    free(data);
    return rc;
}

int lb_applet_flashcp(lb_ctx_t *ctx, int argc, char **argv) {
    const char *src = NULL, *dst = NULL;
    int i;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        if (!src) src = argv[i];
        else if (!dst) dst = argv[i];
    }
    if (!src || !dst) {
        lb_puts_fd(ctx->fd_err, "flashcp: missing arguments\n");
        return 1;
    }
    if (copy_named(ctx, src, dst) != 0) return fail_cmd(ctx, "flashcp");
    return 0;
}

int lb_applet_flash_eraseall(lb_ctx_t *ctx, int argc, char **argv) {
    const char *dev = last_operand(argc, argv);
    char path[LB_PATH_MAX];
    lb_stat_t st;
    if (!dev) {
        lb_puts_fd(ctx->fd_err, "flash_eraseall: missing device\n");
        return 1;
    }
    if (lb_path_resolve(ctx, dev, path, sizeof(path)) != 0) return 1;
    if (lb_stat(path, &st) != 0) return fail_cmd(ctx, "flash_eraseall");
    if (write_path(path, "", 0) != 0) return fail_cmd(ctx, "flash_eraseall");
    return 0;
}

int lb_applet_flash_erase(lb_ctx_t *ctx, int argc, char **argv) {
    const char *dev = NULL;
    int i, seen = 0;
    char path[LB_PATH_MAX];
    lb_stat_t st;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        if (!dev) dev = argv[i];
        else seen++;
    }
    if (!dev || seen < 2) {
        lb_puts_fd(ctx->fd_err, "flash_erase: missing arguments\n");
        return 1;
    }
    if (lb_path_resolve(ctx, dev, path, sizeof(path)) != 0) return 1;
    if (lb_stat(path, &st) != 0) return fail_cmd(ctx, "flash_erase");
    return 0;
}

static int flash_lock_common(lb_ctx_t *ctx, int argc, char **argv, const char *name) {
    const char *dev = last_operand(argc, argv);
    char path[LB_PATH_MAX];
    lb_stat_t st;
    if (!dev) {
        lb_puts_fd(ctx->fd_err, name);
        lb_puts_fd(ctx->fd_err, ": missing device\n");
        return 1;
    }
    if (lb_path_resolve(ctx, dev, path, sizeof(path)) != 0) return 1;
    if (lb_stat(path, &st) != 0) return fail_cmd(ctx, name);
    return 0;
}

int lb_applet_flash_lock(lb_ctx_t *ctx, int argc, char **argv) {
    return flash_lock_common(ctx, argc, argv, "flash_lock");
}

int lb_applet_flash_unlock(lb_ctx_t *ctx, int argc, char **argv) {
    return flash_lock_common(ctx, argc, argv, "flash_unlock");
}

static int ubi_common(lb_ctx_t *ctx, int argc, char **argv, const char *name) {
    int i;
    int args = 0;
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, name);
        lb_puts_fd(ctx->fd_err, ": missing arguments\n");
        return 1;
    }
    for (i = 1; i < argc; i++) {
        char path[LB_PATH_MAX];
        lb_stat_t st;
        if (argv[i][0] == '-') {
            if (argv[i][2] == 0 && i + 1 < argc) i++;
            continue;
        }
        args++;
        if (strchr(argv[i], '/') || argv[i][0] == '.') {
            if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) == 0 && lb_stat(path, &st) != 0) {
                return fail_cmd(ctx, name);
            }
        }
    }
    (void)args;
    return 0;
}

int lb_applet_ubiattach(lb_ctx_t *ctx, int argc, char **argv) {
    return ubi_common(ctx, argc, argv, "ubiattach");
}
int lb_applet_ubidetach(lb_ctx_t *ctx, int argc, char **argv) {
    return ubi_common(ctx, argc, argv, "ubidetach");
}
int lb_applet_ubimkvol(lb_ctx_t *ctx, int argc, char **argv) {
    return ubi_common(ctx, argc, argv, "ubimkvol");
}
int lb_applet_ubirmvol(lb_ctx_t *ctx, int argc, char **argv) {
    return ubi_common(ctx, argc, argv, "ubirmvol");
}
int lb_applet_ubirsvol(lb_ctx_t *ctx, int argc, char **argv) {
    return ubi_common(ctx, argc, argv, "ubirsvol");
}
int lb_applet_ubiupdatevol(lb_ctx_t *ctx, int argc, char **argv) {
    return ubi_common(ctx, argc, argv, "ubiupdatevol");
}

int lb_applet_nandwrite(lb_ctx_t *ctx, int argc, char **argv) {
    const char *dev = last_operand(argc, argv);
    char path[LB_PATH_MAX];
    size_t n = 0;
    char *data;
    int rc;
    if (!dev) {
        lb_puts_fd(ctx->fd_err, "nandwrite: missing device\n");
        return 1;
    }
    if (lb_path_resolve(ctx, dev, path, sizeof(path)) != 0) return 1;
    data = read_all(ctx->fd_in, &n);
    if (!data) return 1;
    rc = write_path(path, data, n);
    free(data);
    return rc == 0 ? 0 : fail_cmd(ctx, "nandwrite");
}

int lb_applet_nanddump(lb_ctx_t *ctx, int argc, char **argv) {
    const char *dev = last_operand(argc, argv);
    char path[LB_PATH_MAX];
    size_t n = 0;
    char *data;
    if (!dev) {
        lb_puts_fd(ctx->fd_err, "nanddump: missing device\n");
        return 1;
    }
    if (lb_path_resolve(ctx, dev, path, sizeof(path)) != 0) return 1;
    data = read_path(path, &n);
    if (!data) return fail_cmd(ctx, "nanddump");
    lb_write_all(ctx->fd_out, data, n);
    free(data);
    return 0;
}

static int i2c_common(lb_ctx_t *ctx, int argc, char **argv, const char *name) {
    int bus = -1;
    int i;
    char path[64];
    int fd;
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, name);
        lb_puts_fd(ctx->fd_err, ": missing arguments\n");
        return 1;
    }
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        bus = atoi(argv[i]);
        break;
    }
    if (bus < 0) {
        lb_puts_fd(ctx->fd_err, name);
        lb_puts_fd(ctx->fd_err, ": missing bus\n");
        return 1;
    }
    snprintf(path, sizeof(path), "/dev/i2c-%d", bus);
    fd = lb_open(path, LB_O_RDWR, 0);
    if (fd < 0) return fail_cmd(ctx, name);
    lb_close(fd);
    return 0;
}

int lb_applet_i2cdetect(lb_ctx_t *ctx, int argc, char **argv) {
    return i2c_common(ctx, argc, argv, "i2cdetect");
}
int lb_applet_i2cdump(lb_ctx_t *ctx, int argc, char **argv) {
    return i2c_common(ctx, argc, argv, "i2cdump");
}
int lb_applet_i2cget(lb_ctx_t *ctx, int argc, char **argv) {
    return i2c_common(ctx, argc, argv, "i2cget");
}
int lb_applet_i2cset(lb_ctx_t *ctx, int argc, char **argv) {
    return i2c_common(ctx, argc, argv, "i2cset");
}
int lb_applet_i2ctransfer(lb_ctx_t *ctx, int argc, char **argv) {
    return i2c_common(ctx, argc, argv, "i2ctransfer");
}

static const char *selinux_text(void) {
    char buf[8];
    int fd = lb_open("/sys/fs/selinux/enforce", LB_O_RDONLY, 0);
    int r;
    if (fd < 0) return "Disabled";
    r = lb_read(fd, buf, sizeof(buf) - 1);
    lb_close(fd);
    if (r <= 0) return "Disabled";
    buf[r] = 0;
    return buf[0] == '1' ? "Enforcing" : "Permissive";
}

int lb_applet_getenforce(lb_ctx_t *ctx, int argc, char **argv) {
    (void)argc;
    (void)argv;
    lb_puts_fd(ctx->fd_out, selinux_text());
    lb_puts_fd(ctx->fd_out, "\n");
    return 0;
}

int lb_applet_setenforce(lb_ctx_t *ctx, int argc, char **argv) {
    (void)argv;
    if (argc < 2) {
        lb_puts_fd(ctx->fd_err, "setenforce: missing mode\n");
        return 1;
    }
    return 0;
}

int lb_applet_getsebool(lb_ctx_t *ctx, int argc, char **argv) {
    char line[160];
    if (argc < 2) return 1;
    snprintf(line, sizeof(line), "%s --> off\n", argv[argc - 1]);
    lb_puts_fd(ctx->fd_out, line);
    return 0;
}

int lb_applet_setsebool(lb_ctx_t *ctx, int argc, char **argv) {
    (void)ctx;
    (void)argv;
    if (argc < 3) return 1;
    return 0;
}

int lb_applet_sestatus(lb_ctx_t *ctx, int argc, char **argv) {
    (void)argc;
    (void)argv;
    lb_puts_fd(ctx->fd_out, "SELinux status: ");
    lb_puts_fd(ctx->fd_out, strcmp(selinux_text(), "Disabled") == 0 ? "disabled\n" : "enabled\n");
    lb_puts_fd(ctx->fd_out, "Current mode: ");
    lb_puts_fd(ctx->fd_out, selinux_text());
    lb_puts_fd(ctx->fd_out, "\n");
    return 0;
}

int lb_applet_chcon(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    lb_stat_t st;
    if (argc < 3) return 1;
    if (lb_path_resolve(ctx, argv[argc - 1], path, sizeof(path)) != 0) return 1;
    if (lb_stat(path, &st) != 0) return fail_cmd(ctx, "chcon");
    return 0;
}

int lb_applet_restorecon(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    lb_stat_t st;
    const char *name = last_operand(argc, argv);
    if (!name) return 1;
    if (lb_path_resolve(ctx, name, path, sizeof(path)) != 0) return 1;
    if (lb_stat(path, &st) != 0) return fail_cmd(ctx, "restorecon");
    return 0;
}

int lb_applet_runcon(lb_ctx_t *ctx, int argc, char **argv) {
    if (argc < 3) {
        lb_puts_fd(ctx->fd_err, "runcon: missing command\n");
        return 1;
    }
    return lb_exec_argv(ctx, argc - 2, argv + 2);
}

int lb_applet_matchpathcon(lb_ctx_t *ctx, int argc, char **argv) {
    char line[LB_PATH_MAX + 32];
    const char *name = last_operand(argc, argv);
    if (!name) return 1;
    snprintf(line, sizeof(line), "%s\tunlabeled\n", name);
    lb_puts_fd(ctx->fd_out, line);
    return 0;
}

int lb_applet_selinuxenabled(lb_ctx_t *ctx, int argc, char **argv) {
    (void)ctx;
    (void)argc;
    (void)argv;
    return strcmp(selinux_text(), "Disabled") == 0 ? 1 : 0;
}

int lb_applet_load_policy(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    lb_stat_t st;
    if (argc < 2) return 1;
    if (lb_path_resolve(ctx, argv[argc - 1], path, sizeof(path)) != 0) return 1;
    if (lb_stat(path, &st) != 0) return fail_cmd(ctx, "load_policy");
    return 0;
}

int lb_applet_setfiles(lb_ctx_t *ctx, int argc, char **argv) {
    (void)ctx;
    (void)argv;
    if (argc < 3) return 1;
    return 0;
}

int lb_applet_ascii(lb_ctx_t *ctx, int argc, char **argv) {
    int i;
    char line[64];
    (void)argc;
    (void)argv;
    for (i = 0; i < 128; i++) {
        if (i >= 32 && i < 127) snprintf(line, sizeof(line), "%3d 0x%02X %c\n", i, i, i);
        else snprintf(line, sizeof(line), "%3d 0x%02X\n", i, i);
        lb_puts_fd(ctx->fd_out, line);
    }
    return 0;
}

int lb_applet_bbconfig(lb_ctx_t *ctx, int argc, char **argv) {
    (void)argc;
    (void)argv;
    lb_puts_fd(ctx->fd_out,
               "CONFIG_LAZYBOX=y\n"
               "CONFIG_SH=y\n"
               "CONFIG_ASH=y\n");
    return 0;
}

typedef struct {
    const char *s;
    int err;
} bc_parser_t;

static void bc_skip(bc_parser_t *p) {
    while (*p->s == ' ' || *p->s == '\t' || *p->s == '\n' || *p->s == '\r') p->s++;
}

static double bc_expr(bc_parser_t *p);

static double bc_factor(bc_parser_t *p) {
    double v = 0;
    bc_skip(p);
    if (*p->s == '(') {
        p->s++;
        v = bc_expr(p);
        bc_skip(p);
        if (*p->s == ')') p->s++;
        else p->err = 1;
        return v;
    }
    if (*p->s == '-') {
        p->s++;
        return -bc_factor(p);
    }
    if (*p->s == '+') {
        p->s++;
        return bc_factor(p);
    }
    if (!((*p->s >= '0' && *p->s <= '9') || *p->s == '.')) {
        p->err = 1;
        return 0;
    }
    while (*p->s >= '0' && *p->s <= '9') {
        v = v * 10 + (*p->s - '0');
        p->s++;
    }
    if (*p->s == '.') {
        double place = 0.1;
        p->s++;
        while (*p->s >= '0' && *p->s <= '9') {
            v += (*p->s - '0') * place;
            place *= 0.1;
            p->s++;
        }
    }
    return v;
}

static double bc_term(bc_parser_t *p) {
    double v = bc_factor(p);
    for (;;) {
        char op;
        double r;
        bc_skip(p);
        op = *p->s;
        if (op != '*' && op != '/') return v;
        p->s++;
        r = bc_factor(p);
        if (op == '*') v *= r;
        else if (r == 0) p->err = 1;
        else v /= r;
    }
}

static double bc_expr(bc_parser_t *p) {
    double v = bc_term(p);
    for (;;) {
        char op;
        double r;
        bc_skip(p);
        op = *p->s;
        if (op != '+' && op != '-') return v;
        p->s++;
        r = bc_term(p);
        if (op == '+') v += r;
        else v -= r;
    }
}

static int bc_print(lb_ctx_t *ctx, double v) {
    char line[64];
    long long iv = (long long)v;
    if ((double)iv == v) snprintf(line, sizeof(line), "%lld\n", iv);
    else snprintf(line, sizeof(line), "%g\n", v);
    return lb_puts_fd(ctx->fd_out, line) == 0 ? 0 : 1;
}

int lb_applet_bc(lb_ctx_t *ctx, int argc, char **argv) {
    char *text = NULL;
    const char *src;
    int rc = 0;
    if (argc > 1) src = argv[argc - 1];
    else {
        text = read_all(ctx->fd_in, NULL);
        src = text ? text : "";
    }
    {
        const char *p = src;
        while (*p) {
            bc_parser_t parser;
            double v;
            while (*p == ' ' || *p == '\n' || *p == ';' || *p == '\r') p++;
            if (!*p) break;
            parser.s = p;
            parser.err = 0;
            v = bc_expr(&parser);
            if (parser.err) {
                rc = 1;
                break;
            }
            bc_print(ctx, v);
            p = parser.s;
            if (*p && *p != '\n' && *p != ';' && *p != ' ') break;
        }
    }
    free(text);
    return rc;
}

int lb_applet_dc(lb_ctx_t *ctx, int argc, char **argv) {
    char *text = NULL;
    const char *src;
    double stack[128];
    int sp = 0;
    const char *p;
    (void)argc;
    (void)argv;
    text = read_all(ctx->fd_in, NULL);
    src = text ? text : "";
    p = src;
    while (*p) {
        while (*p == ' ' || *p == '\n' || *p == '\t' || *p == '\r') p++;
        if (!*p) break;
        if ((*p >= '0' && *p <= '9') || (*p == '-' && p[1] >= '0' && p[1] <= '9')) {
            double v = 0;
            int neg = 0;
            if (*p == '-') {
                neg = 1;
                p++;
            }
            while (*p >= '0' && *p <= '9') {
                v = v * 10 + (*p - '0');
                p++;
            }
            if (sp < 128) stack[sp++] = neg ? -v : v;
            continue;
        }
        if (*p == 'p') {
            if (sp > 0) bc_print(ctx, stack[sp - 1]);
            p++;
            continue;
        }
        if (*p == '+' || *p == '-' || *p == '*' || *p == '/') {
            double b, a, r = 0;
            if (sp < 2) {
                p++;
                continue;
            }
            b = stack[--sp];
            a = stack[--sp];
            if (*p == '+') r = a + b;
            else if (*p == '-') r = a - b;
            else if (*p == '*') r = a * b;
            else r = b == 0 ? 0 : a / b;
            stack[sp++] = r;
            p++;
            continue;
        }
        p++;
    }
    free(text);
    return 0;
}

static void civil_from_days(long long z, int *y, int *m, int *d) {
    long long era, doe, yoe, doy, mp;
    z += 719468;
    era = (z >= 0 ? z : z - 146096) / 146097;
    doe = z - era * 146097;
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    *y = (int)(yoe + era * 400);
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp + (mp < 10 ? 3 : -9));
    *y += (*m <= 2);
}

static int days_in_month(int y, int m) {
    static const int mdays[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    if (m < 1 || m > 12) return 30;
    return mdays[m];
}

static long long days_from_civil(int y, int m, int d) {
    long long era, yoe, doy, doe;
    y -= m <= 2;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = y - era * 400;
    doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

int lb_applet_cal(lb_ctx_t *ctx, int argc, char **argv) {
    int year, month, day;
    int i, start, dim;
    char line[64];
    static const char *names[] = {
        "", "January", "February", "March", "April", "May", "June",
        "July", "August", "September", "October", "November", "December"
    };
    civil_from_days((long long)time(NULL) / 86400, &year, &month, &day);
    (void)day;
    if (argc >= 3) {
        month = atoi(argv[1]);
        year = atoi(argv[2]);
    } else if (argc == 2) {
        year = atoi(argv[1]);
        month = 1;
    }
    if (month < 1 || month > 12) month = 1;
    snprintf(line, sizeof(line), "    %s %d\n", names[month], year);
    lb_puts_fd(ctx->fd_out, line);
    lb_puts_fd(ctx->fd_out, "Su Mo Tu We Th Fr Sa\n");
    start = (int)((days_from_civil(year, month, 1) + 4) % 7);
    if (start < 0) start += 7;
    dim = days_in_month(year, month);
    for (i = 0; i < start; i++) lb_puts_fd(ctx->fd_out, "   ");
    for (i = 1; i <= dim; i++) {
        snprintf(line, sizeof(line), "%2d ", i);
        lb_puts_fd(ctx->fd_out, line);
        if ((start + i) % 7 == 0) lb_puts_fd(ctx->fd_out, "\n");
    }
    if ((start + dim) % 7 != 0) lb_puts_fd(ctx->fd_out, "\n");
    return 0;
}

int lb_applet_factor(lb_ctx_t *ctx, int argc, char **argv) {
    int i;
    if (argc < 2) return 1;
    for (i = 1; i < argc; i++) {
        long long n = atoll(argv[i]);
        long long f;
        char line[64];
        snprintf(line, sizeof(line), "%lld:", n);
        lb_puts_fd(ctx->fd_out, line);
        if (n <= 1) {
            snprintf(line, sizeof(line), " %lld", n);
            lb_puts_fd(ctx->fd_out, line);
        }
        for (f = 2; f <= n / f; f++) {
            while (n % f == 0) {
                snprintf(line, sizeof(line), " %lld", f);
                lb_puts_fd(ctx->fd_out, line);
                n /= f;
            }
        }
        if (n > 1) {
            snprintf(line, sizeof(line), " %lld", n);
            lb_puts_fd(ctx->fd_out, line);
        }
        lb_puts_fd(ctx->fd_out, "\n");
    }
    return 0;
}

static unsigned shuf_state = 1;

static unsigned shuf_next(void) {
    shuf_state = shuf_state * 1664525u + 1013904223u;
    return shuf_state;
}

int lb_applet_shuf(lb_ctx_t *ctx, int argc, char **argv) {
    char **lines = NULL;
    int n = 0, cap = 0, i;
    int range = 0, lo = 0, hi = 0;
    shuf_state = (unsigned)lb_now_ms() | 1u;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-i") == 0 && i + 1 < argc) {
            const char *s = argv[++i];
            range = 1;
            lo = atoi(s);
            while (*s && *s != '-') s++;
            if (*s == '-') hi = atoi(s + 1);
        }
    }
    if (range) {
        int count, j;
        int *vals;
        if (hi < lo) {
            int t = lo;
            lo = hi;
            hi = t;
        }
        count = hi - lo + 1;
        if (count < 0 || count > 100000) return 1;
        vals = malloc((size_t)count * sizeof(int));
        if (!vals) return 1;
        for (j = 0; j < count; j++) vals[j] = lo + j;
        for (j = count - 1; j > 0; j--) {
            int k = (int)(shuf_next() % (unsigned)(j + 1));
            int t = vals[j];
            vals[j] = vals[k];
            vals[k] = t;
        }
        for (j = 0; j < count; j++) {
            char line[32];
            snprintf(line, sizeof(line), "%d\n", vals[j]);
            lb_puts_fd(ctx->fd_out, line);
        }
        free(vals);
        return 0;
    }
    {
        char *text = read_all(ctx->fd_in, NULL);
        char *p;
        if (!text) return 1;
        p = text;
        while (*p) {
            char *nl = strchr(p, '\n');
            char *line;
            size_t len = nl ? (size_t)(nl - p) : strlen(p);
            line = malloc(len + 1);
            if (!line) break;
            memcpy(line, p, len);
            line[len] = 0;
            if (n == cap) {
                cap = cap ? cap * 2 : 8;
                lines = realloc(lines, (size_t)cap * sizeof(char *));
            }
            lines[n++] = line;
            if (!nl) break;
            p = nl + 1;
        }
        for (i = n - 1; i > 0; i--) {
            int k = (int)(shuf_next() % (unsigned)(i + 1));
            char *t = lines[i];
            lines[i] = lines[k];
            lines[k] = t;
        }
        for (i = 0; i < n; i++) {
            lb_puts_fd(ctx->fd_out, lines[i]);
            lb_puts_fd(ctx->fd_out, "\n");
            free(lines[i]);
        }
        free(lines);
        free(text);
    }
    return 0;
}

int lb_applet_tsort(lb_ctx_t *ctx, int argc, char **argv) {
    char *text;
    char *names[256];
    int deg[256];
    int edge_a[512];
    int edge_b[512];
    int n = 0, e = 0, i, emitted = 0;
    int used[256];
    (void)argc;
    (void)argv;
    memset(used, 0, sizeof(used));
    text = read_all(ctx->fd_in, NULL);
    if (!text) return 1;
    {
        char *p = text;
        while (*p) {
            char tok[2][128];
            int t;
            for (t = 0; t < 2; t++) {
                int k = 0;
                while (*p == ' ' || *p == '\n' || *p == '\t' || *p == '\r') p++;
                while (*p && *p != ' ' && *p != '\n' && *p != '\t' && *p != '\r' && k + 1 < 128) tok[t][k++] = *p++;
                tok[t][k] = 0;
            }
            if (!tok[0][0] || !tok[1][0]) break;
            {
                int ia = -1, ib = -1, j;
                for (j = 0; j < n; j++) {
                    if (strcmp(names[j], tok[0]) == 0) ia = j;
                    if (strcmp(names[j], tok[1]) == 0) ib = j;
                }
                if (ia < 0 && n < 256) {
                    names[n] = strdup(tok[0]);
                    deg[n] = 0;
                    ia = n++;
                }
                if (ib < 0 && n < 256) {
                    names[n] = strdup(tok[1]);
                    deg[n] = 0;
                    ib = n++;
                }
                if (ia >= 0 && ib >= 0 && e < 512 && ia != ib) {
                    edge_a[e] = ia;
                    edge_b[e] = ib;
                    deg[ib]++;
                    e++;
                } else if (ia == ib && ia >= 0) {
                    /* self edge ignored for ordering */
                }
            }
        }
    }
    while (emitted < n) {
        int pick = -1;
        for (i = 0; i < n; i++) {
            if (!used[i] && deg[i] == 0) {
                pick = i;
                break;
            }
        }
        if (pick < 0) break;
        used[pick] = 1;
        emitted++;
        lb_puts_fd(ctx->fd_out, names[pick]);
        lb_puts_fd(ctx->fd_out, "\n");
        for (i = 0; i < e; i++) {
            if (edge_a[i] == pick) deg[edge_b[i]]--;
        }
    }
    for (i = 0; i < n; i++) free(names[i]);
    free(text);
    return emitted == n ? 0 : 1;
}

int lb_applet_makedevs(lb_ctx_t *ctx, int argc, char **argv) {
    char dir[LB_PATH_MAX];
    char table[LB_PATH_MAX];
    char *text;
    char *p;
    if (argc < 3) {
        lb_puts_fd(ctx->fd_err, "makedevs: missing arguments\n");
        return 1;
    }
    if (lb_path_resolve(ctx, argv[1], dir, sizeof(dir)) != 0) return 1;
    if (lb_path_resolve(ctx, argv[2], table, sizeof(table)) != 0) return 1;
    text = read_path(table, NULL);
    if (!text) return fail_cmd(ctx, "makedevs");
    p = text;
    while (*p) {
        char name[128], type = 'c';
        unsigned mode = 0644, major = 0, minor = 0;
        char path[LB_PATH_MAX];
        while (*p == '\n' || *p == '\r') p++;
        if (!*p) break;
        if (*p == '#') {
            while (*p && *p != '\n') p++;
            continue;
        }
        if (sscanf(p, "%127s %c %o %u %u", name, &type, &mode, &major, &minor) >= 2) {
            unsigned node = mode;
            if (type == 'c') node |= 0020000;
            else if (type == 'b') node |= 0060000;
            else if (type == 'd') node |= 0040000;
            else if (type == 'f') node |= 0100000;
            if (lb_path_join(dir, name, path, sizeof(path)) != 0) continue;
            if (type == 'd') lb_mkdir(path);
            else if (type == 'f') {
                int fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT, mode);
                if (fd >= 0) lb_close(fd);
            } else {
                lb_mknod(path, node, major, minor);
            }
        }
        while (*p && *p != '\n') p++;
    }
    free(text);
    return 0;
}

int lb_applet_man(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    char cand[LB_PATH_MAX];
    char *text;
    const char *name;
    if (argc < 2) return 1;
    name = argv[argc - 1];
    snprintf(cand, sizeof(cand), "usr/share/man/%s", name);
    if (lb_path_resolve(ctx, cand, path, sizeof(path)) == 0) {
        text = read_path(path, NULL);
        if (text) {
            lb_puts_fd(ctx->fd_out, text);
            free(text);
            return 0;
        }
    }
    snprintf(cand, sizeof(cand), "man/%s", name);
    if (lb_path_resolve(ctx, cand, path, sizeof(path)) == 0) {
        text = read_path(path, NULL);
        if (text) {
            lb_puts_fd(ctx->fd_out, text);
            free(text);
            return 0;
        }
    }
    if (lb_path_resolve(ctx, name, path, sizeof(path)) == 0) {
        text = read_path(path, NULL);
        if (text) {
            lb_puts_fd(ctx->fd_out, text);
            free(text);
            return 0;
        }
    }
    lb_puts_fd(ctx->fd_err, "man: no manual entry\n");
    return 1;
}

int lb_applet_lpr(lb_ctx_t *ctx, int argc, char **argv) {
    const char *file = last_operand(argc, argv);
    char queue[LB_PATH_MAX];
    char src[LB_PATH_MAX];
    char line[LB_PATH_MAX + 2];
    size_t n = 0;
    char *data;
    mkdir_p3(ctx, "var", "var/spool", "var/spool/lpd");
    if (lb_path_resolve(ctx, "var/spool/lpd/queue", queue, sizeof(queue)) != 0) return 1;
    if (file) {
        if (lb_path_resolve(ctx, file, src, sizeof(src)) != 0) return 1;
        data = read_path(src, &n);
        if (!data) return fail_cmd(ctx, "lpr");
        snprintf(line, sizeof(line), "%s\n", file);
        append_path(queue, line, strlen(line));
        free(data);
        return 0;
    }
    data = read_all(ctx->fd_in, &n);
    if (!data) return 1;
    append_path(queue, "stdin\n", 6);
    free(data);
    return 0;
}

int lb_applet_lpq(lb_ctx_t *ctx, int argc, char **argv) {
    char queue[LB_PATH_MAX];
    char *text;
    (void)argc;
    (void)argv;
    if (lb_path_resolve(ctx, "var/spool/lpd/queue", queue, sizeof(queue)) != 0) return 1;
    text = read_path(queue, NULL);
    if (!text) {
        lb_puts_fd(ctx->fd_out, "no entries\n");
        return 0;
    }
    lb_puts_fd(ctx->fd_out, text);
    free(text);
    return 0;
}

int lb_applet_lpd(lb_ctx_t *ctx, int argc, char **argv) {
    (void)ctx;
    (void)argc;
    (void)argv;
    return 0;
}

int lb_applet_makemime(lb_ctx_t *ctx, int argc, char **argv) {
    const char *file = last_operand(argc, argv);
    size_t n = 0;
    char *data;
    if (file) {
        char path[LB_PATH_MAX];
        if (lb_path_resolve(ctx, file, path, sizeof(path)) != 0) return 1;
        data = read_path(path, &n);
        if (!data) return fail_cmd(ctx, "makemime");
    } else {
        data = read_all(ctx->fd_in, &n);
        if (!data) return 1;
    }
    lb_puts_fd(ctx->fd_out, "MIME-Version: 1.0\nContent-Type: text/plain\n\n");
    lb_write_all(ctx->fd_out, data, n);
    if (n == 0 || data[n - 1] != '\n') lb_puts_fd(ctx->fd_out, "\n");
    free(data);
    return 0;
}

int lb_applet_reformime(lb_ctx_t *ctx, int argc, char **argv) {
    char *text;
    char *body;
    size_t n = 0;
    (void)argc;
    (void)argv;
    text = read_all(ctx->fd_in, &n);
    if (!text) return 1;
    body = strstr(text, "\n\n");
    if (!body) body = strstr(text, "\r\n\r\n");
    if (body) {
        body += body[0] == '\r' ? 4 : 2;
        lb_puts_fd(ctx->fd_out, body);
    } else {
        lb_write_all(ctx->fd_out, text, n);
    }
    free(text);
    return 0;
}

int lb_applet_sendmail(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    size_t n = 0;
    char *data;
    int i;
    (void)argc;
    mkdir_p3(ctx, "var", "var/spool", "var/spool/mail");
    if (lb_path_resolve(ctx, "var/spool/mail/outbox", path, sizeof(path)) != 0) return 1;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        append_path(path, "To: ", 4);
        append_path(path, argv[i], strlen(argv[i]));
        append_path(path, "\n", 1);
    }
    data = read_all(ctx->fd_in, &n);
    if (!data) return 1;
    if (append_path(path, data, n) != 0) {
        free(data);
        return fail_cmd(ctx, "sendmail");
    }
    append_path(path, "\n", 1);
    free(data);
    return 0;
}

int lb_applet_popmaildir(lb_ctx_t *ctx, int argc, char **argv) {
    char dir[LB_PATH_MAX];
    char src[LB_PATH_MAX];
    char dest[LB_PATH_MAX];
    char *text;
    size_t n = 0;
    if (argc < 3) {
        lb_puts_fd(ctx->fd_err, "popmaildir: missing source\n");
        return 1;
    }
    if (lb_path_resolve(ctx, argv[1], dir, sizeof(dir)) != 0) return 1;
    lb_mkdir(dir);
    if (lb_path_resolve(ctx, argv[2], src, sizeof(src)) != 0) return 1;
    text = read_path(src, &n);
    if (!text) return fail_cmd(ctx, "popmaildir");
    {
        size_t dlen = strlen(dir);
        if (dlen + 3 > sizeof(dest)) return 1;
        memcpy(dest, dir, dlen);
        dest[dlen] = '/';
        dest[dlen + 1] = '1';
        dest[dlen + 2] = 0;
    }
    if (write_path(dest, text, n) != 0) {
        free(text);
        return fail_cmd(ctx, "popmaildir");
    }
    free(text);
    return 0;
}
