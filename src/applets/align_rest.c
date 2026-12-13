#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>

static char *slurp_fd_b(int fd, size_t *outn) {
    size_t cap = 4096, n = 0;
    char *buf = malloc(cap);
    if (!buf) return NULL;
    for (;;) {
        int r;
        if (n + 4096 + 1 > cap) {
            size_t nc;
            char *nb;
            if (lb_size_grow(cap, n + 4096 + 1, &nc) != 0) { free(buf); return NULL; }
            nb = realloc(buf, nc);
            if (!nb) { free(buf); return NULL; }
            buf = nb;
            cap = nc;
        }
        r = lb_read(fd, buf + n, 4096);
        if (r < 0) { free(buf); return NULL; }
        if (r == 0) break;
        n += (size_t)r;
    }
    buf[n] = 0;
    if (outn) *outn = n;
    return buf;
}

static char *slurp_path_b(lb_ctx_t *ctx, const char *name, size_t *outn) {
    char path[LB_PATH_MAX];
    int fd;
    char *data;
    if (!name || strcmp(name, "-") == 0) return slurp_fd_b(ctx->fd_in, outn);
    if (lb_path_resolve(ctx, name, path, sizeof(path)) != 0) return NULL;
    fd = lb_open(path, LB_O_RDONLY, 0);
    if (fd < 0) return NULL;
    data = slurp_fd_b(fd, outn);
    lb_close(fd);
    return data;
}

static int write_path_b(lb_ctx_t *ctx, const char *name, const void *data, size_t n) {
    char path[LB_PATH_MAX];
    int fd, rc;
    if (lb_path_resolve(ctx, name, path, sizeof(path)) != 0) return -1;
    fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0666);
    if (fd < 0) return -1;
    rc = lb_write_all(fd, data, n);
    lb_close(fd);
    return rc;
}

typedef struct { char **v; int n; } linesb_t;

static int split_b(const char *data, size_t n, linesb_t *ls) {
    size_t i, start = 0;
    ls->v = NULL; ls->n = 0;
    for (i = 0; i <= n; i++) {
        if (i == n || data[i] == '\n') {
            char **nv;
            size_t len = i - start;
            if (i == n && len == 0 && ls->n) break;
            nv = realloc(ls->v, (size_t)(ls->n + 1) * sizeof(char *));
            if (!nv) return -1;
            ls->v = nv;
            ls->v[ls->n] = malloc(len + 1);
            if (!ls->v[ls->n]) return -1;
            memcpy(ls->v[ls->n], data + start, len);
            if (len && ls->v[ls->n][len - 1] == '\r') len--;
            ls->v[ls->n][len] = 0;
            ls->n++;
            start = i + 1;
            if (i == n) break;
        }
    }
    return 0;
}

static void free_lines_b(linesb_t *ls) {
    int i;
    for (i = 0; i < ls->n; i++) free(ls->v[i]);
    free(ls->v);
}

static void field_of(const char *line, int idx, char sep, char *out, size_t n) {
    int f = 1;
    const char *p = line;
    out[0] = 0;
    if (sep == 0) {
        while (*p == ' ' || *p == '\t') p++;
        while (*p && f < idx) {
            while (*p && *p != ' ' && *p != '\t') p++;
            while (*p == ' ' || *p == '\t') p++;
            f++;
        }
        snprintf(out, n, "%s", p);
        {
            char *q = out;
            while (*q && *q != ' ' && *q != '\t') q++;
            *q = 0;
        }
        return;
    }
    while (*p && f < idx) {
        if (*p == sep) f++;
        p++;
    }
    {
        size_t k = 0;
        while (*p && *p != sep && k + 1 < n) out[k++] = *p++;
        out[k] = 0;
    }
}

