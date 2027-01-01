#include <gtest/gtest.h>
#include <array>
#include <cstdint>
#include <cstring>

#include "arch_api.hpp"
#include "task.hpp"
#include "kernel/task/process.hpp"
#include "kernel/mm/mmu.hpp"
#include "kernel/mm/mpu.hpp"
#include "kernel/core/cspace.hpp"
#include "kernel/core/ipc.hpp"
#include "kernel/core/syscall_validator.hpp"
#include "kernel/core/syscall_dispatcher.hpp"

using namespace auroraos::kernel;

namespace {

void dummy_proc_entry() {}

struct MpuSpyState {
    bool configured[8]{};
    Arch::MpuRegion regions[8]{};
    uint32_t disable_count[8]{};

    void reset() {
        *this = MpuSpyState{};
    }
};

MpuSpyState g_mpu_spy;

void test_mpu_config_spy(uint8_t idx, const Arch::MpuRegion& r) {
    if (idx < 8u) {
        g_mpu_spy.configured[idx] = true;
        g_mpu_spy.regions[idx] = r;
    }
}

void test_mpu_disable_spy(uint8_t idx) {
    if (idx < 8u) {
        g_mpu_spy.configured[idx] = false;
        g_mpu_spy.disable_count[idx]++;
    }
}

class ProcessIsolationTest : public ::testing::Test {
protected:
    void SetUp() override {
        g_mpu_spy.reset();
        Arch::g_arch_test_mpu_config_hook = &test_mpu_config_spy;
        Arch::g_arch_test_mpu_disable_hook = &test_mpu_disable_spy;
        Scheduler::instance().init();
        ProcessManager::instance().reset();
    }

    void TearDown() override {
        Arch::g_arch_test_mpu_config_hook = nullptr;
        Arch::g_arch_test_mpu_disable_hook = nullptr;
        ProcessManager::instance().reset();
        Scheduler::instance().init();
    }

