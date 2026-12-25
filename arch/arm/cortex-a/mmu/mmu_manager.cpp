#include "mmu_manager.hpp"
#include "../../../../kernel/mm/page_allocator.hpp"

namespace auroraos {
namespace kernel {
namespace mmu {

namespace {

// AArch64 4KB 粒度页表的四级索引。
//
// 必须先把 vaddr 提升到 uint64_t 再右移：主机测试以 -m32 构建时 uintptr_t
// 只有 32 位，`vaddr >> 39` 是未定义行为（x86 的移位只取低 5 位，等价于
// >>7）。那样 L0 索引会变成 vaddr 的 bit7..15，每 128 字节换一项、每 64KB
// 回绕一次，128MB 的内核映射会反复重建页表子树，4MB 页表池瞬间耗尽，
// map_kernel_regions() 整体失败。
struct VaIndices {
    uint32_t l0;
    uint32_t l1;
    uint32_t l2;
    uint32_t l3;
};

inline VaIndices split_va(uintptr_t vaddr) noexcept {
    const uint64_t va = static_cast<uint64_t>(vaddr);
    return {
        static_cast<uint32_t>((va >> 39) & 0x1FFu),
        static_cast<uint32_t>((va >> 30) & 0x1FFu),
        static_cast<uint32_t>((va >> 21) & 0x1FFu),
        static_cast<uint32_t>((va >> 12) & 0x1FFu),
    };
}

} // namespace

AArch64MmuManager::AArch64MmuManager() {
    l0_table_ = reinterpret_cast<PageTableEntry*>(PageAllocator::instance().alloc_page());
}

AArch64MmuManager::AArch64MmuManager(AArch64MmuManager&& other) noexcept
    : l0_table_(other.l0_table_) {
    other.l0_table_ = nullptr;
}

AArch64MmuManager& AArch64MmuManager::operator=(AArch64MmuManager&& other) noexcept {
    if (this != &other) {
        if (l0_table_) {
            free_table_recursive(l0_table_, 0);
        }
        l0_table_ = other.l0_table_;
        other.l0_table_ = nullptr;
    }
    return *this;
}

void AArch64MmuManager::free_table_recursive(PageTableEntry* table, int level) {
    if (!table)
        return;
    if (level < 3) {
        for (int i = 0; i < 512; ++i) {
            if (table[i].valid && table[i].is_table) {
                PageTableEntry* next_level =
                    reinterpret_cast<PageTableEntry*>(static_cast<uintptr_t>(table[i].output_addr) << 12);
                free_table_recursive(next_level, level + 1);
            }
        }
    }
    PageAllocator::instance().free_page(table);
}

AArch64MmuManager::~AArch64MmuManager() {
    if (l0_table_) {
        free_table_recursive(l0_table_, 0);
        l0_table_ = nullptr;
    }
}

uintptr_t AArch64MmuManager::get_pgdir_base() const {
    return reinterpret_cast<uintptr_t>(l0_table_);
}

PageTableEntry* AArch64MmuManager::get_or_allocate_next_level(PageTableEntry* current_entry) {
    if (current_entry->valid) {
        return reinterpret_cast<PageTableEntry*>(static_cast<uintptr_t>(current_entry->output_addr) << 12);
    }

    void* new_page = PageAllocator::instance().alloc_page();
    if (!new_page)
        return nullptr;

    // 在本地构造完整描述符，屏障确保新页清零可见后再一次性写入 raw，
    // 防止硬件页表遍历观测到 valid=1 但 output_addr 仍为 0 的半成品描述符。
    PageTableEntry desc;
    desc.clear();
    desc.valid = 1;
    desc.is_table = 1;
    desc.output_addr = (reinterpret_cast<uintptr_t>(new_page) >> 12);
#if defined(__aarch64__) || defined(ARCH_AARCH64)
    __asm__ volatile("dsb ishst" : : : "memory");
#endif
    current_entry->set_raw(desc.raw());

    return reinterpret_cast<PageTableEntry*>(new_page);
}

bool AArch64MmuManager::map(uintptr_t vaddr, uintptr_t paddr, MapFlags flags) {
    if ((vaddr & 0xFFF) != 0 || (paddr & 0xFFF) != 0) {
        return false; // Addresses must be 4KB page aligned
    }

    if (!l0_table_) {
        l0_table_ = reinterpret_cast<PageTableEntry*>(PageAllocator::instance().alloc_page());
        if (!l0_table_)
            return false;
    }

    const VaIndices idx = split_va(vaddr);
    const uint32_t l0_idx = idx.l0;
    const uint32_t l1_idx = idx.l1;
    const uint32_t l2_idx = idx.l2;
    const uint32_t l3_idx = idx.l3;

    const bool alloc_l1 = !l0_table_[l0_idx].valid;
    PageTableEntry* l1_table = get_or_allocate_next_level(&l0_table_[l0_idx]);
    if (!l1_table)
        return false;

    const bool alloc_l2 = !l1_table[l1_idx].valid;
    PageTableEntry* l2_table = get_or_allocate_next_level(&l1_table[l1_idx]);
    if (!l2_table) {
        if (alloc_l1) {
            l0_table_[l0_idx].clear();
            PageAllocator::instance().free_page(l1_table);
        }
        return false;
    }

    PageTableEntry* l3_table = get_or_allocate_next_level(&l2_table[l2_idx]);
    if (!l3_table) {
        if (alloc_l2) {
            l1_table[l1_idx].clear();
            PageAllocator::instance().free_page(l2_table);
        }
        if (alloc_l1) {
            l0_table_[l0_idx].clear();
            PageAllocator::instance().free_page(l1_table);
        }
        return false;
    }

    PageTableEntry& pte = l3_table[l3_idx];
    const bool was_valid = (pte.valid != 0);

    PageTableEntry new_pte;
    new_pte.clear();
    new_pte.valid = 1;
    new_pte.is_table = 1; // 1 represents 4KB Page Descriptor at Level 3
    new_pte.output_addr = (paddr >> 12);
    new_pte.af = 1;       // Access flag

    // Memory attributes (MAIR index & shareability)
    if (flags & MapFlags::Device) {
        new_pte.attr_indx = MAIR_IDX_DEVICE_nGnRE;
        new_pte.sh = SH_OUTER_SHAREABLE;
    } else {
        new_pte.attr_indx = MAIR_IDX_NORMAL_WB;
        new_pte.sh = SH_INNER_SHAREABLE;
    }

    // Access permissions (AP[2:1])
    if (flags & MapFlags::User) {
        new_pte.ap = (flags & MapFlags::Write) ? AP_ALL_RW : AP_ALL_RO;
    } else {
        new_pte.ap = (flags & MapFlags::Write) ? AP_EL1_RW_EL0_NONE : AP_EL1_RO_EL0_NONE;
    }

    // Execution permissions (UXN / PXN)
    if (flags & MapFlags::Execute) {
        new_pte.uxn = (flags & MapFlags::User) ? 0 : 1;
        new_pte.pxn = (flags & MapFlags::User) ? 1 : 0;
    } else {
        new_pte.uxn = 1;
        new_pte.pxn = 1;
    }

    // 覆盖已有映射时遵循 Break-Before-Make，先断后建并冲刷 TLB
    if (was_valid) {
        pte.clear();
        invalidate_tlb_va(vaddr);
    }
    pte.set_raw(new_pte.raw());
#if defined(__aarch64__) || defined(ARCH_AARCH64)
    __asm__ volatile("dsb ishst\n\tisb" : : : "memory");
#endif

    return true;
}

bool AArch64MmuManager::unmap(uintptr_t vaddr) {
    if ((vaddr & 0xFFF) != 0 || !l0_table_) {
        return false;
    }

    const VaIndices idx = split_va(vaddr);
    const uint32_t l0_idx = idx.l0;
    const uint32_t l1_idx = idx.l1;
    const uint32_t l2_idx = idx.l2;
    const uint32_t l3_idx = idx.l3;

    if (!l0_table_[l0_idx].valid)
        return false;
    PageTableEntry* l1_table =
        reinterpret_cast<PageTableEntry*>(static_cast<uintptr_t>(l0_table_[l0_idx].output_addr) << 12);

    if (!l1_table[l1_idx].valid)
        return false;
    PageTableEntry* l2_table =
        reinterpret_cast<PageTableEntry*>(static_cast<uintptr_t>(l1_table[l1_idx].output_addr) << 12);

    if (!l2_table[l2_idx].valid)
        return false;
    PageTableEntry* l3_table =
        reinterpret_cast<PageTableEntry*>(static_cast<uintptr_t>(l2_table[l2_idx].output_addr) << 12);

    if (!l3_table[l3_idx].valid)
        return false;

    // Clear the leaf PTE
    l3_table[l3_idx].clear();
    invalidate_tlb_va(vaddr);

    // 必须先清除父表项并冲刷 TLB/walk-cache，再释放下级页表页：
    // 若先 free_page 再 clear 父表项，free_page 写入空闲链表头会立刻破坏仍在被父表指向的页表页。
    bool l3_empty = true;
    for (int i = 0; i < 512; ++i) {
        if (l3_table[i].valid) {
            l3_empty = false;
            break;
        }
    }
    if (l3_empty) {
        l2_table[l2_idx].clear();
        invalidate_tlb_va(vaddr);
        PageAllocator::instance().free_page(l3_table);

        // If the L2 table is now empty, clear parent L1 entry, flush TLB, then free.
        bool l2_empty = true;
        for (int i = 0; i < 512; ++i) {
            if (l2_table[i].valid) {
                l2_empty = false;
                break;
            }
        }
        if (l2_empty) {
            l1_table[l1_idx].clear();
            invalidate_tlb_va(vaddr);
            PageAllocator::instance().free_page(l2_table);

            // If the L1 table is now empty, clear parent L0 entry, flush TLB, then free.
            bool l1_empty = true;
            for (int i = 0; i < 512; ++i) {
                if (l1_table[i].valid) {
                    l1_empty = false;
                    break;
                }
            }
            if (l1_empty) {
                l0_table_[l0_idx].clear();
                invalidate_tlb_va(vaddr);
                PageAllocator::instance().free_page(l1_table);
            }
        }
    }

    return true;
}

bool AArch64MmuManager::translate(uintptr_t vaddr, uintptr_t* paddr_out, MapFlags* flags_out) const {
    if (!l0_table_)
        return false;

    const VaIndices idx = split_va(vaddr);
    const uint32_t l0_idx = idx.l0;
    const uint32_t l1_idx = idx.l1;
    const uint32_t l2_idx = idx.l2;
    const uint32_t l3_idx = idx.l3;

    if (!l0_table_[l0_idx].valid)
        return false;
    const PageTableEntry* l1_table =
        reinterpret_cast<const PageTableEntry*>(static_cast<uintptr_t>(l0_table_[l0_idx].output_addr) << 12);

    if (!l1_table[l1_idx].valid)
        return false;
    const PageTableEntry* l2_table =
        reinterpret_cast<const PageTableEntry*>(static_cast<uintptr_t>(l1_table[l1_idx].output_addr) << 12);

    if (!l2_table[l2_idx].valid)
        return false;
    const PageTableEntry* l3_table =
        reinterpret_cast<const PageTableEntry*>(static_cast<uintptr_t>(l2_table[l2_idx].output_addr) << 12);

    if (!l3_table[l3_idx].valid)
        return false;

    const PageTableEntry& pte = l3_table[l3_idx];
    if (paddr_out) {
        *paddr_out = (static_cast<uintptr_t>(pte.output_addr) << 12) | (vaddr & 0xFFF);
    }

    if (flags_out) {
        MapFlags f = MapFlags::Read;
        if (pte.ap == AP_ALL_RW || pte.ap == AP_EL1_RW_EL0_NONE) {
            f = f | MapFlags::Write;
        }
        if (pte.ap == AP_ALL_RW || pte.ap == AP_ALL_RO) {
            f = f | MapFlags::User;
        }
        if (pte.uxn == 0 || pte.pxn == 0) {
            f = f | MapFlags::Execute;
        }
        if (pte.attr_indx == MAIR_IDX_DEVICE_nGnRE || pte.attr_indx == MAIR_IDX_DEVICE_nGnRnE) {
            f = f | MapFlags::Device;
        }
        *flags_out = f;
    }

    return true;
}

bool AArch64MmuManager::protect(uintptr_t vaddr, MapFlags flags) {
    if ((vaddr & 0xFFF) != 0 || !l0_table_) {
        return false;
    }

    const VaIndices idx = split_va(vaddr);
    const uint32_t l0_idx = idx.l0;
    const uint32_t l1_idx = idx.l1;
    const uint32_t l2_idx = idx.l2;
    const uint32_t l3_idx = idx.l3;

    if (!l0_table_[l0_idx].valid)
        return false;
    PageTableEntry* l1_table =
        reinterpret_cast<PageTableEntry*>(static_cast<uintptr_t>(l0_table_[l0_idx].output_addr) << 12);

    if (!l1_table[l1_idx].valid)
        return false;
    PageTableEntry* l2_table =
        reinterpret_cast<PageTableEntry*>(static_cast<uintptr_t>(l1_table[l1_idx].output_addr) << 12);

    if (!l2_table[l2_idx].valid)
        return false;
    PageTableEntry* l3_table =
        reinterpret_cast<PageTableEntry*>(static_cast<uintptr_t>(l2_table[l2_idx].output_addr) << 12);

    if (!l3_table[l3_idx].valid)
        return false;

    PageTableEntry& pte = l3_table[l3_idx];
    PageTableEntry new_pte;
    new_pte.set_raw(pte.raw());

    // Update attributes
    if (flags & MapFlags::Device) {
        new_pte.attr_indx = MAIR_IDX_DEVICE_nGnRE;
        new_pte.sh = SH_OUTER_SHAREABLE;
    } else {
        new_pte.attr_indx = MAIR_IDX_NORMAL_WB;
        new_pte.sh = SH_INNER_SHAREABLE;
    }

    // Update access permissions
    if (flags & MapFlags::User) {
        new_pte.ap = (flags & MapFlags::Write) ? AP_ALL_RW : AP_ALL_RO;
    } else {
        new_pte.ap = (flags & MapFlags::Write) ? AP_EL1_RW_EL0_NONE : AP_EL1_RO_EL0_NONE;
    }

    // Update execution permissions
    if (flags & MapFlags::Execute) {
        new_pte.uxn = (flags & MapFlags::User) ? 0 : 1;
        new_pte.pxn = (flags & MapFlags::User) ? 1 : 0;
    } else {
        new_pte.uxn = 1;
        new_pte.pxn = 1;
    }

    // Break-Before-Make：当内存属性（Normal <-> Device）变更时必须先清 valid + 冲刷 TLB
    if (new_pte.attr_indx != pte.attr_indx) {
        pte.clear();
        invalidate_tlb_va(vaddr);
    }
    pte.set_raw(new_pte.raw());
    invalidate_tlb_va(vaddr);
    return true;
}

// ── Kernel Mapping Region Setup ──────────────────────────────────────────────

#ifndef KERNEL_RAM_BASE
#define KERNEL_RAM_BASE 0x40000000ULL
#endif
#ifndef KERNEL_RAM_SIZE
#define KERNEL_RAM_SIZE (128ULL * 1024 * 1024)
#endif
#ifndef BOARD_UART0_BASE
#define BOARD_UART0_BASE 0x09000000ULL
#endif
#ifndef BOARD_GIC_DIST_BASE
#define BOARD_GIC_DIST_BASE 0x08000000ULL
#endif
#ifndef BOARD_GIC_DIST_SIZE
#define BOARD_GIC_DIST_SIZE (128ULL * 1024)
#endif

bool AArch64MmuManager::map_kernel_regions() {
    // 1. Map RAM (0x40000000 .. 0x48000000, 128MB) for Kernel execution (Privileged RWX)
    if (!map_range(KERNEL_RAM_BASE, KERNEL_RAM_BASE, KERNEL_RAM_SIZE,
                   MapFlags::Read | MapFlags::Write | MapFlags::Execute)) {
        return false;
    }
    // 2. Map PL011 UART MMIO (0x09000000, 4KB) as Privileged Device memory
    if (!map(BOARD_UART0_BASE, BOARD_UART0_BASE,
             MapFlags::Read | MapFlags::Write | MapFlags::Device)) {
        return false;
    }
    // 3. Map GIC MMIO (0x08000000, 128KB) as Privileged Device memory
    if (!map_range(BOARD_GIC_DIST_BASE, BOARD_GIC_DIST_BASE, BOARD_GIC_DIST_SIZE,
                   MapFlags::Read | MapFlags::Write | MapFlags::Device)) {
        return false;
    }
#if defined(AURORA_MMU_MAP_VIRTIO)
    // 4. Map virtio-mmio transport window (0x0a000000, 32 slots x 0x200 = 16KB)
    //    as Privileged Device memory. 未映射访问会触发 translation fault
    //    （UART/GIC 之外的 MMIO 无隐式映射）。数值与
    //    boards/qemu/aarch64_virt/board.h 的 BOARD_VIRTIO_* 常量一致；
    //    本文件不含 board.h（host 测试共享），故按本文件既有 fallback 模式
    //    内联默认值。仅 AURORA_MMU_MAP_VIRTIO（板级 define）开启时映射，
    //    host 测试（test_mmu_manager）行为零变化。
    constexpr uint64_t kVirtioBase = 0x0a000000ULL;
    constexpr uint64_t kVirtioWindow = 32ULL * 0x200ULL;
    if (!map_range(kVirtioBase, kVirtioBase, kVirtioWindow,
                   MapFlags::Read | MapFlags::Write | MapFlags::Device)) {
        return false;
    }
#endif
    return true;
}

// ── Hardware MMU Management (ARMv8-A EL1 Registers) ──────────────────────────

void AArch64MmuManager::init_mmu_hardware() {
#if defined(__aarch64__) || defined(ARCH_AARCH64)
    // 1. Program MAIR_EL1
    __asm__ volatile("msr mair_el1, %0" : : "r"(MAIR_EL1_VALUE) : "memory");

    // 2. Program TCR_EL1:
    // T0SZ = 16 (48-bit VA, 2^(64-16) = 256TB)
    // TG0 = 00 (4KB granule)
    // SH0 = 11 (Inner Shareable)
    // ORGN0 = 01 (Normal Outer WB-WA)
    // IRGN0 = 01 (Normal Inner WB-WA)
    // IPS = 010 (40-bit PA space, 1TB)
    uint64_t tcr = (16ULL << 0)   // T0SZ = 16 (48-bit VA)
                 | (0ULL << 14)   // TG0 = 4KB
                 | (3ULL << 12)   // SH0 = Inner Shareable
                 | (1ULL << 10)   // ORGN0 = Normal Outer WB-WA
                 | (1ULL << 8)    // IRGN0 = Normal Inner WB-WA
                 | (2ULL << 32);  // IPS = 40-bit Physical Address (1TB)
    __asm__ volatile("msr tcr_el1, %0\n\t"
                     "isb\n\t"
                     :
                     : "r"(tcr)
                     : "memory");
#endif
}

void AArch64MmuManager::set_ttbr0(uintptr_t pgdir_base) {
#if defined(__aarch64__) || defined(ARCH_AARCH64)
    __asm__ volatile("msr ttbr0_el1, %0\n\t"
                     "isb\n\t"
                     "tlbi vmalle1is\n\t"
                     "dsb sy\n\t"
                     "isb\n\t"
                     :
                     : "r"(pgdir_base)
                     : "memory");
#else
    (void)pgdir_base;
#endif
}

void AArch64MmuManager::enable_mmu() {
#if defined(__aarch64__) || defined(ARCH_AARCH64)
    uint64_t sctlr;
    __asm__ volatile("mrs %0, sctlr_el1" : "=r"(sctlr));
    sctlr |= (1ULL << 0)   // M bit: MMU enable
           | (1ULL << 2)   // C bit: Data and unified cache enable
           | (1ULL << 12); // I bit: Instruction cache enable
    __asm__ volatile("msr sctlr_el1, %0\n\t"
                     "isb\n\t"
                     :
                     : "r"(sctlr)
                     : "memory");
#endif
}

void AArch64MmuManager::disable_mmu() {
#if defined(__aarch64__) || defined(ARCH_AARCH64)
    uint64_t sctlr;
    __asm__ volatile("mrs %0, sctlr_el1" : "=r"(sctlr));
    sctlr &= ~(1ULL << 0); // M bit: MMU disable
    __asm__ volatile("msr sctlr_el1, %0\n\t"
                     "isb\n\t"
                     :
                     : "r"(sctlr)
                     : "memory");
#endif
}

void AArch64MmuManager::invalidate_tlb_all() {
#if defined(__aarch64__) || defined(ARCH_AARCH64)
    __asm__ volatile("tlbi vmalle1is\n\t"
                     "dsb sy\n\t"
                     "isb\n\t"
                     :
                     :
                     : "memory");
#endif
}

void AArch64MmuManager::invalidate_tlb_va(uintptr_t vaddr) {
#if defined(__aarch64__) || defined(ARCH_AARCH64)
    uint64_t page = vaddr >> 12;
    // ARMv8-A 要求先 dsb ishst 保证页表写操作对所有观察者可见，再执行 tlbi
    __asm__ volatile("dsb ishst\n\t"
                     "tlbi vaae1is, %0\n\t"
                     "dsb ish\n\t"
                     "isb\n\t"
                     :
                     : "r"(page)
                     : "memory");
#else
    (void)vaddr;
#endif
}

} // namespace mmu
} // namespace kernel
} // namespace auroraos
