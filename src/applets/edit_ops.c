#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char **v;
    int n;
    int cap;
} elines_t;

static int fail_cmd(lb_ctx_t *ctx, const char *name) {
    char line[256];
    snprintf(line, sizeof(line), "%s: %s\n", name, lb_last_error());
    lb_puts_fd(ctx->fd_err, line);
    return 1;
}

static char *slurp_fd(int fd, size_t *outn) {
    size_t cap = 4096, n = 0;
    char *buf = malloc(cap);
    if (!buf) return NULL;
    for (;;) {
        int r;
        if (n + 4096 + 1 > cap) {
            size_t nc;
            char *nb;
            if (lb_size_grow(cap, n + 4096 + 1, &nc) != 0) {
                free(buf);
                return NULL;
            }
            nb = realloc(buf, nc);
            if (!nb) {
                free(buf);
                return NULL;
            }
            buf = nb;
            cap = nc;
        }
        r = lb_read(fd, buf + n, 4096);
        if (r < 0) {
            free(buf);
            return NULL;
        }
        if (r == 0) break;
        n += (size_t)r;
    }
    buf[n] = 0;
    if (outn) *outn = n;
    return buf;
}

static char *slurp_path(lb_ctx_t *ctx, const char *name, size_t *outn) {
    char path[LB_PATH_MAX];
    int fd;
    char *data;
    if (!name || strcmp(name, "-") == 0) return slurp_fd(ctx->fd_in, outn);
    if (lb_path_resolve(ctx, name, path, sizeof(path)) != 0) return NULL;
    fd = lb_open(path, LB_O_RDONLY, 0);
    if (fd < 0) return NULL;
    data = slurp_fd(fd, outn);
    lb_close(fd);
    return data;
}

static int write_path(lb_ctx_t *ctx, const char *name, const void *data, size_t n) {
    char path[LB_PATH_MAX];
    int fd, rc;
    if (!name || !name[0]) return -1;
    if (lb_path_resolve(ctx, name, path, sizeof(path)) != 0) return -1;
    fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0666);
    if (fd < 0) return -1;
    rc = lb_write_all(fd, data, n);
    lb_close(fd);
    return rc;
}

static int el_push(elines_t *ls, const char *s, size_t n) {
    char *d;
    if (ls->n == ls->cap) {
        int nc = ls->cap ? ls->cap * 2 : 16;
        char **nv = realloc(ls->v, (size_t)nc * sizeof(char *));
        if (!nv) return -1;
        ls->v = nv;
        ls->cap = nc;
    }
    d = malloc(n + 1);
    if (!d) return -1;
    memcpy(d, s, n);
    d[n] = 0;
    ls->v[ls->n++] = d;
    return 0;
}

static void el_free(elines_t *ls) {
    int i;
    for (i = 0; i < ls->n; i++) free(ls->v[i]);
    free(ls->v);
    ls->v = NULL;
    ls->n = 0;
    ls->cap = 0;
}

static int el_insert(elines_t *ls, int at, const char *s) {
    char *d;
    if (at < 0) at = 0;
    if (at > ls->n) at = ls->n;
    if (ls->n == ls->cap) {
        int nc = ls->cap ? ls->cap * 2 : 16;
        char **nv = realloc(ls->v, (size_t)nc * sizeof(char *));
        if (!nv) return -1;
        ls->v = nv;
        ls->cap = nc;
    }
    d = malloc(strlen(s) + 1);
    if (!d) return -1;
    strcpy(d, s);
    memmove(ls->v + at + 1, ls->v + at, (size_t)(ls->n - at) * sizeof(char *));
    ls->v[at] = d;
    ls->n++;
    return 0;
}

static void el_delete(elines_t *ls, int at) {
    if (at < 0 || at >= ls->n) return;
    free(ls->v[at]);
    memmove(ls->v + at, ls->v + at + 1, (size_t)(ls->n - at - 1) * sizeof(char *));
    ls->n--;
}

static int split_lines(const char *data, size_t n, elines_t *ls) {
    size_t i = 0, start = 0;
    memset(ls, 0, sizeof(*ls));
    if (!data) return 0;
    while (i < n) {
        if (data[i] == '\n') {
            size_t len = i - start;
            if (len && data[i - 1] == '\r') len--;
            if (el_push(ls, data + start, len) != 0) return -1;
            start = i + 1;
        }
        i++;
    }
    if (start < n && el_push(ls, data + start, n - start) != 0) return -1;
    return 0;
}

