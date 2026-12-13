#include "lb_pal.h"

#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

struct lb_dir {
    HANDLE h;
    WIN32_FIND_DATAW fd;
    int first;
    int done;
};

struct lb_thread {
    HANDLE h;
    lb_thread_fn fn;
    void *arg;
};

static CRITICAL_SECTION spawn_cs;
static int spawn_cs_ready;
/* C11 TLS — avoid MinGW warning that __declspec(thread) is ignored. */
static _Thread_local char errbuf[160];
static _Thread_local int spawn_missing;

static void set_err(const char *msg) {
    snprintf(errbuf, sizeof(errbuf), "%s", msg ? msg : "error");
}

const char *lb_last_error(void) {
    if (!errbuf[0]) return "error";
    return errbuf;
}

void lb_pal_init(void) {
    if (!spawn_cs_ready) {
        InitializeCriticalSection(&spawn_cs);
        spawn_cs_ready = 1;
    }
}

void lb_pal_set_binary_stdio(void) {
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stderr), _O_BINARY);
}

static wchar_t *utf8_to_wide(const char *s) {
    int n;
    wchar_t *w;
    if (!s) return NULL;
    n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) return NULL;
    w = malloc((size_t)n * sizeof(wchar_t));
    if (!w) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

static char *wide_to_utf8(const wchar_t *w) {
    int n;
    char *s;
    if (!w) return NULL;
    n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (n <= 0) return NULL;
    s = malloc((size_t)n);
    if (!s) return NULL;
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL);
    return s;
}

static void slash_to_backslash(wchar_t *w) {
    for (; *w; w++)
        if (*w == L'/') *w = L'\\';
}

static int is_drive_letter_w(wchar_t c) {
    return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z');
}

/* Build Win32 long-path / UNC form when needed. Input path is UTF-8 with '/'. */
static wchar_t *widen_with_long_prefix(const char *path) {
    wchar_t *raw;
    wchar_t *out;
    size_t len;
    int already_long = 0;
    int device = 0;
    int unc = 0;
    int drive_abs = 0;
    const size_t long_thresh = 240; /* near MAX_PATH; avoid early \\?\ */
    if (!path || !path[0]) return NULL;

    /* //?/C:/... or //?/UNC/... -> \\?\... (normalize UNC tag case) */
    if (path[0] == '/' && path[1] == '/' && path[2] == '?' && path[3] == '/') {
        char buf[LB_PATH_MAX + 8];
        size_t i, o = 0;
        if (strlen(path) + 1 > sizeof(buf)) return NULL;
        buf[o++] = '\\';
        buf[o++] = '\\';
        buf[o++] = '?';
        buf[o++] = '\\';
        i = 4;
        if ((path[i] == 'U' || path[i] == 'u') &&
            (path[i + 1] == 'N' || path[i + 1] == 'n') &&
            (path[i + 2] == 'C' || path[i + 2] == 'c') &&
            (path[i + 3] == '/' || path[i + 3] == '\\')) {
            buf[o++] = 'U';
            buf[o++] = 'N';
            buf[o++] = 'C';
            buf[o++] = '\\';
            i += 4;
        }
        for (; path[i] && o + 1 < sizeof(buf); i++)
            buf[o++] = path[i] == '/' ? '\\' : path[i];
        buf[o] = 0;
        return utf8_to_wide(buf);
    }

    /* //./device — keep device namespace; never wrap as \\?\UNC\.\... */
    if (path[0] == '/' && path[1] == '/' && path[2] == '.' && path[3] == '/') {
        char buf[LB_PATH_MAX];
        size_t i, o = 0;
        if (strlen(path) + 1 > sizeof(buf)) return NULL;
        buf[o++] = '\\';
        buf[o++] = '\\';
        buf[o++] = '.';
        buf[o++] = '\\';
        for (i = 4; path[i] && o + 1 < sizeof(buf); i++)
            buf[o++] = path[i] == '/' ? '\\' : path[i];
        buf[o] = 0;
        return utf8_to_wide(buf);
    }

    raw = utf8_to_wide(path);
    if (!raw) return NULL;
    slash_to_backslash(raw);
    len = wcslen(raw);
    if (len >= 4 && raw[0] == L'\\' && raw[1] == L'\\' && raw[2] == L'?' && raw[3] == L'\\')
        already_long = 1;
    if (len >= 4 && raw[0] == L'\\' && raw[1] == L'\\' && raw[2] == L'.' && raw[3] == L'\\')
        device = 1;
    if (len >= 2 && raw[0] == L'\\' && raw[1] == L'\\' && !already_long && !device) unc = 1;
    if (len >= 3 && is_drive_letter_w(raw[0]) && raw[1] == L':' && (raw[2] == L'\\' || raw[2] == 0))
        drive_abs = 1;

    if (already_long || device) return raw;

    if (unc && len >= long_thresh) {
        /* \\server\share -> \\?\UNC\server\share only when near/over MAX_PATH */
        out = malloc((len + 8 + 1) * sizeof(wchar_t));
        if (!out) {
            free(raw);
            return NULL;
        }
        wcscpy(out, L"\\\\?\\UNC\\");
        wcscat(out, raw + 2);
        free(raw);
        return out;
    }

    if (drive_abs && len >= long_thresh) {
        out = malloc((len + 4 + 1) * sizeof(wchar_t));
        if (!out) {
            free(raw);
            return NULL;
        }
        wcscpy(out, L"\\\\?\\");
        wcscat(out, raw);
        free(raw);
        return out;
    }

    return raw;
}

static int wide_path(const char *path, wchar_t **out) {
    wchar_t *w = widen_with_long_prefix(path);
    if (!w) return -1;
    *out = w;
    return 0;
}

static int fd_from_handle(HANDLE h, int flags) {
    int fdflags = _O_BINARY;
    int fd;
    if ((flags & 3) == LB_O_RDONLY) fdflags |= _O_RDONLY;
    fd = _open_osfhandle((intptr_t)h, fdflags);
    if (fd < 0) {
        CloseHandle(h);
        set_err("open handle failed");
        return -1;
    }
    SetHandleInformation((HANDLE)_get_osfhandle(fd), HANDLE_FLAG_INHERIT, 0);
    return fd;
}

int lb_open(const char *path, int flags, int mode) {
    wchar_t *w;
    DWORD access = 0, disp, attr = FILE_ATTRIBUTE_NORMAL;
    HANDLE h;
    int acc = flags & 3;
    (void)mode;
    if (wide_path(path, &w) != 0) return -1;
    /* Refuse following a final-component symlink when NOFOLLOW is requested. */
    if (flags & LB_O_NOFOLLOW) {
        lb_stat_t st;
        if (lb_lstat(path, &st) == 0 && st.is_lnk) {
            free(w);
            set_err("open would follow symlink");
            return -1;
        }
    }
    if (acc == LB_O_WRONLY) access = GENERIC_WRITE;
    else if (acc == LB_O_RDWR) access = GENERIC_READ | GENERIC_WRITE;
    else access = GENERIC_READ;
    if (flags & LB_O_APPEND) access |= FILE_APPEND_DATA;
    if (flags & LB_O_CREAT) {
        if (flags & LB_O_TRUNC) disp = CREATE_ALWAYS;
        else disp = OPEN_ALWAYS;
    } else if (flags & LB_O_TRUNC) {
        disp = TRUNCATE_EXISTING;
    } else {
        disp = OPEN_EXISTING;
    }
    h = CreateFileW(w, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    NULL, disp, attr, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) {
        set_err("open failed");
        return -1;
    }
    if (flags & LB_O_APPEND) {
        SetFilePointer(h, 0, NULL, FILE_END);
    }
    return fd_from_handle(h, flags);
}

int lb_read(int fd, void *buf, size_t n) {
    int r = _read(fd, buf, (unsigned)n);
    if (r < 0) set_err("read failed");
    return r;
}

int lb_write(int fd, const void *buf, size_t n) {
    int w = _write(fd, buf, (unsigned)n);
    if (w < 0) set_err("write failed");
    return w;
}

int lb_close(int fd) {
    if (fd < 0) return 0;
    return _close(fd);
}

int lb_dup(int fd) {
    int n = _dup(fd);
    if (n < 0) set_err("dup failed");
    else SetHandleInformation((HANDLE)_get_osfhandle(n), HANDLE_FLAG_INHERIT, 0);
    return n;
}

static int64_t filetime_to_unix(FILETIME ft) {
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    if (u.QuadPart < 116444736000000000ULL) return 0;
    return (int64_t)((u.QuadPart - 116444736000000000ULL) / 10000000ULL);
}

