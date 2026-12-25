/*
 * Newlib system call stubs for bare-metal builds.
 * These are required by the C library (libg_nano) on ARM targets.
 * They delegate to the auroraOS POSIX layer where available.
 */
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <stdint.h>

// Bare-metal errno: avoid picolibc's TLS __thread errno which conflicts with
// lwIP's plain global errno (LWIP_PROVIDE_ERRNO=1).
#ifndef ENOMEM
#define ENOMEM 12
#endif
int errno = 0;

/* Forward declarations from posix.hpp */
extern int open(const char* path, int flags, ...);
extern int close(int fd);
extern ssize_t read(int fd, void* buf, size_t len);
extern ssize_t write(int fd, const void* buf, size_t len);
extern off_t lseek(int fd, off_t offset, int whence);

int _close(int fd) {
    return close(fd);
}

int _fstat(int fd, struct stat* st) {
    (void)fd;
    st->st_mode = S_IFCHR;
    return 0;
}

int _gettimeofday(struct timeval* tv, void* tz) {
    (void)tv;
    (void)tz;
    return 0;
}

int _isatty(int fd) {
    (void)fd;
    return 1; /* Assume all fds are terminals */
}

off_t _lseek(int fd, off_t offset, int whence) {
    return lseek(fd, offset, whence);
}

int _read(int fd, char* buf, int len) {
    if (len < 0) {
        return -1;
    }
    return (int)read(fd, buf, (size_t)len);
}

int _write(int fd, const char* buf, int len) {
    if (len < 0) {
        return -1;
    }
    return (int)write(fd, buf, (size_t)len);
}

extern uint32_t _heap_start;
extern uint32_t _heap_end;
static char* _heap_ptr = 0;

void* _sbrk(int incr) {
    if (_heap_ptr == 0) {
        _heap_ptr = (char*)&_heap_start;
    }
    char* prev = _heap_ptr;
    const uintptr_t cur = (uintptr_t)_heap_ptr;
    const uintptr_t start = (uintptr_t)&_heap_start;
    const uintptr_t end = (uintptr_t)&_heap_end;

    // 防止负增量下溢越过 _heap_start，或大增量导致 32 位地址回绕越过 _heap_end。
    if (incr >= 0) {
        const uintptr_t delta = (uintptr_t)incr;
        if (cur > end || delta > (end - cur)) {
            errno = ENOMEM;
            return (void*)-1;
        }
        _heap_ptr = (char*)(cur + delta);
    } else {
        const uintptr_t dec = (uintptr_t)(-(int64_t)incr);
        if (cur < start || dec > (cur - start)) {
            errno = ENOMEM;
            return (void*)-1;
        }
        _heap_ptr = (char*)(cur - dec);
    }
    return prev;
}

void _exit(int status) {
    (void)status;
    while (1) {}
}
