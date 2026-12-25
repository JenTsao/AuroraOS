#include <gtest/gtest.h>
#include "../../kernel/mm/page_allocator.hpp"
#include <cstring>

using namespace auroraos::kernel;

TEST(PageAllocatorTest, BasicAllocation) {
    // 64KB buffer for testing (16 pages of 4KB)
    alignas(4096) static uint8_t memory_pool[65536];

    PageAllocator::instance().init(memory_pool, sizeof(memory_pool));

    EXPECT_EQ(PageAllocator::instance().get_total_pages(), 16);
    EXPECT_EQ(PageAllocator::instance().get_free_pages(), 16);

    void* p1 = PageAllocator::instance().alloc_page();
    EXPECT_NE(p1, nullptr);
    EXPECT_EQ(PageAllocator::instance().get_free_pages(), 15);

    void* p2 = PageAllocator::instance().alloc_page();
    EXPECT_NE(p2, nullptr);
    EXPECT_NE(p1, p2);
    EXPECT_EQ(PageAllocator::instance().get_free_pages(), 14);

    PageAllocator::instance().free_page(p1);
    EXPECT_EQ(PageAllocator::instance().get_free_pages(), 15);

    PageAllocator::instance().free_page(p2);
    EXPECT_EQ(PageAllocator::instance().get_free_pages(), 16);
}

TEST(PageAllocatorTest, ExhaustionReturnsNullAndFreeRecoversPool) {
    alignas(4096) static uint8_t memory_pool[4 * PageAllocator::PAGE_SIZE];
    auto& alloc = PageAllocator::instance();
    alloc.init(memory_pool, sizeof(memory_pool));
    ASSERT_EQ(alloc.get_free_pages(), 4u);

    void* pages[4] = {nullptr, nullptr, nullptr, nullptr};
    for (int i = 0; i < 4; ++i) {
        pages[i] = alloc.alloc_page();
        ASSERT_NE(pages[i], nullptr);
        EXPECT_EQ(alloc.get_free_pages(), static_cast<size_t>(3 - i));
        for (int j = 0; j < i; ++j) {
            EXPECT_NE(pages[i], pages[j]) << "Same physical page handed out twice";
        }
    }

    // 全部 4 页耗尽后：继续分配返回 nullptr，空闲计数保持 0 不下溢。
    EXPECT_EQ(alloc.alloc_page(), nullptr);
    EXPECT_EQ(alloc.alloc_page(), nullptr);
    EXPECT_EQ(alloc.get_free_pages(), 0u);

    // 释放一页后立即可重新分配；空闲链表按 LIFO 返回刚释放的页。
    alloc.free_page(pages[1]);
    EXPECT_EQ(alloc.get_free_pages(), 1u);
    void* reused = alloc.alloc_page();
    EXPECT_EQ(reused, pages[1]);
    EXPECT_EQ(alloc.get_free_pages(), 0u);
    EXPECT_EQ(alloc.alloc_page(), nullptr);

    // 全部归还后池完整恢复，可再次满额分配。
    alloc.free_page(pages[0]);
    alloc.free_page(pages[2]);
    alloc.free_page(pages[3]);
    alloc.free_page(reused);
    EXPECT_EQ(alloc.get_free_pages(), 4u);

    void* pages_again[4] = {nullptr, nullptr, nullptr, nullptr};
    for (int i = 0; i < 4; ++i) {
        pages_again[i] = alloc.alloc_page();
        ASSERT_NE(pages_again[i], nullptr);
    }
    EXPECT_EQ(alloc.get_free_pages(), 0u);
    for (int i = 0; i < 4; ++i) {
        alloc.free_page(pages_again[i]);
    }
    EXPECT_EQ(alloc.get_free_pages(), 4u);
}

