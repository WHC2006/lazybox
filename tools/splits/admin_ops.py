SRC = "src/applets/admin_ops.c"
A = "src/applets/"
HEADER = '#include "internal.h"\n#include "cmdutil.h"\n\n#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n#include <stdint.h>\n'
REM_HEADER = HEADER
RENAME = {"fail_cmd": "lb_fail_cmd"}

def one(name, names):
    return {"path": A + name + ".c", "names": names}

OUTPUTS = [
    one("wget", ["lb_applet_wget"]),
    one("curl", ["curl_join_url", "lb_applet_curl"]),
    one("nc", ["lb_applet_nc"]),
    one("du", ["du_walk", "du_mib", "du_print", "du_files", "lb_applet_du"]),
    one("blkid", ["fs_type", "blkid_one", "lb_applet_blkid"]),
    one("cpio", ["hex8", "read_exact", "pad4", "hex_field", "cpio_write_one", "cpio_trailer",
                 "read_line_fd", "ensure_parent", "cpio_read", "lb_applet_cpio"]),
]
