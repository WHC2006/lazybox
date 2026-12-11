#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fail_cmd(lb_ctx_t *ctx, const char *name) {
    char line[256];
    snprintf(line, sizeof(line), "%s: %s\n", name, lb_last_error());
    lb_puts_fd(ctx->fd_err, line);
    return 1;
}

static void print_top(lb_ctx_t *ctx) {
    lb_procinfo_t *list = NULL;
    int n = 0, i;
    if (lb_procinfo_list(&list, &n) != 0) return;
    lb_puts_fd(ctx->fd_out, "PID STATE VSZ RSS NAME\n");
    for (i = 0; i < n; i++) {
        char line[160];
        snprintf(line, sizeof(line), "%d %c %lu %lu %s\n", list[i].pid,
                 list[i].state ? list[i].state : '?', list[i].vsz_kb, list[i].rss_kb, list[i].name);
        lb_puts_fd(ctx->fd_out, line);
    }
    lb_procinfo_free(list);
}

int lb_applet_top(lb_ctx_t *ctx, int argc, char **argv) {
    (void)argc;
    (void)argv;
    print_top(ctx);
    return 0;
}

int lb_applet_renice(lb_ctx_t *ctx, int argc, char **argv) {
    int value = 0;
    int have = 0;
    int i;
    int rc = 0;
    int pids = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-n") == 0 && i + 1 < argc) {
            value = atoi(argv[++i]);
            have = 1;
            continue;
        }
        if (strcmp(argv[i], "-p") == 0) continue;
        if (!have && (argv[i][0] == '-' || (argv[i][0] >= '0' && argv[i][0] <= '9'))) {
            if (argv[i][0] == '-' && argv[i][1] == 'n') continue;
            value = atoi(argv[i]);
            have = 1;
            continue;
        }
        if (lb_renice(atoi(argv[i]), value) != 0) {
            fail_cmd(ctx, "renice");
            rc = 1;
        }
        pids++;
    }
    if (!pids) return 1;
    return rc;
}

static int kill_signal_of(const char *s) {
    if (!s || !s[0]) return 15;
    if (s[0] >= '0' && s[0] <= '9') return atoi(s);
    if (strcmp(s, "TERM") == 0 || strcmp(s, "SIGTERM") == 0) return 15;
    if (strcmp(s, "KILL") == 0 || strcmp(s, "SIGKILL") == 0) return 9;
    if (strcmp(s, "HUP") == 0 || strcmp(s, "SIGHUP") == 0) return 1;
    if (strcmp(s, "INT") == 0 || strcmp(s, "SIGINT") == 0) return 2;
    return -1;
}

int lb_applet_killall5(lb_ctx_t *ctx, int argc, char **argv) {
    int sig = 15;
    lb_ps_t *list = NULL;
    int n = 0, i;
    int self = lb_getpid();
    (void)ctx;
    if (argc >= 2 && argv[1][0] == '-') {
        sig = kill_signal_of(argv[1] + 1);
        if (sig < 0) return 1;
    }
    if (lb_ps_list(&list, &n) != 0) return 1;
    for (i = 0; i < n; i++) {
        if (list[i].pid == self || list[i].pid == 1 || list[i].pid <= 0) continue;
        if (sig == 0) lb_pid_exists(list[i].pid);
        else lb_kill(list[i].pid, sig);
    }
    lb_ps_free(list);
    return 0;
}

