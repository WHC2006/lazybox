#include "internal.h"
#include "compress.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/* ------------------------------------------------------------------- tar */

#define TAR_BLOCK 512

static void tar_octal(char *field, size_t len, long long v) {
    char buf[32];
    size_t n;
    snprintf(buf, sizeof(buf), "%llo", v < 0 ? 0 : v);
    n = strlen(buf);
    memset(field, '0', len);
    if (n + 1 > len) n = len - 1;
    memcpy(field + (len - 1 - n), buf, n);
    field[len - 1] = 0;
}

static long long tar_parse_octal(const char *field, size_t len) {
    long long v = 0;
    size_t i = 0;
    while (i < len && (field[i] == ' ' || field[i] == 0)) i++;
    for (; i < len && field[i] >= '0' && field[i] <= '7'; i++) v = v * 8 + (field[i] - '0');
    return v;
}

static int tar_pad(lb_mbuf_t *b) {
    static const char zero[TAR_BLOCK] = {0};
    size_t rem = b->n % TAR_BLOCK;
    if (rem == 0) return 0;
    return lb_mbuf_put(b, zero, TAR_BLOCK - rem);
}

static int tar_header(lb_mbuf_t *b, const char *name, long long size, long long mtime, char type,
                      long long mode) {
    unsigned char h[TAR_BLOCK];
    unsigned sum = 0;
    int i;
    memset(h, 0, sizeof(h));
    snprintf((char *)h, 100, "%s", name);
    tar_octal((char *)h + 100, 8, mode ? mode : 0644);
    tar_octal((char *)h + 108, 8, 0);
    tar_octal((char *)h + 116, 8, 0);
    tar_octal((char *)h + 124, 12, size);
    tar_octal((char *)h + 136, 12, mtime);
    h[156] = (unsigned char)type;
    memcpy(h + 257, "ustar", 6);
    h[263] = '0';
    h[264] = '0';
    memset(h + 148, ' ', 8);
    for (i = 0; i < TAR_BLOCK; i++) sum += h[i];
    snprintf((char *)h + 148, 8, "%06o", sum);
    h[154] = 0;
    h[155] = ' ';
    return lb_mbuf_put(b, h, sizeof(h));
}

/* strip "./" and leading slashes, collapse trailing '/' unless a directory */
static void arc_name(const char *in, char *out, size_t n) {
    const char *p = in;
    size_t w = 0;
    while (p[0] == '.' && p[1] == '/') p += 2;
    while (*p == '/') p++;
    while (*p && w + 1 < n) {
        if (p[0] == '/' && p[1] == '/') {
            p++;
            continue;
        }
        out[w++] = *p++;
    }
    while (w > 1 && out[w - 1] == '/') w--;
    out[w] = 0;
    if (!out[0]) snprintf(out, n, ".");
}

static int mkdir_parents(const char *path) {
    char tmp[LB_PATH_MAX];
    size_t i, n;
    lb_stat_t st;
    snprintf(tmp, sizeof(tmp), "%s", path);
    n = strlen(tmp);
    for (i = 1; i < n; i++) {
        if (tmp[i] != '/' && tmp[i] != '\\') continue;
        tmp[i] = 0;
        if (tmp[0] && lb_stat(tmp, &st) != 0) lb_mkdir(tmp);
        tmp[i] = '/';
    }
    return 0;
}

static int tar_add(lb_mbuf_t *b, lb_ctx_t *ctx, const char *fs_path, const char *name, int depth);

static int tar_add_dir(lb_mbuf_t *b, lb_ctx_t *ctx, const char *fs_path, const char *name, int depth) {
    lb_dir_t *d = lb_opendir(fs_path);
    lb_dirent_t ent;
    if (!d) return -1;
    while (lb_readdir(d, &ent) == 1) {
        char child_fs[LB_PATH_MAX], child_name[LB_PATH_MAX];
        if (strcmp(ent.name, ".") == 0 || strcmp(ent.name, "..") == 0) continue;
        if (lb_path_join(fs_path, ent.name, child_fs, sizeof(child_fs)) != 0) continue;
        snprintf(child_name, sizeof(child_name), "%s/%s", name, ent.name);
        if (tar_add(b, ctx, child_fs, child_name, depth + 1) != 0) {
            lb_closedir(d);
            return -1;
        }
    }
    lb_closedir(d);
    return 0;
}

