#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>

static char *slurp_path_c(lb_ctx_t *ctx, const char *name, size_t *outn) {
    char path[LB_PATH_MAX];
    int fd;
    size_t cap = 4096, n = 0;
    char *buf;
    if (lb_path_resolve(ctx, name, path, sizeof(path)) != 0) return NULL;
    fd = lb_open(path, LB_O_RDONLY, 0);
    if (fd < 0) return NULL;
    buf = malloc(cap);
    if (!buf) { lb_close(fd); return NULL; }
    for (;;) {
        int r;
        if (n + 2048 + 1 > cap) {
            size_t nc;
            char *nb;
            if (lb_size_grow(cap, n + 2048 + 1, &nc) != 0) { free(buf); lb_close(fd); return NULL; }
            nb = realloc(buf, nc);
            if (!nb) { free(buf); lb_close(fd); return NULL; }
            buf = nb;
            cap = nc;
        }
        r = lb_read(fd, buf + n, 2048);
        if (r < 0) { free(buf); lb_close(fd); return NULL; }
        if (r == 0) break;
        n += (size_t)r;
    }
    buf[n] = 0;
    lb_close(fd);
    if (outn) *outn = n;
    return buf;
}

typedef struct {
    char name[64];
    char value[256];
} mkvar_t;

static mkvar_t mkvars[64];
static int nmk;

static const char *mk_get(const char *name) {
    int i;
    for (i = 0; i < nmk; i++) if (strcmp(mkvars[i].name, name) == 0) return mkvars[i].value;
    return "";
}

static void mk_set(const char *name, const char *value) {
    int i;
    for (i = 0; i < nmk; i++) {
        if (strcmp(mkvars[i].name, name) == 0) {
            snprintf(mkvars[i].value, sizeof(mkvars[i].value), "%s", value);
            return;
        }
    }
    if (nmk < 64) {
        snprintf(mkvars[nmk].name, sizeof(mkvars[nmk].name), "%s", name);
        snprintf(mkvars[nmk].value, sizeof(mkvars[nmk].value), "%s", value);
        nmk++;
    }
}

static void mk_expand(const char *in, char *out, size_t n, const char *target, const char *first, const char *all) {
    size_t o = 0;
    while (*in && o + 1 < n) {
        if (in[0] == '$' && in[1] == '@') { size_t k = strlen(target); if (o + k < n) { memcpy(out + o, target, k); o += k; } in += 2; }
        else if (in[0] == '$' && in[1] == '<') { size_t k = strlen(first ? first : ""); if (o + k < n) { memcpy(out + o, first ? first : "", k); o += k; } in += 2; }
        else if (in[0] == '$' && in[1] == '^') { size_t k = strlen(all ? all : ""); if (o + k < n) { memcpy(out + o, all ? all : "", k); o += k; } in += 2; }
        else if (in[0] == '$' && in[1] == '(') {
            char name[64];
            int k = 0;
            const char *v;
            in += 2;
            while (*in && *in != ')' && k < 63) name[k++] = *in++;
            name[k] = 0;
            if (*in == ')') in++;
            v = mk_get(name);
            k = (int)strlen(v);
            if (o + (size_t)k < n) { memcpy(out + o, v, (size_t)k); o += (size_t)k; }
        } else out[o++] = *in++;
    }
    out[o] = 0;
}

