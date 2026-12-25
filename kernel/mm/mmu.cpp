// =============================================================================
// kernel/mm/mmu.cpp
//
// 统一虚拟内存与 MMU 多任务地址空间隔离子系统实现
// =============================================================================
#include "mmu.hpp"
#include "../task/task.hpp"
#include "../../arch/arm/cortex-a/mmu/mmu_manager.hpp"

namespace auroraos {
namespace kernel {

Mmu& Mmu::instance() {
    static Mmu mmu;
    return mmu;
}

Mmu::Mmu() : kernel_vas_(nullptr), mmu_enabled_(false) {}

bool Mmu::init(void* page_pool, size_t pool_size) {
    if (page_pool && pool_size > 0) {
        // Tear down any existing kernel VAS first so its page tables are
        // returned to the *current* allocator. Re-binding the pool then
        // overwriting those pages would leave kernel_vas_ pointing at a
        // free-list-corrupted page directory (translate() silently fails).
        if (kernel_vas_) {
            destroy_vas(kernel_vas_);
            kernel_vas_ = nullptr;
        }
        PageAllocator::instance().init(page_pool, pool_size);
    }

    // 创建内核常驻虚拟地址空间
    if (!kernel_vas_) {
        kernel_vas_ = create_vas();
    }

#if defined(ARCH_AARCH64)
    if (kernel_vas_) {
        mmu::AArch64MmuManager::init_mmu_hardware();
        mmu::AArch64MmuManager::set_ttbr0(kernel_vas_->get_pgdir_base());
        enable_mmu();
    }
#endif

    return kernel_vas_ != nullptr;
}

bool Mmu::is_mmu_supported() const {
#if defined(ARCH_AARCH64) || defined(AURORA_HOST_TEST)
    return true;
#else
    return false;
#endif
}

bool Mmu::is_mmu_enabled() const {
    return mmu_enabled_;
}

void Mmu::enable_mmu() {
#if defined(ARCH_AARCH64)
    mmu::AArch64MmuManager::enable_mmu();
#endif
    mmu_enabled_ = true;
}

void Mmu::disable_mmu() {
#if defined(ARCH_AARCH64)
    mmu::AArch64MmuManager::disable_mmu();
#endif
    mmu_enabled_ = false;
}

VirtualAddressSpace* Mmu::create_vas() {
    auto* vas = new mmu::AArch64MmuManager();
    if (vas) {
        if (!vas->map_kernel_regions()) {
            delete vas;
            return nullptr;
        }
    }
    return vas;
}

void Mmu::destroy_vas(VirtualAddressSpace* vas) {
    if (vas) {
        delete vas;
    }
}

VirtualAddressSpace* Mmu::get_kernel_vas() {
    return kernel_vas_;
}

bool Mmu::create_task_vas(TaskControlBlock* task) {
    if (!task)
        return false;

    // 清理可能已存在的旧地址空间
    destroy_task_vas(task);

    VirtualAddressSpace* vas = create_vas();
    if (!vas)
        return false;

    task->memory.vasp = vas;
    task->memory.pgdir_base = vas->get_pgdir_base();
    return true;
}

void Mmu::destroy_task_vas(TaskControlBlock* task) {
    if (!task)
        return;

    if (task->memory.vasp) {
        destroy_vas(task->memory.vasp);
        task->memory.vasp = nullptr;
        task->memory.pgdir_base = 0;
    }
}

void Mmu::switch_vas(TaskControlBlock* task) {
    if (!task)
        return;

    uintptr_t pgdir = task->memory.pgdir_base;
    if (pgdir == 0 && kernel_vas_) {
        pgdir = kernel_vas_->get_pgdir_base();
    }

    if (pgdir != 0) {
        Arch::switch_address_space(pgdir);
    }
}

namespace {

// 校验用户虚拟地址区间：禁止越界回绕，且不得覆盖内核常驻 RAM 或特权 MMIO 区域
// （GIC/UART/VirtIO 位于 0x08000000..0x0B000000，内核 RAM 位于 0x40000000..0x48000000），
// 防止通过 protect_user_memory/map_user_memory 将内核内存改标为 EL0 可读写或撤销内核映射。
bool is_valid_user_va_range(uintptr_t vaddr, size_t size) noexcept {
    if (size == 0) {
        return false;
    }
    const uintptr_t end = vaddr + size;
    if (end < vaddr) {
        return false;
    }
    auto overlaps = [&](uint64_t r_start, uint64_t r_end) noexcept {
        return static_cast<uint64_t>(vaddr) < r_end && static_cast<uint64_t>(end) > r_start;
    };
    if (overlaps(0x08000000ULL, 0x0B000000ULL)) {
        return false;
    }
    constexpr uint64_t kKernelRamSize =
#ifdef KERNEL_RAM_SIZE
        static_cast<uint64_t>(KERNEL_RAM_SIZE);
#else
        128ULL * 1024 * 1024;
#endif
    if (overlaps(static_cast<uint64_t>(KERNEL_RAM_BASE),
                 static_cast<uint64_t>(KERNEL_RAM_BASE) + kKernelRamSize)) {
        return false;
    }
    return true;
}

} // namespace

bool Mmu::map_user_memory(TaskControlBlock* task, uintptr_t vaddr, uintptr_t paddr, size_t size, MapFlags flags) {
    if (!task || !task->memory.vasp || !is_valid_user_va_range(vaddr, size))
        return false;

    // 强制确保 User 权限位
    flags |= MapFlags::User;

    return task->memory.vasp->map_range(vaddr, paddr, size, flags);
}

bool Mmu::unmap_user_memory(TaskControlBlock* task, uintptr_t vaddr, size_t size) {
    if (!task || !task->memory.vasp || !is_valid_user_va_range(vaddr, size))
        return false;

    return task->memory.vasp->unmap_range(vaddr, size);
}

bool Mmu::protect_user_memory(TaskControlBlock* task, uintptr_t vaddr, size_t size, MapFlags flags) {
    if (!task || !task->memory.vasp || !is_valid_user_va_range(vaddr, size))
        return false;

    flags |= MapFlags::User;
    return task->memory.vasp->protect_range(vaddr, size, flags);
}

bool Mmu::translate(TaskControlBlock* task, uintptr_t vaddr, uintptr_t* paddr_out, MapFlags* flags_out) const {
    if (!task || !task->memory.vasp)
        return false;

    return task->memory.vasp->translate(vaddr, paddr_out, flags_out);
}

} // namespace kernel
} // namespace auroraos
