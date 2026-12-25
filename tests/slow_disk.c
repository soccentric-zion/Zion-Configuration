/* LD_PRELOAD shim: a card that is busy with other writes. While the file
 * $SLOW_DISK_ON exists, every operation on a file under $SLOW_DISK_DIR takes
 * $SLOW_DISK_MS more, and its name goes to $SLOW_DISK_LOG. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define MAX_FD 4096
static char tracked[MAX_FD];

#define REAL(name) ((__typeof__(&name))dlsym(RTLD_NEXT, #name))

static int ours(const char* path) {
    const char* dir = getenv("SLOW_DISK_DIR");
    return dir && path && strncmp(path, dir, strlen(dir)) == 0;
}

static void slow(const char* what, const char* path) {
    const char* on = getenv("SLOW_DISK_ON");
    const char* log = getenv("SLOW_DISK_LOG");
    const char* ms = getenv("SLOW_DISK_MS");
    if (!on || access(on, F_OK) != 0) return;
    if (log) {
        char line[512];
        const int n = snprintf(line, sizeof line, "%s %s\n", what, path);
        const int fd = REAL(open)(log, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0600);
        if (fd >= 0) {
            if (REAL(write)(fd, line, (size_t)n) < 0) abort();
            REAL(close)(fd);
        }
    }
    const long wait = ms ? atol(ms) : 500;
    const struct timespec t = {wait / 1000, wait % 1000 * 1000000};
    nanosleep(&t, NULL);
}

static void slow_fd(const char* what, int fd) {
    if (fd >= 0 && fd < MAX_FD && tracked[fd]) slow(what, "");
}

static int opened(int fd, const char* path) {
    if (fd >= 0 && fd < MAX_FD) tracked[fd] = (char)ours(path);
    return fd;
}

#define OPEN(name)                                                   \
    int name(const char* path, int flags, ...) {                     \
        va_list ap;                                                  \
        va_start(ap, flags);                                         \
        const mode_t mode = flags & O_CREAT ? va_arg(ap, mode_t) : 0; \
        va_end(ap);                                                  \
        if (ours(path)) slow("open", path);                          \
        return opened(REAL(name)(path, flags, mode), path);          \
    }
OPEN(open)
OPEN(open64)

#define FOPEN(name)                                  \
    FILE* name(const char* path, const char* mode) { \
        if (ours(path)) slow("fopen", path);         \
        return REAL(name)(path, mode);               \
    }
FOPEN(fopen)
FOPEN(fopen64)

int close(int fd) {
    if (fd >= 0 && fd < MAX_FD) tracked[fd] = 0;
    return REAL(close)(fd);
}
int unlink(const char* path) {
    if (ours(path)) slow("unlink", path);
    return REAL(unlink)(path);
}
int fsync(int fd) {
    slow_fd("sync", fd);
    return REAL(fsync)(fd);
}
int fdatasync(int fd) {
    slow_fd("sync", fd);
    return REAL(fdatasync)(fd);
}
ssize_t write(int fd, const void* data, size_t n) {
    slow_fd("write", fd);
    return REAL(write)(fd, data, n);
}
#define PIO(name, buffer)                                    \
    ssize_t name(int fd, buffer data, size_t n, off_t at) {  \
        slow_fd(#name, fd);                                  \
        return REAL(name)(fd, data, n, at);                  \
    }
PIO(pread, void*)
PIO(pread64, void*)
PIO(pwrite, const void*)
PIO(pwrite64, const void*)
