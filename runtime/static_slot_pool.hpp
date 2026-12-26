#ifndef AURORA_RUNTIME_STATIC_SLOT_POOL_HPP
#define AURORA_RUNTIME_STATIC_SLOT_POOL_HPP

#include <stddef.h>
#include <stdint.h>
#include "../kernel/core/arch_api.hpp"
#include "../kernel/core/placement_new.hpp"

// =============================================================================
// StaticSlotPool — 固定槽位静态对象池（完全绕开内核堆）
//
// 背景（KI-016 / P1-3）：内嵌 JS/Lua 私有隔离堆（默认 128KB / 32KB）的动态表盘
// Screen 若用普通 `new` 分配，会落到只有 16KB 的 miband8 内核堆上，触发全局
// operator new 的「OOM 即关中断死循环」PANIC。
//
// 语义约定：
//   1. try_create() 只在槽位空闲时 placement-new 对象；槽位被占用时返回 nullptr，
//      不抛异常、不触碰任何堆；对象构造函数在 `on_create()` 之前不分配 VM 内存。
//   2. 池内对象通过 `delete` 释放时，派生类提供的类级 operator delete 会调用
//      release_pointer() 把槽位归还池中（发生在析构函数完整执行之后），
//      绝不会把静态内存指针误传给 KernelHeap::deallocate。
//   3. 槽位状态检查与翻转均在 Arch::irq_save/irq_restore 临界区内完成。
// =============================================================================
template <typename T, size_t MaxSlots = 1> class StaticSlotPool {
public:
    static constexpr size_t kMaxSlots = MaxSlots;

    static void* allocate_raw() noexcept {
        const uint32_t flags = Arch::irq_save();
        void* result = nullptr;
        for (size_t i = 0; i < MaxSlots; ++i) {
            if (!used_[i]) {
                used_[i] = true;
                result = storage_[i];
                break;
            }
        }
        Arch::irq_restore(flags);
        return result;
    }

    // ptr 属于本池槽位则归还并返回 true；否则返回 false，由调用方回退全局 ::operator delete。
    static bool release_pointer(void* ptr) noexcept {
        if (!ptr)
            return false;
        const uintptr_t p = reinterpret_cast<uintptr_t>(ptr);
        const uint32_t flags = Arch::irq_save();
        bool released = false;
        for (size_t i = 0; i < MaxSlots; ++i) {
            if (reinterpret_cast<uintptr_t>(storage_[i]) == p) {
                used_[i] = false;
                released = true;
                break;
            }
        }
        Arch::irq_restore(flags);
        return released;
    }

    template <typename... Args> static T* try_create(Args&&... args) noexcept {
        void* mem = allocate_raw();
        if (!mem)
            return nullptr;
        return new (mem) T(static_cast<Args&&>(args)...);
    }

    static size_t active_count() noexcept {
        const uint32_t flags = Arch::irq_save();
        size_t count = 0;
        for (size_t i = 0; i < MaxSlots; ++i) {
            if (used_[i])
                count++;
        }
        Arch::irq_restore(flags);
        return count;
    }

private:
    alignas(T) inline static uint8_t storage_[MaxSlots][sizeof(T)]{};
    inline static bool used_[MaxSlots]{};
};

#endif // AURORA_RUNTIME_STATIC_SLOT_POOL_HPP