static void fill_from_attr(DWORD attr, DWORD size_hi, DWORD size_lo, FILETIME mt, int link, lb_stat_t *st) {
    st->size = ((int64_t)size_hi << 32) | size_lo;
    st->mtime = filetime_to_unix(mt);
    st->is_dir = (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
    st->is_lnk = link;
    st->is_reg = !st->is_dir && !link;
    st->readonly = (attr & FILE_ATTRIBUTE_READONLY) != 0;
    st->mode = st->is_dir ? LB_S_IFDIR : (link ? LB_S_IFLNK : LB_S_IFREG);
    st->mode |= st->readonly ? 0444 : 0666;
    if (st->is_dir) st->mode |= 0111;
    st->ino = 0;
    st->nlink = 1;
    st->uid = 0;
    st->gid = 0;
    st->dev = 0;
}

static int stat_common(const char *path, lb_stat_t *st, int follow) {
    wchar_t *w;
    WIN32_FILE_ATTRIBUTE_DATA ad;
    DWORD attr;
    int link = 0;
    if (wide_path(path, &w) != 0) return -1;
    attr = GetFileAttributesW(w);
    if (attr == INVALID_FILE_ATTRIBUTES) {
        free(w);
        set_err("stat failed");
        return -1;
    }
    if (attr & FILE_ATTRIBUTE_REPARSE_POINT) link = 1;
    if (!follow && link) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(w, &fd);
        free(w);
        if (h == INVALID_HANDLE_VALUE) {
            set_err("stat failed");
            return -1;
        }
        FindClose(h);
        fill_from_attr(fd.dwFileAttributes, fd.nFileSizeHigh, fd.nFileSizeLow, fd.ftLastWriteTime, 1, st);
        return 0;
    }
    if (follow && link) {
        HANDLE h = CreateFileW(w, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
        BY_HANDLE_FILE_INFORMATION info;
        free(w);
        if (h == INVALID_HANDLE_VALUE) {
            set_err("stat failed");
            return -1;
        }
        if (!GetFileInformationByHandle(h, &info)) {
            CloseHandle(h);
            set_err("stat failed");
            return -1;
        }
        CloseHandle(h);
        fill_from_attr(info.dwFileAttributes, info.nFileSizeHigh, info.nFileSizeLow, info.ftLastWriteTime, 0, st);
        return 0;
    }
    if (!GetFileAttributesExW(w, GetFileExInfoStandard, &ad)) {
        free(w);
        set_err("stat failed");
        return -1;
    }
    free(w);
    fill_from_attr(ad.dwFileAttributes, ad.nFileSizeHigh, ad.nFileSizeLow, ad.ftLastWriteTime, link, st);
    return 0;
}

int lb_stat(const char *path, lb_stat_t *st) { return stat_common(path, st, 1); }
int lb_lstat(const char *path, lb_stat_t *st) { return stat_common(path, st, 0); }

int lb_unlink(const char *path) {
    wchar_t *w;
    DWORD attr;
    int rc;
    if (wide_path(path, &w) != 0) return -1;
    attr = GetFileAttributesW(w);
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY))
        rc = RemoveDirectoryW(w) ? 0 : -1;
    else
        rc = DeleteFileW(w) ? 0 : -1;
    free(w);
    if (rc != 0) set_err("unlink failed");
    return rc;
}

int lb_rename(const char *from, const char *to) {
    wchar_t *a, *b;
    int rc;
    if (wide_path(from, &a) != 0) return -1;
    if (wide_path(to, &b) != 0) {
        free(a);
        return -1;
    }
    rc = MoveFileExW(a, b, MOVEFILE_REPLACE_EXISTING) ? 0 : -1;
    free(a);
    free(b);
    if (rc != 0) set_err("rename failed");
    return rc;
}

int lb_mkdir(const char *path) {
    wchar_t *w;
    int rc;
    if (wide_path(path, &w) != 0) return -1;
    rc = CreateDirectoryW(w, NULL) ? 0 : -1;
    free(w);
    if (rc != 0) set_err("mkdir failed");
    return rc;
}

int lb_rmdir(const char *path) {
    wchar_t *w;
    int rc;
    if (wide_path(path, &w) != 0) return -1;
    rc = RemoveDirectoryW(w) ? 0 : -1;
    free(w);
    if (rc != 0) set_err("rmdir failed");
    return rc;
}