    alignas(4096) uint32_t stack_a1_[1024]{};
    alignas(4096) uint32_t stack_a2_[1024]{};
    alignas(4096) uint32_t stack_b1_[1024]{};
    alignas(4096) uint8_t data_a_[4096]{};
    alignas(4096) uint8_t code_a_[4096]{};
    alignas(4096) uint8_t data_b_[4096]{};
};

TEST_F(ProcessIsolationTest, LifecycleAttachDetachAndSlotReuse) {
    auto* proc = ProcessManager::instance().create_process("alpha", TaskPrivilege::User);
    ASSERT_NE(proc, nullptr);
    const uint16_t pid = proc->pid;
    EXPECT_GT(pid, 0u);
    EXPECT_EQ(proc->state, ProcessState::Created);
    EXPECT_STREQ(proc->name, "alpha");

    // User 进程必须拒绝挂载内核特权任务
    TaskControlBlock* kern_task =
        Scheduler::instance().create_task(dummy_proc_entry, stack_a1_, sizeof(stack_a1_), TaskPriority::Normal, 12,
                                          TaskPrivilege::Kernel);
    ASSERT_NE(kern_task, nullptr);
    EXPECT_FALSE(ProcessManager::instance().attach_task(pid, kern_task));
    EXPECT_EQ(kern_task->security.process_id, 0u);

    TaskControlBlock* t1 =
        Scheduler::instance().create_task(dummy_proc_entry, stack_a1_, sizeof(stack_a1_), TaskPriority::Normal, 12,
                                          TaskPrivilege::User);
    TaskControlBlock* t2 =
        Scheduler::instance().create_task(dummy_proc_entry, stack_a2_, sizeof(stack_a2_), TaskPriority::Normal, 12,
                                          TaskPrivilege::User);
    ASSERT_NE(t1, nullptr);
    ASSERT_NE(t2, nullptr);

    EXPECT_TRUE(ProcessManager::instance().attach_task(pid, t1));
    EXPECT_TRUE(ProcessManager::instance().attach_task(pid, t2));
    EXPECT_EQ(proc->state, ProcessState::Running);
    EXPECT_EQ(t1->security.process_id, pid);
    EXPECT_EQ(t2->security.process_id, pid);
    EXPECT_EQ(proc->primary_task_id, t1->scheduler.id);

    // 同一任务不可被重复挂载到其他进程
    auto* other = ProcessManager::instance().create_process("beta", TaskPrivilege::User);
    ASSERT_NE(other, nullptr);
    EXPECT_FALSE(ProcessManager::instance().attach_task(other->pid, t1));

    // 第一个线程退出时进程仍保持 Running；最后一个线程退出时自动迁移为 Terminated
    Scheduler::instance().terminate_task(t1->scheduler.id);
    EXPECT_EQ(proc->state, ProcessState::Running);
    EXPECT_EQ(t1->security.process_id, 0u);

    Scheduler::instance().terminate_task(t2->scheduler.id);
    EXPECT_EQ(proc->state, ProcessState::Terminated);
    EXPECT_EQ(proc->thread_mask, 0u);

    // 已终态槽位可回收复用
    EXPECT_TRUE(ProcessManager::instance().reclaim_process(pid));
    EXPECT_EQ(ProcessManager::instance().find_process(pid), nullptr);
    auto* reused = ProcessManager::instance().create_process("gamma", TaskPrivilege::User);
    ASSERT_NE(reused, nullptr);
    EXPECT_EQ(reused->pid, pid);
}

TEST_F(ProcessIsolationTest, ProcessDomainEnforcesWXAlignmentQuotaAndCrc) {
    auto* proc = ProcessManager::instance().create_process("wx_guard", TaskPrivilege::User, 0u, 8192u);
    ASSERT_NE(proc, nullptr);

    // W^X 强制拒绝同时 Write + Execute
    EXPECT_FALSE(ProcessManager::instance().add_region(
        proc->pid, reinterpret_cast<uintptr_t>(code_a_), 4096u, 12u,
        ProcessRegionPerm::Read | ProcessRegionPerm::Write | ProcessRegionPerm::Execute));

    // 权限为 None 被拒
    EXPECT_FALSE(ProcessManager::instance().add_region(
        proc->pid, reinterpret_cast<uintptr_t>(data_a_), 4096u, 12u, ProcessRegionPerm::None));

    // 非 2^12 对齐地址带 size_pow2=12 被拒
    EXPECT_FALSE(ProcessManager::instance().add_region(
        proc->pid, reinterpret_cast<uintptr_t>(data_a_) + 16u, 2048u, 12u, ProcessRegionPerm::ReadWrite));

    // 合法 RX 代码区 + RW 数据区
    EXPECT_TRUE(ProcessManager::instance().add_region(
        proc->pid, reinterpret_cast<uintptr_t>(code_a_), 4096u, 12u, ProcessRegionPerm::ReadExecute));
    EXPECT_TRUE(ProcessManager::instance().add_region(
        proc->pid, reinterpret_cast<uintptr_t>(data_a_), 4096u, 12u, ProcessRegionPerm::ReadWrite));

    // 超过 8192B 内存配额被拒
    EXPECT_FALSE(ProcessManager::instance().add_region(
        proc->pid, reinterpret_cast<uintptr_t>(data_b_), 4096u, 12u, ProcessRegionPerm::ReadWrite));

    EXPECT_TRUE(proc->domain.is_valid());

    // 模拟内存篡改：修改区域权限后未重算 CRC32，校验必须失败
    proc->domain.regions[0].perm = ProcessRegionPerm::ReadWrite;
    EXPECT_FALSE(proc->domain.is_valid());
    EXPECT_FALSE(ProcessManager::instance().validate_process_ptr(
        proc->pid, reinterpret_cast<uintptr_t>(data_a_), 64u, true));
}

TEST_F(ProcessIsolationTest, HardwareMpuContextSwitchClearsStaleRegions) {
    auto* proc_a = ProcessManager::instance().create_process("procA", TaskPrivilege::User);
    auto* proc_b = ProcessManager::instance().create_process("procB", TaskPrivilege::User);
    ASSERT_NE(proc_a, nullptr);
    ASSERT_NE(proc_b, nullptr);

    // 进程 A 拥有 2 个 MPU 区域 (slots 4 & 5): RX 代码 + RW 数据
    ASSERT_TRUE(ProcessManager::instance().add_region(
        proc_a->pid, reinterpret_cast<uintptr_t>(code_a_), 4096u, 12u, ProcessRegionPerm::ReadExecute));
    ASSERT_TRUE(ProcessManager::instance().add_region(
        proc_a->pid, reinterpret_cast<uintptr_t>(data_a_), 4096u, 12u, ProcessRegionPerm::ReadWrite));

    // 进程 B 仅拥有 1 个 MPU 区域 (slot 4): RW 数据
    ASSERT_TRUE(ProcessManager::instance().add_region(
        proc_b->pid, reinterpret_cast<uintptr_t>(data_b_), 4096u, 12u, ProcessRegionPerm::ReadWrite));

    TaskControlBlock* ta = Scheduler::instance().create_task(
        dummy_proc_entry, stack_a1_, sizeof(stack_a1_), TaskPriority::Normal, 12, TaskPrivilege::User);
    TaskControlBlock* tb = Scheduler::instance().create_task(
        dummy_proc_entry, stack_b1_, sizeof(stack_b1_), TaskPriority::Normal, 12, TaskPrivilege::User);
    ASSERT_TRUE(ProcessManager::instance().attach_task(proc_a->pid, ta));
    ASSERT_TRUE(ProcessManager::instance().attach_task(proc_b->pid, tb));

    // 切入进程 A：slots 4,5 激活，slots 6,7 被禁用
    ProcessManager::instance().apply_task_isolation(ta);
    EXPECT_TRUE(g_mpu_spy.configured[4]);
    EXPECT_EQ(g_mpu_spy.regions[4].base, reinterpret_cast<uintptr_t>(code_a_));
    EXPECT_EQ(g_mpu_spy.regions[4].ap, MPU::AP_ALL_RO);
    EXPECT_FALSE(g_mpu_spy.regions[4].execute_never);

    EXPECT_TRUE(g_mpu_spy.configured[5]);
    EXPECT_EQ(g_mpu_spy.regions[5].base, reinterpret_cast<uintptr_t>(data_a_));
    EXPECT_EQ(g_mpu_spy.regions[5].ap, MPU::AP_ALL_RW);
    EXPECT_TRUE(g_mpu_spy.regions[5].execute_never);

    EXPECT_FALSE(g_mpu_spy.configured[6]);
    EXPECT_FALSE(g_mpu_spy.configured[7]);

    // 切入进程 B：slot 4 覆写为进程 B 数据区，陈旧的 slot 5 必须被显式禁用
    ProcessManager::instance().apply_task_isolation(tb);
    EXPECT_TRUE(g_mpu_spy.configured[4]);
    EXPECT_EQ(g_mpu_spy.regions[4].base, reinterpret_cast<uintptr_t>(data_b_));
    EXPECT_FALSE(g_mpu_spy.configured[5]);
    EXPECT_GT(g_mpu_spy.disable_count[5], 0u);
    EXPECT_FALSE(g_mpu_spy.configured[6]);
    EXPECT_FALSE(g_mpu_spy.configured[7]);
}

TEST_F(ProcessIsolationTest, CrossProcessSyscallPointerIsolation) {
    auto* proc_a = ProcessManager::instance().create_process("procA", TaskPrivilege::User);
    auto* proc_b = ProcessManager::instance().create_process("procB", TaskPrivilege::User);
    ASSERT_NE(proc_a, nullptr);
    ASSERT_NE(proc_b, nullptr);

    ASSERT_TRUE(ProcessManager::instance().add_region(
        proc_a->pid, reinterpret_cast<uintptr_t>(code_a_), 4096u, 12u, ProcessRegionPerm::ReadExecute));
    // 带 SRD bit 0 禁用的 4KB 数据区（最低 512B 为哨兵不可访问）
    ASSERT_TRUE(ProcessManager::instance().add_region(
        proc_a->pid, reinterpret_cast<uintptr_t>(data_a_), 4096u, 12u, ProcessRegionPerm::ReadWrite, /*srd=*/0x01u));
    ASSERT_TRUE(ProcessManager::instance().add_region(
        proc_b->pid, reinterpret_cast<uintptr_t>(data_b_), 4096u, 12u, ProcessRegionPerm::ReadWrite));

    TaskControlBlock* ta = Scheduler::instance().create_task(
        dummy_proc_entry, stack_a1_, sizeof(stack_a1_), TaskPriority::Normal, 12, TaskPrivilege::User);
    TaskControlBlock* tb = Scheduler::instance().create_task(
        dummy_proc_entry, stack_b1_, sizeof(stack_b1_), TaskPriority::Normal, 12, TaskPrivilege::User);
    ASSERT_TRUE(ProcessManager::instance().attach_task(proc_a->pid, ta));
    ASSERT_TRUE(ProcessManager::instance().attach_task(proc_b->pid, tb));

    // 进程 A 读写自身非哨兵 RW 区域 -> 允许
    EXPECT_TRUE(SyscallValidator::validate_user_ptr(data_a_ + 512, 128, ta, true));
    EXPECT_TRUE(SyscallValidator::validate_user_ptr(data_a_ + 512, 128, ta, false));

    // 进程 A 命中 SRD 禁用哨兵子区 (offset < 512) -> 拒绝
    EXPECT_FALSE(SyscallValidator::validate_user_ptr(data_a_, 64, ta, false));
    EXPECT_FALSE(SyscallValidator::validate_user_ptr(data_a_ + 480, 64, ta, true));

    // 进程 A 读自身 RX 代码区允许，写自身 RX 代码区拒绝
    EXPECT_TRUE(SyscallValidator::validate_user_ptr(code_a_, 64, ta, false));
    EXPECT_FALSE(SyscallValidator::validate_user_ptr(code_a_, 64, ta, true));

    // 跨进程隔离：进程 A 不可读写进程 B 的数据区或栈，反之亦然
    EXPECT_FALSE(SyscallValidator::validate_user_ptr(data_b_, 64, ta, false));
    EXPECT_FALSE(SyscallValidator::validate_user_ptr(data_b_, 64, ta, true));
    EXPECT_FALSE(SyscallValidator::validate_user_ptr(stack_b1_ + 256, 64, ta, false));
    EXPECT_FALSE(SyscallValidator::validate_user_ptr(data_a_ + 512, 64, tb, false));
    EXPECT_FALSE(SyscallValidator::validate_user_ptr(code_a_, 64, tb, false));
}

TEST_F(ProcessIsolationTest, FaultContainmentTerminatesOnlyOffendingProcess) {
    auto* proc_a = ProcessManager::instance().create_process("faulty", TaskPrivilege::User);
    auto* proc_b = ProcessManager::instance().create_process("healthy", TaskPrivilege::User);
    ASSERT_NE(proc_a, nullptr);
    ASSERT_NE(proc_b, nullptr);

    TaskControlBlock* a1 = Scheduler::instance().create_task(
        dummy_proc_entry, stack_a1_, sizeof(stack_a1_), TaskPriority::Normal, 12, TaskPrivilege::User);
    TaskControlBlock* a2 = Scheduler::instance().create_task(
        dummy_proc_entry, stack_a2_, sizeof(stack_a2_), TaskPriority::Normal, 12, TaskPrivilege::User);
    TaskControlBlock* b1 = Scheduler::instance().create_task(
        dummy_proc_entry, stack_b1_, sizeof(stack_b1_), TaskPriority::Normal, 12, TaskPrivilege::User);
    ASSERT_TRUE(ProcessManager::instance().attach_task(proc_a->pid, a1));
    ASSERT_TRUE(ProcessManager::instance().attach_task(proc_a->pid, a2));
    ASSERT_TRUE(ProcessManager::instance().attach_task(proc_b->pid, b1));

    // 进程 A 的两个线程持有 Endpoint 能力，验证级联清理
    Endpoint ep;
    ASSERT_TRUE(CSpace::cap_insert(a1, 0, Capability(CapType::Endpoint, {true, true, false, 0}, 0x11, &ep)));
    ASSERT_TRUE(CSpace::cap_insert(a2, 0, Capability(CapType::Endpoint, {true, true, false, 0}, 0x22, &ep)));
    ASSERT_TRUE(CSpace::cap_insert(b1, 0, Capability(CapType::Endpoint, {true, true, false, 0}, 0x33, &ep)));

    // 进程 A 触发硬件 MemManage Fault (CFSR = 0x82)
    ProcessManager::instance().terminate_process(proc_a->pid, -1, 0x82u);

    EXPECT_EQ(proc_a->state, ProcessState::Faulted);
    EXPECT_EQ(proc_a->exit_code, -1);
    EXPECT_EQ(proc_a->fault_code, 0x82u);
    EXPECT_EQ(proc_a->thread_mask, 0u);
    EXPECT_EQ(a1->scheduler.state, TaskState::Terminated);
    EXPECT_EQ(a2->scheduler.state, TaskState::Terminated);
    EXPECT_EQ(a1->security.occupied_mask, 0u);
    EXPECT_EQ(a2->security.occupied_mask, 0u);

    // 进程 B 与其线程和能力完全不受影响
    EXPECT_EQ(proc_b->state, ProcessState::Running);
    EXPECT_EQ(b1->scheduler.state, TaskState::Ready);
    EXPECT_NE(CSpace::cap_lookup(b1, 0), nullptr);
}

TEST_F(ProcessIsolationTest, MmuVasSharedWithinProcessAndIsolatedAcrossProcesses) {
    // 准备一块 4MB 物理页池供主机 MMU 多级页表测试使用（与 test_mmu_subsystem.cpp 一致）
    alignas(4096) static uint8_t s_page_pool[4 * 1024 * 1024];
    ASSERT_TRUE(Mmu::instance().init(s_page_pool, sizeof(s_page_pool)));

    auto* proc_a = ProcessManager::instance().create_process("mmuA", TaskPrivilege::User, 0u, 0u, /*create_vas=*/true);
    auto* proc_b = ProcessManager::instance().create_process("mmuB", TaskPrivilege::User, 0u, 0u, /*create_vas=*/true);
    ASSERT_NE(proc_a, nullptr);
    ASSERT_NE(proc_b, nullptr);
    ASSERT_NE(proc_a->vasp, nullptr);
    ASSERT_NE(proc_b->vasp, nullptr);
    EXPECT_NE(proc_a->pgdir_base, proc_b->pgdir_base);

    TaskControlBlock* a1 = Scheduler::instance().create_task(
        dummy_proc_entry, stack_a1_, sizeof(stack_a1_), TaskPriority::Normal, 12, TaskPrivilege::User);
    TaskControlBlock* a2 = Scheduler::instance().create_task(
        dummy_proc_entry, stack_a2_, sizeof(stack_a2_), TaskPriority::Normal, 12, TaskPrivilege::User);
    TaskControlBlock* b1 = Scheduler::instance().create_task(
        dummy_proc_entry, stack_b1_, sizeof(stack_b1_), TaskPriority::Normal, 12, TaskPrivilege::User);

    ASSERT_TRUE(ProcessManager::instance().attach_task(proc_a->pid, a1));
    ASSERT_TRUE(ProcessManager::instance().attach_task(proc_a->pid, a2));
    ASSERT_TRUE(ProcessManager::instance().attach_task(proc_b->pid, b1));

    // 同进程两线程共享同一 VirtualAddressSpace 与页目录基址
    EXPECT_EQ(a1->memory.vasp, proc_a->vasp);
    EXPECT_EQ(a2->memory.vasp, proc_a->vasp);
    EXPECT_EQ(a1->memory.pgdir_base, a2->memory.pgdir_base);
    // 跨进程页目录完全隔离
    EXPECT_NE(a1->memory.pgdir_base, b1->memory.pgdir_base);

    // 仅结束 a1 时，进程 A 的 vasp 不被释放，a2 依然健康
    Scheduler::instance().terminate_task(a1->scheduler.id);
    EXPECT_NE(proc_a->vasp, nullptr);
    EXPECT_EQ(a2->memory.vasp, proc_a->vasp);

    // 终止进程 A：vasp 延迟排队并安全回收（不崩溃、不双重释放）
    ProcessManager::instance().terminate_process(proc_a->pid, 0, 0u);
    EXPECT_EQ(proc_a->vasp, nullptr);
    EXPECT_EQ(ProcessManager::instance().get_pending_deferred_vasp_count(), 1u);
    ProcessManager::instance().reclaim_deferred_vasp();
    EXPECT_EQ(ProcessManager::instance().get_pending_deferred_vasp_count(), 0u);
}

TEST_F(ProcessIsolationTest, SyscallsGetPidProcExitAndCrossProcessKill) {
    auto* proc_a = ProcessManager::instance().create_process("sysA", TaskPrivilege::User);
    auto* proc_b = ProcessManager::instance().create_process("sysB", TaskPrivilege::User);
    ASSERT_NE(proc_a, nullptr);
    ASSERT_NE(proc_b, nullptr);

    TaskControlBlock* a1 = Scheduler::instance().create_task(
        dummy_proc_entry, stack_a1_, sizeof(stack_a1_), TaskPriority::Normal, 12, TaskPrivilege::User);
    TaskControlBlock* a2 = Scheduler::instance().create_task(
        dummy_proc_entry, stack_a2_, sizeof(stack_a2_), TaskPriority::Normal, 12, TaskPrivilege::User);
    TaskControlBlock* b1 = Scheduler::instance().create_task(
        dummy_proc_entry, stack_b1_, sizeof(stack_b1_), TaskPriority::Normal, 12, TaskPrivilege::User);
    ASSERT_TRUE(ProcessManager::instance().attach_task(proc_a->pid, a1));
    ASSERT_TRUE(ProcessManager::instance().attach_task(proc_a->pid, a2));
    ASSERT_TRUE(ProcessManager::instance().attach_task(proc_b->pid, b1));

    // SYS_GETPID 返回调用者所属 PID
    g_current_tcb_ptr = a1;
    InterruptFrame frame{};
    SyscallDispatcher::dispatch(&frame, SYS_GETPID);
    EXPECT_EQ(frame.arg0, proc_a->pid);

    // 跨进程 SYS_KILL：无 Thread 写权能时被拒绝
    frame = InterruptFrame{};
    frame.arg0 = b1->scheduler.id;
    frame.arg1 = SIGUSR1;
    SyscallDispatcher::dispatch(&frame, SYS_KILL);
    EXPECT_EQ(frame.arg0, static_cast<uint32_t>(-1));
    EXPECT_EQ(b1->security.pending_signals, 0u);

    // 授予针对 b1 的 Thread 写权能后，跨进程 SYS_KILL 合法放行
    ASSERT_TRUE(CSpace::cap_insert(a1, 1, Capability(CapType::Thread, {true, true, false, 0}, 0, b1)));
    frame = InterruptFrame{};
    frame.arg0 = b1->scheduler.id;
    frame.arg1 = SIGUSR1;
    SyscallDispatcher::dispatch(&frame, SYS_KILL);
    EXPECT_EQ(frame.arg0, 0u);
    EXPECT_NE(b1->security.pending_signals & (1u << SIGUSR1), 0u);

    // SYS_PROC_EXIT：a1 调用后终止整个进程 A（包括兄弟线程 a2），记录退出码 42，进程 B 不受影响
    frame = InterruptFrame{};
    frame.arg0 = 42u;
    SyscallDispatcher::dispatch(&frame, SYS_PROC_EXIT);
    EXPECT_EQ(proc_a->state, ProcessState::Terminated);
    EXPECT_EQ(proc_a->exit_code, 42);
    EXPECT_EQ(a1->scheduler.state, TaskState::Terminated);
    EXPECT_EQ(a2->scheduler.state, TaskState::Terminated);
    EXPECT_EQ(proc_b->state, ProcessState::Running);
    EXPECT_EQ(b1->scheduler.state, TaskState::Ready);
}

} // namespace
