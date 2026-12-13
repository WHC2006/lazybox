SRC = "src/applets/pack_ops.c"
A = "src/applets/"
HEADER = '#include "internal.h"\n#include "cmdutil.h"\n#include "fsutil.h"\n#include "packio.h"\n\n#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n#include <stdint.h>\n'
REM_HEADER = HEADER
RENAME = {
    "fail_cmd": "lb_fail_cmd", "base_name": "lb_fs_base_name",
    "slurp_fd": "lb_pack_slurp_fd", "slurp_path": "lb_pack_slurp_path",
    "write_path": "lb_pack_write_path", "pack_safe_name": "lb_pack_safe_name",
    "mkdir_parents": "lb_pack_mkdir_parents",
    "put_u32le": "lb_put_u32le", "put_u16le": "lb_put_u16le",
    "get_u32le": "lb_get_u32le", "get_u16le": "lb_get_u16le", "ar_name": "lb_ar_name", "ar_size": "lb_ar_size", "get_u32be": "lb_get_u32be",
}
DROP = ["fail_cmd", "base_name"]  # now lb_fail_cmd (cmdutil) / lb_fs_base_name (fsutil)

def one(name, names):
    return {"path": A + name + ".c", "names": names}

PK = ["slurp_fd", "slurp_path", "write_path", "has_dotdot", "pack_safe_name",
      "mkdir_parents", "put_u32le", "put_u16le", "get_u32le", "get_u16le", "get_u32be", "ar_name", "ar_size"]
OUTPUTS = [
    one("zip", ["zip_crc32", "lb_applet_zip"]),
    one("unzip", ["lb_applet_unzip"]),
    one("tree", ["tree_all", "tree_level", "tree_walk", "lb_applet_tree"]),
    one("patch", ["plines_t", "pl_push", "pl_free", "split_keep", "strip_path", "lb_applet_patch"]),
    one("ar", ["lb_applet_ar"]),
    one("fallocate", ["lb_applet_fallocate"]),
    one("shred", ["lb_applet_shred"]),
    {
        "path": "src/common/packio.c",
        "header": '#include "internal.h"\n#include "packio.h"\n\n#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n#include <stdint.h>\n',
        "names": PK,
        "export": [n for n in PK if n != "has_dotdot"],
    },
]