TEST(PageAllocatorTest, AllocatedPagesAreAlignedAndZeroedOnAllocation) {
    alignas(4096) static uint8_t memory_pool[4 * PageAllocator::PAGE_SIZE];
    // 预填充非零数据，验证 alloc_page() 的清零语义（空闲链表指针也会被一并清零）。
    for (size_t i = 0; i < sizeof(memory_pool); ++i) {
        memory_pool[i] = 0xFF;
    }

    auto& alloc = PageAllocator::instance();
    alloc.init(memory_pool, sizeof(memory_pool));

    const uintptr_t base = reinterpret_cast<uintptr_t>(memory_pool);
    void* pages[4] = {nullptr, nullptr, nullptr, nullptr};
    for (int p = 0; p < 4; ++p) {
        pages[p] = alloc.alloc_page();
        ASSERT_NE(pages[p], nullptr);
        const uintptr_t addr = reinterpret_cast<uintptr_t>(pages[p]);
        EXPECT_EQ(addr % PageAllocator::PAGE_SIZE, 0u);
        EXPECT_GE(addr, base);
        EXPECT_LE(addr + PageAllocator::PAGE_SIZE, base + sizeof(memory_pool));
        const uint8_t* bytes = static_cast<const uint8_t*>(pages[p]);
        for (size_t b = 0; b < PageAllocator::PAGE_SIZE; ++b) {
            ASSERT_EQ(bytes[b], 0u) << "Page " << p << " byte " << b << " not zeroed";
        }
    }

    // 写入脏数据后释放再分配，返回的同页内容再次被清零。
    memset(pages[0], 0x5A, PageAllocator::PAGE_SIZE);
    alloc.free_page(pages[0]);
    void* reallocated = alloc.alloc_page();
    ASSERT_EQ(reallocated, pages[0]);
    const uint8_t* re_bytes = static_cast<const uint8_t*>(reallocated);
    for (size_t b = 0; b < PageAllocator::PAGE_SIZE; ++b) {
        ASSERT_EQ(re_bytes[b], 0u) << "Reallocated page byte " << b << " still dirty";
    }

    alloc.free_page(pages[1]);
    alloc.free_page(pages[2]);
    alloc.free_page(pages[3]);
    alloc.free_page(reallocated);
    EXPECT_EQ(alloc.get_free_pages(), 4u);
}

TEST(PageAllocatorTest, DoubleFreeAndNullFreeAreIgnored) {
    alignas(4096) static uint8_t memory_pool[4 * PageAllocator::PAGE_SIZE];
    auto& alloc = PageAllocator::instance();
    alloc.init(memory_pool, sizeof(memory_pool));

    void* p1 = alloc.alloc_page();
    void* p2 = alloc.alloc_page();
    ASSERT_NE(p1, nullptr);
    ASSERT_NE(p2, nullptr);
    ASSERT_EQ(alloc.get_free_pages(), 2u);

    alloc.free_page(p1);
    EXPECT_EQ(alloc.get_free_pages(), 3u);

    // 重复释放同一页、释放 nullptr 均不得虚增 free_pages_ 或破坏空闲链表。
    alloc.free_page(p1);
    EXPECT_EQ(alloc.get_free_pages(), 3u);
    alloc.free_page(nullptr);
    EXPECT_EQ(alloc.get_free_pages(), 3u);

    // 若 double-free 曾把 p1 重复挂入链表，本次排空会发出重复页或超额页。
    void* drained[4] = {nullptr, nullptr, nullptr, nullptr};
    for (int i = 0; i < 4; ++i) {
        drained[i] = alloc.alloc_page();
        if (drained[i] != nullptr) {
            for (int j = 0; j < i; ++j) {
                ASSERT_NE(drained[i], drained[j]) << "Double-free caused duplicate page allocation";
            }
        }
    }
    EXPECT_NE(drained[0], nullptr);
    EXPECT_NE(drained[1], nullptr);
    EXPECT_NE(drained[2], nullptr);
    EXPECT_EQ(drained[3], nullptr);
    EXPECT_EQ(alloc.get_free_pages(), 0u);

    alloc.free_page(drained[0]);
    alloc.free_page(drained[1]);
    alloc.free_page(drained[2]);
    EXPECT_EQ(alloc.get_free_pages(), 3u);
    alloc.free_page(p2); // p2 尚未释放；其余 3 页已释放（p1 + drained 3 页 = 共 4 页空闲）
    EXPECT_EQ(alloc.get_free_pages(), 4u);
}