int lb_applet_fuser(lb_ctx_t *ctx, int argc, char **argv) {
    int killit = 0;
    int i;
    int rc = 1;
    for (i = 1; i < argc; i++) {
        char path[LB_PATH_MAX];
        int pids[256];
        int n = 0, k;
        char line[64];
        if (strcmp(argv[i], "-k") == 0) {
            killit = 1;
            continue;
        }
        if (lb_path_resolve(ctx, argv[i], path, sizeof(path)) != 0) continue;
        if (lb_fuser_path(path, pids, 256, &n) != 0) {
            fail_cmd(ctx, "fuser");
            continue;
        }
        lb_puts_fd(ctx->fd_out, argv[i]);
        lb_puts_fd(ctx->fd_out, ":");
        for (k = 0; k < n && k < 256; k++) {
            snprintf(line, sizeof(line), " %d", pids[k]);
            lb_puts_fd(ctx->fd_out, line);
            if (killit && pids[k] != lb_getpid()) lb_kill(pids[k], 15);
        }
        lb_puts_fd(ctx->fd_out, "\n");
        rc = 0;
    }
    return rc;
}

int lb_applet_lsof(lb_ctx_t *ctx, int argc, char **argv) {
    int pid = -1;
    int i;
    char *text = NULL;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) pid = atoi(argv[++i]);
    }
    if (lb_proc_fds(pid, &text) != 0) return fail_cmd(ctx, "lsof");
    lb_puts_fd(ctx->fd_out, text);
    lb_text_free(text);
    return 0;
}

int lb_applet_watch(lb_ctx_t *ctx, int argc, char **argv) {
    int interval = 2;
    int start = 1;
    int rc;
    if (argc >= 3 && strcmp(argv[1], "-n") == 0) {
        interval = atoi(argv[2]);
        start = 3;
    }
    if (start >= argc) return 1;
    if (interval < 1) interval = 1;
    rc = lb_exec_argv(ctx, argc - start, argv + start);
    if (!lb_isatty(ctx->fd_out)) return rc;
    for (;;) {
        lb_sleep_ms((unsigned)interval * 1000u);
        rc = lb_exec_argv(ctx, argc - start, argv + start);
    }
}

static void tree_print(lb_ctx_t *ctx, lb_procinfo_t *list, int n, int pid, int depth, int *seen) {
    int i, d;
    char line[128];
    for (i = 0; i < n; i++) {
        if (list[i].pid != pid || seen[i]) continue;
        seen[i] = 1;
        for (d = 0; d < depth; d++) lb_puts_fd(ctx->fd_out, "  ");
        snprintf(line, sizeof(line), "%s(%d)\n", list[i].name, list[i].pid);
        lb_puts_fd(ctx->fd_out, line);
        {
            int k;
            for (k = 0; k < n; k++) {
                if (list[k].ppid == pid && list[k].pid != pid) tree_print(ctx, list, n, list[k].pid, depth + 1, seen);
            }
        }
        break;
    }
}

int lb_applet_pstree(lb_ctx_t *ctx, int argc, char **argv) {
    lb_procinfo_t *list = NULL;
    int n = 0, i, k;
    int *seen;
    (void)argc;
    (void)argv;
    if (lb_procinfo_list(&list, &n) != 0) return fail_cmd(ctx, "pstree");
    seen = calloc((size_t)n ? (size_t)n : 1, sizeof(int));
    if (!seen) {
        lb_procinfo_free(list);
        return 1;
    }
    for (i = 0; i < n; i++) {
        int parent = 0;
        for (k = 0; k < n; k++) {
            if (list[k].pid == list[i].ppid) parent = 1;
        }
        if (!parent || list[i].ppid == list[i].pid) tree_print(ctx, list, n, list[i].pid, 0, seen);
    }
    for (i = 0; i < n; i++) {
        if (!seen[i]) tree_print(ctx, list, n, list[i].pid, 0, seen);
    }
    free(seen);
    lb_procinfo_free(list);
    return 0;
}

int lb_applet_pwdx(lb_ctx_t *ctx, int argc, char **argv) {
    int i;
    int rc = 0;
    if (argc < 2) return 1;
    for (i = 1; i < argc; i++) {
        char *cwd = NULL;
        char line[LB_PATH_MAX + 32];
        int pid = atoi(argv[i]);
        if (lb_proc_cwd(pid, &cwd) != 0) {
            fail_cmd(ctx, "pwdx");
            rc = 1;
            continue;
        }
        snprintf(line, sizeof(line), "%d: %s\n", pid, cwd);
        lb_puts_fd(ctx->fd_out, line);
        lb_text_free(cwd);
    }
    return rc;
}