static int tar_follow;
static int tar_preserve;
static const char *tar_excludes[64];
static int tar_nexclude;
static int tar_strip;

static int tar_name_match(const char *pat, const char *name) {
    const char *base = name;
    const char *p;
    for (p = name; *p; p++)
        if (*p == '/' || *p == '\\') base = p + 1;
    /* Simple glob: *, ?, and literal. Match against full path and basename. */
    {
        const char *candidates[2];
        int c;
        candidates[0] = name;
        candidates[1] = base;
        for (c = 0; c < 2; c++) {
            const char *s = candidates[c];
            const char *pp = pat;
            const char *star = NULL, *mark = NULL;
            for (;;) {
                if (*pp == '*') {
                    star = ++pp;
                    mark = s;
                    continue;
                }
                if (!*pp) return 1;
                if (*s && (*pp == '?' || *pp == *s)) {
                    pp++;
                    s++;
                    continue;
                }
                if (star) {
                    pp = star;
                    s = ++mark;
                    continue;
                }
                break;
            }
        }
    }
    return 0;
}

static int tar_excluded(const char *name) {
    int i;
    for (i = 0; i < tar_nexclude; i++) {
        if (tar_name_match(tar_excludes[i], name)) return 1;
    }
    return 0;
}

static void tar_strip_name(char *name, int n) {
    int left = n;
    char *p = name;
    if (n <= 0) return;
    while (left > 0 && *p) {
        char *slash = strchr(p, '/');
        if (!slash) {
            name[0] = 0;
            return;
        }
        p = slash + 1;
        left--;
    }
    if (p != name) memmove(name, p, strlen(p) + 1);
}

static int tar_add(lb_mbuf_t *b, lb_ctx_t *ctx, const char *fs_path, const char *name, int depth) {
    lb_stat_t st;
    char clean[LB_PATH_MAX];
    if (depth > 64) return 0;
    if (tar_excluded(name)) return 0;
    if ((tar_follow ? lb_stat(fs_path, &st) : lb_lstat(fs_path, &st)) != 0) return -1;
    if (!tar_follow && st.is_lnk) {
        char target[LB_PATH_MAX];
        char clean_link[LB_PATH_MAX];
        if (lb_readlink(fs_path, target, sizeof(target)) != 0) return -1;
        arc_name(name, clean_link, sizeof(clean_link));
        if (tar_header(b, clean_link, 0, st.mtime, '2', st.mode ? (long long)st.mode : 0777) != 0) return -1;
        if (b->n >= TAR_BLOCK) {
            unsigned char *h = b->p + b->n - TAR_BLOCK;
            unsigned sum = 0;
            int i;
            snprintf((char *)h + 157, 100, "%s", target);
            memset(h + 148, ' ', 8);
            for (i = 0; i < TAR_BLOCK; i++) sum += h[i];
            snprintf((char *)h + 148, 8, "%06o", sum);
            h[154] = 0;
            h[155] = ' ';
        }
        return 0;
    }
    arc_name(name, clean, sizeof(clean));
    if (st.is_dir) {
        size_t nl = strlen(clean);
        char dirname[LB_PATH_MAX];
        if (nl + 2 >= sizeof(dirname)) return -1;
        memcpy(dirname, clean, nl);
        dirname[nl] = '/';
        dirname[nl + 1] = 0;
        if (tar_header(b, dirname, 0, st.mtime, '5', st.mode ? (long long)st.mode : 0755) != 0) return -1;
        return tar_add_dir(b, ctx, fs_path, clean, depth);
    }
    {
        int fd = lb_open(fs_path, LB_O_RDONLY, 0);
        lb_mbuf_t data;
        int rc = 0;
        if (fd < 0) return -1;
        memset(&data, 0, sizeof(data));
        if (lb_read_all_fd(fd, &data) != 0) rc = -1;
        lb_close(fd);
        if (rc == 0) {
            if (tar_header(b, clean, (long long)data.n, st.mtime, '0', st.mode ? (long long)st.mode : 0644) != 0)
                rc = -1;
            else if (lb_mbuf_put(b, data.p, data.n) != 0 || tar_pad(b) != 0)
                rc = -1;
        }
        free(data.p);
        return rc;
    }
}