int lb_applet_join(lb_ctx_t *ctx, int argc, char **argv) {
    int f1 = 1, f2 = 1, i;
    char sep = 0;
    const char *fa = NULL, *fb = NULL;
    int show_a = 0, show_b = 0, only_un = 0;
    char *da, *db;
    linesb_t a, b;
    int ia = 0, ib = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-1") == 0 && i + 1 < argc) f1 = atoi(argv[++i]);
        else if (strcmp(argv[i], "-2") == 0 && i + 1 < argc) f2 = atoi(argv[++i]);
        else if (strcmp(argv[i], "-t") == 0 && i + 1 < argc) sep = argv[++i][0];
        else if (strcmp(argv[i], "-a") == 0 && i + 1 < argc) {
            if (argv[++i][0] == '1') show_a = 1; else show_b = 1;
        } else if (strcmp(argv[i], "-v") == 0 && i + 1 < argc) {
            only_un = argv[++i][0] == '1' ? 1 : 2;
        } else if (argv[i][0] != '-' && !fa) fa = argv[i];
        else if (argv[i][0] != '-') fb = argv[i];
    }
    if (!fa || !fb) return 1;
    da = slurp_path_b(ctx, fa, NULL);
    db = slurp_path_b(ctx, fb, NULL);
    if (!da || !db) { free(da); free(db); return 1; }
    split_b(da, strlen(da), &a);
    split_b(db, strlen(db), &b);
    while (ia < a.n && ib < b.n) {
        char ka[256], kb[256];
        int c;
        field_of(a.v[ia], f1, sep, ka, sizeof(ka));
        field_of(b.v[ib], f2, sep, kb, sizeof(kb));
        c = strcmp(ka, kb);
        if (c == 0) {
            if (!only_un) {
                int side, field, first = 1;
                char one[256], piece[280];
                lb_puts_fd(ctx->fd_out, ka);
                for (side = 0; side < 2; side++) {
                    const char *line = side ? b.v[ib] : a.v[ia];
                    int skip = side ? f2 : f1;
                    for (field = 1; field < 32; field++) {
                        if (field == skip) continue;
                        field_of(line, field, sep, one, sizeof(one));
                        if (!one[0]) {
                            /* An empty field may be past the end. Stop when the field is absent. */
                            char probe[8];
                            field_of(line, field, sep, probe, sizeof(probe));
                            if (field > skip + 8) break;
                            if (field > 1 && !one[0]) {
                                int later = 0, k;
                                for (k = field + 1; k < field + 4; k++) {
                                    char more[8];
                                    field_of(line, k, sep, more, sizeof(more));
                                    if (more[0]) later = 1;
                                }
                                if (!later) break;
                            }
                        }
                        snprintf(piece, sizeof(piece), "%c%s", sep ? sep : ' ', one);
                        lb_puts_fd(ctx->fd_out, piece);
                        first = 0;
                    }
                }
                (void)first;
                lb_puts_fd(ctx->fd_out, "\n");
            }
            ia++; ib++;
        } else if (c < 0) {
            if (show_a || only_un == 1) {
                lb_puts_fd(ctx->fd_out, a.v[ia]);
                lb_puts_fd(ctx->fd_out, "\n");
            }
            ia++;
        } else {
            if (show_b || only_un == 2) {
                lb_puts_fd(ctx->fd_out, b.v[ib]);
                lb_puts_fd(ctx->fd_out, "\n");
            }
            ib++;
        }
    }
    while (ia < a.n && (show_a || only_un == 1)) {
        lb_puts_fd(ctx->fd_out, a.v[ia++]);
        lb_puts_fd(ctx->fd_out, "\n");
    }
    while (ib < b.n && (show_b || only_un == 2)) {
        lb_puts_fd(ctx->fd_out, b.v[ib++]);
        lb_puts_fd(ctx->fd_out, "\n");
    }
    free_lines_b(&a); free_lines_b(&b); free(da); free(db);
    return 0;
}

int lb_applet_ts(lb_ctx_t *ctx, int argc, char **argv) {
    int since_start = 0, since_prev = 0, i;
    size_t n = 0;
    char *data;
    linesb_t ls;
    long long start = lb_now_ms(), prev = start;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-s") == 0) since_start = 1;
        else if (strcmp(argv[i], "-i") == 0) since_prev = 1;
    }
    data = slurp_fd_b(ctx->fd_in, &n);
    if (!data) return 1;
    split_b(data, n, &ls);
    for (i = 0; i < ls.n; i++) {
        char pre[64];
        long long now = lb_now_ms();
        if (since_start) snprintf(pre, sizeof(pre), "%lld ", (now - start) / 1000);
        else if (since_prev) snprintf(pre, sizeof(pre), "%lld ", (now - prev) / 1000);
        else snprintf(pre, sizeof(pre), "%lld ", lb_epoch_sec());
        lb_puts_fd(ctx->fd_out, pre);
        lb_puts_fd(ctx->fd_out, ls.v[i]);
        lb_puts_fd(ctx->fd_out, "\n");
        prev = now;
    }
    free_lines_b(&ls);
    free(data);
    return 0;
}