static char *join_lines(const elines_t *ls, size_t *outn) {
    size_t total = 0, used = 0;
    char *buf;
    int i;
    for (i = 0; i < ls->n; i++) total += strlen(ls->v[i]) + 1;
    buf = malloc(total + 1);
    if (!buf) return NULL;
    for (i = 0; i < ls->n; i++) {
        size_t len = strlen(ls->v[i]);
        memcpy(buf + used, ls->v[i], len);
        used += len;
        buf[used++] = '\n';
    }
    buf[used] = 0;
    if (outn) *outn = used;
    return buf;
}

static int write_lines(lb_ctx_t *ctx, const char *name, const elines_t *ls) {
    size_t n = 0;
    char *buf = join_lines(ls, &n);
    int rc;
    if (!buf) return -1;
    rc = write_path(ctx, name, buf, n);
    free(buf);
    return rc;
}

static int read_key(lb_ctx_t *ctx, int *ch) {
    unsigned char c;
    int r = lb_read(ctx->fd_in, &c, 1);
    if (r <= 0) return -1;
    *ch = c;
    return 0;
}

static void show_lines(lb_ctx_t *ctx, const elines_t *ls, int from, int count) {
    int i;
    for (i = 0; i < count && from + i < ls->n; i++) {
        lb_puts_fd(ctx->fd_out, ls->v[from + i]);
        lb_puts_fd(ctx->fd_out, "\n");
    }
}

static int page_text(lb_ctx_t *ctx, const char *data, size_t n, int is_less) {
    elines_t ls;
    int rows = 24, cols = 80;
    int top = 0;
    int page;
    (void)cols;
    if (split_lines(data, n, &ls) != 0) return 1;
    if (lb_term_size(ctx->fd_out, &rows, &cols) != 0 || rows < 2) rows = 24;
    page = rows - 1;
    if (page < 1) page = 1;
    lb_term_save(ctx->fd_in);
    lb_term_raw(ctx->fd_in);
    while (top < ls.n) {
        int shown = ls.n - top;
        int ch = 0;
        if (shown > page) shown = page;
        lb_puts_fd(ctx->fd_out, "\033[H\033[J");
        show_lines(ctx, &ls, top, shown);
        if (top + shown >= ls.n) {
            lb_puts_fd(ctx->fd_out, "(end)");
            if (read_key(ctx, &ch) != 0 || ch == 'q' || ch == 'Q') break;
            if (is_less && ch == 'b') {
                top -= page;
                if (top < 0) top = 0;
            }
            continue;
        }
        lb_puts_fd(ctx->fd_out, is_less ? ":" : "--More--");
        if (read_key(ctx, &ch) != 0 || ch == 'q' || ch == 'Q') break;
        if (ch == ' ') top += page;
        else if (ch == '\r' || ch == '\n') top += 1;
        else if (is_less && ch == 'b') {
            top -= page;
            if (top < 0) top = 0;
        }
    }
    lb_term_restore(ctx->fd_in);
    lb_puts_fd(ctx->fd_out, "\n");
    el_free(&ls);
    return 0;
}

static int pager(lb_ctx_t *ctx, int argc, char **argv, int is_less, const char *name) {
    int i, files = 0, rc = 0;
    int tty = lb_isatty(ctx->fd_out);
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1]) continue;
        files++;
    }
    if (!files) {
        size_t n = 0;
        char *data = slurp_fd(ctx->fd_in, &n);
        if (!data) return 1;
        if (!tty) lb_write_all(ctx->fd_out, data, n);
        else rc = page_text(ctx, data, n, is_less);
        free(data);
        return rc;
    }
    for (i = 1; i < argc; i++) {
        size_t n = 0;
        char *data;
        if (argv[i][0] == '-' && argv[i][1]) continue;
        data = slurp_path(ctx, argv[i], &n);
        if (!data) {
            fail_cmd(ctx, name);
            rc = 1;
            continue;
        }
        if (!tty) lb_write_all(ctx->fd_out, data, n);
        else if (page_text(ctx, data, n, is_less) != 0) rc = 1;
        free(data);
    }
    return rc;
}

int lb_applet_more(lb_ctx_t *ctx, int argc, char **argv) {
    return pager(ctx, argc, argv, 0, "more");
}

int lb_applet_less(lb_ctx_t *ctx, int argc, char **argv) {
    return pager(ctx, argc, argv, 1, "less");
}

