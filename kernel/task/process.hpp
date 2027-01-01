// =============================================================================
// kernel/task/process.hpp
//
// 进程级隔离管理子系统 (ProcessControlBlock / ProcessDomain / ProcessManager)
// 核心职责：
//   1. 独立的进程抽象，不膨胀 TaskControlBlock（TCB 仅保留 16 位 process_id）
//   2. 多区域 MPU/PMP 保护域 (ProcessDomain, slots 4..7)，带 CRC32 防篡改与 W^X 强约束
//   3. 跨进程切换自动重编程本进程区域并禁用陈旧未使用槽位，防跨进程内存泄漏
//   4. MMU 架构下同进程多线程共享 VirtualAddressSpace，跨进程独立页表隔离
//   5. 进程级故障隔离与级联终止（任一线程 Fault 或 SYS_PROC_EXIT 终止全进程并释放资源）
// =============================================================================
#ifndef AURORA_PROCESS_HPP
#define AURORA_PROCESS_HPP

#include <stdint.h>
#include <stddef.h>
#if defined(AURORA_HOST_TEST)
#include "arch_api.hpp"
#endif
#include "task.hpp"
#include "../../utils/hmac_sha256.hpp"

namespace auroraos {
namespace kernel {

// 进程内存区域权限位掩码（W^X 策略禁止同时设置 Write 与 Execute）
namespace ProcessRegionPerm {
constexpr uint8_t None = 0u;
constexpr uint8_t Read = 1u << 0;
constexpr uint8_t Write = 1u << 1;
constexpr uint8_t Execute = 1u << 2;
constexpr uint8_t ReadWrite = Read | Write;
constexpr uint8_t ReadExecute = Read | Execute;
} // namespace ProcessRegionPerm

// 单个进程隔离内存区描述符
struct ProcessRegion {
    uintptr_t base{0};
    uint32_t size_bytes{0};
    uint8_t size_pow2{0};         // 非 0 表示参与硬件 MPU/PMP 编程，范围 [5..17]
    uint8_t subregion_disable{0}; // MPU SRD 子区域禁用位图
    uint8_t perm{ProcessRegionPerm::None};
    uint8_t mpu_slot{0}; // 硬件槽位 [4..7]
};

// 进程多区域硬件保护域（最多 4 个区域映射到 MPU/PMP slots 4..7，带 CRC32 完整性校验）
struct ProcessDomain {
    static constexpr uint8_t MAX_REGIONS = 4u;
    static constexpr uint8_t FIRST_MPU_SLOT = 4u;
    static constexpr uint8_t LAST_MPU_SLOT = FIRST_MPU_SLOT + MAX_REGIONS - 1u;

    ProcessRegion regions[MAX_REGIONS]{};
    uint8_t region_count{0};
    uint8_t reserved[3]{0, 0, 0};
    uint32_t version{1};
    uint32_t crc32{0};

    void seal() noexcept {
        crc32 = compute_crc32();
    }

    [[nodiscard]] bool is_valid() const noexcept {
        return region_count <= MAX_REGIONS && crc32 == compute_crc32();
    }

private:
    [[nodiscard]] uint32_t compute_crc32() const noexcept {
        uint32_t words[2 + MAX_REGIONS * 4]{};
        words[0] = static_cast<uint32_t>(region_count);
        words[1] = version;
        for (uint8_t i = 0; i < MAX_REGIONS; ++i) {
            const size_t off = 2u + static_cast<size_t>(i) * 4u;
            words[off + 0] = static_cast<uint32_t>(regions[i].base & 0xFFFFFFFFULL);
            words[off + 1] = static_cast<uint32_t>((static_cast<uint64_t>(regions[i].base) >> 32) & 0xFFFFFFFFULL);
            words[off + 2] = regions[i].size_bytes;
            words[off + 3] = static_cast<uint32_t>(regions[i].size_pow2) |
                             (static_cast<uint32_t>(regions[i].subregion_disable) << 8) |
                             (static_cast<uint32_t>(regions[i].perm) << 16) |
                             (static_cast<uint32_t>(regions[i].mpu_slot) << 24);
        }
        return Crc32::compute(reinterpret_cast<const uint8_t*>(words), sizeof(words));
    }
};

enum class ProcessState : uint8_t {
    Unallocated = 0,
    Created = 1,
    Running = 2,
    Faulted = 3,
    Terminated = 4
};

// 进程控制块（定长静态分配，零热路径堆开销）
struct ProcessControlBlock {
    uint16_t pid{0}; // 1..MAX_PROCESSES（0 保留为内核伪进程）
    uint16_t parent_pid{0};
    ProcessState state{ProcessState::Unallocated};
    TaskPrivilege privilege{TaskPrivilege::User};
    int32_t exit_code{0};
    uint32_t fault_code{0};
    uint32_t thread_mask{0}; // 成员任务位掩码 (bit i = 1 表示 task_id i 属于本进程)
    uint32_t primary_task_id{0xFFFFFFFFu};
    ProcessDomain domain{};
    VirtualAddressSpace* vasp{nullptr};
    uintptr_t pgdir_base{0};
    uint32_t mem_quota_bytes{0};
    uint32_t mem_used_bytes{0};
    char name[16]{};
};

class ProcessManager {
public:
#if defined(CONFIG_MAX_PROCESSES)
    static constexpr uint16_t MAX_PROCESSES = CONFIG_MAX_PROCESSES;
#elif defined(BOARD_MCU_STM32L031K6)
    static constexpr uint16_t MAX_PROCESSES = 4u;
#else
    static constexpr uint16_t MAX_PROCESSES = 8u;
#endif