TEST(PageAllocatorTest, RejectsOutOfBoundsAndUnalignedFreePointers) {
    alignas(4096) static uint8_t memory_pool[4 * PageAllocator::PAGE_SIZE];
    auto& alloc = PageAllocator::instance();
    alloc.init(memory_pool, sizeof(memory_pool));

    void* p1 = alloc.alloc_page();
    ASSERT_NE(p1, nullptr);
    ASSERT_EQ(alloc.get_free_pages(), 3u);

    const uintptr_t page_addr = reinterpret_cast<uintptr_t>(p1);
    const uintptr_t pool_base = reinterpret_cast<uintptr_t>(memory_pool);
    const uintptr_t pool_end = pool_base + sizeof(memory_pool);

    // 未对齐偏移、越界前一页、越界后一页（end 边界本身属于 [end, ...) 之外）全部拒绝。
    alloc.free_page(reinterpret_cast<void*>(page_addr + 1));
    EXPECT_EQ(alloc.get_free_pages(), 3u);
    alloc.free_page(reinterpret_cast<void*>(pool_base - PageAllocator::PAGE_SIZE));
    EXPECT_EQ(alloc.get_free_pages(), 3u);
    alloc.free_page(reinterpret_cast<void*>(pool_end));
    EXPECT_EQ(alloc.get_free_pages(), 3u);
    alloc.free_page(reinterpret_cast<void*>(pool_end + PageAllocator::PAGE_SIZE));
    EXPECT_EQ(alloc.get_free_pages(), 3u);

    // 被拒绝后空闲链表未被注入伪节点：正常释放 p1 后恰好可分配 4 个互不相同的页。
    alloc.free_page(p1);
    EXPECT_EQ(alloc.get_free_pages(), 4u);
    void* pages[4] = {nullptr, nullptr, nullptr, nullptr};
    for (int i = 0; i < 4; ++i) {
        pages[i] = alloc.alloc_page();
        ASSERT_NE(pages[i], nullptr);
        for (int j = 0; j < i; ++j) {
            EXPECT_NE(pages[i], pages[j]);
        }
    }
    EXPECT_EQ(alloc.alloc_page(), nullptr);
    for (int i = 0; i < 4; ++i) {
        alloc.free_page(pages[i]);
    }
}

TEST(PageAllocatorTest, InitAlignsUnalignedRangeAndRejectsInvalidArguments) {
    alignas(4096) static uint8_t memory_pool[4 * PageAllocator::PAGE_SIZE];
    auto& alloc = PageAllocator::instance();

    // 起始地址偏移 64 字节、总长 2.5 页：向上对齐起点后只剩 1 个完整页可用。
    const uintptr_t raw_base = reinterpret_cast<uintptr_t>(memory_pool);
    alloc.init(memory_pool + 64, 2 * PageAllocator::PAGE_SIZE + PageAllocator::PAGE_SIZE / 2);
    EXPECT_EQ(alloc.get_total_pages(), 1u);
    EXPECT_EQ(alloc.get_free_pages(), 1u);
    void* page = alloc.alloc_page();
    EXPECT_EQ(reinterpret_cast<uintptr_t>(page), raw_base + PageAllocator::PAGE_SIZE);
    EXPECT_EQ(alloc.alloc_page(), nullptr);
    alloc.free_page(page);

    // 空指针与不足一页的长度必须将分配器置为空池而非误发页。
    alloc.init(nullptr, PageAllocator::PAGE_SIZE);
    EXPECT_EQ(alloc.get_total_pages(), 0u);
    EXPECT_EQ(alloc.get_free_pages(), 0u);
    EXPECT_EQ(alloc.alloc_page(), nullptr);

    alloc.init(memory_pool, PageAllocator::PAGE_SIZE - 1);
    EXPECT_EQ(alloc.get_total_pages(), 0u);
    EXPECT_EQ(alloc.get_free_pages(), 0u);
    EXPECT_EQ(alloc.alloc_page(), nullptr);

    // 恢复正常池供后续测试使用。
    alloc.init(memory_pool, sizeof(memory_pool));
    EXPECT_EQ(alloc.get_total_pages(), 4u);
}
