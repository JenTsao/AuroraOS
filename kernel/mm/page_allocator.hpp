#ifndef PAGE_ALLOCATOR_HPP
#define PAGE_ALLOCATOR_HPP

#include <stdint.h>
#include <stddef.h>
#include "mutex.hpp"
#include "arch_api.hpp"

namespace auroraos {
namespace kernel {

class PageAllocator {
public:
    static constexpr size_t PAGE_SIZE = 4096;
    static constexpr size_t MAX_BITMAP_PAGES = 2048u; // 覆盖最高 8MB 物理页的 O(1) 位图追踪

    static PageAllocator& instance() {
        static PageAllocator allocator;
        return allocator;
    }

    void init(void* start_addr, size_t size) {
        IrqGuard lock;
        for (size_t i = 0; i < MAX_BITMAP_PAGES / 32u; ++i) {
            alloc_bitmap_[i] = 0u;
        }

        const uintptr_t raw_start = reinterpret_cast<uintptr_t>(start_addr);
        const uintptr_t raw_end = raw_start + size;
        if (!start_addr || size < PAGE_SIZE || raw_end < raw_start || raw_start > UINTPTR_MAX - (PAGE_SIZE - 1)) {
            base_addr_ = 0;
            total_pages_ = 0;
            free_pages_ = 0;
            free_list_head_ = nullptr;
            return;
        }

        // Align to page boundary
        uintptr_t start = (raw_start + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
        uintptr_t end = raw_end & ~(PAGE_SIZE - 1);

        if (end <= start) {
            base_addr_ = 0;
            total_pages_ = 0;
            free_pages_ = 0;
            free_list_head_ = nullptr;
            return;
        }

        base_addr_ = start;
        total_pages_ = (end - start) / PAGE_SIZE;
        free_pages_ = total_pages_;

        if (total_pages_ == 0) {
            free_list_head_ = nullptr;
            return;
        }

        // Simple free list: each free page contains pointer to next free page
        free_list_head_ = reinterpret_cast<void**>(base_addr_);
        void** current = free_list_head_;
        for (size_t i = 0; i < total_pages_ - 1; ++i) {
            void** next = reinterpret_cast<void**>(reinterpret_cast<uintptr_t>(current) + PAGE_SIZE);
            *current = next;
            current = next;
        }
        *current = nullptr;
    }

    void* alloc_page() {
        IrqGuard lock; // RAII Thread Safety
        if (!free_list_head_)
            return nullptr;

        void* allocated = free_list_head_;
        free_list_head_ = reinterpret_cast<void**>(*free_list_head_);
        free_pages_--;

        const size_t idx = (reinterpret_cast<uintptr_t>(allocated) - base_addr_) / PAGE_SIZE;
        if (idx < MAX_BITMAP_PAGES) {
            alloc_bitmap_[idx >> 5] |= (1u << (idx & 31u));
        }

        // Zero out the page
        char* p = reinterpret_cast<char*>(allocated);
        for (size_t i = 0; i < PAGE_SIZE; ++i)
            p[i] = 0;

        return allocated;
    }

    // 连续多页分配（用于 DMA 缓冲区或大段映射）：基于位图查找连续空闲页并从空闲链表摘除。
    void* alloc_pages(size_t count) {
        if (count == 0) {
            return nullptr;
        }
        if (count == 1u) {
            return alloc_page();
        }
        IrqGuard lock;
        const size_t tracked = (total_pages_ < MAX_BITMAP_PAGES) ? total_pages_ : MAX_BITMAP_PAGES;
        if (count > free_pages_ || count > tracked) {
            return nullptr;
        }

        size_t run_start = 0;
        size_t run_len = 0;
        for (size_t i = 0; i < tracked; ++i) {
            const bool used = (alloc_bitmap_[i >> 5] & (1u << (i & 31u))) != 0u;
            if (!used) {
                if (run_len == 0) {
                    run_start = i;
                }
                ++run_len;
                if (run_len == count) {
                    break;
                }
            } else {
                run_len = 0;
            }
        }
        if (run_len < count) {
            return nullptr;
        }

        const uintptr_t range_begin = base_addr_ + run_start * PAGE_SIZE;
        const uintptr_t range_end = range_begin + count * PAGE_SIZE;

        // 从单页空闲链表中摘除这 count 个连续页
        void** prev = nullptr;
        void** cur = free_list_head_;
        while (cur != nullptr) {
            void** next = reinterpret_cast<void**>(*cur);
            const uintptr_t addr = reinterpret_cast<uintptr_t>(cur);
            if (addr >= range_begin && addr < range_end) {
                if (prev != nullptr) {
                    *prev = next;
                } else {
                    free_list_head_ = next;
                }
            } else {
                prev = cur;
            }
            cur = next;
        }

        for (size_t i = run_start; i < run_start + count; ++i) {
            alloc_bitmap_[i >> 5] |= (1u << (i & 31u));
        }
        free_pages_ -= count;

        char* p = reinterpret_cast<char*>(range_begin);
        const size_t bytes = count * PAGE_SIZE;
        for (size_t i = 0; i < bytes; ++i) {
            p[i] = 0;
        }
        return reinterpret_cast<void*>(range_begin);
    }

    void free_page(void* page) {
        if (!page)
            return;
        IrqGuard lock;

        // 边界与对齐校验（对齐 KernelHeap::deallocate 的三重防护思路）：
        // 拒绝越界/未对齐指针。
        uintptr_t addr = reinterpret_cast<uintptr_t>(page);
        uintptr_t base = base_addr_;
        uintptr_t end = base_addr_ + total_pages_ * PAGE_SIZE;
        if (total_pages_ == 0 || addr < base || addr >= end || (addr % PAGE_SIZE) != 0) {
            return; // 非法指针，拒绝释放
        }

        // O(1) 位图双重释放校验（覆盖 8MB 以内池）；超出位图范围时退化为有界链表扫描。
        const size_t idx = (addr - base) / PAGE_SIZE;
        if (idx < MAX_BITMAP_PAGES) {
            const uint32_t mask = 1u << (idx & 31u);
            if ((alloc_bitmap_[idx >> 5] & mask) == 0u) {
                return; // Double-free detected in O(1)
            }
            alloc_bitmap_[idx >> 5] &= ~mask;
        } else {
            size_t steps = free_pages_;
            void** it = free_list_head_;
            while (it != nullptr && steps-- > 0) {
                if (it == page)
                    return; // Double-free detected
                it = reinterpret_cast<void**>(*it);
            }
        }

        void** p = reinterpret_cast<void**>(page);
        *p = free_list_head_;
        free_list_head_ = p;
        free_pages_++;
    }

    void free_pages(void* ptr, size_t count) {
        if (!ptr || count == 0) {
            return;
        }
        const uintptr_t base = reinterpret_cast<uintptr_t>(ptr);
        for (size_t i = 0; i < count; ++i) {
            free_page(reinterpret_cast<void*>(base + i * PAGE_SIZE));
        }
    }

    size_t get_free_pages() const {
        return free_pages_;
    }

    size_t get_total_pages() const {
        return total_pages_;
    }

private:
    PageAllocator() = default;

    uintptr_t base_addr_{0};
    size_t total_pages_{0};
    size_t free_pages_{0};
    void** free_list_head_{nullptr};
    uint32_t alloc_bitmap_[MAX_BITMAP_PAGES / 32u]{};
};

} // namespace kernel
} // namespace auroraos

#endif // PAGE_ALLOCATOR_HPP