int lb_touch(const char *path) {
    wchar_t *w;
    HANDLE h;
    FILETIME ft;
    DWORD attr;
    if (wide_path(path, &w) != 0) return -1;
    attr = GetFileAttributesW(w);
    if (attr == INVALID_FILE_ATTRIBUTES) {
        h = CreateFileW(w, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                        CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        free(w);
        if (h == INVALID_HANDLE_VALUE) {
            set_err("touch failed");
            return -1;
        }
        CloseHandle(h);
        return 0;
    }
    h = CreateFileW(w, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) {
        set_err("touch failed");
        return -1;
    }
    GetSystemTimeAsFileTime(&ft);
    if (!SetFileTime(h, NULL, NULL, &ft)) {
        CloseHandle(h);
        set_err("touch failed");
        return -1;
    }
    CloseHandle(h);
    return 0;
}

lb_dir_t *lb_opendir(const char *path) {
    lb_dir_t *d;
    wchar_t *w;
    size_t len;
    wchar_t *pat;
    if (wide_path(path, &w) != 0) return NULL;
    len = wcslen(w);
    pat = malloc((len + 3) * sizeof(wchar_t));
    if (!pat) {
        free(w);
        return NULL;
    }
    memcpy(pat, w, (len + 1) * sizeof(wchar_t));
    free(w);
    if (len && pat[len - 1] != L'\\') {
        pat[len++] = L'\\';
        pat[len] = 0;
    }
    pat[len++] = L'*';
    pat[len] = 0;
    d = calloc(1, sizeof(*d));
    if (!d) {
        free(pat);
        return NULL;
    }
    d->h = FindFirstFileW(pat, &d->fd);
    free(pat);
    if (d->h == INVALID_HANDLE_VALUE) {
        set_err("opendir failed");
        free(d);
        return NULL;
    }
    d->first = 1;
    return d;
}

int lb_readdir(lb_dir_t *dir, lb_dirent_t *ent) {
    if (!dir || !ent || dir->done) return 0;
    for (;;) {
        if (!dir->first) {
            if (!FindNextFileW(dir->h, &dir->fd)) {
                dir->done = 1;
                return 0;
            }
        }
        dir->first = 0;
        if (wcscmp(dir->fd.cFileName, L".") == 0 || wcscmp(dir->fd.cFileName, L"..") == 0) continue;
        {
            char *u = wide_to_utf8(dir->fd.cFileName);
            if (!u) return -1;
            snprintf(ent->name, sizeof(ent->name), "%s", u);
            free(u);
        }
        return 1;
    }
}

int lb_closedir(lb_dir_t *dir) {
    if (!dir) return 0;
    if (dir->h != INVALID_HANDLE_VALUE) FindClose(dir->h);
    free(dir);
    return 0;
}

int lb_pipe(int fds[2]) {
    SECURITY_ATTRIBUTES sa;
    HANDLE rd, wr;
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = FALSE;
    if (!CreatePipe(&rd, &wr, &sa, 0)) {
        set_err("pipe failed");
        return -1;
    }
    fds[0] = fd_from_handle(rd, LB_O_RDONLY);
    fds[1] = fd_from_handle(wr, LB_O_WRONLY);
    if (fds[0] < 0 || fds[1] < 0) {
        if (fds[0] >= 0) lb_close(fds[0]);
        else CloseHandle(wr);
        return -1;
    }
    return 0;
}

static int has_slash(const char *s) {
    for (; *s; s++)
        if (*s == '/' || *s == '\\') return 1;
    return 0;
}

static int file_exists_w(const wchar_t *w) {
    DWORD a = GetFileAttributesW(w);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static int try_exe(const char *base, char *out, size_t n) {
    wchar_t *w;
    if (strlen(base) + 5 >= n) return -1;
    snprintf(out, n, "%s", base);
    if (wide_path(out, &w) != 0) return -1;
    if (file_exists_w(w)) {
        free(w);
        return 0;
    }
    free(w);
    snprintf(out, n, "%s.exe", base);
    if (wide_path(out, &w) != 0) return -1;
    if (file_exists_w(w)) {
        free(w);
        return 0;
    }
    free(w);
    return -1;
}

static int is_drive_letter_c(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static int is_path_sep_c(char c) {
    return c == '/' || c == '\\';
}

/* Join dir+name with a single '/', slashify; do not double separators. */
static int join_under(const char *dir, const char *name, char *out, size_t n) {
    size_t dl, nl, o = 0, i;
    if (!name || !out || n == 0) return -1;
    dl = dir ? strlen(dir) : 0;
    nl = strlen(name);
    if (dl + nl + 2 > n) return -1;
    if (dl) {
        memcpy(out, dir, dl);
        o = dl;
        while (o > 1 && is_path_sep_c(out[o - 1])) {
            if (o == 3 && out[1] == ':') break; /* keep X:/ */
            o--;
        }
        if (o == 0 || !is_path_sep_c(out[o - 1])) out[o++] = '/';
    }
    memcpy(out + o, name, nl + 1);
    for (i = 0; out[i]; i++) {
        if (out[i] == '\\') out[i] = '/';
    }
    return 0;
}

static int find_exec(const char *name, const char *const *envp, const char *cwd, char *out, size_t n) {
    const char *path = NULL;
    int i;
    char cand[LB_PATH_MAX];
    if (has_slash(name) ||
        (is_drive_letter_c(name[0]) && name[1] == ':')) {
        char tmp[LB_PATH_MAX];
        int abs = (name[0] == '/' || name[0] == '\\' ||
                   (is_drive_letter_c(name[0]) && name[1] == ':' &&
                    (name[2] == '/' || name[2] == '\\' || name[2] == 0)));
        int drive_rel = (is_drive_letter_c(name[0]) && name[1] == ':' && name[2] &&
                         name[2] != '/' && name[2] != '\\');
        if (abs) {
            snprintf(tmp, sizeof(tmp), "%s", name);
        } else if (drive_rel && cwd && is_drive_letter_c(cwd[0]) && cwd[1] == ':' &&
                   ((name[0] | 32) == (cwd[0] | 32))) {
            /* Same-drive D:foo → join under logical cwd. */
            if (join_under(cwd, name + 2, tmp, sizeof(tmp)) != 0) return -1;
        } else if (drive_rel) {
            /* Other drive or no cwd: leave as D:foo for Win32 process drive cwd. */
            snprintf(tmp, sizeof(tmp), "%s", name);
        } else if (join_under(cwd ? cwd : ".", name, tmp, sizeof(tmp)) != 0) {
            return -1;
        }
        for (i = 0; tmp[i]; i++) {
            if (tmp[i] == '\\') tmp[i] = '/';
        }
        return try_exe(tmp, out, n);
    }
    if (envp) {
        for (i = 0; envp[i]; i++) {
            if (_strnicmp(envp[i], "PATH=", 5) == 0) {
                path = envp[i] + 5;
                break;
            }
        }
    }
    if (!path) {
        wchar_t buf[32768];
        DWORD got = GetEnvironmentVariableW(L"PATH", buf, 32768);
        if (got > 0 && got < 32768) {
            char *u = wide_to_utf8(buf);
            if (u) {
                const char *p = u;
                if (cwd && join_under(cwd, name, cand, sizeof(cand)) == 0 &&
                    try_exe(cand, out, n) == 0) {
                    free(u);
                    return 0;
                }
                while (*p) {
                    const char *sep = strchr(p, ';');
                    size_t len = sep ? (size_t)(sep - p) : strlen(p);
                    char base[LB_PATH_MAX];
                    if (len > 0 && len < sizeof(base)) {
                        memcpy(base, p, len);
                        base[len] = 0;
                        if (join_under(base, name, cand, sizeof(cand)) == 0 &&
                            try_exe(cand, out, n) == 0) {
                            free(u);
                            return 0;
                        }
                    }
                    if (!sep) break;
                    p = sep + 1;
                }
                free(u);
            }
        }
        return -1;
    }
    {
        const char *p = path;
        if (cwd && join_under(cwd, name, cand, sizeof(cand)) == 0 && try_exe(cand, out, n) == 0)
            return 0;
        while (*p) {
            const char *sep = strchr(p, ';');
            size_t len = sep ? (size_t)(sep - p) : strlen(p);
            char base[LB_PATH_MAX];
            if (len > 0 && len < sizeof(base)) {
                memcpy(base, p, len);
                base[len] = 0;
                if (join_under(base, name, cand, sizeof(cand)) == 0 && try_exe(cand, out, n) == 0)
                    return 0;
            }
            if (!sep) break;
            p = sep + 1;
        }
    }
    return -1;
}

static void append_quoted(char *dst, size_t cap, size_t *len, const char *arg) {
    size_t i;
    int need = 0;
    if (!arg[0]) need = 1;
    for (i = 0; arg[i]; i++) {
        if (arg[i] == ' ' || arg[i] == '\t' || arg[i] == '"') need = 1;
    }
    if (*len + 1 >= cap) return;
    if (!need) {
        for (i = 0; arg[i] && *len + 1 < cap; i++) dst[(*len)++] = arg[i];
        dst[*len] = 0;
        return;
    }
    dst[(*len)++] = '"';
    for (i = 0; arg[i] && *len + 2 < cap; i++) {
        if (arg[i] == '"') {
            dst[(*len)++] = '\\';
            dst[(*len)++] = '"';
        } else if (arg[i] == '\\') {
            size_t bs = 0;
            while (arg[i] == '\\') {
                bs++;
                i++;
            }
            if (arg[i] == '"' || arg[i] == 0) {
                size_t k;
                for (k = 0; k < bs * 2 && *len + 1 < cap; k++) dst[(*len)++] = '\\';
                if (arg[i] == '"') {
                    if (*len + 2 < cap) {
                        dst[(*len)++] = '\\';
                        dst[(*len)++] = '"';
                    }
                } else {
                    i--;
                }
            } else {
                size_t k;
                i--;
                for (k = 0; k < bs && *len + 1 < cap; k++) dst[(*len)++] = '\\';
            }
        } else {
            dst[(*len)++] = arg[i];
        }
    }
    if (*len + 1 < cap) dst[(*len)++] = '"';
    dst[*len] = 0;
}

static HANDLE dup_inherit(int fd) {
    HANDLE src, dup = NULL;
    if (fd < 0) return GetStdHandle(STD_INPUT_HANDLE);
    src = (HANDLE)_get_osfhandle(fd);
    if (src == INVALID_HANDLE_VALUE) return INVALID_HANDLE_VALUE;
    if (!DuplicateHandle(GetCurrentProcess(), src, GetCurrentProcess(), &dup, 0, TRUE, DUPLICATE_SAME_ACCESS))
        return INVALID_HANDLE_VALUE;
    return dup;
}

static wchar_t *build_env_block(const char *const *envp) {
    size_t total = 1;
    int i;
    wchar_t *block, *p;
    if (!envp) return NULL;
    for (i = 0; envp[i]; i++) {
        int n = MultiByteToWideChar(CP_UTF8, 0, envp[i], -1, NULL, 0);
        if (n <= 0) return NULL;
        total += (size_t)n;
    }
    total += 1;
    block = calloc(total, sizeof(wchar_t));
    if (!block) return NULL;
    p = block;
    for (i = 0; envp[i]; i++) {
        int n = MultiByteToWideChar(CP_UTF8, 0, envp[i], -1, p, (int)(total - (size_t)(p - block)));
        if (n <= 0) {
            free(block);
            return NULL;
        }
        p += n;
    }
    *p = 0;
    return block;
}

int lb_spawn_not_found(void) { return spawn_missing; }

int lb_spawn(const lb_spawn_opts_t *opts, lb_proc_t *out_proc) {
    char exe[LB_PATH_MAX];
    char cmdline[32768];
    size_t clen = 0;
    int i;
    int in_fd, out_fd, err_fd;
    HANDLE hin, hout, herr;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    wchar_t *wcmd, *wexe, *wcwd = NULL, *wenv = NULL;
    BOOL ok;
    spawn_missing = 0;
    if (!opts || !opts->argv || !opts->argv[0] || !out_proc) return -1;
    if (!spawn_cs_ready) lb_pal_init();
    if (find_exec(opts->argv[0], opts->envp, opts->cwd, exe, sizeof(exe)) != 0) {
        spawn_missing = 1;
        set_err("not found");
        return -1;
    }
    cmdline[0] = 0;
    for (i = 0; opts->argv[i]; i++) {
        if (i) {
            if (clen + 1 < sizeof(cmdline)) cmdline[clen++] = ' ';
            cmdline[clen] = 0;
        }
        append_quoted(cmdline, sizeof(cmdline), &clen, opts->argv[i]);
    }
    in_fd = opts->fd_in >= 0 ? opts->fd_in : opts->inherit_in;
    out_fd = opts->fd_out >= 0 ? opts->fd_out : opts->inherit_out;
    err_fd = opts->fd_err >= 0 ? opts->fd_err : opts->inherit_err;
    hin = dup_inherit(in_fd);
    hout = dup_inherit(out_fd);
    herr = dup_inherit(err_fd);
    if (hin == INVALID_HANDLE_VALUE || hout == INVALID_HANDLE_VALUE || herr == INVALID_HANDLE_VALUE) {
        set_err("dup handle failed");
        return -1;
    }
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = hin;
    si.hStdOutput = hout;
    si.hStdError = herr;
    wcmd = utf8_to_wide(cmdline);
    wexe = widen_with_long_prefix(exe);
    if (opts->cwd) wcwd = widen_with_long_prefix(opts->cwd);
    if (opts->envp) wenv = build_env_block(opts->envp);
    EnterCriticalSection(&spawn_cs);
    ok = CreateProcessW(wexe, wcmd, NULL, NULL, TRUE, CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW,
                        wenv, wcwd, &si, &pi);
    LeaveCriticalSection(&spawn_cs);
    CloseHandle(hin);
    CloseHandle(hout);
    CloseHandle(herr);
    free(wcmd);
    free(wexe);
    free(wcwd);
    free(wenv);
    if (!ok) {
        set_err("spawn failed");
        return -1;
    }
    CloseHandle(pi.hThread);
    out_proc->handle = (intptr_t)pi.hProcess;
    out_proc->id = (int)pi.dwProcessId;
    return 0;
}

int lb_wait(lb_proc_t *proc, int *status) {
    DWORD code = 1;
    HANDLE h;
    if (!proc) return -1;
    h = (HANDLE)proc->handle;
    WaitForSingleObject(h, INFINITE);
    GetExitCodeProcess(h, &code);
    CloseHandle(h);
    proc->handle = 0;
    if (status) *status = (int)code;
    return 0;
}

int lb_wait_pid(lb_proc_t *proc, int *status, int nohang) {
    DWORD code = 1;
    HANDLE h;
    DWORD wr;
    if (!proc || !proc->handle) return -1;
    h = (HANDLE)proc->handle;
    wr = WaitForSingleObject(h, nohang ? 0 : INFINITE);
    if (wr == WAIT_TIMEOUT) return 0;
    if (wr != WAIT_OBJECT_0) return -1;
    GetExitCodeProcess(h, &code);
    CloseHandle(h);
    proc->handle = 0;
    if (status) *status = (int)code;
    return 1;
}

int lb_isatty(int fd) { return _isatty(fd); }
void lb_sleep_ms(unsigned ms) {
    Sleep(ms);
}

long long lb_now_ms(void) { return (long long)GetTickCount64(); }

int lb_getpid(void) { return (int)GetCurrentProcessId(); }

static int win_umask = 0;

int lb_umask(int mask, int set) {
    int prev = win_umask;
    if (set) win_umask = mask;
    return prev;
}

int lb_setpgid(int pid, int pgid) {
    (void)pid;
    (void)pgid;
    return 0;
}
int lb_tcgetpgrp(int fd) {
    (void)fd;
    return 0;
}
int lb_tcsetpgrp(int fd, int pgrp) {
    (void)fd;
    (void)pgrp;
    return 0;
}
int lb_kill(int pid, int sig) {
    HANDLE h;
    (void)sig;
    h = OpenProcess(PROCESS_TERMINATE, FALSE, (DWORD)pid);
    if (!h) return -1;
    TerminateProcess(h, 1);
    CloseHandle(h);
    return 0;
}
int lb_kill_group(int pid, int sig) { return lb_kill(pid, sig); }

int lb_getcwd(char *buf, size_t n) {
    wchar_t w[LB_PATH_MAX];
    char *u;
    size_t i;
    DWORD got = GetCurrentDirectoryW(LB_PATH_MAX, w);
    if (got == 0 || got >= LB_PATH_MAX) {
        set_err("getcwd failed");
        return -1;
    }
    u = wide_to_utf8(w);
    if (!u) return -1;
    if (strlen(u) + 1 > n) {
        free(u);
        return -1;
    }
    memcpy(buf, u, strlen(u) + 1);
    free(u);
    for (i = 0; buf[i]; i++)
        if (buf[i] == '\\') buf[i] = '/';
    return 0;
}

char **lb_env_snapshot(void) {
    wchar_t *block = GetEnvironmentStringsW();
    wchar_t *p;
    int n = 0, i = 0;
    char **out;
    if (!block) return NULL;
    for (p = block; *p; p += wcslen(p) + 1) n++;
    out = calloc((size_t)n + 1, sizeof(char *));
    if (!out) {
        FreeEnvironmentStringsW(block);
        return NULL;
    }
    for (p = block; *p; p += wcslen(p) + 1) {
        out[i] = wide_to_utf8(p);
        if (!out[i]) {
            lb_env_free(out);
            FreeEnvironmentStringsW(block);
            return NULL;
        }
        i++;
    }
    FreeEnvironmentStringsW(block);
    return out;
}

void lb_env_free(char **env) {
    int i;
    if (!env) return;
    for (i = 0; env[i]; i++) free(env[i]);
    free(env);
}

static unsigned __stdcall thread_tramp(void *arg) {
    lb_thread_t *t = arg;
    t->fn(t->arg);
    return 0;
}

int lb_thread_create(lb_thread_t **out, lb_thread_fn fn, void *arg) {
    lb_thread_t *t = calloc(1, sizeof(*t));
    uintptr_t h;
    if (!t) return -1;
    t->fn = fn;
    t->arg = arg;
    h = _beginthreadex(NULL, 0, thread_tramp, t, 0, NULL);
    if (!h) {
        free(t);
        set_err("thread create failed");
        return -1;
    }
    t->h = (HANDLE)h;
    *out = t;
    return 0;
}

int lb_thread_join(lb_thread_t *thread) {
    if (!thread) return 0;
    WaitForSingleObject(thread->h, INFINITE);
    CloseHandle(thread->h);
    free(thread);
    return 0;
}

#include <tlhelp32.h>

static int win_unsupported(void) {
    set_err("not supported");
    return -1;
}

int lb_chmod(const char *path, unsigned mode) {
    wchar_t *w;
    DWORD attr;
    if (wide_path(path, &w) != 0) return -1;
    attr = GetFileAttributesW(w);
    if (attr == INVALID_FILE_ATTRIBUTES) {
        free(w);
        set_err("chmod failed");
        return -1;
    }
    if (mode & 0222) attr &= ~FILE_ATTRIBUTE_READONLY;
    else attr |= FILE_ATTRIBUTE_READONLY;
    if (!SetFileAttributesW(w, attr)) {
        free(w);
        set_err("chmod failed");
        return -1;
    }
    free(w);
    return 0;
}

int lb_chown(const char *path, int uid, int gid) {
    (void)path; (void)uid; (void)gid;
    return win_unsupported();
}
int lb_lookup_user(const char *name, int *uid, int *gid) {
    (void)name; (void)uid; (void)gid;
    return win_unsupported();
}
int lb_lookup_group(const char *name, int *gid) {
    (void)name; (void)gid;
    return win_unsupported();
}

int lb_link(const char *target, const char *name) {
    wchar_t *a, *b;
    int ok;
    if (wide_path(target, &a) != 0) return -1;
    if (wide_path(name, &b) != 0) {
        free(a);
        return -1;
    }
    ok = CreateHardLinkW(b, a, NULL);
    free(a);
    free(b);
    if (!ok) {
        set_err("link failed");
        return -1;
    }
    return 0;
}

int lb_symlink(const char *target, const char *name) {
    wchar_t *a, *b;
    DWORD flags = 0x2; /* SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE */
    DWORD attr;
    int ok;
    if (wide_path(target, &a) != 0) return -1;
    if (wide_path(name, &b) != 0) {
        free(a);
        return -1;
    }
    attr = GetFileAttributesW(a);
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) flags |= 1;
    ok = CreateSymbolicLinkW(b, a, flags & ~0x2u);
    if (!ok) ok = CreateSymbolicLinkW(b, a, flags);
    free(a);
    free(b);
    if (!ok) {
        set_err("symlink failed");
        return -1;
    }
    return 0;
}

int lb_mknod(const char *path, unsigned mode, unsigned major, unsigned minor) {
    (void)path; (void)mode; (void)major; (void)minor;
    return win_unsupported();
}
int lb_mount(const char *src, const char *dst, const char *fstype, unsigned long flags, const char *data) {
    (void)src; (void)dst; (void)fstype; (void)flags; (void)data;
    return win_unsupported();
}
int lb_umount(const char *path) { (void)path; return win_unsupported(); }
int lb_umount2(const char *path, int flags) { (void)path; (void)flags; return win_unsupported(); }
int lb_mount_move(const char *from, const char *to) { (void)from; (void)to; return win_unsupported(); }
int lb_mounts(char *buf, size_t n) { (void)buf; (void)n; return win_unsupported(); }
int lb_chroot(const char *path) { (void)path; return win_unsupported(); }
int lb_pivot_root(const char *new_root, const char *put_old) { (void)new_root; (void)put_old; return win_unsupported(); }
int lb_chdir_path(const char *path) { (void)path; return win_unsupported(); }
int lb_insmod(const char *path, const char *params) { (void)path; (void)params; return win_unsupported(); }
int lb_rmmod(const char *name) { (void)name; return win_unsupported(); }
int lb_losetup(const char *dev, const char *file, int attach) { (void)dev; (void)file; (void)attach; return win_unsupported(); }
int lb_losetup_list(char *buf, size_t n) { (void)buf; (void)n; return win_unsupported(); }
int lb_sync(void) { return 0; }
int lb_reboot(int action) { (void)action; return win_unsupported(); }
int lb_dmesg(char *buf, size_t n) { (void)buf; (void)n; return win_unsupported(); }

int lb_ps_list(lb_ps_t **out, int *count) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W pe;
    lb_ps_t *list = NULL;
    int n = 0, cap = 0;
    if (snap == INVALID_HANDLE_VALUE) {
        set_err("cannot list processes");
        return -1;
    }
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            char *name;
            if (n == cap) {
                int nc = cap ? cap * 2 : 32;
                lb_ps_t *nl = realloc(list, (size_t)nc * sizeof(lb_ps_t));
                if (!nl) {
                    free(list);
                    CloseHandle(snap);
                    return -1;
                }
                list = nl;
                cap = nc;
            }
            name = wide_to_utf8(pe.szExeFile);
            list[n].pid = (int)pe.th32ProcessID;
            list[n].ppid = (int)pe.th32ParentProcessID;
            snprintf(list[n].name, sizeof(list[n].name), "%s", name ? name : "");
            free(name);
            n++;
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    *out = list;
    *count = n;
    return 0;
}

void lb_ps_free(lb_ps_t *list) { free(list); }

int lb_hostname(char *buf, size_t n, const char *set) {
    DWORD len = (DWORD)n;
    if (set) return win_unsupported();
    if (!GetComputerNameA(buf, &len)) {
        set_err("hostname failed");
        return -1;
    }
    return 0;
}

int lb_meminfo(unsigned long *total_kb, unsigned long *avail_kb) {
    (void)total_kb; (void)avail_kb;
    return win_unsupported();
}
int lb_uptime(double *seconds) { (void)seconds; return win_unsupported(); }
int lb_ifconfig_list(char *buf, size_t n) {
    if (buf && n) snprintf(buf, n, "lo\n");
    return 0;
}
int lb_ifconfig_set(const char *name, const char *addr, int up) {
    (void)name; (void)addr; (void)up;
    return win_unsupported();
}
int lb_ip_addr_add(const char *name, const char *addr) {
    (void)name; (void)addr;
    return win_unsupported();
}
int lb_ip_addr_del(const char *name, const char *addr) {
    (void)name; (void)addr;
    return win_unsupported();
}
int lb_ip_route(char *buf, size_t n) { (void)buf; (void)n; return win_unsupported(); }
int lb_dhcp(const char *iface, char *out, size_t n) { (void)iface; (void)out; (void)n; return win_unsupported(); }
int lb_ping(const char *host, int count, char *out, size_t n) {
    (void)host; (void)count; (void)out; (void)n;
    return win_unsupported();
}
int lb_wait_any(int *pid, int *status) { (void)pid; (void)status; return win_unsupported(); }

int lb_self_exe(char *buf, size_t n) {
    wchar_t w[LB_PATH_MAX];
    char *u;
    DWORD got = GetModuleFileNameW(NULL, w, LB_PATH_MAX);
    if (got == 0 || got >= LB_PATH_MAX) {
        set_err("cannot find executable");
        return -1;
    }
    u = wide_to_utf8(w);
    if (!u) return -1;
    snprintf(buf, n, "%s", u);
    free(u);
    return 0;
}

int lb_readlink(const char *path, char *buf, size_t n) {
    wchar_t *w;
    HANDLE h;
    unsigned char raw[16384];
    DWORD got = 0;
    typedef struct {
        ULONG ReparseTag;
        USHORT ReparseDataLength;
        USHORT Reserved;
        USHORT SubstituteNameOffset;
        USHORT SubstituteNameLength;
        USHORT PrintNameOffset;
        USHORT PrintNameLength;
        ULONG Flags;
        WCHAR PathBuffer[1];
    } lb_reparse_t;
    lb_reparse_t *rp = (lb_reparse_t *)raw;
    WCHAR *name;
    int chars;
    char *u;
    if (wide_path(path, &w) != 0) return -1;
    h = CreateFileW(w, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                    FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) {
        set_err("readlink failed");
        return -1;
    }
    if (!DeviceIoControl(h, 0x000900A8, NULL, 0, raw, sizeof(raw), &got, NULL)) {
        CloseHandle(h);
        set_err("readlink failed");
        return -1;
    }
    CloseHandle(h);
    name = (WCHAR *)((char *)rp->PathBuffer + rp->PrintNameOffset);
    chars = rp->PrintNameLength / (int)sizeof(WCHAR);
    if (chars <= 0) {
        name = (WCHAR *)((char *)rp->PathBuffer + rp->SubstituteNameOffset);
        chars = rp->SubstituteNameLength / (int)sizeof(WCHAR);
    }
    if (chars < 0) chars = 0;
    {
        WCHAR tmp[LB_PATH_MAX];
        if (chars >= LB_PATH_MAX) chars = LB_PATH_MAX - 1;
        memcpy(tmp, name, (size_t)chars * sizeof(WCHAR));
        tmp[chars] = 0;
        u = wide_to_utf8(tmp);
    }
    if (!u) return -1;
    snprintf(buf, n, "%s", u);
    free(u);
    for (got = 0; buf[got]; got++) {
        if (buf[got] == '\\') buf[got] = '/';
    }
    return 0;
}

int lb_realpath(const char *path, char *buf, size_t n) {
    wchar_t *w;
    wchar_t full[LB_PATH_MAX];
    char *u;
    DWORD got;
    if (wide_path(path, &w) != 0) return -1;
    got = GetFullPathNameW(w, LB_PATH_MAX, full, NULL);
    free(w);
    if (got == 0 || got >= LB_PATH_MAX) {
        set_err("realpath failed");
        return -1;
    }
    u = wide_to_utf8(full);
    if (!u) return -1;
    snprintf(buf, n, "%s", u);
    free(u);
    for (got = 0; buf[got]; got++) {
        if (buf[got] == '\\') buf[got] = '/';
    }
    return 0;
}

int lb_fs_usage(const char *path, unsigned long *total_kb, unsigned long *avail_kb) {
    wchar_t *w;
    ULARGE_INTEGER avail, total, freeb;
    if (wide_path(path, &w) != 0) return -1;
    if (!GetDiskFreeSpaceExW(w, &avail, &total, &freeb)) {
        free(w);
        set_err("df failed");
        return -1;
    }
    free(w);
    if (total_kb) *total_kb = (unsigned long)(total.QuadPart / 1024);
    if (avail_kb) *avail_kb = (unsigned long)(avail.QuadPart / 1024);
    return 0;
}

int lb_identity(int *uid, int *euid, int *gid, int *egid, char *user, size_t n) {
    DWORD len = (DWORD)n;
    if (uid) *uid = 0;
    if (euid) *euid = 0;
    if (gid) *gid = 0;
    if (egid) *egid = 0;
    if (user && n) {
        if (!GetUserNameA(user, &len)) snprintf(user, n, "user");
    }
    return 0;
}

int lb_ttyname(int fd, char *buf, size_t n) {
    if (!_isatty(fd)) {
        set_err("not a tty");
        return -1;
    }
    snprintf(buf, n, "CON");
    return 0;
}

int lb_stty_show(int fd, char *buf, size_t n) {
    (void)fd;
    if (!buf || n == 0) return -1;
    snprintf(buf, n, "echo=1\n");
    return 0;
}
int lb_stty_set(int fd, const char *op) { (void)fd; (void)op; return 0; }
int lb_term_size(int fd, int *rows, int *cols) {
    (void)fd;
    if (rows) *rows = 25;
    if (cols) *cols = 80;
    return 0;
}
int lb_setsid(void) { return win_unsupported(); }
int lb_ctty_attach(void) { return 0; }
int lb_groups(char *buf, size_t n) {
    char user[128];
    DWORD len = sizeof(user);
    if (!GetUserNameA(user, &len)) snprintf(user, sizeof(user), "user");
    snprintf(buf, n, "%s\n", user);
    return 0;
}
int lb_ignore_hup(void) { return 0; }
int lb_nice(int inc) { (void)inc; return 0; }
int lb_lsmod(char *buf, size_t n) { (void)buf; (void)n; return win_unsupported(); }
int lb_set_epoch(long long epoch) { (void)epoch; return win_unsupported(); }
int lb_hwclock(int op, char *buf, size_t n) { (void)op; (void)buf; (void)n; return win_unsupported(); }
int lb_syslog(const char *msg) { (void)msg; return win_unsupported(); }
int lb_route_add(const char *dest, const char *gw, const char *dev) {
    (void)dest; (void)gw; (void)dev;
    return win_unsupported();
}
int lb_route_del(const char *dest, const char *gw, const char *dev) {
    (void)dest; (void)gw; (void)dev;
    return win_unsupported();
}
int lb_http_get(const char *url, char **body, size_t *len) {
    (void)url; (void)body; (void)len;
    return win_unsupported();
}
int lb_tcp_relay(const char *host, int port, int listen_mode, int fd_in, int fd_out) {
    (void)host; (void)port; (void)listen_mode; (void)fd_in; (void)fd_out;
    return win_unsupported();
}

int lb_mkfifo(const char *path, unsigned mode) {
    (void)path;
    (void)mode;
    return win_unsupported();
}

int lb_truncate(const char *path, long long size) {
    int fd = lb_open(path, LB_O_RDWR, 0);
    HANDLE h;
    LARGE_INTEGER li;
    if (fd < 0) {
        fd = lb_open(path, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0666);
        if (fd < 0) return -1;
    }
    h = (HANDLE)_get_osfhandle(fd);
    li.QuadPart = size;
    if (!SetFilePointerEx(h, li, NULL, FILE_BEGIN) || !SetEndOfFile(h)) {
        lb_close(fd);
        set_err("truncate failed");
        return -1;
    }
    lb_close(fd);
    return 0;
}

int lb_fsync_path(const char *path) {
    int fd = lb_open(path, LB_O_RDWR, 0);
    HANDLE h;
    if (fd < 0) fd = lb_open(path, LB_O_RDONLY, 0);
    if (fd < 0) return -1;
    h = (HANDLE)_get_osfhandle(fd);
    if (!FlushFileBuffers(h)) {
        lb_close(fd);
        set_err("fsync failed");
        return -1;
    }
    lb_close(fd);
    return 0;
}

int lb_nproc(void) {
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    if (info.dwNumberOfProcessors < 1) return 1;
    return (int)info.dwNumberOfProcessors;
}

int lb_hostid(char *buf, size_t n) {
    char name[128];
    DWORD len = sizeof(name);
    unsigned long id = 0;
    size_t i;
    if (!GetComputerNameA(name, &len)) snprintf(name, sizeof(name), "host");
    for (i = 0; name[i]; i++) id = id * 33u + (unsigned char)name[i];
    snprintf(buf, n, "%08lx", id & 0xffffffffUL);
    return 0;
}

int lb_arch(char *buf, size_t n) {
#if defined(__x86_64__) || defined(_M_X64)
    snprintf(buf, n, "x86_64");
#elif defined(__aarch64__) || defined(_M_ARM64)
    snprintf(buf, n, "aarch64");
#elif defined(__i386__) || defined(_M_IX86)
    snprintf(buf, n, "i686");
#else
    snprintf(buf, n, "unknown");
#endif
    return 0;
}

void lb_sleep_us(unsigned us) {
    Sleep((us + 999u) / 1000u);
}

int lb_fallocate(const char *path, long long size) {
    return lb_truncate(path, size);
}

static DWORD term_saved_in;
static DWORD term_saved_out;
static HANDLE term_saved_hin;
static HANDLE term_saved_hout;
static int term_have_saved;

int lb_term_save(int fd) {
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    HANDLE hout = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode;
    term_have_saved = 0;
    if (h == INVALID_HANDLE_VALUE) return 0;
    if (!GetConsoleMode(h, &mode)) return 0;
    term_saved_in = mode;
    term_saved_hin = h;
    term_saved_hout = hout;
    if (hout && hout != INVALID_HANDLE_VALUE && GetConsoleMode(hout, &mode))
        term_saved_out = mode;
    else
        term_saved_out = 0;
    term_have_saved = 1;
    return 0;
}

int lb_term_raw(int fd) {
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    HANDLE hout = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode;
    if (h == INVALID_HANDLE_VALUE) return 0;
    if (!GetConsoleMode(h, &mode)) return 0;
    mode &= ~(DWORD)(ENABLE_ECHO_INPUT | ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT);
    mode |= ENABLE_VIRTUAL_TERMINAL_INPUT;
    SetConsoleMode(h, mode);
    if (hout && hout != INVALID_HANDLE_VALUE && GetConsoleMode(hout, &mode)) {
        mode |= ENABLE_VIRTUAL_TERMINAL_PROCESSING;
        SetConsoleMode(hout, mode);
    }
    return 0;
}

int lb_term_restore(int fd) {
    (void)fd;
    if (!term_have_saved) return 0;
    if (term_saved_hin) SetConsoleMode(term_saved_hin, term_saved_in);
    if (term_saved_hout && term_saved_hout != INVALID_HANDLE_VALUE && term_saved_out)
        SetConsoleMode(term_saved_hout, term_saved_out);
    term_have_saved = 0;
    return 0;
}

int lb_procinfo_list(lb_procinfo_t **out, int *count) {
    lb_ps_t *ps = NULL;
    lb_procinfo_t *list = NULL;
    int n = 0, i;
    if (lb_ps_list(&ps, &n) != 0) return -1;
    if (n) {
        list = calloc((size_t)n, sizeof(*list));
        if (!list) {
            lb_ps_free(ps);
            return -1;
        }
    }
    for (i = 0; i < n; i++) {
        list[i].pid = ps[i].pid;
        list[i].ppid = ps[i].ppid;
        list[i].state = '?';
        snprintf(list[i].name, sizeof(list[i].name), "%s", ps[i].name);
    }
    lb_ps_free(ps);
    *out = list;
    *count = n;
    return 0;
}

void lb_procinfo_free(lb_procinfo_t *list) { free(list); }

int lb_pid_exists(int pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    if (!h) return 0;
    CloseHandle(h);
    return 1;
}

int lb_proc_cwd(int pid, char **out) {
    char buf[LB_PATH_MAX];
    if (pid != (int)GetCurrentProcessId()) return win_unsupported();
    if (!GetCurrentDirectoryA(sizeof(buf), buf)) return win_unsupported();
    *out = malloc(strlen(buf) + 1);
    if (!*out) return -1;
    strcpy(*out, buf);
    return 0;
}

int lb_proc_maps(int pid, char **out) {
    (void)pid; (void)out;
    return win_unsupported();
}

int lb_proc_fds(int pid, char **out) {
    (void)pid; (void)out;
    return win_unsupported();
}

int lb_fuser_path(const char *path, int *pids, int cap, int *count) {
    (void)path; (void)pids; (void)cap; (void)count;
    return win_unsupported();
}

int lb_renice(int pid, int value) {
    (void)pid; (void)value;
    return win_unsupported();
}

int lb_taskset(int pid, int set, unsigned long *mask) {
    (void)pid; (void)set; (void)mask;
    return win_unsupported();
}

int lb_ionice(int pid, int *cls, int *prio) {
    (void)pid; (void)cls; (void)prio;
    return win_unsupported();
}

int lb_chrt(int pid, int *policy, int *prio) {
    (void)pid; (void)policy; (void)prio;
    return win_unsupported();
}

int lb_sysctl_get(const char *name, char *buf, size_t n) {
    (void)name; (void)buf; (void)n;
    return win_unsupported();
}

int lb_sysctl_set(const char *name, const char *value) {
    (void)name; (void)value;
    return win_unsupported();
}

int lb_sysctl_list(char *buf, size_t n) {
    (void)buf; (void)n;
    return win_unsupported();
}

int lb_loadavg(double *a, double *b, double *c) {
    if (a) *a = 0;
    if (b) *b = 0;
    if (c) *c = 0;
    return 0;
}

int lb_cpu_stat(unsigned long *user, unsigned long *nicev, unsigned long *sys, unsigned long *idle) {
    if (user) *user = 0;
    if (nicev) *nicev = 0;
    if (sys) *sys = 0;
    if (idle) *idle = 0;
    return 0;
}

int lb_diskstats(char *buf, size_t n) {
    if (buf && n) buf[0] = 0;
    return 0;
}

int lb_who_list(char *buf, size_t n) {
    char user[128];
    DWORD len = sizeof(user);
    if (!buf || n == 0) return -1;
    if (!GetUserNameA(user, &len)) snprintf(user, sizeof(user), "user");
    snprintf(buf, n, "%s\n", user);
    return 0;
}

int lb_last_list(char *buf, size_t n) {
    if (buf && n) buf[0] = 0;
    return 0;
}

void lb_text_free(char *text) { free(text); }

long long lb_seek(int fd, long long off, int whence) {
    long long r = _lseeki64(fd, off, whence);
    if (r < 0) {
        set_err("seek failed");
        return -1;
    }
    return r;
}

int lb_is_mountpoint(const char *path) {
    wchar_t *w;
    wchar_t full[MAX_PATH];
    DWORD n;
    if (wide_path(path, &w) != 0) return -1;
    n = GetFullPathNameW(w, MAX_PATH, full, NULL);
    free(w);
    if (n == 0 || n >= MAX_PATH) {
        set_err("path failed");
        return -1;
    }
    if (full[0] && full[1] == L':' && (full[2] == L'\\' || full[2] == L'/') && full[3] == 0) return 1;
    if (full[0] && full[1] == L':' && full[2] == 0) return 1;
    return 0;
}

int lb_swapon(const char *path, int enable) {
    (void)path;
    (void)enable;
    set_err("unsupported");
    return -1;
}

int lb_swap_list(char *buf, size_t n) {
    if (buf && n) buf[0] = 0;
    return 0;
}

int lb_block_bytes(const char *path, unsigned long long *bytes) {
    lb_stat_t st;
    if (lb_stat(path, &st) != 0) return -1;
    if (bytes) *bytes = (unsigned long long)st.size;
    return 0;
}

int lb_list_blocks(char *buf, size_t n) {
    if (buf && n) buf[0] = 0;
    return 0;
}

int lb_fstrim(const char *path) {
    lb_stat_t st;
    if (lb_stat(path, &st) != 0) return -1;
    return 0;
}

int lb_blkdiscard(const char *path) {
    lb_stat_t st;
    if (lb_stat(path, &st) != 0) return -1;
    return 0;
}

int lb_file_flags(const char *path, unsigned *flags, int set) {
    (void)path;
    (void)flags;
    (void)set;
    set_err("unsupported");
    return -1;
}

int lb_eject(const char *path) {
    (void)path;
    set_err("unsupported");
    return -1;
}

int lb_freeramdisk(const char *path) {
    lb_stat_t st;
    if (lb_stat(path, &st) != 0) return -1;
    return 0;
}

static int winsock_ready;

static int winsock_init(void) {
    WSADATA wsa;
    if (winsock_ready) return 0;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        set_err("winsock failed");
        return -1;
    }
    winsock_ready = 1;
    return 0;
}

