#ifndef MEMORY_POOL_HPP
#define MEMORY_POOL_HPP

#include <stdint.h>
#include <stddef.h>
#include "mutex.hpp"
#include "../core/placement_new.hpp"

template <typename T, size_t PoolSize> class MemoryPool {
private:
    // 同时满足 T 与 void* 对齐：空闲槽位头部复用为 next 指针，若 alignof(T) < alignof(void*)
    // 则在 ARMv6-M (M0+) 上解引用 void** 会触发未对齐 HardFault。
    struct alignas(T) alignas(void*) Slot {
        char storage[sizeof(T) > sizeof(void*) ? sizeof(T) : sizeof(void*)];
    };

    Slot buffer_[PoolSize];
    uint32_t allocated_[(PoolSize + 31) / 32];
    void* free_list_{nullptr}; // 指向下一个空闲 Slot
    size_t used_count_{0};
    bool initialized_{false};

    // 获取 Slot 内嵌的 next 指针（空闲链表用）
    static void** next_ptr(Slot* s) {
        return reinterpret_cast<void**>(s);
    }

public:
    MemoryPool() : buffer_{} {
        init();
    }

    void init() {
        IrqGuard lock;
        free_list_ = &buffer_[0];
        for (size_t i = 0; i < PoolSize - 1; ++i) {
            *next_ptr(&buffer_[i]) = &buffer_[i + 1];
        }
        *next_ptr(&buffer_[PoolSize - 1]) = nullptr;
        for (size_t i = 0; i < (PoolSize + 31) / 32; ++i) {
            allocated_[i] = 0;
        }
        used_count_ = 0;
        initialized_ = true;
    }

    // Allocate a raw slot from the pool in O(1) time (ISR-safe via IrqGuard)
    T* allocate() {
        IrqGuard lock;
        if (!initialized_) {
            init();
        }
        if (free_list_ == nullptr) {
            return nullptr; // Pool exhausted
        }
        Slot* slot = static_cast<Slot*>(free_list_);
        free_list_ = *next_ptr(slot);
        size_t index = slot - &buffer_[0];
        allocated_[index / 32] |= (1U << (index % 32));
        ++used_count_;
        return reinterpret_cast<T*>(slot);
    }

    // Deallocate a slot back to the pool in O(1) time (ISR-safe via IrqGuard)
    void deallocate(T* ptr) {
        if (!ptr)
            return;

        // 边界检查：确保 ptr 在 buffer_ 的范围内
        uintptr_t ptr_addr = reinterpret_cast<uintptr_t>(ptr);
        uintptr_t pool_start = reinterpret_cast<uintptr_t>(&buffer_[0]);
        uintptr_t pool_end = pool_start + sizeof(buffer_);

        if (ptr_addr < pool_start || ptr_addr >= pool_end || ((ptr_addr - pool_start) % sizeof(Slot)) != 0) {
            return; // 越界或未对齐到槽位边界的内部指针
        }

        IrqGuard lock;
        Slot* slot = reinterpret_cast<Slot*>(ptr);
        size_t index = slot - &buffer_[0];

        // Double free check
        if (!(allocated_[index / 32] & (1U << (index % 32)))) {
            return; // Already free!
        }
        allocated_[index / 32] &= ~(1U << (index % 32));
        if (used_count_ > 0) {
            --used_count_;
        }

        // 将 Slot 重新链入空闲链表头部
        *next_ptr(slot) = free_list_;
        free_list_ = slot;
    }

    // Placement-new 构造：分配槽位并在其上构造 T 对象
    template <typename... Args> T* create(Args&&... args) {
        T* ptr = allocate();
        if (ptr) {
            new (ptr) T(static_cast<Args&&>(args)...);
        }
        return ptr;
    }

    // 析构并归还槽位
    void destroy(T* ptr) {
        if (ptr) {
            ptr->~T();
            deallocate(ptr);
        }
    }

    size_t get_capacity() const {
        return PoolSize;
    }

    size_t get_used_count() const {
        IrqGuard lock;
        return used_count_;
    }

    size_t get_free_count() const {
        IrqGuard lock;
        return PoolSize - used_count_;
    }
};

#endif // MEMORY_POOL_HPP
