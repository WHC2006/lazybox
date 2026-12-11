#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct lb_shell {
    lb_ctx_t ctx;
};

static int env_load(lb_ctx_t *ctx) {
    return lb_vars_load(ctx);
}

lb_shell_t *lb_shell_new(const lb_shell_opts_t *opts) {
    lb_shell_t *sh;
    lb_pal_init();
    sh = calloc(1, sizeof(*sh));
    if (!sh) return NULL;
    if (opts && opts->cwd && opts->cwd[0]) {
        snprintf(sh->ctx.cwd, sizeof(sh->ctx.cwd), "%s", opts->cwd);
    } else if (lb_getcwd(sh->ctx.cwd, sizeof(sh->ctx.cwd)) != 0) {
        free(sh);
        return NULL;
    }
    if (env_load(&sh->ctx) != 0) {
        free(sh);
        return NULL;
    }
    sh->ctx.fd_in = 0;
    sh->ctx.fd_out = 1;
    sh->ctx.fd_err = 2;
    return sh;
}

void lb_shell_free(lb_shell_t *sh) {
    if (!sh) return;
    lb_vars_free(&sh->ctx);
    lb_funcs_free(&sh->ctx);
    lb_jobs_free(&sh->ctx);
    lb_alias_free(&sh->ctx);
    lb_pos_clear(&sh->ctx);
    free(sh->ctx.arg0);
    free(sh->ctx.trap_exit);
    free(sh->ctx.trap_int);
    free(sh->ctx.trap_term);
    free(sh);
}

static int read_one_line(int fd, char **out) {
    char *buf = NULL;
    size_t len = 0, cap = 0;
    for (;;) {
        char c;
        int r = lb_read(fd, &c, 1);
        if (r <= 0) {
            if (len == 0) {
                free(buf);
                *out = NULL;
                return 0;
            }
            break;
        }
        if (c == '\r') continue;
        if (len + 2 > cap) {
            size_t nc = cap ? cap * 2 : 64;
            char *nb = realloc(buf, nc);
            if (!nb) {
                free(buf);
                return -1;
            }
            buf = nb;
            cap = nc;
        }
        if (c == '\n') break;
        buf[len++] = c;
    }
    if (!buf) {
        buf = calloc(1, 1);
        if (!buf) return -1;
    } else {
        buf[len] = 0;
    }
    *out = buf;
    return 1;
}

static void redraw_line(int fd, const char *prompt, const char *buf, size_t len, size_t pos) {
    lb_puts_fd(fd, "\r");
    lb_puts_fd(fd, prompt);
    if (len) lb_write_all(fd, buf, len);
    lb_puts_fd(fd, "\x1b[K");
    if (pos < len) {
        char seq[32];
        snprintf(seq, sizeof(seq), "\x1b[%zuD", len - pos);
        lb_puts_fd(fd, seq);
    }
}

static int complete_word(lb_ctx_t *ctx, char *buf, size_t *len, size_t cap) {
    size_t start = *len;
    const char *prefix;
    size_t plen;
    char match[LB_NAME_MAX];
    int matches = 0;
    while (start && buf[start - 1] != ' ' && buf[start - 1] != '\t') start--;
    prefix = buf + start;
    plen = *len - start;
    match[0] = 0;
    if (start == 0) {
        int i, n = lb_applet_count();
        for (i = 0; i < n; i++) {
            const char *name = lb_applet_name(i);
            if (name && strncmp(name, prefix, plen) == 0) {
                matches++;
                snprintf(match, sizeof(match), "%s", name);
            }
        }
    }
    {
        lb_dir_t *d = lb_opendir(ctx->cwd);
        lb_dirent_t ent;
        if (d) {
            while (lb_readdir(d, &ent) == 1) {
                if (strncmp(ent.name, prefix, plen) == 0) {
                    matches++;
                    snprintf(match, sizeof(match), "%s", ent.name);
                }
            }
            lb_closedir(d);
        }
    }
    if (matches == 1 && match[0]) {
        size_t mlen = strlen(match);
        if (start + mlen + 1 < cap) {
            memcpy(buf + start, match, mlen);
            *len = start + mlen;
            buf[*len] = 0;
        }
    }
    return 0;
}