int lb_resolve(const char *host, int ipv6, char *out, size_t n) {
    struct addrinfo hints, *res = NULL, *p;
    size_t used = 0;
    if (!host || !out || n == 0) return -1;
    out[0] = 0;
    if (winsock_init() != 0) return -1;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = ipv6 ? AF_INET6 : AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res) {
        set_err("unknown host");
        return -1;
    }
    for (p = res; p; p = p->ai_next) {
        char addr[128];
        int wrote;
        addr[0] = 0;
        if (p->ai_family == AF_INET) {
            struct sockaddr_in *in = (struct sockaddr_in *)p->ai_addr;
            inet_ntop(AF_INET, &in->sin_addr, addr, sizeof(addr));
        } else if (p->ai_family == AF_INET6) {
            struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)p->ai_addr;
            inet_ntop(AF_INET6, &in6->sin6_addr, addr, sizeof(addr));
        }
        if (!addr[0]) continue;
        wrote = snprintf(out + used, n - used, "%s\n", addr);
        if (wrote < 0 || used + (size_t)wrote + 1 >= n) break;
        used += (size_t)wrote;
    }
    freeaddrinfo(res);
    return out[0] ? 0 : -1;
}

int lb_tcp_connect(const char *host, int port) {
    struct addrinfo hints, *res = NULL;
    char portbuf[16];
    SOCKET s;
    int fd;
    if (!host || winsock_init() != 0) return -1;
    snprintf(portbuf, sizeof(portbuf), "%d", port);
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, portbuf, &hints, &res) != 0 || !res) {
        set_err("unknown host");
        return -1;
    }
    s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == INVALID_SOCKET || connect(s, res->ai_addr, (int)res->ai_addrlen) != 0) {
        if (s != INVALID_SOCKET) closesocket(s);
        freeaddrinfo(res);
        set_err("connect failed");
        return -1;
    }
    freeaddrinfo(res);
    fd = _open_osfhandle((intptr_t)s, _O_RDWR | _O_BINARY);
    if (fd < 0) {
        closesocket(s);
        set_err("socket handle failed");
        return -1;
    }
    return fd;
}