int lb_applet_ttysize(lb_ctx_t *ctx, int argc, char **argv) {
    int rows = 24, cols = 80;
    char line[64];
    (void)argc; (void)argv;
    if (lb_term_size(ctx->fd_in, &rows, &cols) != 0) { rows = 24; cols = 80; }
    snprintf(line, sizeof(line), "%d %d\n", cols, rows);
    return lb_puts_fd(ctx->fd_out, line) == 0 ? 0 : 1;
}

int lb_applet_pipe_progress(lb_ctx_t *ctx, int argc, char **argv) {
    char buf[1024];
    int r, dots = 0;
    (void)argc; (void)argv;
    while ((r = lb_read(ctx->fd_in, buf, sizeof(buf))) > 0) {
        if (lb_write_all(ctx->fd_out, buf, (size_t)r) != 0) return 1;
        lb_puts_fd(ctx->fd_err, ".");
        dots++;
    }
    if (dots) lb_puts_fd(ctx->fd_err, "\n");
    return r < 0 ? 1 : 0;
}

int lb_applet_uuidgen(lb_ctx_t *ctx, int argc, char **argv) {
    unsigned char b[16];
    char line[48];
    (void)argc; (void)argv;
    if (lb_random(b, sizeof(b)) != 0) return 1;
    b[6] = (unsigned char)((b[6] & 0x0f) | 0x40);
    b[8] = (unsigned char)((b[8] & 0x3f) | 0x80);
    snprintf(line, sizeof(line),
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x\n",
             b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
             b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
    return lb_puts_fd(ctx->fd_out, line) == 0 ? 0 : 1;
}

int lb_applet_hexedit(lb_ctx_t *ctx, int argc, char **argv) {
    const char *file = argc > 1 ? argv[argc - 1] : NULL;
    size_t n = 0;
    char *data;
    if (!file || file[0] == '-') return 1;
    data = slurp_path_b(ctx, file, &n);
    if (!data) return 1;
    if (!lb_isatty(ctx->fd_in)) {
        size_t sn = 0;
        char *script = slurp_fd_b(ctx->fd_in, &sn);
        char *p = script;
        while (p && *p) {
            long off;
            int val;
            if (sscanf(p, "%ld %i", &off, &val) == 2 && off >= 0 && (size_t)off < n)
                data[off] = (char)val;
            while (*p && *p != '\n') p++;
            if (*p == '\n') p++;
        }
        free(script);
        write_path_b(ctx, file, data, n);
    } else {
        size_t i;
        for (i = 0; i < n; i += 16) {
            char line[96];
            int k, used = snprintf(line, sizeof(line), "%08x ", (unsigned)i);
            for (k = 0; k < 16; k++) {
                if (i + (size_t)k < n) used += snprintf(line + used, sizeof(line) - (size_t)used, "%02x ", (unsigned char)data[i + k]);
            }
            line[used++] = '\n';
            line[used] = 0;
            lb_puts_fd(ctx->fd_out, line);
        }
    }
    free(data);
    return 0;
}

int lb_applet_flock(lb_ctx_t *ctx, int argc, char **argv) {
    int shared = 0, unlock = 0, nonblock = 0, i = 1;
    const char *file;
    char path[LB_PATH_MAX];
    int fd, rc;
    while (i < argc && argv[i][0] == '-') {
        if (strchr(argv[i], 's')) shared = 1;
        if (strchr(argv[i], 'x')) shared = 0;
        if (strchr(argv[i], 'u')) unlock = 1;
        if (strchr(argv[i], 'n')) nonblock = 1;
        i++;
    }
    if (i >= argc) return 1;
    file = argv[i++];
    if (file[0] >= '0' && file[0] <= '9' && file[1] == 0) fd = atoi(file);
    else {
        if (lb_path_resolve(ctx, file, path, sizeof(path)) != 0) return 1;
        fd = lb_open(path, LB_O_RDWR | LB_O_CREAT, 0666);
        if (fd < 0) return 1;
    }
    if (lb_flock_fd(fd, shared, unlock, nonblock) != 0) return 1;
    if (i < argc) rc = lb_exec_argv(ctx, argc - i, argv + i);
    else rc = 0;
    lb_flock_fd(fd, shared, 1, 0);
    if (!(file[0] >= '0' && file[0] <= '9' && file[1] == 0)) lb_close(fd);
    return rc;
}

static int label_rw(lb_ctx_t *ctx, const char *file, long off, int len, const char *neu) {
    char path[LB_PATH_MAX];
    int fd;
    char buf[32];
    if (lb_path_resolve(ctx, file, path, sizeof(path)) != 0) return 1;
    fd = lb_open(path, neu ? LB_O_RDWR : LB_O_RDONLY, 0);
    if (fd < 0) return 1;
    if (lb_seek(fd, off, 0) < 0) { lb_close(fd); return 1; }
    if (neu) {
        memset(buf, ' ', (size_t)len);
        memcpy(buf, neu, strlen(neu) < (size_t)len ? strlen(neu) : (size_t)len);
        if (lb_write_all(fd, buf, (size_t)len) != 0) { lb_close(fd); return 1; }
    } else {
        int r = lb_read(fd, buf, (size_t)len);
        int k;
        if (r < 0) { lb_close(fd); return 1; }
        buf[r > 0 ? r : 0] = 0;
        k = r;
        while (k > 0 && (buf[k - 1] == ' ' || buf[k - 1] == 0)) buf[--k] = 0;
        lb_puts_fd(ctx->fd_out, buf);
        lb_puts_fd(ctx->fd_out, "\n");
    }
    lb_close(fd);
    return 0;
}

int lb_applet_fatlabel(lb_ctx_t *ctx, int argc, char **argv) {
    if (argc < 2) return 1;
    return label_rw(ctx, argv[1], 0x47, 11, argc > 2 ? argv[2] : NULL);
}

int lb_applet_swaplabel(lb_ctx_t *ctx, int argc, char **argv) {
    const char *file = NULL, *neu = NULL;
    int i;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-L") == 0 && i + 1 < argc) neu = argv[++i];
        else if (argv[i][0] != '-') file = argv[i];
    }
    if (!file) return 1;
    return label_rw(ctx, file, 1052, 16, neu);
}