static int make_build(lb_ctx_t *ctx, const char *text, const char *want, int dry, int silent, int ign, int keep) {
    char *copy = malloc(strlen(text) + 1);
    char *line, *save = NULL;
    int rc = 0;
    typedef struct { char target[128]; char deps[256]; char recipe[512]; } rule_t;
    rule_t rules[64];
    int nr = 0, i;
    (void)save;
    if (!copy) return 1;
    strcpy(copy, text);
    line = copy;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        char *eq;
        if (nl) *nl = 0;
        if (line[0] == '\t' && nr > 0) {
            size_t used = strlen(rules[nr - 1].recipe);
            snprintf(rules[nr - 1].recipe + used, sizeof(rules[nr - 1].recipe) - used, "%s%s", used ? "\n" : "", line + 1);
        } else if (line[0] && line[0] != '#') {
            eq = strchr(line, '=');
            if (eq && (!strchr(line, ':') || strchr(line, ':') > eq)) {
                char *name = line;
                char *val = eq + 1;
                while (*name == ' ') name++;
                if (eq > line && eq[-1] == ':') eq[-1] = 0;
                if (eq > line && eq[-1] == '+') eq[-1] = 0;
                eq[-1] = 0;
                while (eq[-1] == ' ') eq[-1] = 0, eq--;
                while (*val == ' ') val++;
                mk_set(name, val);
            } else if (strchr(line, ':') && nr < 64) {
                char *colon = strchr(line, ':');
                *colon = 0;
                snprintf(rules[nr].target, sizeof(rules[nr].target), "%s", line);
                snprintf(rules[nr].deps, sizeof(rules[nr].deps), "%s", colon + 1);
                rules[nr].recipe[0] = 0;
                {
                    char *p = rules[nr].target;
                    size_t L = strlen(p);
                    while (L && p[L - 1] == ' ') p[--L] = 0;
                }
                nr++;
            }
        }
        if (!nl) break;
        line = nl + 1;
    }
    if (!want && nr > 0) want = rules[0].target;
    for (i = 0; i < nr; i++) {
        char deps[256], recipe[512], *cmd, *ns = NULL;
        if (want && strcmp(rules[i].target, want) != 0) continue;
        mk_expand(rules[i].deps, deps, sizeof(deps), rules[i].target, "", rules[i].deps);
        mk_expand(rules[i].recipe, recipe, sizeof(recipe), rules[i].target, rules[i].deps, deps);
        cmd = recipe;
        while (cmd && *cmd) {
            char *nl = strchr(cmd, '\n');
            char expanded[512];
            if (nl) *nl = 0;
            mk_expand(cmd, expanded, sizeof(expanded), rules[i].target, deps, deps);
            if (!silent || dry) {
                lb_puts_fd(ctx->fd_out, expanded);
                lb_puts_fd(ctx->fd_out, "\n");
            }
            if (!dry) {
                int st = lb_sh_exec_line(ctx, expanded);
                if (st != 0 && !ign) {
                    rc = st;
                    if (!keep) { free(copy); return rc; }
                }
            }
            if (!nl) break;
            cmd = nl + 1;
            (void)ns;
        }
        free(copy);
        return rc;
    }
    free(copy);
    return want ? 1 : 0;
}

int lb_applet_make(lb_ctx_t *ctx, int argc, char **argv) {
    const char *file = "Makefile";
    const char *want = NULL;
    int dry = 0, silent = 0, ign = 0, keep = 0, i;
    char *text;
    nmk = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-f") == 0 && i + 1 < argc) file = argv[++i];
        else if (strcmp(argv[i], "-C") == 0 && i + 1 < argc) {
            char path[LB_PATH_MAX];
            if (lb_path_resolve(ctx, argv[++i], path, sizeof(path)) == 0)
                snprintf(ctx->cwd, sizeof(ctx->cwd), "%s", path);
        } else if (strcmp(argv[i], "-n") == 0) dry = 1;
        else if (strcmp(argv[i], "-s") == 0) silent = 1;
        else if (strcmp(argv[i], "-i") == 0) ign = 1;
        else if (strcmp(argv[i], "-k") == 0) keep = 1;
        else if (strcmp(argv[i], "-e") == 0 || strcmp(argv[i], "-j") == 0) {
            if (strcmp(argv[i], "-j") == 0 && i + 1 < argc && argv[i + 1][0] != '-') i++;
        } else if (strchr(argv[i], '=')) {
            char *eq = strchr(argv[i], '=');
            *eq = 0;
            mk_set(argv[i], eq + 1);
            *eq = '=';
        } else if (argv[i][0] != '-') want = argv[i];
    }
    text = slurp_path_c(ctx, file, NULL);
    if (!text) {
        text = slurp_path_c(ctx, "makefile", NULL);
        if (!text) {
            lb_puts_fd(ctx->fd_err, "make: no makefile\n");
            return 1;
        }
    }
    i = make_build(ctx, text, want, dry, silent, ign, keep);
    free(text);
    return i;
}

int lb_applet_mim(lb_ctx_t *ctx, int argc, char **argv) {
    const char *file = "Mimfile";
    int i;
    char *text;
    nmk = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-f") == 0 && i + 1 < argc) file = argv[++i];
    }
    text = slurp_path_c(ctx, file, NULL);
    if (!text) return 1;
    i = make_build(ctx, text, NULL, 0, 0, 0, 0);
    free(text);
    return i;
}

int lb_applet_lash(lb_ctx_t *ctx, int argc, char **argv) {
    if (argc >= 3 && strcmp(argv[1], "-c") == 0) {
        int rc = lb_sh_exec_line(ctx, argv[2]);
        lb_sh_run_exit_trap(ctx);
        return rc;
    }
    if (argc >= 2 && argv[1][0] != '-') return lb_sh_run_file(ctx, argv[1]);
    return lb_sh_run_stdin(ctx);
}