int lb_tcp_listen(const char *host, int port, int *bound_port) {
    SOCKET s;
    struct sockaddr_in addr;
    int alen = sizeof(addr);
    int yes = 1;
    int fd;
    if (winsock_init() != 0) return -1;
    s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == INVALID_SOCKET) {
        set_err("socket failed");
        return -1;
    }
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&yes, sizeof(yes));
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((unsigned short)port);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    (void)host;
    if (bind(s, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(s, 8) != 0) {
        closesocket(s);
        set_err("listen failed");
        return -1;
    }
    if (getsockname(s, (struct sockaddr *)&addr, &alen) == 0 && bound_port) *bound_port = ntohs(addr.sin_port);
    else if (bound_port) *bound_port = port;
    fd = _open_osfhandle((intptr_t)s, _O_RDWR | _O_BINARY);
    if (fd < 0) {
        closesocket(s);
        return -1;
    }
    return fd;
}

int lb_tcp_accept(int fd) {
    SOCKET s = (SOCKET)_get_osfhandle(fd);
    SOCKET c = accept(s, NULL, NULL);
    int nfd;
    if (c == INVALID_SOCKET) {
        set_err("accept failed");
        return -1;
    }
    nfd = _open_osfhandle((intptr_t)c, _O_RDWR | _O_BINARY);
    if (nfd < 0) {
        closesocket(c);
        return -1;
    }
    return nfd;
}

