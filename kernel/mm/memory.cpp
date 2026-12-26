#include "memory.hpp"
#include <stddef.h>
#ifndef AURORA_HOST_TEST
#include "autoconf.h"
#endif
#include "arch_api.hpp"
#include "../core/panic.hpp"

// std::align_val_t / std::nothrow_t 属于 <new>。裸机工具链不一定提供 libstdc++ 头（RV32 走
// picolibc，无 <new>），故有则用、无则前置声明该标记类型；其底层类型必须与
// 标准库一致（size_t），否则过对齐 new/delete 的符号名对不上。
#if defined(__has_include)
#if __has_include(<new>)
#include <new>
#define AURORA_HAS_STD_NEW 1
#endif
#endif

#ifndef AURORA_HAS_STD_NEW
namespace std {
enum class align_val_t : decltype(sizeof(0));

struct nothrow_t {
    explicit nothrow_t() = default;
};
} // namespace std
#endif

// 声明链接脚本里暴露的外部边界符号
extern "C" {
extern char* _heap_start;
extern char* _heap_end;
}

void* operator new(size_t size) {
#ifdef CONFIG_NO_DYNAMIC_ALLOCATION
    (void)size;
    auroraos::kernel::panic("mm", "operator new called with CONFIG_NO_DYNAMIC_ALLOCATION");
#else
    void* p = KernelHeap::instance().allocate(size);
    if (!p) {
        auroraos::kernel::panic("mm", "KernelHeap OOM in operator new", static_cast<uint32_t>(size));
    }
    return p;
#endif
}

void* operator new[](size_t size) {
#ifdef CONFIG_NO_DYNAMIC_ALLOCATION
    (void)size;
    auroraos::kernel::panic("mm", "operator new[] called with CONFIG_NO_DYNAMIC_ALLOCATION");
#else
    void* p = KernelHeap::instance().allocate(size);
    if (!p) {
        auroraos::kernel::panic("mm", "KernelHeap OOM in operator new[]", static_cast<uint32_t>(size));
    }
    return p;
#endif
}

void* operator new(size_t size, const std::nothrow_t&) noexcept {
#ifdef CONFIG_NO_DYNAMIC_ALLOCATION
    (void)size;
    return nullptr;
#else
    return KernelHeap::instance().allocate(size);
#endif
}

void* operator new[](size_t size, const std::nothrow_t&) noexcept {
#ifdef CONFIG_NO_DYNAMIC_ALLOCATION
    (void)size;
    return nullptr;
#else
    return KernelHeap::instance().allocate(size);
#endif
}

void* operator new(size_t size, std::align_val_t align) {
#ifdef CONFIG_NO_DYNAMIC_ALLOCATION
    (void)size;
    (void)align;
    auroraos::kernel::panic("mm", "aligned operator new called with CONFIG_NO_DYNAMIC_ALLOCATION");
#else
    void* p = KernelHeap::instance().allocate_aligned(size, static_cast<size_t>(align));
    if (!p) {
        auroraos::kernel::panic("mm", "KernelHeap OOM in aligned operator new", static_cast<uint32_t>(size));
    }
    return p;
#endif
}

void* operator new[](size_t size, std::align_val_t align) {
#ifdef CONFIG_NO_DYNAMIC_ALLOCATION
    (void)size;
    (void)align;
    auroraos::kernel::panic("mm", "aligned operator new[] called with CONFIG_NO_DYNAMIC_ALLOCATION");
#else
    void* p = KernelHeap::instance().allocate_aligned(size, static_cast<size_t>(align));
    if (!p) {
        auroraos::kernel::panic("mm", "KernelHeap OOM in aligned operator new[]", static_cast<uint32_t>(size));
    }
    return p;
#endif
}

void* operator new(size_t size, std::align_val_t align, const std::nothrow_t&) noexcept {
#ifdef CONFIG_NO_DYNAMIC_ALLOCATION
    (void)size;
    (void)align;
    return nullptr;
#else
    return KernelHeap::instance().allocate_aligned(size, static_cast<size_t>(align));
#endif
}

void* operator new[](size_t size, std::align_val_t align, const std::nothrow_t&) noexcept {
#ifdef CONFIG_NO_DYNAMIC_ALLOCATION
    (void)size;
    (void)align;
    return nullptr;
#else
    return KernelHeap::instance().allocate_aligned(size, static_cast<size_t>(align));
#endif
}

// 覆写标准 C++ 全局 delete 运算符
void operator delete(void* ptr) noexcept {
    KernelHeap::instance().deallocate(ptr);
}

void operator delete[](void* ptr) noexcept {
    KernelHeap::instance().deallocate(ptr);
}

// 针对 C++ 虚函数或特殊销毁机制的防报错桩函数
void operator delete(void* ptr, size_t size) noexcept {
    (void)size;
    KernelHeap::instance().deallocate(ptr);
}

void operator delete[](void* ptr, size_t size) noexcept {
    (void)size;
    KernelHeap::instance().deallocate(ptr);
}

// C++17 过对齐类型释放路径，与 allocate_aligned / aligned operator new 配套。
void operator delete(void* ptr, std::align_val_t) noexcept {
    KernelHeap::instance().deallocate(ptr);
}

void operator delete[](void* ptr, std::align_val_t) noexcept {
    KernelHeap::instance().deallocate(ptr);
}

void operator delete(void* ptr, size_t size, std::align_val_t) noexcept {
    (void)size;
    KernelHeap::instance().deallocate(ptr);
}

void operator delete[](void* ptr, size_t size, std::align_val_t) noexcept {
    (void)size;
    KernelHeap::instance().deallocate(ptr);
}

// 解决 C++ 全局静态对象析构的链接缺失问题
void* __dso_handle = nullptr;

extern "C" {
int __aeabi_atexit(void*, void (*)(void*), void*) {
    return 0;
}
}