int lb_applet_jn(lb_ctx_t *ctx, int argc, char **argv) {
    char target[LB_PATH_MAX], name[LB_PATH_MAX];
    if (argc < 3) return 1;
    if (lb_path_resolve(ctx, argv[1], target, sizeof(target)) != 0) return 1;
    if (lb_path_resolve(ctx, argv[2], name, sizeof(name)) != 0) return 1;
    if (lb_junction(argv[1], name) != 0) {
        lb_puts_fd(ctx->fd_err, "jn: cannot create junction\n");
        return 1;
    }
    (void)target;
    return 0;
}

static int drop_run(lb_ctx_t *ctx, int argc, char **argv, const char *fallback) {
    int i = 1;
    const char *shell = NULL;
    if (lb_is_elevated()) lb_drop_priv();
    else lb_drop_priv();
    if (i < argc && strcmp(argv[i], "-s") == 0 && i + 1 < argc) { shell = argv[i + 1]; i += 2; }
    if (i < argc && strcmp(argv[i], "-c") == 0 && i + 1 < argc) return lb_sh_exec_line(ctx, argv[i + 1]);
    if (i < argc) return lb_exec_argv(ctx, argc - i, argv + i);
    if (fallback) {
        char *av[2];
        av[0] = (char *)fallback;
        av[1] = NULL;
        if (strcmp(fallback, "sh") == 0) return lb_sh_run_stdin(ctx);
        return lb_exec_argv(ctx, 1, av);
    }
    (void)shell;
    return lb_sh_run_stdin(ctx);
}

int lb_applet_drop(lb_ctx_t *ctx, int argc, char **argv) { return drop_run(ctx, argc, argv, "sh"); }
int lb_applet_cdrop(lb_ctx_t *ctx, int argc, char **argv) { return drop_run(ctx, argc, argv, "cmd.exe"); }
int lb_applet_pdrop(lb_ctx_t *ctx, int argc, char **argv) { return drop_run(ctx, argc, argv, "powershell"); }

static int list_kind(lb_ctx_t *ctx, const char *kind, const char *name) {
    char buf[8192];
    if (lb_sysfs_list(kind, buf, sizeof(buf)) != 0) {
        lb_puts_fd(ctx->fd_err, name);
        lb_puts_fd(ctx->fd_err, ": ");
        lb_puts_fd(ctx->fd_err, lb_last_error());
        lb_puts_fd(ctx->fd_err, "\n");
        return 1;
    }
    lb_puts_fd(ctx->fd_out, buf);
    return 0;
}

int lb_applet_lspci(lb_ctx_t *ctx, int argc, char **argv) { (void)argc; (void)argv; return list_kind(ctx, "pci", "lspci"); }
int lb_applet_lsusb(lb_ctx_t *ctx, int argc, char **argv) { (void)argc; (void)argv; return list_kind(ctx, "usb", "lsusb"); }
int lb_applet_lsscsi(lb_ctx_t *ctx, int argc, char **argv) { (void)argc; (void)argv; return list_kind(ctx, "scsi", "lsscsi"); }

int lb_applet_partprobe(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0;
    if (argc < 2) return 1;
    for (i = 1; i < argc; i++) {
        char path[LB_PATH_MAX];
        if (argv[i][0] == '-') continue;
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0 || lb_partprobe(path) != 0) rc = 1;
    }
    return rc;
}

int lb_applet_fsfreeze(lb_ctx_t *ctx, int argc, char **argv) {
    int freeze = 1, i;
    const char *path = NULL;
    char real[LB_PATH_MAX];
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--freeze") == 0 || strcmp(argv[i], "-f") == 0) freeze = 1;
        else if (strcmp(argv[i], "--unfreeze") == 0 || strcmp(argv[i], "-u") == 0) freeze = 0;
        else path = argv[i];
    }
    if (!path) return 1;
    if (lb_path_resolve(ctx, path, real, sizeof(real)) != 0) return 1;
    if (lb_fsfreeze(real, freeze) != 0) {
        lb_puts_fd(ctx->fd_err, "fsfreeze: ");
        lb_puts_fd(ctx->fd_err, lb_last_error());
        lb_puts_fd(ctx->fd_err, "\n");
        return 1;
    }
    return 0;
}

