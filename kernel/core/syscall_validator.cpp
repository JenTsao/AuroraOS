// =============================================================================
// kernel/core/syscall_validator.cpp
//
// 用户态指针与内存区间合法性校验器实现
// =============================================================================
#include "syscall_validator.hpp"
#include "../task/task.hpp"
#include "../mm/memory.hpp"
#include "../mm/mmu.hpp"

extern "C" bool kernel_validate_process_ptr(uint16_t pid, uintptr_t addr, size_t len, bool need_write);
extern "C" int kernel_validate_process_code_ptr(uint16_t pid, uintptr_t addr);

#if defined(AURORA_HOST_TEST)
extern "C" {
    extern uintptr_t _flash_start;
    extern uintptr_t _flash_end;
    extern uintptr_t _sdata;
    extern uintptr_t _edata;
    extern uintptr_t _sbss;
    extern uintptr_t _ebss;
    extern uintptr_t _heap_start;
    extern uintptr_t _heap_end;
}
static inline uintptr_t sym_val(const uintptr_t& sym) {
    return sym;
}
#else
extern "C" {
    __attribute__((weak)) extern uint32_t _flash_start;
    __attribute__((weak)) extern uint32_t _flash_end;
    __attribute__((weak)) extern uint32_t _sdata;
    __attribute__((weak)) extern uint32_t _edata;
    __attribute__((weak)) extern uint32_t _sbss;
    __attribute__((weak)) extern uint32_t _ebss;
    __attribute__((weak)) extern uint32_t _heap_start;
    __attribute__((weak)) extern uint32_t _heap_end;
}
static inline uintptr_t sym_val(const uint32_t& sym) {
    return reinterpret_cast<uintptr_t>(&sym);
}
#endif

