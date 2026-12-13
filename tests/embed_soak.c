/* In-process soak: repeated sh/awk/sed/tar via liblazybox; gate RSS + FD growth. */
#include "lazybox.h"
#include "lb_pal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#else
#include <dirent.h>
#include <unistd.h>
#endif

static long sample_rss_kb(void) {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc;
    memset(&pmc, 0, sizeof(pmc));
    pmc.cb = sizeof(pmc);
    if (!GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) return -1;
    return (long)(pmc.WorkingSetSize / 1024);
#else
    FILE *f = fopen("/proc/self/status", "r");
    char line[256];
    long kb = -1;
    if (!f) return -1;
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "VmRSS:", 6) == 0) {
            kb = strtol(line + 6, NULL, 10);
            break;
        }
    }
    fclose(f);
    return kb;
#endif
}

static int sample_fd_count(void) {
#ifdef _WIN32
    /* Approximate open handles; not exact FD count but catches leaks. */
    DWORD handles = 0;
    if (!GetProcessHandleCount(GetCurrentProcess(), &handles)) return -1;
    return (int)handles;
#else
    DIR *d = opendir("/proc/self/fd");
    struct dirent *e;
    int n = 0;
    if (!d) return -1;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        n++;
    }
    closedir(d);
    return n;
#endif
}

static int sink_fd(void) {
    char path[LB_PATH_MAX];
    int fd;
    snprintf(path, sizeof(path), "embed_soak_sink_%d", lb_getpid());
    fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0600);
    if (fd >= 0) lb_unlink(path);
    return fd;
}

static int make_tiny_tar(const char *path) {
    /* Two empty ustar blocks — valid empty archive for extract. */
    char zeros[1024];
    int fd;
    memset(zeros, 0, sizeof(zeros));
    fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0600);
    if (fd < 0) return -1;
    if (lb_write(fd, zeros, sizeof(zeros)) != (int)sizeof(zeros)) {
        lb_close(fd);
        lb_unlink(path);
        return -1;
    }
    lb_close(fd);
    return 0;
}

static int run_once(lb_shell_t *sh, const char *workdir, const char *tarpath) {
    lb_capture_result_t cap;
    char *argv[8];
    int pin[2], sink, rc;
    char outdir[LB_PATH_MAX];

    if (lb_shell_capture(sh, "echo soak", workdir, 64, &cap) != 0) return -1;
    lb_capture_result_free(&cap);

    sink = sink_fd();
    if (sink < 0) return -1;

    if (lb_pipe(pin) != 0) {
        lb_close(sink);
        return -1;
    }
    lb_write(pin[1], "a b\n", 4);
    lb_close(pin[1]);
    argv[0] = "awk";
    argv[1] = "{print $1}";
    argv[2] = NULL;
    rc = lb_applet_run("awk", 2, argv, pin[0], sink, sink);
    lb_close(pin[0]);
    if (rc < 0) {
        lb_close(sink);
        return -1;
    }

    if (lb_pipe(pin) != 0) {
        lb_close(sink);
        return -1;
    }
    lb_write(pin[1], "hello\n", 6);
    lb_close(pin[1]);
    argv[0] = "sed";
    argv[1] = "s/hello/hi/";
    argv[2] = NULL;
    rc = lb_applet_run("sed", 2, argv, pin[0], sink, sink);
    lb_close(pin[0]);
    if (rc < 0) {
        lb_close(sink);
        return -1;
    }

    {
        size_t wlen = strlen(workdir);
        if (wlen + 6 > sizeof(outdir)) {
            lb_close(sink);
            return -1;
        }
        memcpy(outdir, workdir, wlen);
        memcpy(outdir + wlen, "/tout", 6);
    }
    lb_mkdir(outdir);
    argv[0] = "tar";
    argv[1] = "-xf";
    argv[2] = (char *)tarpath;
    argv[3] = "-C";
    argv[4] = outdir;
    argv[5] = NULL;
    rc = lb_applet_run("tar", 5, argv, 0, sink, sink);
    lb_close(sink);
    (void)rc;
    return 0;
}

