SRC = "src/applets/text_ops.c"
A = "src/applets/"
HEADER = '#include "internal.h"\n#include "textio.h"\n\n#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n'
HEADER_RE = HEADER.replace('#include <stdio.h>', '#include "regex.h"\n\n#include <stdio.h>')

RENAME = {
    "buf_t": "lb_buf_t", "buf_add": "lb_buf_add",
    "line_fn": "lb_line_fn", "read_lines": "lb_read_lines",
    "foreach_input": "lb_foreach_input",
    "lines_t": "lb_lines_t", "lines_add": "lb_lines_add",
    "collect_line": "lb_collect_line", "load_lines": "lb_load_lines",
    "shorthand_n": "lb_ht_shorthand_n", "head_bytes": "lb_ht_bytes",
    "head_quiet": "lb_ht_quiet", "head_verbose": "lb_ht_verbose",
    "tail_follow": "lb_ht_follow", "head_header": "lb_ht_header",
    "parse_n": "lb_ht_parse_n", "copy_bytes": "lb_ht_copy_bytes",
}

def one(name, names, header=None):
    d = {"path": A + name + ".c", "names": names}
    if header:
        d["header"] = header
    return d

OUTPUTS = [
    one("echo", ["lb_applet_echo"]),
    one("cat", ["copy_fd", "cat_number", "cat_prev_blank", "cat_emit", "cat_copy", "lb_applet_cat"]),
    one("grep", ["grep_opt_t", "grep_hit", "grep_context_stream", "grep_word_char",
                 "grep_bounds", "grep_find", "grep_stream", "grep_one_file", "grep_tree",
                 "lb_applet_grep"], HEADER_RE),
    one("head", ["head_state_t", "head_line", "lb_applet_head"]),
    one("tail", ["tail_state_t", "tail_collect", "tail_run", "lb_applet_tail"]),
    one("wc", ["wc_state_t", "wc_count_fd", "lb_applet_wc"]),
    one("sed", ["sed_state_t", "sed_replace", "sed_line", "sed_extended", "sed_parse_addr",
                "parse_sed", "sed_prog_t", "sed_addr_hit", "sed_selected", "sed_apply",
                "sed_prog_line", "sed_flush", "sed_add", "sed_read_file", "lb_applet_sed"],
        HEADER_RE),
    one("xargs", ["lb_applet_xargs"]),
    one("sort", ["sort_reverse", "sort_numeric", "sort_key", "sort_sep", "sort_fold",
                 "sort_month_value", "sort_cmp_text", "sort_field", "cmp_line",
                 "lb_applet_sort"]),
    one("uniq", ["lb_applet_uniq"]),
    one("cut", ["field_wanted", "cut_state_t", "cut_line", "lb_applet_cut"]),
    one("tr", ["expand_set", "lb_applet_tr"]),
    one("printf", ["put_escaped", "lb_applet_printf"]),
    one("seq", ["lb_applet_seq"]),
    one("tee", ["lb_applet_tee"]),
    {
        "path": "src/common/textio.c",
        "header": '#include "internal.h"\n#include "textio.h"\n\n#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n',
        "names": ["buf_add", "read_lines", "foreach_input", "lines_add", "collect_line",
                  "load_lines", "shorthand_n", "head_bytes", "head_quiet", "head_header",
                  "parse_n", "copy_bytes"],
        "export": ["buf_add", "read_lines", "foreach_input", "lines_add", "collect_line",
                   "load_lines", "shorthand_n", "head_bytes", "head_quiet", "head_header",
                   "parse_n", "copy_bytes"],
    },
    {
        "path": "src/common/textio.h",
        "header": '#ifndef LB_TEXTIO_H\n#define LB_TEXTIO_H\n\n#include "internal.h"\n\n#include <stddef.h>\n',
        "names": ["buf_t", "line_fn", "lines_t"],
        "footer": '''
int lb_buf_add(lb_buf_t *b, const char *s, size_t n);
int lb_read_lines(int fd, lb_line_fn fn, lb_ctx_t *ctx, void *ud);
int lb_foreach_input(lb_ctx_t *ctx, int argc, char **argv, int optind, lb_line_fn fn, void *ud,
                     int (*whole)(lb_ctx_t *, int, void *));
int lb_lines_add(lb_lines_t *ls, const char *line);
int lb_collect_line(lb_ctx_t *ctx, const char *line, int lineno, void *ud);
int lb_load_lines(lb_ctx_t *ctx, int argc, char **argv, int optind, lb_lines_t *ls);

/* head/tail shared option state and helpers. */
extern int lb_ht_bytes;
extern int lb_ht_quiet, lb_ht_verbose, lb_ht_follow;
int lb_ht_shorthand_n(const char *a);
void lb_ht_header(lb_ctx_t *ctx, const char *name, int files, int index);
int lb_ht_parse_n(lb_getopt_t *g, int argc, char **argv, const char *opts, int *n, int *optind_out);
int lb_ht_copy_bytes(lb_ctx_t *ctx, int argc, char **argv, int optind, int nbytes, int tail);

#endif
''',
    },
]