int lb_applet_e2label(lb_ctx_t *ctx, int argc, char **argv) {
    if (argc < 2) return 1;
    return label_rw(ctx, argv[1], 1144, 16, argc > 2 ? argv[2] : NULL);
}

int lb_applet_fatattr(lb_ctx_t *ctx, int argc, char **argv) {
    int i, set = 0, clear = 0, mode = 0;
    char bits = 0;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '+' || argv[i][0] == '-') {
            const char *p = argv[i] + 1;
            int on = argv[i][0] == '+';
            mode = 1;
            for (; *p; p++) {
                int bit = 0;
                if (*p == 'r') bit = 1;
                else if (*p == 'h') bit = 2;
                else if (*p == 's') bit = 4;
                else if (*p == 'v') bit = 8;
                else if (*p == 'd') bit = 16;
                else if (*p == 'a') bit = 32;
                if (on) set |= bit; else clear |= bit;
            }
        } else {
            char side[LB_PATH_MAX];
            char path[LB_PATH_MAX];
            int fd;
            unsigned char cur = 0;
            if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) return 1;
            if (strlen(path) + 9 > sizeof(side)) return 1;
            memcpy(side, path, strlen(path) + 1);
            memcpy(side + strlen(path), ".fatattr", 9);
            fd = lb_open(side, LB_O_RDONLY, 0);
            if (fd >= 0) { lb_read(fd, &cur, 1); lb_close(fd); }
            if (mode) {
                cur = (unsigned char)((cur | set) & ~clear);
                fd = lb_open(side, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0644);
                if (fd >= 0) { lb_write_all(fd, &cur, 1); lb_close(fd); }
            }
            bits = (char)cur;
            {
                char line[64];
                snprintf(line, sizeof(line), "%c%c%c%c%c%c %s\n",
                         (bits & 1) ? 'r' : '-', (bits & 2) ? 'h' : '-',
                         (bits & 4) ? 's' : '-', (bits & 8) ? 'v' : '-',
                         (bits & 16) ? 'd' : '-', (bits & 32) ? 'a' : '-', argv[i]);
                lb_puts_fd(ctx->fd_out, line);
            }
        }
    }
    return 0;
}

static int nuke_path(const char *path) {
    lb_stat_t st;
    if (lb_lstat(path, &st) != 0) return -1;
    if (st.is_dir && !st.is_lnk) {
        lb_dir_t *dir = lb_opendir(path);
        lb_dirent_t ent;
        if (!dir) return -1;
        while (lb_readdir(dir, &ent) == 1) {
            char child[LB_PATH_MAX];
            if (lb_path_join(path, ent.name, child, sizeof(child)) == 0) nuke_path(child);
        }
        lb_closedir(dir);
        return lb_rmdir(path);
    }
    return lb_unlink(path);
}

