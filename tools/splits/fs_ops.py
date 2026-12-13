SRC = "src/applets/fs_ops.c"
A = "src/applets/"
HEADER = '#include "internal.h"\n#include "fsutil.h"\n\n#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n'
HEADER_RE = HEADER.replace('#include <stdio.h>', '#include "regex.h"\n\n#include <stdio.h>')

RENAME = {
    "base_name": "lb_fs_base_name", "copy_path": "lb_fs_copy_path",
    "dest_for": "lb_fs_dest_for", "remove_path_dir": "lb_fs_remove_path_dir",
    "cp_preserve": "lb_fs_cp_preserve", "cp_noclobber": "lb_fs_cp_noclobber",
    "cp_verbose": "lb_fs_cp_verbose", "cp_follow": "lb_fs_cp_follow",
    "cp_links": "lb_fs_cp_links",
}

def one(name, names, header=None):
    d = {"path": A + name + ".c", "names": names}
    if header:
        d["header"] = header
    return d

SHARED = ["base_name", "copy_file", "cp_preserve", "copy_path", "dest_for", "remove_path_dir"]
OUTPUTS = [
    one("ls", ["fmt_mode", "fmt_time", "ls_opt_t", "ls_ent_t", "ls_sort", "fmt_human",
               "cmp_ls", "ls_time", "ls_shown", "print_one_follow", "print_one_opt",
               "list_dir", "lb_applet_ls"]),
    one("mkdir", ["mkdir_one", "lb_applet_mkdir"]),
    one("touch", ["touch_parse_t", "lb_applet_touch"]),
    one("cp", ["lb_applet_cp"]),
    one("mv", ["copy_then_remove", "lb_applet_mv"]),
    one("rm", ["lb_applet_rm"]),
    one("find", ["name_match", "name_match_ci", "FP_RP", "find_tok_t", "find_opt_t",
                 "find_empty", "find_cmp_num", "find_parse_num", "find_or", "find_pred",
                 "find_primary", "find_and", "find_walk", "find_push", "lb_applet_find"],
        HEADER_RE),
    {
        "path": "src/common/fsutil.c",
        "header": '#include "internal.h"\n#include "fsutil.h"\n\n#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n',
        "names": SHARED,
        "export": ["base_name", "cp_preserve", "copy_path", "dest_for", "remove_path_dir"],
    },
]