int lb_udp_exchange(const char *host, int port, const void *req, size_t reqn, void *rep, size_t repn, int timeout_ms) {
    struct addrinfo hints, *res = NULL;
    char portbuf[16];
    SOCKET s;
    DWORD tv;
    int r;
    if (!host || !req || !rep || winsock_init() != 0) return -1;
    snprintf(portbuf, sizeof(portbuf), "%d", port);
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host, portbuf, &hints, &res) != 0 || !res) {
        set_err("unknown host");
        return -1;
    }
    s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == INVALID_SOCKET) {
        freeaddrinfo(res);
        return -1;
    }
    tv = timeout_ms > 0 ? (DWORD)timeout_ms : 1000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
    sendto(s, (const char *)req, (int)reqn, 0, res->ai_addr, (int)res->ai_addrlen);
    r = recv(s, (char *)rep, (int)repn, 0);
    closesocket(s);
    freeaddrinfo(res);
    if (r < 0) {
        set_err("timeout");
        return -1;
    }
    return r;
}

int lb_net_table(const char *name, char *buf, size_t n) {
    (void)name;
    if (buf && n) buf[0] = 0;
    return 0;
}

int lb_ping6(const char *host, int count, char *out, size_t n) {
    (void)host;
    (void)count;
    if (out && n) out[0] = 0;
    set_err("unsupported");
    return -1;
}