/* Reject anything that would escape the target directory. */
static int tar_safe_name(const char *name) {
    const char *p = name;
    if (!name[0]) return 0;
    if (name[0] == '/' || name[0] == '\\') return 0;
    if (name[1] == ':' && ((name[0] >= 'a' && name[0] <= 'z') || (name[0] >= 'A' && name[0] <= 'Z')))
        return 0;
    while (*p) {
        if (p[0] == '.' && p[1] == '.' && (p[2] == 0 || p[2] == '/' || p[2] == '\\')) return 0;
        p++;
    }
    return 1;
}

static int tar_to_stdout;
static int tar_keep;

static int tar_walk(lb_mbuf_t *b, lb_ctx_t *ctx, const char *base, int create, int verbose, int list,
                    const char *target) {
    size_t off = 0;
    int rc = 0;
    if (create) {
        char fs_path[LB_PATH_MAX];
        if (base && base[0]) {
            char joined[LB_PATH_MAX];
            if (lb_path_resolve(ctx, base, joined, sizeof(joined)) != 0) return -1;
            if (lb_path_join(joined, target, fs_path, sizeof(fs_path)) != 0) return -1;
        } else if (lb_path_resolve(ctx, target, fs_path, sizeof(fs_path)) != 0) {
            return -1;
        }
        if (tar_add(b, ctx, fs_path, target, 0) != 0) return -1;
        return 0;
    }
    while (off + TAR_BLOCK <= b->n) {
        const unsigned char *h = b->p + off;
        char name[LB_PATH_MAX];
        long long size;
        char type;
        if (h[0] == 0) break;
        snprintf(name, sizeof(name), "%s", (const char *)h);
        size = tar_parse_octal((const char *)h + 124, 12);
        type = (char)h[156];
        off += TAR_BLOCK;
        if (!list && !tar_to_stdout) tar_strip_name(name, tar_strip);
        if (name[0] == 0) {
            if (size > 0) {
                off += (size_t)size;
                if (off % TAR_BLOCK) off += TAR_BLOCK - (off % TAR_BLOCK);
            }
            continue;
        }
        if (verbose) {
            char line[LB_PATH_MAX + 128];
            char mode[12];
            int i;
            for (i = 0; i < 9; i++) {
                static const char bits[9] = {'r', 'w', 'x', 'r', 'w', 'x', 'r', 'w', 'x'};
                long long m = tar_parse_octal((const char *)h + 100, 8);
                mode[i] = (m & (1LL << (8 - i))) ? bits[i] : '-';
            }
            mode[9] = 0;
            snprintf(line, sizeof(line), "%c%s %8lld %s\n", type == '5' ? 'd' : '-', mode, size, name);
            lb_puts_fd(ctx->fd_out, line);
        } else if (list) {
            lb_puts_fd(ctx->fd_out, name);
            lb_puts_fd(ctx->fd_out, "\n");
        }
        if (!tar_safe_name(name)) {
            char line[LB_PATH_MAX + 64];
            snprintf(line, sizeof(line), "tar: skipping unsafe name '%s'\n", name);
            lb_puts_fd(ctx->fd_err, line);
            rc = 1;
        } else if (type == '5') {
            char joined[LB_PATH_MAX];
            size_t nl = strlen(name);
            if (base && base[0]) {
                char root[LB_PATH_MAX];
                if (lb_path_resolve(ctx, base, root, sizeof(root)) == 0 &&
                    lb_path_join(root, name, joined, sizeof(joined)) != 0)
                    joined[0] = 0;
            } else if (lb_path_resolve(ctx, name, joined, sizeof(joined)) != 0) {
                joined[0] = 0;
            }
            if (joined[0]) {
                while (nl > 1 && joined[strlen(joined) - 1] == '/') joined[strlen(joined) - 1] = 0;
                mkdir_parents(joined);
                lb_mkdir(joined);
                if (tar_preserve) lb_chmod(joined, (unsigned)tar_parse_octal((const char *)h + 100, 8));
            }
        } else if (type == '2') {
            char joined[LB_PATH_MAX];
            char target[101];
            memcpy(target, h + 157, 100);
            target[100] = 0;
            if (base && base[0]) {
                char root[LB_PATH_MAX];
                if (lb_path_resolve(ctx, base, root, sizeof(root)) == 0 &&
                    lb_path_join(root, name, joined, sizeof(joined)) != 0)
                    joined[0] = 0;
            } else if (lb_path_resolve(ctx, name, joined, sizeof(joined)) != 0) {
                joined[0] = 0;
            }
            if (joined[0] && !list) {
                mkdir_parents(joined);
                lb_unlink(joined);
                if (lb_symlink(target, joined) != 0) rc = 1;
            }
        } else if (type == '0' || type == 0) {
            char joined[LB_PATH_MAX];
            if (base && base[0]) {
                char root[LB_PATH_MAX];
                if (lb_path_resolve(ctx, base, root, sizeof(root)) == 0 &&
                    lb_path_join(root, name, joined, sizeof(joined)) != 0)
                    joined[0] = 0;
            } else if (lb_path_resolve(ctx, name, joined, sizeof(joined)) != 0) {
                joined[0] = 0;
            }
            if (tar_to_stdout && !list) {
                if (size > 0 && off + (size_t)size <= b->n)
                    lb_write_all_fd(ctx->fd_out, b->p + off, (size_t)size);
            } else if (joined[0]) {
                int fd;
                lb_stat_t exists;
                if (tar_keep && lb_stat(joined, &exists) == 0) {
                    if (size > 0) {
                        off += (size_t)size;
                        if (off % TAR_BLOCK) off += TAR_BLOCK - (off % TAR_BLOCK);
                    }
                    continue;
                }
                mkdir_parents(joined);
                fd = lb_open(joined, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0644);
                if (fd < 0) {
                    char line[LB_PATH_MAX + 64];
                    snprintf(line, sizeof(line), "tar: %s: %s\n", name, lb_last_error());
                    lb_puts_fd(ctx->fd_err, line);
                    rc = 1;
                } else {
                    if (size > 0 && off + (size_t)size <= b->n) {
                        if (lb_write_all_fd(fd, b->p + off, (size_t)size) != 0) rc = 1;
                    }
                    lb_close(fd);
                    if (tar_preserve) lb_chmod(joined, (unsigned)tar_parse_octal((const char *)h + 100, 8));
                }
            }
        } else if (verbose) {
            lb_puts_fd(ctx->fd_err, "tar: unsupported entry type, skipped\n");
        }
        if (size > 0) {
            off += (size_t)size;
            if (off % TAR_BLOCK) off += TAR_BLOCK - (off % TAR_BLOCK);
        }
    }
    return rc;
}