    static ProcessManager& instance() noexcept;

    void init() noexcept;
    void reset() noexcept;

    // 创建新进程；若 create_vas=true 且平台支持 MMU，自动创建独立 VirtualAddressSpace
    [[nodiscard]] ProcessControlBlock* create_process(const char* name, TaskPrivilege priv = TaskPrivilege::User,
                                                      uint16_t parent_pid = 0, uint32_t mem_quota_bytes = 0,
                                                      bool create_vas = false) noexcept;

    // 一体化启动隔离用户进程：原子完成创建 User 进程 → 注册私有栈区（RW+XN+SRD）与可选数据区（RW+XN）
    // → 创建 TaskPrivilege::User 主线程 → 挂载绑定；任一步失败完整回滚。
    [[nodiscard]] ProcessControlBlock* spawn_user_process(const char* name, void (*entry)(void), uint32_t* stack_space,
                                                          uint32_t stack_size, uint8_t stack_size_pow2,
                                                          TaskPriority prio = TaskPriority::Normal,
                                                          uintptr_t data_base = 0, uint32_t data_size = 0,
                                                          uint8_t data_size_pow2 = 0, uint32_t mem_quota_bytes = 0,
                                                          TaskControlBlock** out_task = nullptr) noexcept;

    // 为进程注册隔离内存区（强制 W^X、防回绕、检查对齐与配额，并重算 CRC32；若有 MMU 则同步映射）
    [[nodiscard]] bool add_region(uint16_t pid, uintptr_t base, uint32_t size_bytes, uint8_t size_pow2, uint8_t perm,
                                  uint8_t subregion_disable = 0) noexcept;

    // 将任务挂载至进程（User 进程拒绝挂载 Kernel 任务；自动共享进程 MMU 地址空间）
    [[nodiscard]] bool attach_task(uint16_t pid, TaskControlBlock* task) noexcept;

    // 从进程解绑任务（最后一个线程退出时进程自动迁移到 Terminated 并排队回收 vasp）
    void detach_task(uint16_t pid, uint32_t task_id) noexcept;

    // 进程级级联终止与故障隔离（ISR/IrqGuard 安全；零堆 delete）
    void terminate_process(uint16_t pid, int32_t exit_code, uint32_t fault_code = 0) noexcept;

    // 回收已终态且无活跃线程的进程槽位
    bool reclaim_process(uint16_t pid) noexcept;

    // 在开中断线程上下文安全释放延迟排队的 VirtualAddressSpace 对象
    void reclaim_deferred_vasp() noexcept;

    // 查询接口
    [[nodiscard]] ProcessControlBlock* find_process(uint16_t pid) noexcept;
    [[nodiscard]] const ProcessControlBlock* find_process(uint16_t pid) const noexcept;
    [[nodiscard]] ProcessControlBlock* get_process_for_task(const TaskControlBlock* task) noexcept;
    [[nodiscard]] const ProcessControlBlock* get_process_for_task(const TaskControlBlock* task) const noexcept;

    // 校验地址区间 [addr, addr+len) 是否合法落在该进程的保护域内并满足读写权限与 SRD 约束
    [[nodiscard]] bool validate_process_ptr(uint16_t pid, uintptr_t addr, size_t len, bool need_write) const noexcept;

    // 校验用户态可执行代码指针：
    //   1  = 落在本进程的只读可执行区 (Execute && !Write)
    //  -1  = 落在可写区或其他进程的保护域（显式拒绝）
    //   0  = 未命中任何进程数据区（允许上层继续检查 Flash .text）
    [[nodiscard]] int validate_process_code_ptr(uint16_t pid, uintptr_t addr) const noexcept;

    // 在上下文切换时编程本进程的硬件 MPU/PMP 多区域并清除未使用的旧槽位
    void apply_task_isolation(const TaskControlBlock* next) const noexcept;

    // 禁用全部用户进程保留槽位 (slots 4..7)
    static void clear_user_mpu_slots() noexcept;

    [[nodiscard]] uint32_t get_active_process_count() const noexcept;

    [[nodiscard]] uint32_t get_pending_deferred_vasp_count() const noexcept {
        return deferred_vasp_count_;
    }

private:
    ProcessManager() noexcept {
        init();
    }

    ProcessControlBlock* slot_for_pid(uint16_t pid) noexcept;
    const ProcessControlBlock* slot_for_pid(uint16_t pid) const noexcept;
    void enqueue_deferred_vasp_locked(VirtualAddressSpace* vas) noexcept;

    ProcessControlBlock processes_[MAX_PROCESSES]{};
    VirtualAddressSpace* deferred_vasp_[MAX_PROCESSES]{};
    uint8_t deferred_vasp_count_{0};
};

} // namespace kernel
} // namespace auroraos

#endif // AURORA_PROCESS_HPP