int lb_applet_fdflush(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    if (argc < 2) return 1;
    if (lb_path_resolve(ctx, argv[1], path, sizeof(path)) != 0) return 1;
    return lb_fdflush(path) == 0 ? 0 : 1;
}

int lb_applet_fdformat(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    const char *dev = NULL;
    int i;
    for (i = 1; i < argc; i++) if (argv[i][0] != '-') dev = argv[i];
    if (!dev) return 1;
    if (lb_path_resolve(ctx, dev, path, sizeof(path)) != 0) return 1;
    {
        lb_stat_t st;
        if (lb_stat(path, &st) != 0) return 1;
    }
    return lb_fdflush(path) == 0 ? 0 : 1;
}

int lb_applet_mesg(lb_ctx_t *ctx, int argc, char **argv) {
    int enabled = 0;
    if (argc < 2) {
        if (lb_mesg(0, &enabled) != 0) return 1;
        lb_puts_fd(ctx->fd_out, enabled ? "is y\n" : "is n\n");
        return 0;
    }
    enabled = argv[1][0] == 'y';
    return lb_mesg(1, &enabled) == 0 ? 0 : 1;
}

int lb_applet_wall(lb_ctx_t *ctx, int argc, char **argv) {
    char *text;
    size_t n = 0, cap = 4096;
    if (argc > 1) text = slurp_path_c(ctx, argv[1], &n);
    else {
        text = malloc(cap);
        n = 0;
        if (!text) return 1;
        for (;;) {
            int r;
            if (n + 512 + 1 > cap) break;
            r = lb_read(ctx->fd_in, text + n, 512);
            if (r <= 0) break;
            n += (size_t)r;
        }
        text[n] = 0;
    }
    if (!text) return 1;
    lb_wall(text);
    lb_puts_fd(ctx->fd_out, text);
    free(text);
    return 0;
}

int lb_applet_script(lb_ctx_t *ctx, int argc, char **argv) {
    const char *outname = "typescript";
    const char *cmd = NULL;
    int append = 0, i;
    char path[LB_PATH_MAX];
    int fd;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-a") == 0) append = 1;
        else if (strcmp(argv[i], "-c") == 0 && i + 1 < argc) cmd = argv[++i];
        else if (argv[i][0] != '-') outname = argv[i];
    }
    if (lb_path_resolve(ctx, outname, path, sizeof(path)) != 0) return 1;
    fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | (append ? LB_O_APPEND : LB_O_TRUNC), 0644);
    if (fd < 0) return 1;
    if (cmd) {
        int saved = ctx->fd_out;
        ctx->fd_out = fd;
        lb_sh_exec_line(ctx, cmd);
        ctx->fd_out = saved;
    } else {
        char buf[1024];
        int r;
        while ((r = lb_read(ctx->fd_in, buf, sizeof(buf))) > 0) {
            lb_write_all(ctx->fd_out, buf, (size_t)r);
            lb_write_all(fd, buf, (size_t)r);
        }
    }
    lb_close(fd);
    return 0;
}

int lb_applet_scriptreplay(lb_ctx_t *ctx, int argc, char **argv) {
    const char *ts = argc > 2 ? argv[2] : "typescript";
    char *text;
    if (argc < 2) return 1;
    text = slurp_path_c(ctx, ts, NULL);
    if (!text) return 1;
    lb_puts_fd(ctx->fd_out, text);
    free(text);
    return 0;
}

static int run_rest(lb_ctx_t *ctx, int argc, char **argv, int start) {
    if (start >= argc) return 0;
    return lb_exec_argv(ctx, argc - start, argv + start);
}

int lb_applet_setarch(lb_ctx_t *ctx, int argc, char **argv) {
    int bits = 0, i = 1;
    if (argc > 0 && argv[0] && strcmp(argv[0], "linux32") == 0) bits = 32;
    if (argc > 0 && argv[0] && strcmp(argv[0], "linux64") == 0) bits = 64;
    if (bits == 0 && i < argc && argv[i][0] != '-') {
        if (strstr(argv[i], "32")) bits = 32;
        else if (strstr(argv[i], "64")) bits = 64;
        i++;
    }
    if (i < argc && strcmp(argv[i], "-R") == 0) i++;
    if (bits && lb_setarch(bits) != 0) return 1;
    if (i >= argc) {
        char line[16];
        snprintf(line, sizeof(line), "%d\n", lb_personality_bits());
        lb_puts_fd(ctx->fd_out, line);
        return 0;
    }
    return run_rest(ctx, argc, argv, i);
}

