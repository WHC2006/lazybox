#include "internal.h"
#include "fsutil.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *lb_fs_base_name(const char *path) {
    const char *s = path;
    const char *p;
    for (p = path; *p; p++) {
        if (*p == '/' || *p == '\\') s = p + 1;
    }
    return s;
}

static int copy_file(const char *src, const char *dst) {
    int in, out;
    char buf[32768];
    in = lb_open(src, LB_O_RDONLY, 0);
    if (in < 0) return -1;
    out = lb_open(dst, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0666);
    if (out < 0) {
        lb_close(in);
        return -1;
    }
    for (;;) {
        int r = lb_read(in, buf, sizeof(buf));
        if (r < 0) {
            lb_close(in);
            lb_close(out);
            return -1;
        }
        if (r == 0) break;
        if (lb_write_all(out, buf, (size_t)r) != 0) {
            lb_close(in);
            lb_close(out);
            return -1;
        }
    }
    lb_close(in);
    lb_close(out);
    return 0;
}

int lb_fs_cp_preserve, lb_fs_cp_noclobber, lb_fs_cp_verbose, lb_fs_cp_follow, lb_fs_cp_links;

int lb_fs_copy_path(const char *src, const char *dst, int recursive) {
    lb_stat_t st;
    if ((lb_fs_cp_follow ? lb_stat(src, &st) : lb_lstat(src, &st)) != 0) return -1;
    if (lb_fs_cp_noclobber) {
        lb_stat_t ds;
        if (lb_lstat(dst, &ds) == 0) return 0;
    }
    if (lb_fs_cp_links && st.is_lnk) {
        char target[LB_PATH_MAX];
        if (lb_readlink(src, target, sizeof(target)) != 0) return -1;
        lb_unlink(dst);
        if (lb_symlink(target, dst) != 0) return -1;
        if (lb_fs_cp_verbose) {
            /* printed by caller with names */
        }
        return 0;
    }
    if (st.is_dir) {
        lb_dir_t *dir;
        lb_dirent_t ent;
        if (!recursive) return -1;
        if (lb_mkdir(dst) != 0) {
            lb_stat_t ds;
            if (lb_stat(dst, &ds) != 0 || !ds.is_dir) return -1;
        }
        dir = lb_opendir(src);
        if (!dir) return -1;
        while (lb_readdir(dir, &ent) == 1) {
            char s2[LB_PATH_MAX], d2[LB_PATH_MAX];
            if (lb_path_join(src, ent.name, s2, sizeof(s2)) != 0 ||
                lb_path_join(dst, ent.name, d2, sizeof(d2)) != 0 ||
                lb_fs_copy_path(s2, d2, 1) != 0) {
                lb_closedir(dir);
                return -1;
            }
        }
        lb_closedir(dir);
        if (lb_fs_cp_preserve) {
            long long atime = 0, mtime = 0;
            lb_chmod(dst, st.mode);
            if (lb_file_times(src, &atime, &mtime, NULL) == 0) lb_utime(dst, atime, mtime);
        }
        return 0;
    }
    if (copy_file(src, dst) != 0) return -1;
    if (lb_fs_cp_preserve) {
        long long atime = 0, mtime = 0;
        lb_chmod(dst, st.mode);
        if (lb_file_times(src, &atime, &mtime, NULL) == 0) lb_utime(dst, atime, mtime);
    }
    return 0;
}

int lb_fs_dest_for(const char *src, const char *dest, int dest_is_dir, char *out, size_t n) {
    if (dest_is_dir) return lb_path_join(dest, lb_fs_base_name(src), out, n);
    if (strlen(dest) + 1 > n) return -1;
    memcpy(out, dest, strlen(dest) + 1);
    return 0;
}

int lb_fs_remove_path_dir(const char *path, int recursive, int force, int dirs) {
    lb_stat_t st;
    if (lb_lstat(path, &st) != 0) return force ? 0 : -1;
    if (st.is_dir && !st.is_lnk) {
        lb_dir_t *dir;
        lb_dirent_t ent;
        if (!recursive) return dirs ? lb_rmdir(path) : -1;
        dir = lb_opendir(path);
        if (!dir) return force ? 0 : -1;
        while (lb_readdir(dir, &ent) == 1) {
            char child[LB_PATH_MAX];
            if (lb_path_join(path, ent.name, child, sizeof(child)) != 0 ||
                lb_fs_remove_path_dir(child, 1, force, dirs) != 0) {
                lb_closedir(dir);
                return -1;
            }
        }
        lb_closedir(dir);
        return lb_rmdir(path);
    }
    return lb_unlink(path);
}