static int parse_one_addr(const elines_t *ls, int cur, const char *s, int *pos, int *addr, int *have) {
    int i = *pos;
    *have = 0;
    while (s[i] == ' ') i++;
    if (s[i] == '.') {
        *addr = cur;
        *have = 1;
        i++;
    } else if (s[i] == '$') {
        *addr = ls->n;
        *have = 1;
        i++;
    } else if (s[i] >= '0' && s[i] <= '9') {
        int v = 0;
        while (s[i] >= '0' && s[i] <= '9') v = v * 10 + (s[i++] - '0');
        *addr = v;
        *have = 1;
    }
    *pos = i;
    return 0;
}

static int subst_line(char **line, const char *old, const char *rep, int global) {
    const char *src = *line;
    size_t ol = strlen(old), rl = strlen(rep);
    size_t cap, used = 0;
    char *out;
    int hits = 0;
    if (!ol) return 0;
    cap = strlen(src) + 1;
    out = malloc(cap);
    if (!out) return -1;
    while (*src) {
        if (strncmp(src, old, ol) == 0 && (global || hits == 0)) {
            while (used + rl + strlen(src) + 1 > cap) {
                char *nb;
                cap *= 2;
                nb = realloc(out, cap);
                if (!nb) {
                    free(out);
                    return -1;
                }
                out = nb;
            }
            memcpy(out + used, rep, rl);
            used += rl;
            src += ol;
            hits++;
            if (!global) {
                size_t rest = strlen(src);
                while (used + rest + 1 > cap) {
                    char *nb;
                    cap *= 2;
                    nb = realloc(out, cap);
                    if (!nb) {
                        free(out);
                        return -1;
                    }
                    out = nb;
                }
                memcpy(out + used, src, rest + 1);
                used += rest;
                src += rest;
                break;
            }
        } else {
            if (used + 2 > cap) {
                char *nb;
                cap *= 2;
                nb = realloc(out, cap);
                if (!nb) {
                    free(out);
                    return -1;
                }
                out = nb;
            }
            out[used++] = *src++;
        }
    }
    out[used] = 0;
    if (hits) {
        free(*line);
        *line = out;
    } else free(out);
    return hits;
}

static int parse_subst(const char *s, char *old, size_t on, char *rep, size_t rn, int *global) {
    char delim;
    size_t i = 0;
    *global = 0;
    if (s[0] != 's' || !s[1]) return -1;
    delim = s[1];
    s += 2;
    while (*s && *s != delim && i + 1 < on) old[i++] = *s++;
    old[i] = 0;
    if (*s != delim) return -1;
    s++;
    i = 0;
    while (*s && *s != delim && i + 1 < rn) rep[i++] = *s++;
    rep[i] = 0;
    if (*s == delim) s++;
    if (*s == 'g') *global = 1;
    return 0;
}

static int read_text_block(elines_t *src, int *li, elines_t *dst) {
    while (*li < src->n) {
        const char *line = src->v[*li];
        (*li)++;
        if (strcmp(line, ".") == 0) return 0;
        if (el_push(dst, line, strlen(line)) != 0) return -1;
    }
    return 0;
}