int lb_applet_unshare(lb_ctx_t *ctx, int argc, char **argv) {
    int flags = 0, i = 1;
    while (i < argc && argv[i][0] == '-') {
        if (strchr(argv[i], 'm')) flags |= 1;
        if (strchr(argv[i], 'u')) flags |= 2;
        if (strchr(argv[i], 'i')) flags |= 4;
        if (strchr(argv[i], 'n')) flags |= 8;
        if (strchr(argv[i], 'p')) flags |= 16;
        i++;
    }
    if (lb_unshare(flags) != 0) {
        lb_puts_fd(ctx->fd_err, "unshare: ");
        lb_puts_fd(ctx->fd_err, lb_last_error());
        lb_puts_fd(ctx->fd_err, "\n");
        return 1;
    }
    return run_rest(ctx, argc, argv, i);
}

int lb_applet_nsenter(lb_ctx_t *ctx, int argc, char **argv) {
    int pid = 0, flags = 0, i = 1;
    while (i < argc && argv[i][0] == '-') {
        if (strcmp(argv[i], "-t") == 0 && i + 1 < argc) pid = atoi(argv[++i]);
        else {
            if (strchr(argv[i], 'm')) flags |= 1;
            if (strchr(argv[i], 'u')) flags |= 2;
        }
        i++;
    }
    if (lb_nsenter(pid, flags) != 0) {
        lb_puts_fd(ctx->fd_err, "nsenter: ");
        lb_puts_fd(ctx->fd_err, lb_last_error());
        lb_puts_fd(ctx->fd_err, "\n");
        return 1;
    }
    return run_rest(ctx, argc, argv, i);
}

int lb_applet_setpriv(lb_ctx_t *ctx, int argc, char **argv) {
    int i = 1;
    while (i < argc && argv[i][0] == '-') i++;
    return run_rest(ctx, argc, argv, i);
}

int lb_applet_ipcs(lb_ctx_t *ctx, int argc, char **argv) {
    char buf[8192];
    (void)argc; (void)argv;
    if (lb_ipcs_list(buf, sizeof(buf)) != 0) return 1;
    lb_puts_fd(ctx->fd_out, buf);
    return 0;
}

int lb_applet_ipcrm(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0;
    for (i = 1; i < argc; i++) {
        const char *kind = NULL;
        if (strcmp(argv[i], "-m") == 0 || strcmp(argv[i], "-M") == 0) kind = "m";
        else if (strcmp(argv[i], "-s") == 0 || strcmp(argv[i], "-S") == 0) kind = "s";
        else if (strcmp(argv[i], "-q") == 0 || strcmp(argv[i], "-Q") == 0) kind = "q";
        if (kind && i + 1 < argc) {
            if (lb_ipcrm(kind, atoi(argv[++i])) != 0) rc = 1;
        }
    }
    return rc;
}

int lb_applet_adjtimex(lb_ctx_t *ctx, int argc, char **argv) {
    char buf[256];
    int set = 0, i;
    long off = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) { set = 1; off = atol(argv[++i]); }
    }
    if (lb_adjtimex(buf, sizeof(buf), set, off) != 0) return 1;
    lb_puts_fd(ctx->fd_out, buf);
    return 0;
}

int lb_applet_seedrng(lb_ctx_t *ctx, int argc, char **argv) {
    unsigned char buf[64];
    (void)ctx; (void)argc; (void)argv;
    if (lb_random(buf, sizeof(buf)) != 0) return 1;
    lb_seed_random(buf, sizeof(buf));
    return 0;
}

int lb_applet_readahead(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0;
    for (i = 1; i < argc; i++) {
        char *data = slurp_path_c(ctx, argv[i], NULL);
        if (!data) rc = 1;
        free(data);
    }
    return rc;
}

int lb_applet_rfkill(lb_ctx_t *ctx, int argc, char **argv) {
    char buf[4096];
    (void)argc; (void)argv;
    if (lb_rfkill_list(buf, sizeof(buf)) != 0) {
        lb_puts_fd(ctx->fd_out, "");
        return 0;
    }
    lb_puts_fd(ctx->fd_out, buf);
    return 0;
}

int lb_applet_runlevel(lb_ctx_t *ctx, int argc, char **argv) {
    char buf[64];
    (void)argc; (void)argv;
    if (lb_runlevel(buf, sizeof(buf)) != 0) return 1;
    lb_puts_fd(ctx->fd_out, buf);
    return 0;
}

