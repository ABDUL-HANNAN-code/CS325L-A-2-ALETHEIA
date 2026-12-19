/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "common.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifdef __linux__
#include <linux/fs.h>
#endif

void vlog(const char *level, const char *fmt, ...)
{
    char ts[32];
    now_iso(ts);
    fprintf(stderr, "%s [%s] ", ts, level);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    fflush(stderr);
}

void die(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    exit(1);
}

void *xmalloc(size_t n)
{
    void *p = malloc(n ? n : 1);
    if (!p)
        die("out of memory");
    return p;
}

void *xcalloc(size_t n, size_t size)
{
    void *p = calloc(n ? n : 1, size ? size : 1);
    if (!p)
        die("out of memory");
    return p;
}

char *xstrdup(const char *s)
{
    char *p = strdup(s ? s : "");
    if (!p)
        die("out of memory");
    return p;
}

char *xasprintf(const char *fmt, ...)
{
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0)
        die("formatting failed");
    char *out = xmalloc((size_t)n + 1);
    vsnprintf(out, (size_t)n + 1, fmt, ap2);
    va_end(ap2);
    return out;
}

char *path_join(const char *a, const char *b)
{
    size_t la = strlen(a), lb = strlen(b);
    int slash = la > 0 && a[la - 1] != '/';
    char *out = xmalloc(la + lb + 2);
    memcpy(out, a, la);
    if (slash)
        out[la++] = '/';
    memcpy(out + la, b, lb + 1);
    return out;
}

char *trim(char *s)
{
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')
        s++;
    char *end = s + strlen(s);
    while (end > s && (end[-1] == ' ' || end[-1] == '\t' ||
                       end[-1] == '\r' || end[-1] == '\n'))
        *--end = '\0';
    return s;
}

void sanitize_field(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    if (cap == 0)
        return;
    for (const char *p = src ? src : ""; *p && i + 1 < cap; p++)
        dst[i++] = (*p == '|' || *p == '\n' || *p == '\r') ? ';' : *p;
    dst[i] = '\0';
}

void json_escape(const char *src, char *dst, size_t cap)
{
    size_t i = 0;
    if (cap == 0)
        return;
    for (const unsigned char *p = (const unsigned char *)(src ? src : "");
         *p && i + 6 < cap; p++) {
        switch (*p) {
        case '"':  dst[i++] = '\\'; dst[i++] = '"'; break;
        case '\\': dst[i++] = '\\'; dst[i++] = '\\'; break;
        case '\n': dst[i++] = '\\'; dst[i++] = 'n'; break;
        case '\r': dst[i++] = '\\'; dst[i++] = 'r'; break;
        case '\t': dst[i++] = '\\'; dst[i++] = 't'; break;
        default:
            if (*p < 0x20) {
                i += (size_t)snprintf(dst + i, cap - i, "\\u%04x", *p);
            } else {
                dst[i++] = (char)*p;
            }
        }
    }
    dst[i] = '\0';
}

int mkdir_p(const char *path, mode_t mode)
{
    char *tmp = xstrdup(path);
    size_t len = strlen(tmp);
    while (len > 1 && tmp[len - 1] == '/')
        tmp[--len] = '\0';

    for (char *p = tmp + 1; *p; p++) {
        if (*p != '/')
            continue;
        *p = '\0';
        if (mkdir(tmp, mode) != 0 && errno != EEXIST) {
            free(tmp);
            return -1;
        }
        *p = '/';
    }
    int rc = 0;
    if (mkdir(tmp, mode) != 0 && errno != EEXIST)
        rc = -1;
    free(tmp);
    return rc;
}

void now_iso(char out[32])
{
    time_t t = time(NULL);
    struct tm tm;
    gmtime_r(&t, &tm);
    strftime(out, 32, "%Y-%m-%dT%H:%M:%SZ", &tm);
}

void now_iso_ms(char out[40])
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm;
    gmtime_r(&ts.tv_sec, &tm);
    char base[32];
    strftime(base, sizeof(base), "%Y-%m-%dT%H:%M:%S", &tm);
    snprintf(out, 40, "%s.%03dZ", base, (int)(ts.tv_nsec / 1000000L));
}

int is_block_device(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0)
        return 0;
    return S_ISBLK(st.st_mode);
}

int file_size(const char *path, uint64_t *size)
{
    struct stat st;
    if (stat(path, &st) != 0)
        return -1;
    if (S_ISBLK(st.st_mode)) {
#ifdef __linux__
        int fd = open(path, O_RDONLY);
        if (fd < 0)
            return -1;
        uint64_t bytes = 0;
        int rc = ioctl(fd, BLKGETSIZE64, &bytes);
        close(fd);
        if (rc != 0)
            return -1;
        *size = bytes;
        return 0;
#else
        return -1;
#endif
    }
    if (!S_ISREG(st.st_mode))
        return -1;
    *size = (uint64_t)st.st_size;
    return 0;
}