namespace auroraos {
namespace kernel {

constexpr size_t MAX_SYSCALL_USER_PTR_LEN = 16 * 1024 * 1024; // 16MB

bool SyscallValidator::validate_user_ptr(const void* ptr, size_t len, uintptr_t task_stack_base, size_t task_stack_size,
                                         bool /*need_write*/) noexcept {
    if (!ptr)
        return false;

    if (len > MAX_SYSCALL_USER_PTR_LEN)
        return false;

    const uintptr_t p = reinterpret_cast<uintptr_t>(ptr);
    const uintptr_t end = p + len;

    // 整数溢出与回绕检查
    if (end < p)
        return false;

    // 0 长度指针非空即合法
    if (len == 0)
        return true;

    // 检查是否在任务私有栈空间内 (栈空间为可读写内存)
    if (task_stack_size > 0) {
        if (p >= task_stack_base && end <= task_stack_base + task_stack_size) {
            return true;
        }
    }

    return false;
}

bool SyscallValidator::validate_user_ptr(const void* ptr, size_t len,
                                         const TaskControlBlock* task,
                                         bool need_write) noexcept {
    if (!ptr)
        return false;

    if (len > MAX_SYSCALL_USER_PTR_LEN)
        return false;

    const uintptr_t p = reinterpret_cast<uintptr_t>(ptr);
    const uintptr_t end = p + len;

    if (end < p)
        return false;

    if (len == 0)
        return true;

    if (task != nullptr) {
        const bool is_user = (task->privilege == static_cast<uint32_t>(TaskPrivilege::User));

        // (0) 进程级多区域保护域校验（强制读写权限与 SRD 子区哨兵约束，阻断跨进程越界）
        if (task->security.process_id != 0u) {
            if (kernel_validate_process_ptr(task->security.process_id, p, len, need_write)) {
                return true;
            }
        }
        auto hits_disabled_srd = [](uintptr_t range_start, uintptr_t range_end, uintptr_t region_base,
                                    size_t region_size, uint8_t srd_mask) noexcept -> bool {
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
        };

        // (1) 检查任务栈底水印与私有栈基址（用户态强制检查 MPU SRD 禁用子区，防止内核代写栈哨兵区）
        uintptr_t stack_base = task->memory.stack_base;
        size_t stack_size = (task->memory.size_pow2 > 0 && task->memory.size_pow2 < 32)
                                ? (static_cast<size_t>(1) << task->memory.size_pow2)
                                : 0;

        if (stack_size > 0 && p >= stack_base && end <= stack_base + stack_size) {
            if (!is_user || !hits_disabled_srd(p, end, stack_base, stack_size, task->memory.subregion_disable)) {
                return true;
            }
        }

        if (task->stack_canary_ptr != nullptr) {
            uintptr_t canary_addr = reinterpret_cast<uintptr_t>(task->stack_canary_ptr);
            if (stack_size > 0 && p >= canary_addr && end <= canary_addr + stack_size) {
                if (!is_user || !hits_disabled_srd(p, end, canary_addr, stack_size, task->memory.subregion_disable)) {
                    return true;
                }
            }
        }

        // (2) 检查任务 MPU / PMP 沙盒保护区域
        if (task->memory.mpu_sandbox.is_valid()) {
            uintptr_t sb_base = task->memory.mpu_sandbox.stack_base;
            size_t sb_size = (task->memory.mpu_sandbox.size_pow2 > 0 && task->memory.mpu_sandbox.size_pow2 < 32)
                                 ? (static_cast<size_t>(1) << task->memory.mpu_sandbox.size_pow2)
                                 : 0;
            if (sb_size > 0 && p >= sb_base && end <= sb_base + sb_size) {
                if (!is_user ||
                    !hits_disabled_srd(p, end, sb_base, sb_size, task->memory.mpu_sandbox.subregion_disable)) {
                    return true;
                }
            }
        }

        // (3) 检查 MMU 虚拟地址空间已映射的用户页 (MMU User Pages)
        if (task->memory.vasp != nullptr) {
            uintptr_t cur_va = p & ~(MMU_PAGE_SIZE - 1);
            bool all_mapped_valid = true;
            while (cur_va < end) {
                uintptr_t pa = 0;
                MapFlags flags = MapFlags::None;
                if (!task->memory.vasp->translate(cur_va, &pa, &flags)) {
                    all_mapped_valid = false;
                    break;
                }
                // 必须具有 User 访问权限
                if (!test_flags(flags, MapFlags::User)) {
                    all_mapped_valid = false;
                    break;
                }
                // 若需要写权限，必须具备 Write 标志；只读访问须具备 Read 标志
                if (need_write && !test_flags(flags, MapFlags::Write)) {
                    all_mapped_valid = false;
                    break;
                }
                if (!need_write && !test_flags(flags, MapFlags::Read)) {
                    all_mapped_valid = false;
                    break;
                }
                const uintptr_t next_va = cur_va + MMU_PAGE_SIZE;
                if (next_va < cur_va) {
                    // 顶页回绕防护：已验证包含 end 的最高虚拟页
                    break;
                }
                cur_va = next_va;
            }
            if (all_mapped_valid) {
                return true;
            }
        }

        // (4) 若为特权内核任务，允许访问内核堆/数据段/BSS与只读Flash
        if (task->privilege == static_cast<uint32_t>(TaskPrivilege::Kernel)) {
            if (KernelHeap::instance().contains(ptr, len)) {
                return true;
            }
            const uintptr_t heap_s = sym_val(_heap_start);
            const uintptr_t heap_e = sym_val(_heap_end);
            if (heap_s != heap_e && p >= heap_s && end <= heap_e) {
                return true;
            }
            const uintptr_t data_s = sym_val(_sdata);
            const uintptr_t data_e = sym_val(_edata);
            if (data_s != data_e && p >= data_s && end <= data_e) {
                return true;
            }
            const uintptr_t bss_s = sym_val(_sbss);
            const uintptr_t bss_e = sym_val(_ebss);
            if (bss_s != bss_e && p >= bss_s && end <= bss_e) {
                return true;
            }
            if (!need_write) {
                const uintptr_t flash_s = sym_val(_flash_start);
                const uintptr_t flash_e = sym_val(_flash_end);
                if (flash_s != flash_e && p >= flash_s && end <= flash_e) {
                    return true;
                }
            }
        }
    }

    // 说明：栈/沙盒/MMU 分支按"任务私有内存恒为可读写"假设放行，
    // need_write 仅在 MMU 页权限与 Kernel 特权 Flash 只读分支生效。

    // 此前版本在尾部用同一 stack_base/size 再跑一遍 4 参重载——
    // 前文已检查且失败，属死代码且制造"存在额外放行路径"的错觉，已删除。
    return false;
}

bool SyscallValidator::validate_user_code_ptr(const void* fn_ptr, const TaskControlBlock* task) noexcept {
    if (!fn_ptr || !task) {
        return false;
    }
    const uintptr_t raw_addr = reinterpret_cast<uintptr_t>(fn_ptr);
    const uintptr_t addr = raw_addr & ~static_cast<uintptr_t>(1u); // 兼容 Thumb LSB=1

    // 1. 严禁跳转到内核堆或内核 Data/BSS（W^X 与特权隔离防线）
    if (KernelHeap::instance().contains(reinterpret_cast<const void*>(addr), 1u)) {
        return false;
    }
    const uintptr_t heap_s = sym_val(_heap_start);
    const uintptr_t heap_e = sym_val(_heap_end);
    if (heap_s != heap_e && addr >= heap_s && addr < heap_e) {
        return false;
    }
    const uintptr_t data_s = sym_val(_sdata);
    const uintptr_t data_e = sym_val(_edata);
    if (data_s != data_e && addr >= data_s && addr < data_e) {
        return false;
    }
    const uintptr_t bss_s = sym_val(_sbss);
    const uintptr_t bss_e = sym_val(_ebss);
    if (bss_s != bss_e && addr >= bss_s && addr < bss_e) {
        return false;
    }

    // 2. 严禁跳转到自身私有栈（防止栈上 Shellcode 执行）
    if (task->memory.size_pow2 > 0u && task->memory.size_pow2 < 32u) {
        const size_t stack_sz = static_cast<size_t>(1u) << task->memory.size_pow2;
        if (addr >= task->memory.stack_base && addr < task->memory.stack_base + stack_sz) {
            return false;
        }
    }

    // 3. 进程保护域校验：命中自身 RX 区域直接放行，命中可写区或其他进程区域直接拒绝
    const int proc_check = kernel_validate_process_code_ptr(task->security.process_id, addr);
    if (proc_check > 0) {
        return true;
    }
    if (proc_check < 0) {
        return false;
    }

    // 4. 若任务绑定 MMU 虚拟地址空间，要求目标页映射为 User | Execute 且不可写 (W^X)
    if (task->memory.vasp != nullptr) {
        uintptr_t pa = 0;
        MapFlags flags = MapFlags::None;
        if (!task->memory.vasp->translate(addr, &pa, &flags)) {
            return false;
        }
        return test_flags(flags, MapFlags::User) && test_flags(flags, MapFlags::Execute) &&
               !test_flags(flags, MapFlags::Write);
    }

    // 5. MCU 固件非 MMU 场景：允许内置 User 任务跳转到只读 Flash .text
    const uintptr_t flash_s = sym_val(_flash_start);
    const uintptr_t flash_e = sym_val(_flash_end);
    if (flash_s != flash_e) {
        return addr >= flash_s && addr < flash_e;
    }

    // 6. 宿主机单元测试（_flash_start == _flash_end == 0）：已排除堆/数据/栈/其他进程域，允许合法代码指针
#if defined(AURORA_HOST_TEST)
    return true;
#else
    return false;
#endif
}

namespace {

inline uintptr_t resolve_task_addr(const TaskControlBlock* task, uintptr_t va, bool* ok) noexcept {
#if defined(ARCH_AARCH64)
    if (task && task->memory.vasp != nullptr) {
        uintptr_t pa = 0;
        MapFlags flags = MapFlags::None;
        if (!task->memory.vasp->translate(va, &pa, &flags)) {
            *ok = false;
            return 0;
        }
        *ok = true;
        return pa;
    }
#else
    (void)task;
#endif
    *ok = true;
    return va;
}

} // namespace

bool SyscallValidator::copy_from_user(void* kernel_dst, const void* user_src, size_t len,
                                      const TaskControlBlock* task) noexcept {
    if (len == 0) {
        return user_src != nullptr;
    }
    if (!kernel_dst || !validate_user_ptr(user_src, len, task, false)) {
        return false;
    }
    uint8_t* dst = static_cast<uint8_t*>(kernel_dst);
    uintptr_t src_va = reinterpret_cast<uintptr_t>(user_src);
    size_t remaining = len;
    while (remaining > 0) {
        bool ok = false;
        const uintptr_t src_addr = resolve_task_addr(task, src_va, &ok);
        if (!ok) {
            return false;
        }
        size_t chunk = remaining;
#if defined(ARCH_AARCH64)
        if (task && task->memory.vasp != nullptr) {
            const size_t page_rem = MMU_PAGE_SIZE - (src_va & (MMU_PAGE_SIZE - 1u));
            if (chunk > page_rem) {
                chunk = page_rem;
            }
        }
#endif
        const uint8_t* src = reinterpret_cast<const uint8_t*>(src_addr);
        for (size_t i = 0; i < chunk; ++i) {
            dst[i] = src[i];
        }
        dst += chunk;
        src_va += chunk;
        remaining -= chunk;
    }
    return true;
}

bool SyscallValidator::copy_to_user(void* user_dst, const void* kernel_src, size_t len,
                                    const TaskControlBlock* task) noexcept {
    if (len == 0) {
        return user_dst != nullptr;
    }
    if (!kernel_src || !validate_user_ptr(user_dst, len, task, true)) {
        return false;
    }
    const uint8_t* src = static_cast<const uint8_t*>(kernel_src);
    uintptr_t dst_va = reinterpret_cast<uintptr_t>(user_dst);
    size_t remaining = len;
    while (remaining > 0) {
        bool ok = false;
        const uintptr_t dst_addr = resolve_task_addr(task, dst_va, &ok);
        if (!ok) {
            return false;
        }
        size_t chunk = remaining;
#if defined(ARCH_AARCH64)
        if (task && task->memory.vasp != nullptr) {
            const size_t page_rem = MMU_PAGE_SIZE - (dst_va & (MMU_PAGE_SIZE - 1u));
            if (chunk > page_rem) {
                chunk = page_rem;
            }
        }
#endif
        uint8_t* dst = reinterpret_cast<uint8_t*>(dst_addr);
        for (size_t i = 0; i < chunk; ++i) {
            dst[i] = src[i];
        }
        src += chunk;
        dst_va += chunk;
        remaining -= chunk;
    }
    return true;
}

bool SyscallValidator::copy_str_from_user(char* kernel_dst, size_t max_len, const char* user_src,
                                          const TaskControlBlock* task) noexcept {
    if (!kernel_dst || !user_src || max_len == 0) {
        return false;
    }
    for (size_t i = 0; i < max_len; ++i) {
        char ch = '\0';
        if (!copy_from_user(&ch, user_src + i, 1u, task)) {
            kernel_dst[0] = '\0';
            return false;
        }
        kernel_dst[i] = ch;
        if (ch == '\0') {
            return true;
        }
    }
    kernel_dst[max_len - 1u] = '\0';
    return false;
}

bool SyscallValidator::copy_between_tasks(const TaskControlBlock* dst_task, void* dst_ptr,
                                          const TaskControlBlock* src_task, const void* src_ptr, size_t len) noexcept {
    if (len == 0) {
        return true;
    }
    if (!dst_ptr || !src_ptr) {
        return false;
    }
    uintptr_t dst_va = reinterpret_cast<uintptr_t>(dst_ptr);
    uintptr_t src_va = reinterpret_cast<uintptr_t>(src_ptr);
    size_t remaining = len;
    while (remaining > 0) {
        bool src_ok = false;
        bool dst_ok = false;
        const uintptr_t src_addr = resolve_task_addr(src_task, src_va, &src_ok);
        const uintptr_t dst_addr = resolve_task_addr(dst_task, dst_va, &dst_ok);
        if (!src_ok || !dst_ok) {
            return false;
        }
        size_t chunk = remaining;
#if defined(ARCH_AARCH64)
        if (src_task && src_task->memory.vasp != nullptr) {
            const size_t r = MMU_PAGE_SIZE - (src_va & (MMU_PAGE_SIZE - 1u));
            if (chunk > r) {
                chunk = r;
            }
        }
        if (dst_task && dst_task->memory.vasp != nullptr) {
            const size_t r = MMU_PAGE_SIZE - (dst_va & (MMU_PAGE_SIZE - 1u));
            if (chunk > r) {
                chunk = r;
            }
        }
#endif
        const uint8_t* src = reinterpret_cast<const uint8_t*>(src_addr);
        uint8_t* dst = reinterpret_cast<uint8_t*>(dst_addr);
        for (size_t i = 0; i < chunk; ++i) {
            dst[i] = src[i];
        }
        src_va += chunk;
        dst_va += chunk;
        remaining -= chunk;
    }
    return true;
}

} // namespace kernel
} // namespace auroraos