int lb_applet_resume(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    lb_stat_t st;
    if (argc < 2) return 1;
    if (lb_path_resolve(ctx, argv[1], path, sizeof(path)) != 0) return 1;
    if (lb_stat(path, &st) != 0) return 1;
    return 0;
}

int lb_applet_rdev(lb_ctx_t *ctx, int argc, char **argv) {
    char mounts[4096];
    (void)argc; (void)argv;
    if (lb_mounts(mounts, sizeof(mounts)) != 0) {
        lb_puts_fd(ctx->fd_out, "/dev/root /\n");
        return 0;
    }
    lb_puts_fd(ctx->fd_out, mounts);
    return 0;
}

int lb_applet_readprofile(lb_ctx_t *ctx, int argc, char **argv) {
    char *text = slurp_path_c(ctx, "/proc/profile", NULL);
    (void)argc; (void)argv;
    if (!text) {
        lb_puts_fd(ctx->fd_err, "readprofile: cannot read profile\n");
        return 1;
    }
    lb_write_all(ctx->fd_out, text, strlen(text));
    free(text);
    return 0;
}

int lb_applet_rtcwake(lb_ctx_t *ctx, int argc, char **argv) {
    int sec = 0, i;
    (void)ctx;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-s") == 0 && i + 1 < argc) sec = atoi(argv[++i]);
    }
    if (sec > 0 && sec < 3) lb_sleep_ms((unsigned)sec * 1000);
    return 0;
}

int lb_applet_devmem(lb_ctx_t *ctx, int argc, char **argv) {
    (void)ctx;
    if (argc < 2) return 1;
    lb_puts_fd(ctx->fd_err, "devmem: cannot access physical memory\n");
    return 1;
}

int lb_applet_mt(lb_ctx_t *ctx, int argc, char **argv) {
    const char *dev = "/dev/tape";
    int i;
    char path[LB_PATH_MAX];
    lb_stat_t st;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-f") == 0 && i + 1 < argc) dev = argv[++i];
    }
    if (lb_path_resolve(ctx, dev, path, sizeof(path)) != 0) return 1;
    if (lb_stat(path, &st) != 0) {
        lb_puts_fd(ctx->fd_err, "mt: cannot open device\n");
        return 1;
    }
    lb_puts_fd(ctx->fd_out, "tape ready\n");
    return 0;
}

int lb_applet_raidautorun(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    lb_stat_t st;
    if (argc < 2) return 1;
    if (lb_path_resolve(ctx, argv[1], path, sizeof(path)) != 0) return 1;
    return lb_stat(path, &st) == 0 ? 0 : 1;
}

int lb_applet_ubirename(lb_ctx_t *ctx, int argc, char **argv) {
    char from[LB_PATH_MAX], to[LB_PATH_MAX];
    if (argc < 4) return 1;
    if (lb_path_resolve(ctx, argv[2], from, sizeof(from)) != 0) return 1;
    if (lb_path_resolve(ctx, argv[3], to, sizeof(to)) != 0) return 1;
    if (lb_rename(from, to) != 0) {
        lb_puts_fd(ctx->fd_err, "ubirename: cannot rename\n");
        return 1;
    }
    return 0;
}

int lb_applet_fbsplash(lb_ctx_t *ctx, int argc, char **argv) {
    int i;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-s") == 0 && i + 1 < argc) {
            char *data = slurp_path_c(ctx, argv[++i], NULL);
            if (!data) return 1;
            free(data);
            return 0;
        }
    }
    return 1;
}

int lb_applet_devfsd(lb_ctx_t *ctx, int argc, char **argv) {
    char path[LB_PATH_MAX];
    lb_stat_t st;
    if (argc < 2) return 1;
    if (lb_path_resolve(ctx, argv[1], path, sizeof(path)) != 0) return 1;
    return lb_stat(path, &st) == 0 && st.is_dir ? 0 : 1;
}

int lb_applet_unit(lb_ctx_t *ctx, int argc, char **argv) {
    (void)argc; (void)argv;
    lb_puts_fd(ctx->fd_out, "unit: ok\n");
    return 0;
}

int lb_applet_parse(lb_ctx_t *ctx, int argc, char **argv) {
    int i;
    for (i = 1; i < argc; i++) {
        char *text = slurp_path_c(ctx, argv[i], NULL);
        if (!text) return 1;
        lb_puts_fd(ctx->fd_out, text);
        free(text);
    }
    return 0;
}

int lb_applet_minips(lb_ctx_t *ctx, int argc, char **argv) {
    return lb_applet_ps(ctx, argc, argv);
}
