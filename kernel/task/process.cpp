// =============================================================================
// kernel/task/process.cpp
//
// 进程级隔离管理子系统实现
// =============================================================================
#include "process.hpp"
#include "../mm/mmu.hpp"
#include "../mm/mpu.hpp"

namespace auroraos {
namespace kernel {

namespace {

bool hits_disabled_srd(uintptr_t range_start, uintptr_t range_end, uintptr_t region_base, size_t region_size,
                       uint8_t srd_mask) noexcept {
    if (srd_mask == 0u || region_size < 256u) {
        return false;
    }
    const size_t sub_size = region_size >> 3;
    const size_t first_sub = static_cast<size_t>((range_start - region_base) / sub_size);
    const size_t last_sub = static_cast<size_t>((range_end - 1u - region_base) / sub_size);
    for (size_t s = first_sub; s <= last_sub && s < 8u; ++s) {
        if ((srd_mask & (1u << s)) != 0u) {
            return true;
        }
    }
    return false;
}

void copy_proc_name(char (&dst)[16], const char* src) noexcept {
    size_t i = 0;
    if (src != nullptr) {
        while (i < 15u && src[i] != '\0') {
            dst[i] = src[i];
            ++i;
        }
    }
    while (i < 16u) {
        dst[i++] = '\0';
    }
}

MapFlags perm_to_map_flags(uint8_t perm) noexcept {
    MapFlags flags = MapFlags::User;
    if (perm & ProcessRegionPerm::Read) {
        flags |= MapFlags::Read;
    }
    if (perm & ProcessRegionPerm::Write) {
        flags |= MapFlags::Write;
    }
    if (perm & ProcessRegionPerm::Execute) {
        flags |= MapFlags::Execute;
    }
    return flags;
}

} // namespace

ProcessManager& ProcessManager::instance() noexcept {
    static ProcessManager mgr;
    return mgr;
}

void ProcessManager::init() noexcept {
    IrqGuard guard;
    for (uint16_t i = 0; i < MAX_PROCESSES; ++i) {
        processes_[i] = ProcessControlBlock{};
        deferred_vasp_[i] = nullptr;
    }
    deferred_vasp_count_ = 0u;
}

void ProcessManager::reset() noexcept {
    {
        IrqGuard guard;
        for (uint16_t i = 0; i < MAX_PROCESSES; ++i) {
            if (processes_[i].vasp != nullptr) {
                enqueue_deferred_vasp_locked(processes_[i].vasp);
                processes_[i].vasp = nullptr;
                processes_[i].pgdir_base = 0u;
            }
            processes_[i] = ProcessControlBlock{};
        }
    }
    reclaim_deferred_vasp();
}

ProcessControlBlock* ProcessManager::slot_for_pid(uint16_t pid) noexcept {
    if (pid == 0u || pid > MAX_PROCESSES) {
        return nullptr;
    }
    return &processes_[pid - 1u];
}

const ProcessControlBlock* ProcessManager::slot_for_pid(uint16_t pid) const noexcept {
    if (pid == 0u || pid > MAX_PROCESSES) {
        return nullptr;
    }
    return &processes_[pid - 1u];
}

void ProcessManager::enqueue_deferred_vasp_locked(VirtualAddressSpace* vas) noexcept {
    if (!vas) {
        return;
    }
    if (deferred_vasp_count_ < MAX_PROCESSES) {
        deferred_vasp_[deferred_vasp_count_++] = vas;
    }
}

void ProcessManager::reclaim_deferred_vasp() noexcept {
#if (defined(ARCH_AARCH64) || defined(AURORA_HOST_TEST)) && !defined(AURORA_NO_MMU)
    while (true) {
        VirtualAddressSpace* vas = nullptr;
        {
            IrqGuard guard;
            if (deferred_vasp_count_ == 0u) {
                break;
            }
            vas = deferred_vasp_[--deferred_vasp_count_];
            deferred_vasp_[deferred_vasp_count_] = nullptr;
        }
        Mmu::instance().destroy_vas(vas);
    }
#else
    IrqGuard guard;
    deferred_vasp_count_ = 0u;
#endif
}

ProcessControlBlock* ProcessManager::create_process(const char* name, TaskPrivilege priv, uint16_t parent_pid,
                                                    uint32_t mem_quota_bytes, bool create_vas) noexcept {
    reclaim_deferred_vasp();

    // 若需要 MMU 独立地址空间，在开中断线程上下文先分配页表，避免在 IrqGuard 内调用堆分配
    VirtualAddressSpace* new_vas = nullptr;
#if (defined(ARCH_AARCH64) || defined(AURORA_HOST_TEST)) && !defined(AURORA_NO_MMU)
    if (create_vas && Mmu::instance().is_mmu_supported()) {
        new_vas = Mmu::instance().create_vas();
        if (!new_vas) {
            return nullptr;
        }
    }
#else
    (void)create_vas;
#endif

    ProcessControlBlock* allocated = nullptr;
    {
        IrqGuard guard;
        for (uint16_t i = 0; i < MAX_PROCESSES; ++i) {
            ProcessControlBlock& slot = processes_[i];
            const bool reusable = (slot.state == ProcessState::Unallocated) ||
                                  ((slot.state == ProcessState::Terminated || slot.state == ProcessState::Faulted) &&
                                   slot.thread_mask == 0u);
            if (!reusable) {
                continue;
            }
            if (slot.vasp != nullptr) {
                enqueue_deferred_vasp_locked(slot.vasp);
            }
            slot = ProcessControlBlock{};
            slot.pid = static_cast<uint16_t>(i + 1u);
            slot.parent_pid = parent_pid;
            slot.state = ProcessState::Created;
            slot.privilege = priv;
            slot.mem_quota_bytes = mem_quota_bytes;
            slot.vasp = new_vas;
            slot.pgdir_base = new_vas ? new_vas->get_pgdir_base() : 0u;
            slot.domain.region_count = 0u;
            slot.domain.version = 1u;
            slot.domain.seal();
            copy_proc_name(slot.name, name);
            allocated = &slot;
            break;
        }
    }

    if (!allocated && new_vas) {
#if (defined(ARCH_AARCH64) || defined(AURORA_HOST_TEST)) && !defined(AURORA_NO_MMU)
        Mmu::instance().destroy_vas(new_vas);
#endif
    }
    return allocated;
}

ProcessControlBlock* ProcessManager::spawn_user_process(const char* name,
                                                        void (*entry)(void),
                                                        uint32_t* stack_space,
                                                        uint32_t stack_size,
                                                        uint8_t stack_size_pow2,
                                                        TaskPriority prio,
                                                        uintptr_t data_base,
                                                        uint32_t data_size,
                                                        uint8_t data_size_pow2,
                                                        uint32_t mem_quota_bytes,
                                                        TaskControlBlock** out_task) noexcept {
    if (!entry || !stack_space || stack_size == 0u) {
        return nullptr;
    }

    ProcessControlBlock* proc = create_process(name, TaskPrivilege::User, 0u, mem_quota_bytes, /*create_vas=*/false);
    if (!proc) {
        return nullptr;
    }

    // 1. 创建非特权主线程（若栈对齐则自动计算 SRD 栈哨兵掩码）
    TaskControlBlock* task = Scheduler::instance().create_task(
        entry, stack_space, stack_size, prio, stack_size_pow2, TaskPrivilege::User);
    if (!task) {
        terminate_process(proc->pid, -1, 0u);
        reclaim_process(proc->pid);
        return nullptr;
    }

    // 2. 注册进程私有栈区（RW + XN，含 SRD 哨兵）
    const uintptr_t stack_addr = reinterpret_cast<uintptr_t>(stack_space);
    uint8_t effective_stack_pow2 = 0u;
    if (stack_size_pow2 >= 5u && stack_size_pow2 <= 17u) {
        const uintptr_t span = static_cast<uintptr_t>(1u) << stack_size_pow2;
        if ((stack_addr & (span - 1u)) == 0u && stack_size <= span) {
            effective_stack_pow2 = stack_size_pow2;
        }
    }
    if (!add_region(proc->pid, stack_addr, stack_size, effective_stack_pow2, ProcessRegionPerm::ReadWrite,
                    task->memory.subregion_disable)) {
        Scheduler::instance().terminate_task(task->scheduler.id);
        terminate_process(proc->pid, -1, 0u);
        reclaim_process(proc->pid);
        return nullptr;
    }

    // 3. 注册可选进程私有数据/缓冲区（RW + XN，严禁执行）
    if (data_base != 0u && data_size > 0u) {
        if (!add_region(proc->pid, data_base, data_size, data_size_pow2, ProcessRegionPerm::ReadWrite, 0u)) {
            Scheduler::instance().terminate_task(task->scheduler.id);
            terminate_process(proc->pid, -1, 0u);
            reclaim_process(proc->pid);
            return nullptr;
        }
    }

    // 4. 将任务挂载到进程
    if (!attach_task(proc->pid, task)) {
        Scheduler::instance().terminate_task(task->scheduler.id);
        terminate_process(proc->pid, -1, 0u);
        reclaim_process(proc->pid);
        return nullptr;
    }

    if (out_task) {
        *out_task = task;
    }
    return proc;
}

bool ProcessManager::add_region(uint16_t pid, uintptr_t base, uint32_t size_bytes, uint8_t size_pow2, uint8_t perm,
                                uint8_t subregion_disable) noexcept {
    // 1. 强制 W^X：绝不允许任何区域同时具备写权限与执行权限
    if ((perm & ProcessRegionPerm::Write) && (perm & ProcessRegionPerm::Execute)) {
        return false;
    }
    // 必须至少具有一项可读/可写/可执行权限
    if (perm == ProcessRegionPerm::None) {
        return false;
    }
    // 2. 边界与回绕校验
    if (base == 0u || size_bytes == 0u) {
        return false;
    }
    const uintptr_t end = base + size_bytes;
    if (end < base) {
        return false;
    }
    // 3. 若参与硬件 MPU/PMP 编程，校验 2 的幂次范围 [5..17] 及基址对齐
    if (size_pow2 != 0u) {
        if (size_pow2 < 5u || size_pow2 > 17u) {
            return false;
        }
        const uintptr_t region_span = static_cast<uintptr_t>(1u) << size_pow2;
        if ((base & (region_span - 1u)) != 0u) {
            return false;
        }
        if (size_bytes > region_span) {
            return false;
        }
    }

    VirtualAddressSpace* vas_to_map = nullptr;
    {
        IrqGuard guard;
        ProcessControlBlock* proc = slot_for_pid(pid);
        if (!proc || (proc->state != ProcessState::Created && proc->state != ProcessState::Running)) {
            return false;
        }
        if (!proc->domain.is_valid() || proc->domain.region_count >= ProcessDomain::MAX_REGIONS) {
            return false;
        }
        // 4. 进程内存配额校验（若设置了非零配额）
        if (proc->mem_quota_bytes > 0u) {
            if (size_bytes > proc->mem_quota_bytes || proc->mem_used_bytes > proc->mem_quota_bytes - size_bytes) {
                return false;
            }
        }
        vas_to_map = proc->vasp;
    }

    // 若进程持有 MMU 虚拟地址空间，先在开中断上下文同步建立页表映射（内部校验禁写内核/MMIO区）
    if (vas_to_map != nullptr) {
        const MapFlags flags = perm_to_map_flags(perm);
        if (!vas_to_map->map_range(base, base, size_bytes, flags)) {
            return false;
        }
    }

    IrqGuard guard;
    ProcessControlBlock* proc = slot_for_pid(pid);
    if (!proc || (proc->state != ProcessState::Created && proc->state != ProcessState::Running) ||
        !proc->domain.is_valid() || proc->domain.region_count >= ProcessDomain::MAX_REGIONS) {
        return false;
    }
    if (proc->mem_quota_bytes > 0u &&
        (size_bytes > proc->mem_quota_bytes || proc->mem_used_bytes > proc->mem_quota_bytes - size_bytes)) {
        return false;
    }

    const uint8_t idx = proc->domain.region_count;
    ProcessRegion& r = proc->domain.regions[idx];
    r.base = base;
    r.size_bytes = size_bytes;
    r.size_pow2 = size_pow2;
    r.subregion_disable = subregion_disable;
    r.perm = perm;
    r.mpu_slot = static_cast<uint8_t>(ProcessDomain::FIRST_MPU_SLOT + idx);
    proc->domain.region_count = static_cast<uint8_t>(idx + 1u);
    proc->domain.version++;
    proc->domain.seal();
    proc->mem_used_bytes += size_bytes;
    return true;
}

bool ProcessManager::attach_task(uint16_t pid, TaskControlBlock* task) noexcept {
    if (!task) {
        return false;
    }
    IrqGuard guard;
    ProcessControlBlock* proc = slot_for_pid(pid);
    if (!proc || (proc->state != ProcessState::Created && proc->state != ProcessState::Running)) {
        return false;
    }
    if (task->scheduler.state == TaskState::Unallocated || task->scheduler.state == TaskState::Terminated) {
        return false;
    }
    if (task->scheduler.id >= 32u) {
        return false;
    }
    // 禁止已归属其他进程的任务重复绑定
    if (task->security.process_id != 0u && task->security.process_id != pid) {
        return false;
    }
    // 特权隔离约束：用户进程绝不允许挂载内核特权任务
    if (proc->privilege == TaskPrivilege::User && task->privilege == static_cast<uint32_t>(TaskPrivilege::Kernel)) {
        return false;
    }

    task->security.process_id = pid;
    if (proc->vasp != nullptr) {
        task->memory.vasp = proc->vasp;
        task->memory.pgdir_base = proc->pgdir_base;
    }
    if (proc->thread_mask == 0u) {
        proc->primary_task_id = task->scheduler.id;
    }
    proc->thread_mask |= (1u << task->scheduler.id);
    proc->state = ProcessState::Running;
    return true;
}

void ProcessManager::detach_task(uint16_t pid, uint32_t task_id) noexcept {
    if (task_id >= 32u) {
        return;
    }
    IrqGuard guard;
    ProcessControlBlock* proc = slot_for_pid(pid);
    if (!proc || proc->state == ProcessState::Unallocated) {
        return;
    }
    proc->thread_mask &= ~(1u << task_id);
    if (proc->thread_mask == 0u && (proc->state == ProcessState::Running || proc->state == ProcessState::Created)) {
        proc->state = ProcessState::Terminated;
        if (proc->vasp != nullptr) {
            enqueue_deferred_vasp_locked(proc->vasp);
            proc->vasp = nullptr;
            proc->pgdir_base = 0u;
        }
    }
}

void ProcessManager::terminate_process(uint16_t pid, int32_t exit_code, uint32_t fault_code) noexcept {
    uint32_t mask_to_kill = 0u;
    {
        IrqGuard guard;
        ProcessControlBlock* proc = slot_for_pid(pid);
        if (!proc || proc->state == ProcessState::Unallocated) {
            return;
        }
        if (proc->state == ProcessState::Terminated || proc->state == ProcessState::Faulted) {
            return;
        }
        mask_to_kill = proc->thread_mask;
        proc->thread_mask = 0u;
        proc->exit_code = exit_code;
        proc->fault_code = fault_code;
        proc->state = (fault_code != 0u) ? ProcessState::Faulted : ProcessState::Terminated;
        if (proc->vasp != nullptr) {
            enqueue_deferred_vasp_locked(proc->vasp);
            proc->vasp = nullptr;
            proc->pgdir_base = 0u;
        }
        // 先解除所有成员线程的 process_id 与共享 vasp 绑定，避免 terminate_task 回调重入或重复释放
        while (mask_to_kill != 0u) {
            const int32_t tid = Arch::find_lowest_bit(mask_to_kill);
            if (tid < 0) {
                break;
            }
            mask_to_kill &= ~(1u << static_cast<uint32_t>(tid));
            TaskControlBlock* member = Scheduler::instance().get_task_by_id(static_cast<uint32_t>(tid));
            if (member != nullptr && member->security.process_id == pid) {
                member->security.process_id = 0u;
                member->memory.vasp = nullptr;
                member->memory.pgdir_base = 0u;
                Scheduler::instance().terminate_task(static_cast<uint32_t>(tid));
            }
        }
    }
}

bool ProcessManager::reclaim_process(uint16_t pid) noexcept {
    bool reclaimed = false;
    {
        IrqGuard guard;
        ProcessControlBlock* proc = slot_for_pid(pid);
        if (!proc) {
            return false;
        }
        if ((proc->state != ProcessState::Terminated && proc->state != ProcessState::Faulted) ||
            proc->thread_mask != 0u) {
            return false;
        }
        if (proc->vasp != nullptr) {
            enqueue_deferred_vasp_locked(proc->vasp);
        }
        *proc = ProcessControlBlock{};
        reclaimed = true;
    }
    if (reclaimed && !Arch::in_interrupt()) {
        reclaim_deferred_vasp();
    }
    return reclaimed;
}

ProcessControlBlock* ProcessManager::find_process(uint16_t pid) noexcept {
    ProcessControlBlock* proc = slot_for_pid(pid);
    if (!proc || proc->state == ProcessState::Unallocated) {
        return nullptr;
    }
    return proc;
}

const ProcessControlBlock* ProcessManager::find_process(uint16_t pid) const noexcept {
    const ProcessControlBlock* proc = slot_for_pid(pid);
    if (!proc || proc->state == ProcessState::Unallocated) {
        return nullptr;
    }
    return proc;
}

ProcessControlBlock* ProcessManager::get_process_for_task(const TaskControlBlock* task) noexcept {
    if (!task || task->security.process_id == 0u) {
        return nullptr;
    }
    return find_process(task->security.process_id);
}

const ProcessControlBlock* ProcessManager::get_process_for_task(const TaskControlBlock* task) const noexcept {
    if (!task || task->security.process_id == 0u) {
        return nullptr;
    }
    return find_process(task->security.process_id);
}

bool ProcessManager::validate_process_ptr(uint16_t pid, uintptr_t addr, size_t len, bool need_write) const noexcept {
    if (addr == 0u || len == 0u) {
        return false;
    }
    const uintptr_t end = addr + len;
    if (end < addr) {
        return false;
    }

    const ProcessControlBlock* proc = find_process(pid);
    if (!proc || (proc->state != ProcessState::Created && proc->state != ProcessState::Running)) {
        return false;
    }
    if (!proc->domain.is_valid()) {
        return false;
    }

    for (uint8_t i = 0; i < proc->domain.region_count; ++i) {
        const ProcessRegion& r = proc->domain.regions[i];
        if (r.base == 0u || r.size_bytes == 0u) {
            continue;
        }
        const uintptr_t r_end = r.base + r.size_bytes;
        if (r_end < r.base) {
            continue;
        }
        if (addr < r.base || end > r_end) {
            continue;
        }
        if (need_write) {
            if ((r.perm & ProcessRegionPerm::Write) == 0u) {
                return false;
            }
        } else {
            if ((r.perm & ProcessRegionPerm::Read) == 0u) {
                return false;
            }
        }
        // 若配置了 MPU SRD 子区域禁用，校验目标范围不得落入被禁用的哨兵子区
        if (r.subregion_disable != 0u && r.size_pow2 >= 8u && r.size_pow2 <= 17u) {
            const size_t mpu_span = static_cast<size_t>(1u) << r.size_pow2;
            if (hits_disabled_srd(addr, end, r.base, mpu_span, r.subregion_disable)) {
                return false;
            }
        }
        return true;
    }

    return false;
}

int ProcessManager::validate_process_code_ptr(uint16_t pid, uintptr_t addr) const noexcept {
    if (addr == 0u) {
        return -1;
    }
    // 清除 ARM Thumb 最低位以便与段基址对齐比较
    const uintptr_t aligned_addr = addr & ~static_cast<uintptr_t>(1u);

    // 先检查是否命中任何活跃进程的保护域
    for (uint16_t i = 0; i < MAX_PROCESSES; ++i) {
        const ProcessControlBlock& proc = processes_[i];
        if (proc.state != ProcessState::Created && proc.state != ProcessState::Running) {
            continue;
        }
        if (!proc.domain.is_valid()) {
            continue;
        }
        for (uint8_t r_idx = 0; r_idx < proc.domain.region_count; ++r_idx) {
            const ProcessRegion& r = proc.domain.regions[r_idx];
            if (r.base == 0u || r.size_bytes == 0u) {
                continue;
            }
            const uintptr_t r_end = r.base + r.size_bytes;
            if (r_end < r.base) {
                continue;
            }
            if (aligned_addr >= r.base && aligned_addr < r_end) {
                if (proc.pid != pid) {
                    // 严禁跨进程跳转至其他进程的任何区域
                    return -1;
                }
                const bool is_exec = (r.perm & ProcessRegionPerm::Execute) != 0u;
                const bool is_write = (r.perm & ProcessRegionPerm::Write) != 0u;
                return (is_exec && !is_write) ? 1 : -1;
            }
        }
    }
    return 0;
}

void ProcessManager::clear_user_mpu_slots() noexcept {
    for (uint8_t slot = ProcessDomain::FIRST_MPU_SLOT; slot <= ProcessDomain::LAST_MPU_SLOT; ++slot) {
        MPU::instance().disable_region(slot);
    }
}

void ProcessManager::apply_task_isolation(const TaskControlBlock* next) const noexcept {
    if (!next || next->security.process_id == 0u) {
        clear_user_mpu_slots();
        return;
    }

    const ProcessControlBlock* proc = find_process(next->security.process_id);
    if (!proc || (proc->state != ProcessState::Created && proc->state != ProcessState::Running)) {
        clear_user_mpu_slots();
        return;
    }
    if (!proc->domain.is_valid()) {
        KERNEL_ASSERT(false, "ProcessDomain CRC32 mismatch");
        clear_user_mpu_slots();
        return;
    }

    uint8_t programmed_mask = 0u;
    for (uint8_t i = 0; i < proc->domain.region_count; ++i) {
        const ProcessRegion& r = proc->domain.regions[i];
        if (r.size_pow2 < 5u || r.size_pow2 > 17u) {
            continue;
        }
        if (r.mpu_slot < ProcessDomain::FIRST_MPU_SLOT || r.mpu_slot > ProcessDomain::LAST_MPU_SLOT) {
            continue;
        }
        // W^X 二次防线（防内存篡改）
        if ((r.perm & ProcessRegionPerm::Write) && (r.perm & ProcessRegionPerm::Execute)) {
            KERNEL_ASSERT(false, "ProcessDomain W^X violation");
            clear_user_mpu_slots();
            return;
        }
        const uintptr_t align_mask = (static_cast<uintptr_t>(1u) << r.size_pow2) - 1u;
        if ((r.base & align_mask) != 0u) {
            KERNEL_ASSERT(false, "ProcessDomain region misaligned");
            clear_user_mpu_slots();
            return;
        }
        const uint32_t ap = (r.perm & ProcessRegionPerm::Write) ? MPU::AP_ALL_RW : MPU::AP_ALL_RO;
        const bool xn = (r.perm & ProcessRegionPerm::Execute) == 0u;
        MPU::instance().configure_region(r.mpu_slot, r.base, r.size_pow2, ap, xn, /*is_device=*/false,
                                         r.subregion_disable);
        programmed_mask |= static_cast<uint8_t>(1u << (r.mpu_slot - ProcessDomain::FIRST_MPU_SLOT));
    }

    // 显式清除本进程未占用的用户槽位，杜绝前一个进程的 MPU/PMP 映射残留泄漏
    for (uint8_t slot = ProcessDomain::FIRST_MPU_SLOT; slot <= ProcessDomain::LAST_MPU_SLOT; ++slot) {
        const uint8_t bit = static_cast<uint8_t>(1u << (slot - ProcessDomain::FIRST_MPU_SLOT));
        if ((programmed_mask & bit) == 0u) {
            MPU::instance().disable_region(slot);
        }
    }
}

uint32_t ProcessManager::get_active_process_count() const noexcept {
    IrqGuard guard;
    uint32_t count = 0u;
    for (uint16_t i = 0; i < MAX_PROCESSES; ++i) {
        if (processes_[i].state == ProcessState::Created || processes_[i].state == ProcessState::Running) {
            ++count;
        }
    }
    return count;
}

} // namespace kernel
} // namespace auroraos

extern "C" void kernel_process_on_task_exit(uint16_t pid, uint32_t task_id) {
    auroraos::kernel::ProcessManager::instance().detach_task(pid, task_id);
}

extern "C" void kernel_process_on_scheduler_init(void) {
    auroraos::kernel::ProcessManager::instance().reset();
}

extern "C" bool kernel_validate_process_ptr(uint16_t pid, uintptr_t addr, size_t len, bool need_write) {
    return auroraos::kernel::ProcessManager::instance().validate_process_ptr(pid, addr, len, need_write);
}

extern "C" int kernel_validate_process_code_ptr(uint16_t pid, uintptr_t addr) {
    return auroraos::kernel::ProcessManager::instance().validate_process_code_ptr(pid, addr);
}
