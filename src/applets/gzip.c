#include "internal.h"
#include "compress.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static int gzip_add_file(char ***files, int *nf, int *cap, const char *name) {
    char *copy;
    if (*nf == *cap) {
        int nc = *cap ? *cap * 2 : 16;
        char **nv = realloc(*files, (size_t)nc * sizeof(char *));
        if (!nv) return -1;
        *files = nv;
        *cap = nc;
    }
    copy = malloc(strlen(name) + 1);
    if (!copy) return -1;
    strcpy(copy, name);
    (*files)[(*nf)++] = copy;
    return 0;
}

static int gzip_walk(lb_ctx_t *ctx, const char *shown, char ***files, int *nf, int *cap, int decompress) {
    char path[LB_PATH_MAX];
    lb_stat_t st;
    lb_dir_t *dir;
    lb_dirent_t ent;
    if (lb_path_resolve(ctx, shown, path, sizeof(path)) != 0) return -1;
    if (lb_stat(path, &st) != 0) return gzip_add_file(files, nf, cap, shown);
    if (!st.is_dir) return gzip_add_file(files, nf, cap, shown);
    dir = lb_opendir(path);
    if (!dir) return -1;
    while (lb_readdir(dir, &ent) == 1) {
        char child[LB_PATH_MAX];
        if (strcmp(ent.name, ".") == 0 || strcmp(ent.name, "..") == 0) continue;
        snprintf(child, sizeof(child), "%s/%s", shown, ent.name);
        if (gzip_walk(ctx, child, files, nf, cap, decompress) != 0) {
            lb_closedir(dir);
            return -1;
        }
    }
    lb_closedir(dir);
    (void)decompress;
    return 0;
}