static int ed_run(lb_ctx_t *ctx, const char *start_file, const char *script, size_t sn, int vi_mode) {
    elines_t file, cmds, block;
    char filename[LB_PATH_MAX];
    int cur = 0;
    int li;
    int quit = 0;
    int rc = 0;
    memset(&file, 0, sizeof(file));
    memset(&cmds, 0, sizeof(cmds));
    filename[0] = 0;
    if (start_file) snprintf(filename, sizeof(filename), "%s", start_file);
    if (start_file) {
        size_t n = 0;
        char *data = slurp_path(ctx, start_file, &n);
        if (data) {
            split_lines(data, n, &file);
            free(data);
            if (file.n) cur = 1;
        } else if (!vi_mode) {
            /* missing file starts empty */
        }
    }
    if (split_lines(script, sn, &cmds) != 0) {
        el_free(&file);
        return 1;
    }
    for (li = 0; li < cmds.n && !quit; li++) {
        const char *s = cmds.v[li];
        int pos = 0;
        int a1 = 0, a2 = 0, h1 = 0, h2 = 0;
        int from, to;
        const char *cmd;
        while (s[pos] == ' ' || s[pos] == '\t') pos++;
        if (!s[pos]) continue;
        if (vi_mode && (strcmp(s + pos, "i") == 0 || strcmp(s + pos, "a") == 0)) {
            int after = s[pos] == 'a';
            int at;
            int k;
            memset(&block, 0, sizeof(block));
            li++;
            read_text_block(&cmds, &li, &block);
            li--;
            at = cur > 0 ? cur - 1 : 0;
            if (after) at = cur > 0 ? cur : 0;
            if (file.n == 0) at = 0;
            for (k = 0; k < block.n; k++) {
                el_insert(&file, at + k, block.v[k]);
            }
            if (block.n) cur = at + block.n;
            el_free(&block);
            continue;
        }
        if (vi_mode && strcmp(s + pos, "d") == 0) {
            if (cur >= 1 && cur <= file.n) {
                el_delete(&file, cur - 1);
                if (cur > file.n) cur = file.n;
            }
            continue;
        }
        if (s[pos] == ':') pos++;
        parse_one_addr(&file, cur, s, &pos, &a1, &h1);
        while (s[pos] == ' ') pos++;
        if (s[pos] == ',') {
            pos++;
            parse_one_addr(&file, cur, s, &pos, &a2, &h2);
        } else {
            a2 = a1;
            h2 = h1;
        }
        while (s[pos] == ' ') pos++;
        cmd = s + pos;
        from = h1 ? a1 : cur;
        to = h2 ? a2 : from;
        if (h1 && !h2) to = a1;
        if (!h1 && (cmd[0] == 'p' || cmd[0] == 'd') && s[pos - 1] == ',') {
            from = 1;
            to = file.n;
        }
        if (cmd[0] == 'a' || cmd[0] == 'i') {
            int at;
            int k;
            memset(&block, 0, sizeof(block));
            li++;
            read_text_block(&cmds, &li, &block);
            li--;
            if (cmd[0] == 'a') at = h1 ? a1 : cur;
            else at = (h1 ? a1 : cur) - 1;
            if (at < 0) at = 0;
            if (file.n == 0) at = 0;
            for (k = 0; k < block.n; k++) el_insert(&file, at + k, block.v[k]);
            if (block.n) cur = at + block.n;
            el_free(&block);
            continue;
        }
        if (cmd[0] == 'p') {
            int n;
            if (!h1 && strncmp(cmd, "p", 1) == 0 && from == cur && to == cur && file.n == 0) continue;
            if (!h1) {
                from = cur;
                to = cur;
            }
            if (from < 1) from = 1;
            if (to > file.n) to = file.n;
            for (n = from; n <= to; n++) {
                if (n >= 1 && n <= file.n) {
                    lb_puts_fd(ctx->fd_out, file.v[n - 1]);
                    lb_puts_fd(ctx->fd_out, "\n");
                    cur = n;
                }
            }
            continue;
        }
        if (cmd[0] == 'd') {
            int n;
            if (!h1) {
                from = cur;
                to = cur;
            }
            if (from < 1) from = 1;
            if (to > file.n) to = file.n;
            for (n = to; n >= from; n--) {
                if (n >= 1 && n <= file.n) el_delete(&file, n - 1);
            }
            cur = from;
            if (cur > file.n) cur = file.n;
            continue;
        }
        if (cmd[0] == 's' || (vi_mode && cmd[0] == 's')) {
            char old[256], rep[256];
            int global = 0;
            int line = h1 ? a1 : cur;
            if (parse_subst(cmd, old, sizeof(old), rep, sizeof(rep), &global) != 0 ||
                line < 1 || line > file.n) {
                lb_puts_fd(ctx->fd_out, "?\n");
                continue;
            }
            subst_line(&file.v[line - 1], old, rep, global);
            cur = line;
            continue;
        }
        if (strncmp(cmd, "wq", 2) == 0 || cmd[0] == 'w') {
            const char *dest = filename;
            const char *arg = cmd + (strncmp(cmd, "wq", 2) == 0 ? 2 : 1);
            while (*arg == ' ') arg++;
            if (*arg) dest = arg;
            if (!dest || !dest[0] || write_lines(ctx, dest, &file) != 0) {
                lb_puts_fd(ctx->fd_out, "?\n");
                rc = 1;
            } else if (*arg) {
                snprintf(filename, sizeof(filename), "%s", dest);
            }
            if (strncmp(cmd, "wq", 2) == 0) quit = 1;
            continue;
        }
        if (cmd[0] == 'q') {
            quit = 1;
            continue;
        }
        if (vi_mode && strncmp(cmd, "q!", 2) == 0) {
            quit = 1;
            continue;
        }
        lb_puts_fd(ctx->fd_out, "?\n");
    }
    el_free(&cmds);
    el_free(&file);
    return rc;
}