int lb_ulimit(int which, long long *value, int set) {
    (void)which;
    (void)set;
    if (value && !set) *value = 256;
    return 0;
}

int lb_times(double *user, double *sys) {
    if (user) *user = 0;
    if (sys) *sys = 0;
    return 0;
}

int lb_vt_switch(int n) {
    (void)n;
    set_err("unsupported");
    return -1;
}

int lb_vt_dealloc(int n) {
    (void)n;
    set_err("unsupported");
    return -1;
}

int lb_fgconsole(int *n) {
    (void)n;
    set_err("unsupported");
    return -1;
}

int lb_kbd_mode(int set, int *mode) {
    (void)set;
    (void)mode;
    set_err("unsupported");
    return -1;
}

int lb_console_beep(int freq, int ms) {
    (void)freq;
    (void)ms;
    return 0;
}

int lb_setuid(int uid) {
    (void)uid;
    return 0;
}

int lb_setgid(int gid) {
    (void)gid;
    return 0;
}

int lb_flock_fd(int fd, int shared, int unlock, int nonblock) {
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    OVERLAPPED ov;
    DWORD flags = 0;
    memset(&ov, 0, sizeof(ov));
    if (h == INVALID_HANDLE_VALUE) {
        set_err("bad fd");
        return -1;
    }
    if (unlock) {
        if (!UnlockFileEx(h, 0, 0xffffffffu, 0xffffffffu, &ov)) {
            set_err("unlock failed");
            return -1;
        }
        return 0;
    }
    if (!shared) flags |= LOCKFILE_EXCLUSIVE_LOCK;
    if (nonblock) flags |= LOCKFILE_FAIL_IMMEDIATELY;
    if (!LockFileEx(h, flags, 0, 0xffffffffu, 0xffffffffu, &ov)) {
        set_err("lock failed");
        return -1;
    }
    return 0;
}

int lb_xattr_list(const char *path, char *buf, size_t n, int nofollow) {
    (void)path; (void)nofollow;
    if (buf && n) buf[0] = 0;
    return 0;
}

int lb_xattr_get(const char *path, const char *name, void *buf, size_t n, int nofollow) {
    char stream[LB_PATH_MAX];
    int fd, r;
    (void)nofollow;
    snprintf(stream, sizeof(stream), "%s:%s", path, name ? name : "");
    fd = lb_open(stream, LB_O_RDONLY, 0);
    if (fd < 0) return -1;
    r = lb_read(fd, buf, n);
    lb_close(fd);
    return r;
}

int lb_xattr_set(const char *path, const char *name, const void *buf, size_t n, int nofollow) {
    char stream[LB_PATH_MAX];
    int fd, rc;
    (void)nofollow;
    snprintf(stream, sizeof(stream), "%s:%s", path, name ? name : "");
    fd = lb_open(stream, LB_O_WRONLY | LB_O_CREAT | LB_O_TRUNC, 0666);
    if (fd < 0) return -1;
    rc = lb_write(fd, buf, n) < 0 ? -1 : 0;
    lb_close(fd);
    return rc;
}