int lb_applet_gzip(lb_ctx_t *ctx, int argc, char **argv) {
    int decompress, to_stdout, keep, force, recursive, listing, testing;
    int level = 6, i, rc = 0, nf = 0, cap = 0;
    char **files = NULL;
    const char *self = argc > 0 ? argv[0] : "gzip";
    decompress = strcmp(self, "gunzip") == 0 || strcmp(self, "zcat") == 0;
    to_stdout = strcmp(self, "zcat") == 0;
    keep = 0;
    force = 0;
    recursive = 0;
    listing = 0;
    testing = 0;
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) continue;
        if (strcmp(a, "--") == 0) {
            i++;
            break;
        }
        if (strcmp(a, "--decompress") == 0 || strcmp(a, "--uncompress") == 0) decompress = 1;
        else if (strcmp(a, "--stdout") == 0 || strcmp(a, "--to-stdout") == 0) to_stdout = 1;
        else if (strcmp(a, "--keep") == 0) keep = 1;
        else if (a[1] >= '1' && a[1] <= '9' && !a[2]) level = a[1] - '0';
        else if (strcmp(a, "--list") == 0) listing = 1;
        else if (strcmp(a, "--test") == 0) testing = 1;
        else if (strcmp(a, "--force") == 0) force = 1;
        else if (strcmp(a, "--recursive") == 0) recursive = 1;
        else {
            const char *o;
            for (o = a + 1; *o; o++) {
                if (*o >= '1' && *o <= '9') level = *o - '0';
                else if (*o == 'd') decompress = 1;
                else if (*o == 'c') to_stdout = 1;
                else if (*o == 'k') keep = 1;
                else if (*o == 'f') force = 1;
                else if (*o == 'v') continue;
                else if (*o == 'l') listing = 1;
                else if (*o == 't') testing = 1;
                else if (*o == 'r') recursive = 1;
                else {
                    lb_puts_fd(ctx->fd_err, "gzip: usage: gzip [-dc] [FILE...]\n");
                    return 1;
                }
            }
        }
    }
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1]) continue;
        if (recursive) gzip_walk(ctx, argv[i], &files, &nf, &cap, decompress);
        else gzip_add_file(&files, &nf, &cap, argv[i]);
    }
    if (nf == 0) {
        lb_mbuf_t in, out;
        memset(&in, 0, sizeof(in));
        memset(&out, 0, sizeof(out));
        if (lb_read_all_fd(ctx->fd_in, &in) != 0) {
            free(in.p);
            return 1;
        }
        if (testing) decompress = 1;
        if ((decompress ? lb_gz_decompress(in.p, in.n, &out) : lb_gz_compress(in.p, in.n, &out, level)) != 0) {
            lb_puts_fd(ctx->fd_err, decompress ? "gzip: not in gzip format\n" : "gzip: cannot compress\n");
            free(in.p);
            free(out.p);
            return 1;
        }
        if (!testing && lb_write_all_fd(ctx->fd_out, out.p, out.n) != 0) rc = 1;
        free(in.p);
        free(out.p);
        free(files);
        return rc;
    }
    if (listing) {
        lb_puts_fd(ctx->fd_out, "  compressed uncompressed  ratio uncompressed_name\n");
        for (i = 0; i < nf; i++) {
            char path[LB_PATH_MAX], line[LB_PATH_MAX + 80];
            lb_mbuf_t in;
            lb_stat_t st;
            uint32_t usize = 0;
            double ratio = 0;
            memset(&in, 0, sizeof(in));
            if (lb_path_resolve(ctx, files[i], path, sizeof(path)) != 0 || lb_stat(path, &st) != 0) {
                rc = 1;
                continue;
            }
            {
                int fd = lb_open(path, LB_O_RDONLY, 0);
                if (fd < 0 || lb_read_all_fd(fd, &in) != 0) {
                    if (fd >= 0) lb_close(fd);
                    free(in.p);
                    rc = 1;
                    continue;
                }
                lb_close(fd);
            }
            if (in.n >= 4) usize = lb_get_u32le_c(in.p + in.n - 4);
            if (usize) ratio = 100.0 * (1.0 - (double)st.size / (double)usize);
            snprintf(line, sizeof(line), "%12lld %12u %5.1f%% %s\n", (long long)st.size, usize, ratio, files[i]);
            lb_puts_fd(ctx->fd_out, line);
            free(in.p);
        }
        for (i = 0; i < nf; i++) free(files[i]);
        free(files);
        return rc;
    }
    for (i = 0; i < nf; i++) {
        char path[LB_PATH_MAX], dest[LB_PATH_MAX];
        lb_mbuf_t in, out;
        int fd;
        size_t nl;
        memset(&in, 0, sizeof(in));
        memset(&out, 0, sizeof(out));
        if (lb_path_resolve(ctx, files[i], path, sizeof(path)) != 0) {
            rc = 1;
            continue;
        }
        fd = lb_open(path, LB_O_RDONLY, 0);
        if (fd < 0) {
            char line[LB_PATH_MAX + 64];
            snprintf(line, sizeof(line), "gzip: %s: %s\n", files[i], lb_last_error());
            lb_puts_fd(ctx->fd_err, line);
            rc = 1;
            continue;
        }
        if (lb_read_all_fd(fd, &in) != 0) {
            lb_close(fd);
            free(in.p);
            rc = 1;
            continue;
        }
        lb_close(fd);
        if (testing) decompress = 1;
        if ((decompress ? lb_gz_decompress(in.p, in.n, &out) : lb_gz_compress(in.p, in.n, &out, level)) != 0) {
            char line[LB_PATH_MAX + 64];
            snprintf(line, sizeof(line), "gzip: %s: %s\n", files[i],
                     decompress ? "not in gzip format" : "cannot compress");
            lb_puts_fd(ctx->fd_err, line);
            free(in.p);
            free(out.p);
            rc = 1;
            continue;
        }
        if (testing) {
            free(in.p);
            free(out.p);
            continue;
        }
        if (to_stdout) {
            if (lb_write_all_fd(ctx->fd_out, out.p, out.n) != 0) rc = 1;
        } else {
            nl = strlen(path);
            if (decompress) {
                if (nl > 3 && strcmp(path + nl - 3, ".gz") == 0) {
                    memcpy(dest, path, nl - 3);
                    dest[nl - 3] = 0;
                } else if (nl > 4 && strcmp(path + nl - 4, ".tgz") == 0) {
                    memcpy(dest, path, nl - 4);
                    dest[nl - 4] = 0;
                    strcat(dest, ".tar");
                } else {
                    lb_puts_fd(ctx->fd_err, "gzip: unknown suffix -- ignored\n");
                    free(in.p);
                    free(out.p);
                    rc = 1;
                    continue;
                }
            } else {
                if (nl + 4 >= sizeof(dest)) {
                    free(in.p);
                    free(out.p);
                    rc = 1;
                    continue;
                }
                memcpy(dest, path, nl);
                strcpy(dest + nl, ".gz");
            }
            {
                lb_stat_t dstst;
                int ofd;
                if (!force && lb_stat(dest, &dstst) == 0) {
                    char line[LB_PATH_MAX + 64];
                    snprintf(line, sizeof(line), "gzip: %s already exists\n", dest);
                    lb_puts_fd(ctx->fd_err, line);
                    free(in.p);
                    free(out.p);
                    rc = 1;
                    continue;
                }
                ofd = lb_open(dest, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0644);
                if (ofd < 0) {
                    char line[LB_PATH_MAX + 64];
                    snprintf(line, sizeof(line), "gzip: %s: %s\n", dest, lb_last_error());
                    lb_puts_fd(ctx->fd_err, line);
                    rc = 1;
                } else {
                    if (lb_write_all_fd(ofd, out.p, out.n) != 0) rc = 1;
                    lb_close(ofd);
                    if (!keep) lb_unlink(path);
                }
            }
        }
        free(in.p);
        free(out.p);
    }
    for (i = 0; i < nf; i++) free(files[i]);
    free(files);
    return rc;
}

