#ifndef LB_FSUTIL_H
#define LB_FSUTIL_H

#include "internal.h"

/* Shared by cp, mv and rm (src/common/fsutil.c). cp sets the lb_fs_cp_* flags
 * before calling lb_fs_copy_path(); mv relies on their current values. */
extern int lb_fs_cp_preserve, lb_fs_cp_noclobber, lb_fs_cp_verbose, lb_fs_cp_follow, lb_fs_cp_links;

const char *lb_fs_base_name(const char *path);
int lb_fs_copy_path(const char *src, const char *dst, int recursive);
int lb_fs_dest_for(const char *src, const char *dest, int dest_dir, char *out, size_t cap);
int lb_fs_remove_path_dir(const char *path, int recursive, int force, int dirs);

#endif