/* tar [-c|-x|-t] [-z] [-v] [-f ARCHIVE] [-C DIR] [NAME...] */
static int tar_load_names(lb_ctx_t *ctx, const char *listfile, const char **names, char **owned, int *nnames,
                          int maxn) {
    char path[LB_PATH_MAX];
    char line[LB_PATH_MAX];
    size_t i = 0;
    int fd;
    if (lb_path_resolve(ctx, listfile, path, sizeof(path)) != 0) return -1;
    fd = lb_open(path, LB_O_RDONLY, 0);
    if (fd < 0) return -1;
    for (;;) {
        char c;
        int r = lb_read(fd, &c, 1);
        if (r < 0) {
            lb_close(fd);
            return -1;
        }
        if (r == 0 || c == '\n') {
            if (i > 0) {
                char *dup;
                line[i] = 0;
                if (*nnames >= maxn) {
                    lb_close(fd);
                    return -1;
                }
                dup = malloc(i + 1);
                if (!dup) {
                    lb_close(fd);
                    return -1;
                }
                memcpy(dup, line, i + 1);
                owned[*nnames] = dup;
                names[(*nnames)++] = dup;
                i = 0;
            }
            if (r == 0) break;
            continue;
        }
        if (c == '\r') continue;
        if (i + 1 < sizeof(line)) line[i++] = c;
    }
    lb_close(fd);
    return 0;
}