static int read_edited_line(lb_ctx_t *ctx, const char *prompt, char **out) {
    char buf[1024];
    size_t len = 0, pos = 0;
    int hist_at = lb_history_count();
    buf[0] = 0;
    if (lb_term_save(ctx->fd_in) != 0 || lb_term_raw(ctx->fd_in) != 0) {
        return read_one_line(ctx->fd_in, out);
    }
    lb_puts_fd(ctx->fd_err, prompt);
    for (;;) {
        char c;
        int r = lb_read(ctx->fd_in, &c, 1);
        if (r <= 0) {
            lb_term_restore(ctx->fd_in);
            if (len == 0) {
                *out = NULL;
                return 0;
            }
            break;
        }
        if (c == '\r' || c == '\n') {
            lb_puts_fd(ctx->fd_err, "\r\n");
            break;
        }
        if (c == 4) {
            lb_term_restore(ctx->fd_in);
            *out = NULL;
            return 0;
        }
        if (c == 127 || c == 8) {
            if (pos > 0) {
                memmove(buf + pos - 1, buf + pos, len - pos);
                pos--;
                len--;
                buf[len] = 0;
            }
        } else if (c == 9) {
            complete_word(ctx, buf, &len, sizeof(buf));
            pos = len;
        } else if (c == 27) {
            char a, b;
            if (lb_read(ctx->fd_in, &a, 1) <= 0) continue;
            if (a != '[') continue;
            if (lb_read(ctx->fd_in, &b, 1) <= 0) continue;
            if (b == 'C' && pos < len) pos++;
            else if (b == 'D' && pos > 0) pos--;
            else if (b == 'A' && hist_at > 0) {
                const char *h;
                hist_at--;
                h = lb_history_get(hist_at);
                if (h) {
                    snprintf(buf, sizeof(buf), "%s", h);
                    len = strlen(buf);
                    pos = len;
                }
            } else if (b == 'B') {
                if (hist_at + 1 < lb_history_count()) {
                    const char *h;
                    hist_at++;
                    h = lb_history_get(hist_at);
                    if (h) {
                        snprintf(buf, sizeof(buf), "%s", h);
                        len = strlen(buf);
                        pos = len;
                    }
                } else {
                    hist_at = lb_history_count();
                    len = 0;
                    pos = 0;
                    buf[0] = 0;
                }
            }
        } else if ((unsigned char)c >= 32 && len + 1 < sizeof(buf)) {
            memmove(buf + pos + 1, buf + pos, len - pos);
            buf[pos++] = c;
            len++;
            buf[len] = 0;
        }
        redraw_line(ctx->fd_err, prompt, buf, len, pos);
    }
    lb_term_restore(ctx->fd_in);
    *out = malloc(len + 1);
    if (!*out) return -1;
    memcpy(*out, buf, len + 1);
    return 1;
}