int lb_applet_ed(lb_ctx_t *ctx, int argc, char **argv) {
    const char *file = NULL;
    size_t n = 0;
    char *script;
    int i;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1]) continue;
        file = argv[i];
        break;
    }
    script = slurp_fd(ctx->fd_in, &n);
    if (!script) return 1;
    i = ed_run(ctx, file, script, n, 0);
    free(script);
    return i;
}

static void vi_draw(lb_ctx_t *ctx, const elines_t *ls, int row, int col, int top, int rows) {
    int i;
    char status[80];
    lb_puts_fd(ctx->fd_out, "\033[H\033[J");
    for (i = 0; i < rows - 1; i++) {
        int ln = top + i;
        if (ln < ls->n) lb_puts_fd(ctx->fd_out, ls->v[ln]);
        else lb_puts_fd(ctx->fd_out, "~");
        lb_puts_fd(ctx->fd_out, "\r\n");
    }
    snprintf(status, sizeof(status), "\033[7m %d,%d \033[0m", row + 1, col + 1);
    lb_puts_fd(ctx->fd_out, status);
}

static void vi_clamp(const elines_t *ls, int *row, int *col) {
    int len;
    if (ls->n == 0) {
        *row = 0;
        *col = 0;
        return;
    }
    if (*row < 0) *row = 0;
    if (*row >= ls->n) *row = ls->n - 1;
    len = (int)strlen(ls->v[*row]);
    if (*col < 0) *col = 0;
    if (*col > len) *col = len;
}