int lb_applet_tar(lb_ctx_t *ctx, int argc, char **argv) {
    int create = 0, extract = 0, list = 0, gz = 0, bz = 0, xz = 0, verbose = 0;
    tar_follow = 0;
    tar_preserve = 0;
    tar_to_stdout = 0;
    tar_keep = 0;
    tar_nexclude = 0;
    tar_strip = 0;
    const char *archive = NULL;
    const char *base = NULL;
    int i, rc = 0, nnames = 0;
    const char *names[256];
    char *owned[256];
    lb_mbuf_t in, out;
    memset(owned, 0, sizeof(owned));

    /* Traditional tar: first arg may be option letters without a leading '-' (czf). */
    if (argc > 1 && argv[1][0] != '-') {
        int only_opts = 1;
        const char *o;
        for (o = argv[1]; *o; o++) {
            if (!strchr("cxtzjJhvpOkfCT", *o)) {
                only_opts = 0;
                break;
            }
        }
        if (only_opts && argv[1][0] && strlen(argv[1]) < 62) {
            char *dashed = malloc(strlen(argv[1]) + 2);
            if (dashed) {
                dashed[0] = '-';
                memcpy(dashed + 1, argv[1], strlen(argv[1]) + 1);
                argv[1] = dashed;
            }
        }
    }
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] == '-' && a[1] == '-') {
            if (strcmp(a, "--version") == 0) {
                /* Avoid mise probes for bsdtar / busybox / GNU >= 1.31. */
                lb_puts_fd(ctx->fd_out, "tar (lazybox) 1.22\n");
                return 0;
            } else if (strcmp(a, "--help") == 0) {
                lb_puts_fd(ctx->fd_out,
                           "Usage: tar [-ctx] [-v] [-z] [-f ARCHIVE] [-C DIR] [--exclude PATTERN]\n"
                           "           [--strip-components N] [--no-same-owner] [FILE...]\n");
                return 0;
            } else if (strcmp(a, "--no-same-owner") == 0 || strcmp(a, "--no-same-permissions") == 0) {
                /* Ownership/mode restore is already a no-op; accept for installers. */
            } else if (strncmp(a, "--file=", 7) == 0) {
                archive = a + 7;
            } else if (strcmp(a, "--file") == 0 && i + 1 < argc) {
                archive = argv[++i];
            } else if (strncmp(a, "--directory=", 12) == 0) {
                base = a + 12;
            } else if (strcmp(a, "--directory") == 0 && i + 1 < argc) {
                base = argv[++i];
            } else if (strcmp(a, "--gzip") == 0) {
                gz = 1;
            } else if (strcmp(a, "--create") == 0) {
                create = 1;
            } else if (strcmp(a, "--extract") == 0 || strcmp(a, "--get") == 0) {
                extract = 1;
            } else if (strcmp(a, "--list") == 0) {
                list = 1;
            } else if (strcmp(a, "--verbose") == 0) {
                verbose = 1;
            } else if (strncmp(a, "--exclude=", 10) == 0) {
                if (tar_nexclude < (int)(sizeof(tar_excludes) / sizeof(tar_excludes[0])))
                    tar_excludes[tar_nexclude++] = a + 10;
            } else if (strcmp(a, "--exclude") == 0 && i + 1 < argc) {
                if (tar_nexclude < (int)(sizeof(tar_excludes) / sizeof(tar_excludes[0])))
                    tar_excludes[tar_nexclude++] = argv[++i];
            } else if (strncmp(a, "--strip-components=", 19) == 0) {
                tar_strip = atoi(a + 19);
            } else if (strcmp(a, "--strip-components") == 0 && i + 1 < argc) {
                tar_strip = atoi(argv[++i]);
            } else {
                lb_puts_fd(ctx->fd_err, "tar: unknown option -- see busybox tar\n");
                return 1;
            }
            continue;
        }
        if (a[0] == '-' && a[1]) {
            const char *o;
            for (o = a + 1; *o; o++) {
                if (*o == 'c') create = 1;
                else if (*o == 'x') extract = 1;
                else if (*o == 't') list = 1;
                else if (*o == 'z') gz = 1;
                else if (*o == 'j') bz = 1;
                else if (*o == 'J') xz = 1;
                else if (*o == 'h') tar_follow = 1;
                else if (*o == 'p') tar_preserve = 1;
                else if (*o == 'v') verbose = 1;
                else if (*o == 'O') tar_to_stdout = 1;
                else if (*o == 'k') tar_keep = 1;
                else if (*o == 'f') {
                    if (o[1]) {
                        archive = o + 1;
                        o += strlen(o) - 1;
                    } else if (i + 1 < argc) {
                        archive = argv[++i];
                    }
                } else if (*o == 'C') {
                    if (o[1]) {
                        base = o + 1;
                        o += strlen(o) - 1;
                    } else if (i + 1 < argc) {
                        base = argv[++i];
                    }
                } else if (*o == 'T') {
                    const char *listfile = NULL;
                    if (o[1]) {
                        listfile = o + 1;
                        o += strlen(o) - 1;
                    } else if (i + 1 < argc) {
                        listfile = argv[++i];
                    }
                    if (!listfile || tar_load_names(ctx, listfile, names, owned, &nnames,
                                                    (int)(sizeof(names) / sizeof(names[0]))) != 0) {
                        lb_puts_fd(ctx->fd_err, "tar: cannot read -T list\n");
                        for (i = 0; i < nnames; i++) free(owned[i]);
                        return 1;
                    }
                } else {
                    lb_puts_fd(ctx->fd_err, "tar: unknown option\n");
                    return 1;
                }
            }
            continue;
        }
        if (nnames < (int)(sizeof(names) / sizeof(names[0]))) names[nnames++] = a;
    }
    if (create + extract + list != 1) {
        lb_puts_fd(ctx->fd_err, "tar: pick exactly one of -c, -x, -t\n");
        return 1;
    }
    memset(&in, 0, sizeof(in));
    memset(&out, 0, sizeof(out));
    if (create) {
        lb_mbuf_t raw;
        if (nnames == 0) {
            lb_puts_fd(ctx->fd_err, "tar: -c needs a NAME\n");
            return 1;
        }
        memset(&raw, 0, sizeof(raw));
        for (i = 0; i < nnames; i++)
            if (tar_walk(&raw, ctx, base, 1, verbose, 0, names[i]) != 0) {
                char line[LB_PATH_MAX + 64];
                snprintf(line, sizeof(line), "tar: %s: cannot add\n", names[i]);
                lb_puts_fd(ctx->fd_err, line);
                rc = 1;
            }
        {
            /* two zero blocks end an archive (GNU warns when only one is there) */
            static const char endblk[1024] = {0};
            if (lb_mbuf_put(&raw, endblk, sizeof(endblk)) != 0) rc = 1;
        }
        if (tar_pad(&raw) != 0) rc = 1;
        if (gz) {
            if (lb_gz_compress(raw.p, raw.n, &out, 6) != 0) rc = 1;
        } else if (bz) {
            unsigned char *enc = NULL;
            size_t encn = 0;
            if (lb_bz2_encode(raw.p, raw.n, &enc, &encn) != 0) rc = 1;
            else if (lb_mbuf_put(&out, enc, encn) != 0) rc = 1;
            free(enc);
        } else if (xz) {
            unsigned char *enc = NULL;
            size_t encn = 0;
            if (lb_xz_encode(raw.p, raw.n, &enc, &encn) != 0) rc = 1;
            else if (lb_mbuf_put(&out, enc, encn) != 0) rc = 1;
            free(enc);
        } else if (lb_mbuf_put(&out, raw.p, raw.n) != 0) {
            rc = 1;
        }
        free(raw.p);
        if (archive) {
            char path[LB_PATH_MAX];
            int fd;
            if (lb_path_resolve(ctx, archive, path, sizeof(path)) != 0) {
                free(out.p);
                return 1;
            }
            fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0644);
            if (fd < 0) {
                char line[LB_PATH_MAX + 64];
                snprintf(line, sizeof(line), "tar: %s: %s\n", archive, lb_last_error());
                lb_puts_fd(ctx->fd_err, line);
                free(out.p);
                return 1;
            }
            if (lb_write_all_fd(fd, out.p, out.n) != 0) rc = 1;
            lb_close(fd);
        } else if (lb_write_all_fd(ctx->fd_out, out.p, out.n) != 0) {
            rc = 1;
        }
        free(out.p);
        for (i = 0; i < nnames; i++) free(owned[i]);
        return rc;
    }
    /* read the archive */
    if (archive) {
        char path[LB_PATH_MAX];
        int fd;
        if (lb_path_resolve(ctx, archive, path, sizeof(path)) != 0) {
            for (i = 0; i < nnames; i++) free(owned[i]);
            return 1;
        }
        fd = lb_open(path, LB_O_RDONLY, 0);
        if (fd < 0) {
            char line[LB_PATH_MAX + 64];
            snprintf(line, sizeof(line), "tar: %s: %s\n", archive, lb_last_error());
            lb_puts_fd(ctx->fd_err, line);
            for (i = 0; i < nnames; i++) free(owned[i]);
            return 1;
        }
        if (lb_read_all_fd(fd, &in) != 0) rc = 1;
        lb_close(fd);
    } else if (lb_read_all_fd(ctx->fd_in, &in) != 0) {
        rc = 1;
    }
    if (rc != 0) {
        free(in.p);
        for (i = 0; i < nnames; i++) free(owned[i]);
        return 1;
    }
    if (bz || (in.n > 3 && in.p[0] == 'B' && in.p[1] == 'Z' && in.p[2] == 'h')) {
        unsigned char *plain = NULL;
        size_t plainn = 0;
        if (lb_bz2_decode(in.p, in.n, &plain, &plainn) != 0) {
            lb_puts_fd(ctx->fd_err, "tar: not a bzip2 stream\n");
            free(in.p);
            return 1;
        }
        free(in.p);
        in.p = plain;
        in.n = plainn;
        in.cap = plainn;
    } else if (xz || (in.n > 6 && in.p[0] == 0xfd && in.p[1] == '7' && in.p[2] == 'z')) {
        unsigned char *plain = NULL;
        size_t plainn = 0;
        if (lb_xz_decode(in.p, in.n, &plain, &plainn) != 0) {
            lb_puts_fd(ctx->fd_err, "tar: not an xz stream\n");
            free(in.p);
            return 1;
        }
        free(in.p);
        in.p = plain;
        in.n = plainn;
        in.cap = plainn;
    } else if (gz || (in.n > 2 && in.p[0] == 0x1f && in.p[1] == 0x8b)) {
        lb_mbuf_t plain;
        memset(&plain, 0, sizeof(plain));
        if (lb_gz_decompress(in.p, in.n, &plain) != 0) {
            lb_puts_fd(ctx->fd_err, "tar: not a gzip stream\n");
            free(in.p);
            return 1;
        }
        free(in.p);
        in = plain;
    }
    if (nnames == 0) {
        names[nnames++] = NULL;
    }
    for (i = 0; i < nnames; i++) {
        if (tar_walk(&in, ctx, base, 0, verbose, list, names[i] ? names[i] : "") != 0) rc = 1;
    }
    free(in.p);
    for (i = 0; i < nnames; i++) free(owned[i]);
    return rc;
}