static int incomplete(const char *s) {
    int sq = 0, dq = 0;
    int depth_if = 0, depth_loop = 0, depth_case = 0, brace = 0, paren = 0;
    const char *p = s;
    int word = 1;
    while (*p) {
        if (!sq && !dq && *p == '\\' && p[1]) {
            p += 2;
            word = 0;
            continue;
        }
        if (!dq && *p == '\'') {
            sq = !sq;
            p++;
            word = 0;
            continue;
        }
        if (!sq && *p == '"') {
            dq = !dq;
            p++;
            word = 0;
            continue;
        }
        if (sq || dq) {
            p++;
            continue;
        }
        if (*p == '{') brace++;
        if (*p == '}') brace--;
        if (*p == '(') paren++;
        if (*p == ')') paren--;
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')) {
            char w[16];
            size_t n = 0;
            if (word) {
                while (((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')) && n + 1 < sizeof(w))
                    w[n++] = *p++;
                w[n] = 0;
                if (strcmp(w, "if") == 0) depth_if++;
                else if (strcmp(w, "fi") == 0) depth_if--;
                else if (strcmp(w, "for") == 0 || strcmp(w, "while") == 0 || strcmp(w, "until") == 0) depth_loop++;
                else if (strcmp(w, "done") == 0) depth_loop--;
                else if (strcmp(w, "case") == 0) depth_case++;
                else if (strcmp(w, "esac") == 0) depth_case--;
                word = 0;
                continue;
            }
        }
        if (*p == ' ' || *p == '\t' || *p == '\n' || *p == ';' || *p == '|' || *p == '&') word = 1;
        else word = 0;
        p++;
    }
    if (sq || dq) return 1;
    if (depth_if > 0 || depth_loop > 0 || depth_case > 0 || brace > 0 || paren > 0) return 1;
    {
        size_t n = strlen(s);
        while (n && (s[n - 1] == ' ' || s[n - 1] == '\t')) n--;
        if (n && (s[n - 1] == '|' || s[n - 1] == '&' || s[n - 1] == '\\')) return 1;
    }
    return 0;
}

static void expand_alias_line(lb_ctx_t *ctx, char **line) {
    const char *p = *line;
    const char *al;
    char name[128];
    size_t n = 0;
    char *out;
    while (*p == ' ' || *p == '\t') p++;
    while (*p && *p != ' ' && *p != '\t' && n + 1 < sizeof(name)) name[n++] = *p++;
    name[n] = 0;
    al = lb_alias_get(ctx, name);
    if (!al) return;
    out = malloc(strlen(al) + strlen(p) + 2);
    if (!out) return;
    sprintf(out, "%s%s", al, p);
    free(*line);
    *line = out;
}

int lb_sh_run_stdin(lb_ctx_t *ctx) {
    int interactive = lb_isatty(ctx->fd_in);
    int rc = 0;
    char *acc = NULL;
    ctx->interactive = interactive;
    if (!interactive) {
        char *data = NULL;
        size_t len = 0, cap = 0;
        char buf[4096];
        for (;;) {
            int r = lb_read(ctx->fd_in, buf, sizeof(buf));
            if (r < 0) return 1;
            if (r == 0) break;
            if (len + (size_t)r + 1 > cap) {
                size_t nc = cap ? cap * 2 : 4096;
                char *nd;
                while (nc < len + (size_t)r + 1) nc *= 2;
                nd = realloc(data, nc);
                if (!nd) {
                    free(data);
                    return 1;
                }
                data = nd;
                cap = nc;
            }
            memcpy(data + len, buf, (size_t)r);
            len += (size_t)r;
        }
        if (!data) return 0;
        data[len] = 0;
        rc = lb_sh_exec_script(ctx, data);
        free(data);
        if (ctx->exit_requested) return ctx->exit_code;
        return rc;
    }
    for (;;) {
        char *line = NULL;
        const char *ps;
        int got;
        if (ctx->exit_requested) break;
        if (acc) {
            if (lb_ctx_env_get(ctx, "PS2", &ps) != 0) ps = "> ";
        } else if (lb_ctx_env_get(ctx, "PS1", &ps) != 0) {
            ps = "$ ";
        }
        if (lb_isatty(ctx->fd_in)) got = read_edited_line(ctx, ps, &line);
        else {
            lb_puts_fd(ctx->fd_err, ps);
            got = read_one_line(ctx->fd_in, &line);
        }
        if (got <= 0) {
            free(line);
            break;
        }
        if (!acc) {
            acc = line;
            if (ctx->interactive) expand_alias_line(ctx, &acc);
        } else {
            char *nacc = realloc(acc, strlen(acc) + strlen(line) + 2);
            if (!nacc) {
                free(line);
                break;
            }
            acc = nacc;
            strcat(acc, "\n");
            strcat(acc, line);
            free(line);
        }
        if (incomplete(acc)) continue;
        rc = lb_sh_exec_script(ctx, acc);
        free(acc);
        acc = NULL;
        if (ctx->exit_requested) break;
    }
    free(acc);
    ctx->interactive = 0;
    if (ctx->exit_requested) return ctx->exit_code;
    return rc;
}

int lb_shell_run_file(lb_shell_t *sh, const char *path, int *exit_code) {
    int rc;
    if (!sh) return -1;
    sh->ctx.fd_in = 0;
    sh->ctx.fd_out = 1;
    sh->ctx.fd_err = 2;
    sh->ctx.exit_requested = 0;
    rc = lb_sh_run_file(&sh->ctx, path);
    if (sh->ctx.exit_requested) rc = sh->ctx.exit_code;
    if (exit_code) *exit_code = rc;
    return 0;
}

int lb_shell_run_argv(lb_shell_t *sh, int argc, char **argv, int *exit_code) {
    int rc;
    if (!sh || argc < 1) return -1;
    sh->ctx.fd_in = 0;
    sh->ctx.fd_out = 1;
    sh->ctx.fd_err = 2;
    sh->ctx.exit_requested = 0;
    rc = lb_builtin_run(&sh->ctx, argc, argv);
    if (sh->ctx.exit_requested) rc = sh->ctx.exit_code;
    if (exit_code) *exit_code = rc;
    return 0;
}

int lb_shell_run_fds(lb_shell_t *sh, const char *cmd, int fd_in, int fd_out, int fd_err, int *exit_code) {
    int rc;
    if (!sh) return -1;
    sh->ctx.fd_in = fd_in;
    sh->ctx.fd_out = fd_out;
    sh->ctx.fd_err = fd_err;
    sh->ctx.exit_requested = 0;
    rc = lb_sh_exec_line(&sh->ctx, cmd);
    if (sh->ctx.exit_requested) rc = sh->ctx.exit_code;
    if (exit_code) *exit_code = rc;
    return 0;
}

typedef struct {
    int fd;
    char **buf;
    size_t *len;
    size_t *cap;
    size_t max;
    int *truncated;
} drain_t;

static void drain_thread(void *arg) {
    drain_t *d = arg;
    char tmp[4096];
    for (;;) {
        int r = lb_read(d->fd, tmp, sizeof(tmp));
        if (r <= 0) break;
        if (*d->len + (size_t)r > d->max) {
            size_t room = d->max > *d->len ? d->max - *d->len : 0;
            if (d->truncated && (size_t)r > room) *d->truncated = 1;
            r = (int)room;
            if (r <= 0) continue;
        }
        if (*d->len + (size_t)r + 1 > *d->cap) {
            size_t nc = *d->cap ? *d->cap * 2 : 256;
            char *nb;
            while (nc < *d->len + (size_t)r + 1) nc *= 2;
            nb = realloc(*d->buf, nc);
            if (!nb) break;
            *d->buf = nb;
            *d->cap = nc;
        }
        memcpy(*d->buf + *d->len, tmp, (size_t)r);
        *d->len += (size_t)r;
        (*d->buf)[*d->len] = 0;
    }
}

int lb_shell_run(lb_shell_t *sh, const char *cmd, lb_run_result_t *out, size_t max_out) {
    int pin[2], pout[2], perr[2];
    drain_t dout, derr;
    lb_thread_t *tout = NULL, *terr = NULL;
    int code = 0;
    if (!sh || !out) return -1;
    memset(out, 0, sizeof(*out));
    if (max_out == 0) max_out = 512 * 1024;
    if (lb_pipe(pin) != 0 || lb_pipe(pout) != 0 || lb_pipe(perr) != 0) return -1;
    lb_close(pin[1]); /* stdin is empty */
    out->out = calloc(1, 1);
    out->err = calloc(1, 1);
    dout.fd = pout[0];
    dout.buf = &out->out;
    dout.len = &out->out_len;
    {
        size_t cap = 1;
        dout.cap = &cap;
        dout.max = max_out;
        dout.truncated = NULL;
        derr.fd = perr[0];
        derr.buf = &out->err;
        derr.len = &out->err_len;
        {
            size_t cap2 = 1;
            derr.cap = &cap2;
            derr.max = max_out;
            derr.truncated = NULL;
            if (lb_thread_create(&tout, drain_thread, &dout) != 0 ||
                lb_thread_create(&terr, drain_thread, &derr) != 0) {
                return -1;
            }
            lb_shell_run_fds(sh, cmd, pin[0], pout[1], perr[1], &code);
            lb_close(pout[1]);
            lb_close(perr[1]);
            lb_close(pin[0]);
            lb_thread_join(tout);
            lb_thread_join(terr);
            lb_close(pout[0]);
            lb_close(perr[0]);
        }
    }
    out->exit_code = code;
    return 0;
}

int lb_shell_capture(lb_shell_t *sh, const char *cmd, const char *cwd, size_t max_out,
                     lb_capture_result_t *out) {
    int pin[2], pout[2];
    int errfd;
    drain_t dout;
    lb_thread_t *tout = NULL;
    int code = 0;
    size_t cap = 1;
    if (!sh || !out || !cmd) return -1;
    memset(out, 0, sizeof(*out));
    if (max_out == 0) max_out = 512 * 1024;
    if (cwd && cwd[0]) {
        char resolved[LB_PATH_MAX];
        if (cwd[0] == '/' || cwd[0] == '\\' ||
            (((cwd[0] >= 'A' && cwd[0] <= 'Z') || (cwd[0] >= 'a' && cwd[0] <= 'z')) && cwd[1] == ':')) {
            if (lb_path_normalize(cwd, resolved, sizeof(resolved)) == 0)
                snprintf(sh->ctx.cwd, sizeof(sh->ctx.cwd), "%s", resolved);
            else
                snprintf(sh->ctx.cwd, sizeof(sh->ctx.cwd), "%s", cwd);
        } else if (lb_path_resolve(&sh->ctx, cwd, resolved, sizeof(resolved)) == 0) {
            char norm[LB_PATH_MAX];
            if (lb_path_normalize(resolved, norm, sizeof(norm)) == 0)
                snprintf(sh->ctx.cwd, sizeof(sh->ctx.cwd), "%s", norm);
            else
                snprintf(sh->ctx.cwd, sizeof(sh->ctx.cwd), "%s", resolved);
        }
    }
    if (lb_pipe(pin) != 0 || lb_pipe(pout) != 0) return -1;
    lb_close(pin[1]);
    errfd = lb_dup(pout[1]);
    if (errfd < 0) {
        lb_close(pin[0]);
        lb_close(pout[0]);
        lb_close(pout[1]);
        return -1;
    }
    out->text = calloc(1, 1);
    if (!out->text) return -1;
    dout.fd = pout[0];
    dout.buf = &out->text;
    dout.len = &out->len;
    dout.cap = &cap;
    dout.max = max_out;
    dout.truncated = &out->truncated;
    if (lb_thread_create(&tout, drain_thread, &dout) != 0) {
        lb_close(pin[0]);
        lb_close(pout[0]);
        lb_close(pout[1]);
        lb_close(errfd);
        return -1;
    }
    sh->ctx.exit_requested = 0;
    lb_shell_run_fds(sh, cmd, pin[0], pout[1], errfd, &code);
    lb_close(pout[1]);
    lb_close(errfd);
    lb_close(pin[0]);
    lb_thread_join(tout);
    lb_close(pout[0]);
    out->exit_code = code;
    return 0;
}

void lb_capture_result_free(lb_capture_result_t *r) {
    if (!r) return;
    free(r->text);
    r->text = NULL;
    r->len = 0;
}

void lb_run_result_free(lb_run_result_t *r) {
    if (!r) return;
    free(r->out);
    free(r->err);
    r->out = NULL;
    r->err = NULL;
}

int lb_applet_run(const char *name, int argc, char **argv, int fd_in, int fd_out, int fd_err) {
    lb_ctx_t ctx;
    const lb_applet_ent_t *ap;
    lb_pal_init();
    ap = lb_applet_lookup(name);
    if (!ap) return 127;
    memset(&ctx, 0, sizeof(ctx));
    if (lb_getcwd(ctx.cwd, sizeof(ctx.cwd)) != 0) return 1;
    if (lb_vars_load(&ctx) != 0) return 1;
    ctx.fd_in = fd_in;
    ctx.fd_out = fd_out;
    ctx.fd_err = fd_err;
    {
        int rc = ap->fn(&ctx, argc, argv);
        lb_vars_free(&ctx);
        return rc;
    }
}