int lb_xattr_remove(const char *path, const char *name, int nofollow) {
    char stream[LB_PATH_MAX];
    (void)nofollow;
    snprintf(stream, sizeof(stream), "%s:%s", path, name ? name : "");
    return lb_unlink(stream);
}

int lb_junction(const char *target, const char *name) {
    return lb_symlink(target, name);
}

int lb_random(void *buf, size_t n) {
    unsigned char *p = buf;
    size_t i;
    static unsigned seed;
    if (!seed) seed = (unsigned)GetTickCount() ^ (unsigned)GetCurrentProcessId();
    for (i = 0; i < n; i++) {
        seed = seed * 1664525u + 1013904223u;
        p[i] = (unsigned char)(seed >> 16);
    }
    return 0;
}

long long lb_epoch_sec(void) {
    FILETIME ft;
    ULARGE_INTEGER u;
    GetSystemTimeAsFileTime(&ft);
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    if (u.QuadPart < 116444736000000000ULL) return 0;
    return (long long)((u.QuadPart - 116444736000000000ULL) / 10000000ULL);
}

int lb_utime(const char *path, long long atime, long long mtime) {
    wchar_t *w;
    HANDLE h;
    FILETIME fa, fm;
    ULARGE_INTEGER ua, um;
    if (wide_path(path, &w) != 0) return -1;
    h = CreateFileW(w, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) {
        set_err("utime failed");
        return -1;
    }
    ua.QuadPart = (unsigned long long)atime * 10000000ULL + 116444736000000000ULL;
    um.QuadPart = (unsigned long long)mtime * 10000000ULL + 116444736000000000ULL;
    fa.dwLowDateTime = ua.LowPart;
    fa.dwHighDateTime = ua.HighPart;
    fm.dwLowDateTime = um.LowPart;
    fm.dwHighDateTime = um.HighPart;
    if (!SetFileTime(h, NULL, &fa, &fm)) {
        CloseHandle(h);
        set_err("utime failed");
        return -1;
    }
    CloseHandle(h);
    return 0;
}

int lb_file_times(const char *path, long long *atime, long long *mtime, long long *ctime) {
    lb_stat_t st;
    if (lb_stat(path, &st) != 0) return -1;
    if (atime) *atime = st.mtime;
    if (mtime) *mtime = st.mtime;
    if (ctime) *ctime = st.mtime;
    return 0;
}

int lb_sysfs_list(const char *kind, char *buf, size_t n) {
    (void)kind;
    if (buf && n) buf[0] = 0;
    set_err("unsupported");
    return -1;
}

int lb_mesg(int set, int *enabled) {
    (void)set;
    if (enabled) *enabled = 1;
    return 0;
}

int lb_drop_priv(void) { return 0; }
int lb_is_elevated(void) { return 0; }

int lb_partprobe(const char *path) {
    lb_stat_t st;
    if (lb_stat(path, &st) != 0) return -1;
    return 0;
}

int lb_fsfreeze(const char *path, int freeze) {
    (void)path; (void)freeze;
    set_err("unsupported");
    return -1;
}

int lb_fdflush(const char *path) {
    lb_stat_t st;
    if (lb_stat(path, &st) != 0) return -1;
    return 0;
}

int lb_setarch(int bits) { (void)bits; return 0; }
int lb_personality_bits(void) { return 64; }

int lb_unshare(int flags) {
    (void)flags;
    set_err("unsupported");
    return -1;
}

int lb_nsenter(int pid, int flags) {
    (void)pid; (void)flags;
    set_err("unsupported");
    return -1;
}

int lb_ipcs_list(char *buf, size_t n) {
    if (buf && n) snprintf(buf, n, "no sysvipc objects\n");
    return 0;
}

int lb_ipcrm(const char *kind, int id) {
    (void)kind; (void)id;
    set_err("unsupported");
    return -1;
}

int lb_adjtimex(char *buf, size_t n, int set, long offset) {
    (void)set; (void)offset;
    snprintf(buf, n, "offset 0 freq 0 status 0\n");
    return 0;
}

int lb_rfkill_list(char *buf, size_t n) {
    return lb_sysfs_list("rfkill", buf, n);
}

int lb_runlevel(char *buf, size_t n) {
    snprintf(buf, n, "unknown\n");
    return 0;
}

int lb_wall(const char *msg) { (void)msg; return 0; }

int lb_fs_info(const char *path, unsigned long *total_kb, unsigned long *avail_kb,
               unsigned long *inodes, unsigned long *ifree, char *type, size_t typen) {
    wchar_t *w;
    ULARGE_INTEGER avail, total, freeb;
    char root[8] = "C:\\";
    char fsname[64];
    if (wide_path(path, &w) != 0) return -1;
    if (!GetDiskFreeSpaceExW(w, &avail, &total, &freeb)) {
        free(w);
        set_err("df failed");
        return -1;
    }
    if (w[0] && w[1] == L':') {
        root[0] = (char)w[0];
    }
    free(w);
    if (total_kb) *total_kb = (unsigned long)(total.QuadPart / 1024);
    if (avail_kb) *avail_kb = (unsigned long)(avail.QuadPart / 1024);
    if (inodes) *inodes = 0;
    if (ifree) *ifree = 0;
    fsname[0] = 0;
    GetVolumeInformationA(root, NULL, 0, NULL, NULL, NULL, fsname, sizeof(fsname));
    if (type && typen) snprintf(type, typen, "%s", fsname[0] ? fsname : "fs");
    return 0;
}

int lb_group_ids(char *buf, size_t n) {
    if (!buf || n == 0) return -1;
    snprintf(buf, n, "0");
    return 0;
}

int lb_group_name(int gid, char *buf, size_t n) {
    char user[128];
    DWORD len = sizeof(user);
    (void)gid;
    if (!buf || n == 0) return -1;
    if (!GetUserNameA(user, &len)) snprintf(user, sizeof(user), "user");
    snprintf(buf, n, "%s", user);
    return 0;
}

int lb_wait_io(int sock, int other, int timeout_ms, int *sock_ready, int *other_ready) {
    fd_set rf;
    struct timeval tv;
    SOCKET s = sock >= 0 ? (SOCKET)_get_osfhandle(sock) : INVALID_SOCKET;
    int rc;
    FD_ZERO(&rf);
    if (sock >= 0) FD_SET(s, &rf);
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    rc = select(0, &rf, NULL, NULL, timeout_ms < 0 ? NULL : &tv);
    if (sock_ready) *sock_ready = rc > 0;
    if (other_ready) *other_ready = 0;
    if (other >= 0) {
        HANDLE h = (HANDLE)_get_osfhandle(other);
        DWORD avail = 0;
        if (PeekNamedPipe(h, NULL, 0, NULL, &avail, NULL) && avail > 0) {
            if (other_ready) *other_ready = 1;
        } else if (GetFileType(h) == FILE_TYPE_DISK) {
            if (other_ready) *other_ready = 1;
        } else if (!*sock_ready) {
            DWORD wait = WaitForSingleObject(h, timeout_ms > 0 ? (DWORD)timeout_ms : 50);
            if (wait == WAIT_OBJECT_0 && other_ready) *other_ready = 1;
        }
    }
    return rc < 0 ? -1 : 0;
}

int lb_sock_read(int fd, void *buf, size_t n) {
    SOCKET s = (SOCKET)_get_osfhandle(fd);
    int r = recv(s, buf, (int)n, 0);
    if (r < 0) set_err("recv failed");
    return r;
}

int lb_sock_write(int fd, const void *buf, size_t n) {
    SOCKET s = (SOCKET)_get_osfhandle(fd);
    const char *p = buf;
    size_t left = n;
    while (left) {
        int w = send(s, p, (int)left, 0);
        if (w <= 0) return -1;
        p += w;
        left -= (size_t)w;
    }
    return 0;
}

int lb_http_get_ex(const char *url, char **body, size_t *len, const char *extra, int timeout_ms,
                   long long offset, int *status_out, char *location, size_t location_n) {
    (void)extra;
    (void)timeout_ms;
    (void)offset;
    if (status_out) *status_out = 0;
    if (location && location_n) location[0] = 0;
    return lb_http_get(url, body, len);
}

int lb_http_get_opt(const char *url, char **body, size_t *len, const char *extra, int timeout_ms,
                    long long offset) {
    return lb_http_get_ex(url, body, len, extra, timeout_ms, offset, NULL, NULL, 0);
}

int lb_nc_relay(const char *host, int port, int listen_mode, int udp, int local_port, int timeout_ms,
                int probe, int fd_in, int fd_out) {
    (void)udp; (void)local_port; (void)timeout_ms;
    if (probe) {
        int fd;
        if (listen_mode) return -1;
        fd = lb_tcp_connect(host, port);
        if (fd < 0) return -1;
        lb_close(fd);
        return 0;
    }
    return lb_tcp_relay(host, port, listen_mode, fd_in, fd_out);
}

int lb_seed_random(const void *buf, size_t n) { (void)buf; (void)n; return 0; }