static int vi_interactive(lb_ctx_t *ctx, const char *file) {
    elines_t ls;
    char *yank = NULL;
    int row = 0, col = 0, top = 0;
    int rows = 24, cols = 80;
    int insert = 0;
    int cmdmode = 0;
    char cmdline[256];
    int cmdlen = 0;
    int pending = 0;
    int running = 1;
    char filename[LB_PATH_MAX];
    memset(&ls, 0, sizeof(ls));
    filename[0] = 0;
    if (file) {
        size_t n = 0;
        char *data;
        snprintf(filename, sizeof(filename), "%s", file);
        data = slurp_path(ctx, file, &n);
        if (data) {
            split_lines(data, n, &ls);
            free(data);
        }
    }
    if (ls.n == 0) el_push(&ls, "", 0);
    if (lb_term_size(ctx->fd_out, &rows, &cols) != 0 || rows < 3) rows = 24;
    (void)cols;
    lb_term_save(ctx->fd_in);
    lb_term_raw(ctx->fd_in);
    while (running) {
        int ch = 0;
        if (row < top) top = row;
        if (row >= top + rows - 1) top = row - rows + 2;
        if (top < 0) top = 0;
        vi_draw(ctx, &ls, row, col, top, rows);
        if (cmdmode) {
            lb_puts_fd(ctx->fd_out, "\r\n:");
            lb_write_all(ctx->fd_out, cmdline, (size_t)cmdlen);
        }
        if (read_key(ctx, &ch) != 0) break;
        if (cmdmode) {
            if (ch == 27) {
                cmdmode = 0;
                cmdlen = 0;
            } else if (ch == '\r' || ch == '\n') {
                cmdline[cmdlen] = 0;
                if (strcmp(cmdline, "w") == 0 || strncmp(cmdline, "w ", 2) == 0) {
                    const char *dest = filename;
                    if (cmdline[0] == 'w' && cmdline[1] == ' ') dest = cmdline + 2;
                    if (dest[0]) write_lines(ctx, dest, &ls);
                } else if (strcmp(cmdline, "q") == 0 || strcmp(cmdline, "q!") == 0) {
                    running = 0;
                } else if (strcmp(cmdline, "wq") == 0) {
                    if (filename[0]) write_lines(ctx, filename, &ls);
                    running = 0;
                }
                cmdmode = 0;
                cmdlen = 0;
            } else if (ch == 127 || ch == 8) {
                if (cmdlen) cmdlen--;
            } else if (cmdlen + 1 < (int)sizeof(cmdline) && ch >= 32) {
                cmdline[cmdlen++] = (char)ch;
            }
            continue;
        }
        if (insert) {
            if (ch == 27) {
                insert = 0;
                if (col > 0) col--;
                vi_clamp(&ls, &row, &col);
            } else if (ch == '\r' || ch == '\n') {
                char *line = ls.v[row];
                char *right = malloc(strlen(line + col) + 1);
                if (right) {
                    strcpy(right, line + col);
                    line[col] = 0;
                    el_insert(&ls, row + 1, right);
                    free(right);
                    row++;
                    col = 0;
                }
            } else if (ch == 127 || ch == 8) {
                char *line = ls.v[row];
                if (col > 0) {
                    memmove(line + col - 1, line + col, strlen(line + col) + 1);
                    col--;
                } else if (row > 0) {
                    int prev = (int)strlen(ls.v[row - 1]);
                    char *joined = malloc((size_t)prev + strlen(line) + 1);
                    if (joined) {
                        strcpy(joined, ls.v[row - 1]);
                        strcat(joined, line);
                        free(ls.v[row - 1]);
                        ls.v[row - 1] = joined;
                        el_delete(&ls, row);
                        row--;
                        col = prev;
                    }
                }
            } else if (ch >= 32 || ch == '\t') {
                char *line = ls.v[row];
                size_t len = strlen(line);
                char *nl = malloc(len + 2);
                if (nl) {
                    memcpy(nl, line, (size_t)col);
                    nl[col] = (char)ch;
                    memcpy(nl + col + 1, line + col, len - (size_t)col + 1);
                    free(line);
                    ls.v[row] = nl;
                    col++;
                }
            }
            continue;
        }
        if (ch == 27) {
            int c2 = 0, c3 = 0;
            if (read_key(ctx, &c2) == 0 && c2 == '[') {
                if (read_key(ctx, &c3) == 0) {
                    if (c3 == 'A') ch = 'k';
                    else if (c3 == 'B') ch = 'j';
                    else if (c3 == 'C') ch = 'l';
                    else if (c3 == 'D') ch = 'h';
                    else continue;
                } else continue;
            } else continue;
        }
        if (pending == 'd' || pending == 'y') {
            if (ch == pending) {
                if (pending == 'y') {
                    free(yank);
                    yank = malloc(strlen(ls.v[row]) + 1);
                    if (yank) strcpy(yank, ls.v[row]);
                } else if (ls.n > 0) {
                    free(yank);
                    yank = malloc(strlen(ls.v[row]) + 1);
                    if (yank) strcpy(yank, ls.v[row]);
                    el_delete(&ls, row);
                    if (ls.n == 0) el_push(&ls, "", 0);
                    vi_clamp(&ls, &row, &col);
                }
            }
            pending = 0;
            continue;
        }
        if (ch == 'h') col--;
        else if (ch == 'l') col++;
        else if (ch == 'j') row++;
        else if (ch == 'k') row--;
        else if (ch == 'i') insert = 1;
        else if (ch == 'a') {
            insert = 1;
            if (ls.v[row][col]) col++;
        } else if (ch == 'o') {
            el_insert(&ls, row + 1, "");
            row++;
            col = 0;
            insert = 1;
        } else if (ch == 'x') {
            char *line = ls.v[row];
            size_t len = strlen(line);
            if (col < (int)len) memmove(line + col, line + col + 1, len - (size_t)col);
        } else if (ch == 'd' || ch == 'y') {
            pending = ch;
        } else if (ch == 'p') {
            if (yank) {
                el_insert(&ls, row + 1, yank);
                row++;
                col = 0;
            }
        } else if (ch == ':') {
            cmdmode = 1;
            cmdlen = 0;
        }
        vi_clamp(&ls, &row, &col);
    }
    lb_term_restore(ctx->fd_in);
    lb_puts_fd(ctx->fd_out, "\033[H\033[J");
    free(yank);
    el_free(&ls);
    return 0;
}

int lb_applet_vi(lb_ctx_t *ctx, int argc, char **argv) {
    const char *file = NULL;
    int i;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1]) continue;
        file = argv[i];
        break;
    }
    if (lb_isatty(ctx->fd_in) && lb_isatty(ctx->fd_out)) return vi_interactive(ctx, file);
    {
        size_t n = 0;
        char *script = slurp_fd(ctx->fd_in, &n);
        int rc;
        if (!script) return 1;
        rc = ed_run(ctx, file, script, n, 1);
        free(script);
        return rc;
    }
}