int main(int argc, char **argv) {
    unsigned n = 10000;
    unsigned i, sample_every;
    const char *env = getenv("EMBED_SOAK_N");
    char work[LB_PATH_MAX], tarpath[LB_PATH_MAX];
    lb_shell_t *sh;
    long rss0, rss, rss_max;
    int fd0, fd, fd_max;
    (void)argc;
    (void)argv;

    if (env && env[0]) n = (unsigned)atoi(env);
    if (n < 10) n = 10;
    if (n > 1000000) n = 1000000;
    sample_every = n / 20;
    if (sample_every < 1) sample_every = 1;

    lb_pal_init();
    /* Absolute cwd each iteration — relative paths nest under prior shell cwd. */
    {
        char cwd[LB_PATH_MAX];
        char leaf[64];
        size_t clen, llen;
        if (lb_getcwd(cwd, sizeof(cwd)) != 0) {
            fprintf(stderr, "embed_soak: getcwd failed\n");
            return 1;
        }
        snprintf(leaf, sizeof(leaf), "es_%d", lb_getpid());
        clen = strlen(cwd);
        llen = strlen(leaf);
        if (clen + 1 + llen + 1 > sizeof(work)) {
            fprintf(stderr, "embed_soak: path too long\n");
            return 1;
        }
        memcpy(work, cwd, clen);
        work[clen] = '/';
        memcpy(work + clen + 1, leaf, llen + 1);
    }
    lb_mkdir(work);
    {
        size_t wlen = strlen(work);
        static const char suf[] = "/empty.tar";
        if (wlen + sizeof(suf) > sizeof(tarpath)) {
            fprintf(stderr, "embed_soak: tar path too long\n");
            return 1;
        }
        memcpy(tarpath, work, wlen);
        memcpy(tarpath + wlen, suf, sizeof(suf));
    }
    if (make_tiny_tar(tarpath) != 0) {
        fprintf(stderr, "embed_soak: make tar failed\n");
        return 1;
    }

    sh = lb_shell_new(NULL);
    if (!sh) {
        fprintf(stderr, "embed_soak: shell_new failed\n");
        return 1;
    }

    /* Warm-up so allocator/page cache settles before baseline. */
    for (i = 0; i < 20; i++) {
        if (run_once(sh, work, tarpath) != 0) {
            fprintf(stderr, "embed_soak: warmup failed at %u\n", i);
            lb_shell_free(sh);
            return 1;
        }
    }

    rss0 = sample_rss_kb();
    fd0 = sample_fd_count();
    if (rss0 < 0 || fd0 < 0) {
        fprintf(stderr, "embed_soak: cannot sample rss/fd (rss=%ld fd=%d)\n", rss0, fd0);
        lb_shell_free(sh);
        return 1;
    }
    rss_max = rss0;
    fd_max = fd0;

    for (i = 0; i < n; i++) {
        if (run_once(sh, work, tarpath) != 0) {
            fprintf(stderr, "embed_soak: iter %u failed\n", i);
            lb_shell_free(sh);
            return 1;
        }
        if ((i % sample_every) == 0 || i + 1 == n) {
            rss = sample_rss_kb();
            fd = sample_fd_count();
            if (rss > rss_max) rss_max = rss;
            if (fd > fd_max) fd_max = fd;
            /* FD must not climb more than a small slack above baseline. */
            if (fd > fd0 + 8) {
                fprintf(stderr, "embed_soak: FD leak: base=%d now=%d iter=%u\n", fd0, fd, i);
                lb_shell_free(sh);
                return 1;
            }
        }
    }

    rss = sample_rss_kb();
    fd = sample_fd_count();
    /* Allow growth from fragmentation/caches, but refuse unbounded climb (~2x + 8MiB). */
    if (rss > rss0 * 2 + 8192) {
        fprintf(stderr, "embed_soak: RSS climbed: base=%ldKB end=%ldKB max=%ldKB n=%u\n",
                rss0, rss, rss_max, n);
        lb_shell_free(sh);
        return 1;
    }
    if (fd > fd0 + 8) {
        fprintf(stderr, "embed_soak: FD end leak: base=%d end=%d max=%d\n", fd0, fd, fd_max);
        lb_shell_free(sh);
        return 1;
    }

    lb_shell_free(sh);
    {
        char *rmav[] = {"rm", "-rf", work, NULL};
        int s = sink_fd();
        if (s >= 0) {
            lb_applet_run("rm", 3, rmav, 0, s, s);
            lb_close(s);
        }
    }
    printf("embed_soak ok n=%u rss0=%ldKB rss=%ldKB fd0=%d fd=%d\n", n, rss0, rss, fd0, fd);
    return 0;
}
