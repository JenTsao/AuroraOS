#include "posix.hpp"
#include "vfs.hpp"
#include "task.hpp"
#include "semaphore.hpp"
#include "audit.hpp"
#include "syscall_validator.hpp"

#include "syscall.hpp"

// POSIX 函数实现 — 签名与 newlib <unistd.h> 声明保持一致
// open() 为 variadic，lseek 用 off_t，usleep 用 useconds_t

extern "C" {

#ifndef AURORA_HOST_TEST
#include <stdarg.h>
#include <sys/types.h> // off_t, useconds_t

int open(const char* path, int flags, ...) {
    // 审计与 VFS 路径校验（DS-06）：对用户态任务逐字节校验直至 '\0'（上限 256 字节），
    // 校验失败时必须立即中止并置 EFAULT，绝不把非法指针继续传入 VfsManager::open()。
    bool path_readable = (path != nullptr);
    if (path_readable) {
        TaskControlBlock* audit_cur = Scheduler::instance().get_current_tcb();
        // 仅约束 User 特权任务的指针来源（Kernel 任务可访问内核数据段/堆，
        // 且 ota 等内核组件以内核字符串调用 open()）。
        if (audit_cur && audit_cur->privilege == static_cast<uint32_t>(TaskPrivilege::User)) {
            constexpr size_t MAX_PATH_CHECK = 256u;
            bool found_nul = false;
            for (size_t i = 0; i < MAX_PATH_CHECK; ++i) {
                if (!auroraos::kernel::SyscallValidator::validate_user_ptr(path + i, 1, audit_cur, false)) {
                    break;
                }
                if (path[i] == '\0') {
                    found_nul = true;
                    break;
                }
            }
            path_readable = found_nul;
        }
    }
    if (!path_readable) {
        AUDIT_HOOK_OPEN(nullptr, -1, flags);
        errno = EFAULT;
        return -1;
    }

#ifdef CONFIG_VFS
    int res = VfsManager::instance().open(path, flags);
    AUDIT_HOOK_OPEN(path, res, flags);
    if (res < 0) {
        errno = ENOENT;
        return -1;
    }
    return res;
#else
    AUDIT_HOOK_OPEN(path, -1, flags);
    errno = ENOSYS;
    return -1;
#endif
}

int close(int fd) {
#ifdef CONFIG_VFS
    int ret = VfsManager::instance().close(fd);
    AUDIT_HOOK_CLOSE(fd, ret);
    if (ret < 0) {
        errno = EBADF;
        return -1;
    }
    return 0;
#else
    (void)fd;
    AUDIT_HOOK_CLOSE(fd, -1);
    errno = ENOSYS;
    return -1;
#endif
}

ssize_t read(int fd, void* buf, size_t count) {
    if (count > 0) {
        TaskControlBlock* cur = Scheduler::instance().get_current_tcb();
        if (!buf || (cur && cur->privilege == static_cast<uint32_t>(TaskPrivilege::User) &&
                     !auroraos::kernel::SyscallValidator::validate_user_ptr(buf, count, cur, true))) {
            AUDIT_HOOK_READ(fd, -1);
            errno = EFAULT;
            return -1;
        }
    }
#ifdef CONFIG_VFS
    int res = VfsManager::instance().read(fd, static_cast<char*>(buf), count);
    AUDIT_HOOK_READ(fd, res);
    if (res < 0) {
        errno = EIO;
        return -1;
    }
    return res;
#else
    (void)fd;
    (void)buf;
    (void)count;
    AUDIT_HOOK_READ(fd, -1);
    errno = ENOSYS;
    return -1;
#endif
}

ssize_t write(int fd, const void* buf, size_t count) {
    if (count > 0) {
        TaskControlBlock* cur = Scheduler::instance().get_current_tcb();
        if (!buf || (cur && cur->privilege == static_cast<uint32_t>(TaskPrivilege::User) &&
                     !auroraos::kernel::SyscallValidator::validate_user_ptr(buf, count, cur, false))) {
            AUDIT_HOOK_WRITE(fd, -1);
            errno = EFAULT;
            return -1;
        }
    }
#ifdef CONFIG_VFS
    int res = VfsManager::instance().write(fd, static_cast<const char*>(buf), count);
    AUDIT_HOOK_WRITE(fd, res);
    if (res < 0) {
        errno = EIO;
        return -1;
    }
    return res;
#else
    (void)fd;
    (void)buf;
    (void)count;
    AUDIT_HOOK_WRITE(fd, -1);
    errno = ENOSYS;
    return -1;
#endif
}

int ioctl(int fd, int request, void* arg) {
    if (arg != nullptr) {
        TaskControlBlock* cur = Scheduler::instance().get_current_tcb();
        if (cur && cur->privilege == static_cast<uint32_t>(TaskPrivilege::User) &&
            !auroraos::kernel::SyscallValidator::validate_user_ptr(arg, 1u, cur, false)) {
            errno = EFAULT;
            return -1;
        }
    }
#ifdef CONFIG_VFS
    int res = VfsManager::instance().ioctl(fd, request, arg);
    if (res < 0) {
        errno = EINVAL;
        return -1;
    }
    return res;
#else
    (void)fd;
    (void)request;
    (void)arg;
    errno = ENOSYS;
    return -1;
#endif
}

off_t lseek(int fd, off_t offset, int whence) {
#ifdef CONFIG_VFS
    int res = VfsManager::instance().lseek(fd, offset, whence);
    if (res < 0) {
        errno = EINVAL;
        return -1;
    }
    return res;
#else
    (void)fd;
    (void)offset;
    (void)whence;
    errno = ENOSYS;
    return -1;
#endif
}

unsigned int sleep(unsigned int seconds) {
    // SyscallDispatcher::handle_sleep 单次上限 600000ms (600s)；超长休眠分片执行，
    // 避免 seconds > 600 被内核拒绝而 0 延迟静默返回。
    constexpr uint32_t kMaxChunkSec = 600u;
    while (seconds > 0) {
        const uint32_t chunk = (seconds > kMaxChunkSec) ? kMaxChunkSec : seconds;
        sys_sleep(chunk * 1000u);
        seconds -= chunk;
    }
    return 0;
}

int usleep(useconds_t usec) {
    if (usec == 0) {
        return 0;
    }
    uint32_t ms = static_cast<uint32_t>((static_cast<uint64_t>(usec) + 999ULL) / 1000ULL);
    constexpr uint32_t kMaxChunkMs = 600000u;
    while (ms > 0) {
        const uint32_t chunk = (ms > kMaxChunkMs) ? kMaxChunkMs : ms;
        sys_sleep(chunk);
        ms -= chunk;
    }
    return 0;
}
#endif

constexpr size_t MAX_POSIX_SEMAPHORES = 16;
struct PosixSemSlot {
    Semaphore sem;
    bool in_use = false;
};
static PosixSemSlot s_posix_sem_pool[MAX_POSIX_SEMAPHORES];

static PosixSemSlot* find_posix_sem_slot(void* handle) {
    if (!handle) {
        return nullptr;
    }
    Semaphore* s = static_cast<Semaphore*>(handle);
    for (size_t i = 0; i < MAX_POSIX_SEMAPHORES; ++i) {
        if (&s_posix_sem_pool[i].sem == s && s_posix_sem_pool[i].in_use) {
            return &s_posix_sem_pool[i];
        }
    }
    return nullptr;
}

int sem_init(sem_t* sem, int pshared, unsigned int value) {
    (void)pshared;
    if (!sem || value > 0x7FFFFFFFu) {
        errno = EINVAL;
        return -1;
    }

    IrqGuard guard;
    for (size_t i = 0; i < MAX_POSIX_SEMAPHORES; i++) {
        if (!s_posix_sem_pool[i].in_use) {
            s_posix_sem_pool[i].in_use = true;
            s_posix_sem_pool[i].sem.init(static_cast<int>(value));
            *sem = &s_posix_sem_pool[i].sem;
            return 0;
        }
    }
    errno = ENOSPC;
    *sem = nullptr;
    return -1;
}

int sem_wait(sem_t* sem) {
    if (!sem || !*sem) {
        errno = EINVAL;
        return -1;
    }
    Semaphore* s = nullptr;
    {
        IrqGuard guard;
        PosixSemSlot* slot = find_posix_sem_slot(*sem);
        if (!slot) {
            errno = EINVAL;
            return -1;
        }
        s = &slot->sem;
    }
    if (!s->wait()) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

int sem_trywait(sem_t* sem) {
    if (!sem || !*sem) {
        errno = EINVAL;
        return -1;
    }
    IrqGuard guard;
    PosixSemSlot* slot = find_posix_sem_slot(*sem);
    if (!slot) {
        errno = EINVAL;
        return -1;
    }
    if (slot->sem.try_wait()) {
        return 0;
    }
    errno = EAGAIN;
    return -1;
}

int sem_post(sem_t* sem) {
    if (!sem || !*sem) {
        errno = EINVAL;
        return -1;
    }
    Semaphore* s = nullptr;
    {
        IrqGuard guard;
        PosixSemSlot* slot = find_posix_sem_slot(*sem);
        if (!slot) {
            errno = EINVAL;
            return -1;
        }
        s = &slot->sem;
    }
    s->signal();
    return 0;
}

int sem_destroy(sem_t* sem) {
    if (!sem || !*sem) {
        errno = EINVAL;
        return -1;
    }
    IrqGuard guard;
    PosixSemSlot* slot = find_posix_sem_slot(*sem);
    if (!slot) {
        errno = EINVAL;
        return -1;
    }
    if (!slot->sem.wait_queue().empty()) {
        errno = EBUSY;
        return -1;
    }
    slot->in_use = false;
    *sem = nullptr;
    return 0;
}
}