int lb_applet_iostat(lb_ctx_t *ctx, int argc, char **argv) {
    unsigned long user = 0, nicev = 0, sys = 0, idle = 0;
    char disk[8192];
    char line[160];
    (void)argc;
    (void)argv;
    if (lb_cpu_stat(&user, &nicev, &sys, &idle) != 0) return fail_cmd(ctx, "iostat");
    snprintf(line, sizeof(line), "cpu %lu %lu %lu %lu\n", user, nicev, sys, idle);
    lb_puts_fd(ctx->fd_out, line);
    if (lb_diskstats(disk, sizeof(disk)) == 0 && disk[0]) lb_puts_fd(ctx->fd_out, disk);
    return 0;
}

int lb_applet_vmstat(lb_ctx_t *ctx, int argc, char **argv) {
    unsigned long total = 0, avail = 0;
    unsigned long user = 0, nicev = 0, sys = 0, idle = 0;
    double a = 0, b = 0, c = 0;
    char line[192];
    (void)argc;
    (void)argv;
    lb_meminfo(&total, &avail);
    lb_cpu_stat(&user, &nicev, &sys, &idle);
    lb_loadavg(&a, &b, &c);
    snprintf(line, sizeof(line), "mem %lu %lu cpu %lu %lu %lu %lu load %.2f %.2f %.2f\n",
             total, avail, user, nicev, sys, idle, a, b, c);
    lb_puts_fd(ctx->fd_out, line);
    return 0;
}

int lb_applet_mpstat(lb_ctx_t *ctx, int argc, char **argv) {
    unsigned long user = 0, nicev = 0, sys = 0, idle = 0;
    char line[128];
    (void)argc;
    (void)argv;
    if (lb_cpu_stat(&user, &nicev, &sys, &idle) != 0) return fail_cmd(ctx, "mpstat");
    snprintf(line, sizeof(line), "CPU user %lu nice %lu sys %lu idle %lu\n", user, nicev, sys, idle);
    lb_puts_fd(ctx->fd_out, line);
    return 0;
}

int lb_applet_pmap(lb_ctx_t *ctx, int argc, char **argv) {
    char *maps = NULL;
    int pid;
    if (argc < 2) return 1;
    pid = atoi(argv[1]);
    if (lb_proc_maps(pid, &maps) != 0) return fail_cmd(ctx, "pmap");
    lb_puts_fd(ctx->fd_out, maps);
    lb_text_free(maps);
    return 0;
}

int lb_applet_taskset(lb_ctx_t *ctx, int argc, char **argv) {
    unsigned long mask = 0;
    int pid;
    char line[64];
    if (argc >= 3 && strcmp(argv[1], "-p") == 0) {
        if (argc >= 4) {
            pid = atoi(argv[3]);
            mask = strtoul(argv[2], NULL, 16);
            if (lb_taskset(pid, 1, &mask) != 0) return fail_cmd(ctx, "taskset");
            return 0;
        }
        pid = atoi(argv[2]);
        if (lb_taskset(pid, 0, &mask) != 0) return fail_cmd(ctx, "taskset");
        snprintf(line, sizeof(line), "pid %d affinity %lx\n", pid, mask);
        lb_puts_fd(ctx->fd_out, line);
        return 0;
    }
    return 1;
}

int lb_applet_ionice(lb_ctx_t *ctx, int argc, char **argv) {
    int cls = 0, prio = 0, pid;
    char line[80];
    if (argc >= 3 && strcmp(argv[1], "-p") == 0) pid = atoi(argv[2]);
    else if (argc >= 2) pid = atoi(argv[1]);
    else return 1;
    if (lb_ionice(pid, &cls, &prio) != 0) return fail_cmd(ctx, "ionice");
    snprintf(line, sizeof(line), "class %d priority %d\n", cls, prio);
    lb_puts_fd(ctx->fd_out, line);
    return 0;
}