int lb_applet_nuke(lb_ctx_t *ctx, int argc, char **argv) {
    int i, rc = 0;
    if (argc < 2) return 1;
    for (i = 1; i < argc; i++) {
        char path[LB_PATH_MAX];
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0 || nuke_path(path) != 0) rc = 1;
    }
    return rc;
}

int lb_applet_getfattr(lb_ctx_t *ctx, int argc, char **argv) {
    int dump = 0, nofollow = 0, i;
    const char *name = NULL;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-d") == 0) dump = 1;
        else if (strcmp(argv[i], "-h") == 0) nofollow = 1;
        else if (strcmp(argv[i], "-n") == 0 && i + 1 < argc) name = argv[++i];
        else if (argv[i][0] != '-') {
            char path[LB_PATH_MAX];
            char list[2048];
            int r;
            if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) return 1;
            lb_puts_fd(ctx->fd_out, "# file: ");
            lb_puts_fd(ctx->fd_out, argv[i]);
            lb_puts_fd(ctx->fd_out, "\n");
            if (dump || !name) {
                r = lb_xattr_list(path, list, sizeof(list) - 1, nofollow);
                if (r < 0) return 1;
                {
                    int p = 0;
                    while (p < r) {
                        char val[512];
                        int vn = lb_xattr_get(path, list + p, val, sizeof(val) - 1, nofollow);
                        lb_puts_fd(ctx->fd_out, list + p);
                        if (vn >= 0) {
                            val[vn] = 0;
                            lb_puts_fd(ctx->fd_out, "=\"");
                            lb_puts_fd(ctx->fd_out, val);
                            lb_puts_fd(ctx->fd_out, "\"");
                        }
                        lb_puts_fd(ctx->fd_out, "\n");
                        p += (int)strlen(list + p) + 1;
                    }
                }
            } else {
                char val[512];
                int vn = lb_xattr_get(path, name, val, sizeof(val) - 1, nofollow);
                if (vn < 0) return 1;
                val[vn] = 0;
                lb_puts_fd(ctx->fd_out, name);
                lb_puts_fd(ctx->fd_out, "=\"");
                lb_puts_fd(ctx->fd_out, val);
                lb_puts_fd(ctx->fd_out, "\"\n");
            }
        }
    }
    return 0;
}

int lb_applet_setfattr(lb_ctx_t *ctx, int argc, char **argv) {
    const char *name = NULL, *val = "", *del = NULL;
    int nofollow = 0, i;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0) nofollow = 1;
        else if (strcmp(argv[i], "-n") == 0 && i + 1 < argc) name = argv[++i];
        else if (strcmp(argv[i], "-v") == 0 && i + 1 < argc) val = argv[++i];
        else if (strcmp(argv[i], "-x") == 0 && i + 1 < argc) del = argv[++i];
        else if (argv[i][0] != '-') {
            char path[LB_PATH_MAX];
            if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) return 1;
            if (del) {
                if (lb_xattr_remove(path, del, nofollow) != 0) return 1;
            } else if (name) {
                if (lb_xattr_set(path, name, val, strlen(val), nofollow) != 0) return 1;
            }
        }
    }
    return 0;
}

int lb_applet_volname(lb_ctx_t *ctx, int argc, char **argv) {
    const char *file = argc > 1 ? argv[1] : NULL;
    char path[LB_PATH_MAX];
    int fd, r, i;
    char buf[32];
    if (!file) return 1;
    if (lb_path_resolve(ctx, file, path, sizeof(path)) != 0) return 1;
    fd = lb_open(path, LB_O_RDONLY, 0);
    if (fd < 0) return 1;
    if (lb_seek(fd, 32768 + 40, 0) < 0) { lb_close(fd); return 1; }
    r = lb_read(fd, buf, 32);
    lb_close(fd);
    if (r < 0) return 1;
    if (r < 32) buf[r > 0 ? r : 0] = 0;
    else buf[31] = 0;
    i = (int)strlen(buf);
    while (i > 0 && buf[i - 1] == ' ') buf[--i] = 0;
    lb_puts_fd(ctx->fd_out, buf);
    lb_puts_fd(ctx->fd_out, "\n");
    return 0;
}