int same_file(const char *a, const char *b)
{
    struct stat sa, sb;
    if (stat(a, &sa) != 0 || stat(b, &sb) != 0)
        return 0;
    if (sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino)
        return 1;
    char ra[PATH_MAX], rb[PATH_MAX];
    if (realpath(a, ra) && realpath(b, rb) && strcmp(ra, rb) == 0)
        return 1;
    return 0;
}

int write_all(int fd, const void *buf, size_t n)
{
    const char *p = buf;
    while (n > 0) {
        ssize_t w = write(fd, p, n);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

int read_line(int fd, char *buf, size_t cap)
{
    size_t used = 0;
    while (used + 1 < cap) {
        char c;
        ssize_t r = read(fd, &c, 1);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (r == 0)
            break;
        if (c == '\n')
            break;
        buf[used++] = c;
    }
    buf[used] = '\0';
    return (int)used;
}

int parse_fields(char *line, char **fields, int max_fields)
{
    int n = 0;
    char *p = line;
    while (n < max_fields) {
        fields[n++] = p;
        char *bar = strchr(p, '|');
        if (!bar)
            break;
        *bar = '\0';
        p = bar + 1;
    }
    return n;
}

int read_file(const char *path, char *buf, size_t cap)
{
    if (cap == 0)
        return -1;
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    size_t used = 0;
    while (used + 1 < cap) {
        ssize_t r = read(fd, buf + used, cap - 1 - used);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            close(fd);
            return -1;
        }
        if (r == 0)
            break;
        used += (size_t)r;
    }
    close(fd);
    buf[used] = '\0';
    return (int)used;
}

int write_file_atomic(const char *path, const char *data)
{
    char *tmp = xasprintf("%s.tmp.%ld", path, (long)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        free(tmp);
        return -1;
    }
    int rc = write_all(fd, data, strlen(data));
    if (close(fd) != 0)
        rc = -1;
    if (rc != 0 || rename(tmp, path) != 0) {
        unlink(tmp);
        free(tmp);
        return -1;
    }
    free(tmp);
    return 0;
}

pid_t spawn_exec(char *const argv[])
{
    pid_t pid = fork();
    if (pid < 0)
        return -1;
    if (pid == 0) {
        execv(argv[0], argv);
        execvp(argv[0], argv); /* allow bare names found in PATH */
        _exit(127);
    }
    return pid;
}

int wait_pid(pid_t pid, int *status)
{
    int st = 0;
    while (waitpid(pid, &st, 0) < 0) {
        if (errno != EINTR)
            return -1;
    }
    if (status)
        *status = st;
    return 0;
}

int run_command(char *const argv[], int *exit_code)
{
    pid_t pid = spawn_exec(argv);
    if (pid < 0) {
        if (exit_code)
            *exit_code = 127;
        return -1;
    }
    int st = 0;
    if (wait_pid(pid, &st) != 0) {
        if (exit_code)
            *exit_code = 127;
        return -1;
    }
    int code = WIFEXITED(st) ? WEXITSTATUS(st) : 127;
    if (exit_code)
        *exit_code = code;
    return 0;
}

char *self_dir(void)
{
    char buf[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = '\0';
        char *slash = strrchr(buf, '/');
        if (slash) {
            *slash = '\0';
            return xstrdup(buf);
        }
    }
    return xstrdup(".");
}

char *sibling_bin(const char *name)
{
    char *dir = self_dir();
    char *path = path_join(dir, name);
    free(dir);
    if (access(path, X_OK) == 0)
        return path;
    /* Running from a build tree where tools live one directory down. */
    char *parent = xstrdup(path);
    char *slash = strrchr(parent, '/');
    if (slash) {
        *slash = '\0';
        char *alt = path_join(parent, name);
        if (access(alt, X_OK) == 0) {
            free(path);
            free(parent);
            return alt;
        }
        free(alt);
    }
    free(parent);
    free(path);
    const char *env = getenv("ALETHEIA_BIN_DIR");
    if (env && *env)
        return path_join(env, name);
    return xstrdup(name);
}

int ensure_fifo(const char *path, mode_t mode)
{
    if (mkfifo(path, mode) != 0 && errno != EEXIST)
        return -1;
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISFIFO(st.st_mode))
        return -1;
    return 0;
}

int open_fifo_reader(const char *path)
{
    /* O_RDWR keeps a read end alive even when no writer has opened yet. */
    return open(path, O_RDWR | O_NONBLOCK);
}

int open_fifo_writer(const char *path, int timeout_ms)
{
    int waited = 0;
    for (;;) {
        int fd = open(path, O_WRONLY | O_NONBLOCK);
        if (fd >= 0)
            return fd;
        if (errno != ENXIO && errno != ENOENT && errno != EINTR)
            return -1;
        if (waited >= timeout_ms)
            return -1;
        struct timespec ts = { .tv_sec = 0, .tv_nsec = 50 * 1000 * 1000L };
        nanosleep(&ts, NULL);
        waited += 50;
    }
}

int send_fifo_line(const char *path, const char *line, int timeout_ms)
{
    int fd = open_fifo_writer(path, timeout_ms);
    if (fd < 0)
        return -1;
    int rc = write_all(fd, line, strlen(line));
    int saved = errno;
    close(fd);
    errno = saved;
    return rc;
}