int lb_applet_chrt(lb_ctx_t *ctx, int argc, char **argv) {
    int policy = 0, prio = 0, pid;
    char line[80];
    if (argc >= 3 && strcmp(argv[1], "-p") == 0) pid = atoi(argv[2]);
    else if (argc >= 2) pid = atoi(argv[1]);
    else return 1;
    if (lb_chrt(pid, &policy, &prio) != 0) return fail_cmd(ctx, "chrt");
    snprintf(line, sizeof(line), "policy %d priority %d\n", policy, prio);
    lb_puts_fd(ctx->fd_out, line);
    return 0;
}

int lb_applet_sysctl(lb_ctx_t *ctx, int argc, char **argv) {
    int i;
    int rc = 0;
    if (argc >= 2 && strcmp(argv[1], "-a") == 0) {
        char *buf = malloc(256 * 1024);
        if (!buf) return 1;
        if (lb_sysctl_list(buf, 256 * 1024) != 0) {
            free(buf);
            return fail_cmd(ctx, "sysctl");
        }
        lb_puts_fd(ctx->fd_out, buf);
        free(buf);
        return 0;
    }
    if (argc < 2) return 1;
    for (i = 1; i < argc; i++) {
        char *eq = strchr(argv[i], '=');
        char val[512];
        char line[640];
        if (eq) {
            *eq = 0;
            if (lb_sysctl_set(argv[i], eq + 1) != 0) {
                fail_cmd(ctx, "sysctl");
                rc = 1;
            }
            *eq = '=';
            continue;
        }
        if (lb_sysctl_get(argv[i], val, sizeof(val)) != 0) {
            fail_cmd(ctx, "sysctl");
            rc = 1;
            continue;
        }
        snprintf(line, sizeof(line), "%s = %s\n", argv[i], val);
        lb_puts_fd(ctx->fd_out, line);
    }
    return rc;
}

int lb_applet_who(lb_ctx_t *ctx, int argc, char **argv) {
    char buf[8192];
    (void)argc;
    (void)argv;
    if (lb_who_list(buf, sizeof(buf)) != 0) return fail_cmd(ctx, "who");
    lb_puts_fd(ctx->fd_out, buf);
    return 0;
}

int lb_applet_users(lb_ctx_t *ctx, int argc, char **argv) {
    char buf[8192];
    char *p;
    int first = 1;
    (void)argc;
    (void)argv;
    if (lb_who_list(buf, sizeof(buf)) != 0) return fail_cmd(ctx, "users");
    p = buf;
    while (*p) {
        char name[64];
        size_t n = 0;
        while (*p == ' ' || *p == '\n') p++;
        if (!*p) break;
        while (*p && *p != ' ' && *p != '\n' && n + 1 < sizeof(name)) name[n++] = *p++;
        name[n] = 0;
        while (*p && *p != '\n') p++;
        if (!first) lb_puts_fd(ctx->fd_out, " ");
        lb_puts_fd(ctx->fd_out, name);
        first = 0;
    }
    lb_puts_fd(ctx->fd_out, "\n");
    return 0;
}

int lb_applet_w(lb_ctx_t *ctx, int argc, char **argv) {
    char buf[8192];
    (void)argc;
    (void)argv;
    if (lb_who_list(buf, sizeof(buf)) != 0) return fail_cmd(ctx, "w");
    lb_puts_fd(ctx->fd_out, "USER TTY\n");
    lb_puts_fd(ctx->fd_out, buf);
    return 0;
}

int lb_applet_last(lb_ctx_t *ctx, int argc, char **argv) {
    char buf[16384];
    (void)argc;
    (void)argv;
    if (lb_last_list(buf, sizeof(buf)) != 0) return fail_cmd(ctx, "last");
    lb_puts_fd(ctx->fd_out, buf);
    return 0;
}
