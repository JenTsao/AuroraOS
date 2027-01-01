#include <gtest/gtest.h>
#include <cstdint>
#include <cstring>
#include <vector>

#include "arch_api.hpp"
#include "task.hpp"
#include "kernel/task/process.hpp"
#include "kernel/core/signal_trampoline.hpp"
#include "kernel/core/syscall_dispatcher.hpp"
#include "kernel/core/syscall_validator.hpp"
#include "kernel/core/cspace.hpp"
#include "kernel/core/ipc.hpp"
#include "kernel/mm/memory.hpp"
#include "kernel/mm/page_allocator.hpp"
#include "services/service_manager.hpp"
#include "services/service_cap_broker.hpp"
#include "services/sensor/sensor_ipc.hpp"
#include "services/display/display_ipc.hpp"
#include "runtime/app_manifest.hpp"
#include "apps/elf.hpp"
#include "apps/elf_loader.hpp"
#include "vfs/vfs.hpp"
#include "vfs/ramfs.hpp"

using namespace auroraos::kernel;
using namespace auroraos::services;
using namespace auroraos::runtime;

namespace {

void dummy_user_entry() {}
void valid_user_sig_handler(int /*sig*/) {}

void put_bytes(std::vector<uint8_t>& buf, const void* src, size_t len) {
    const auto* p = static_cast<const uint8_t*>(src);
    buf.insert(buf.end(), p, p + len);
}

void align_vec(std::vector<uint8_t>& buf, size_t alignment) {
    while (buf.size() % alignment != 0) {
        buf.push_back(0);
    }
}

// 构造可选带 .aurora_manifest 与可选 UNDEF 符号重定位的合法 ARM ELF32 镜像
std::vector<uint8_t> build_manifest_elf(const AppManifest* manifest, const char* undef_sym_name = nullptr) {
    std::vector<uint8_t> buf(sizeof(Elf32_Ehdr) + sizeof(Elf32_Phdr), 0);

    align_vec(buf, 16);
    const uint32_t seg_offset = static_cast<uint32_t>(buf.size());
    const uint8_t code_payload[32] = {0x00, 0xBF, 0xFE, 0xE7}; // nop; b .
    put_bytes(buf, code_payload, sizeof(code_payload));

    // 构建 .shstrtab
    std::string shstrtab;
    shstrtab.push_back('\0');
    const uint32_t shstr_manifest_off = static_cast<uint32_t>(shstrtab.size());
    shstrtab.append(".aurora_manifest");
    shstrtab.push_back('\0');
    const uint32_t shstr_symtab_off = static_cast<uint32_t>(shstrtab.size());
    shstrtab.append(".symtab");
    shstrtab.push_back('\0');
    const uint32_t shstr_strtab_off = static_cast<uint32_t>(shstrtab.size());
    shstrtab.append(".strtab");
    shstrtab.push_back('\0');
    const uint32_t shstr_rel_off = static_cast<uint32_t>(shstrtab.size());
    shstrtab.append(".rel.text");
    shstrtab.push_back('\0');
    const uint32_t shstr_shstrtab_off = static_cast<uint32_t>(shstrtab.size());
    shstrtab.append(".shstrtab");
    shstrtab.push_back('\0');

    align_vec(buf, 4);
    const uint32_t shstrtab_offset = static_cast<uint32_t>(buf.size());
    put_bytes(buf, shstrtab.data(), shstrtab.size());

    uint32_t manifest_offset = 0;
    if (manifest != nullptr) {
        align_vec(buf, 8);
        manifest_offset = static_cast<uint32_t>(buf.size());
        put_bytes(buf, manifest, sizeof(AppManifest));
    }

    uint32_t symtab_offset = 0;
    uint32_t strtab_offset = 0;
    uint32_t strtab_size = 0;
    uint32_t rel_offset = 0;
    if (undef_sym_name != nullptr) {
        std::string strtab;
        strtab.push_back('\0');
        const uint32_t sym_name_off = static_cast<uint32_t>(strtab.size());
        strtab.append(undef_sym_name);
        strtab.push_back('\0');
        strtab_size = static_cast<uint32_t>(strtab.size());

        align_vec(buf, 4);
        strtab_offset = static_cast<uint32_t>(buf.size());
        put_bytes(buf, strtab.data(), strtab.size());

        Elf32_Sym syms[2]{};
        syms[1].st_name = sym_name_off;
        syms[1].st_shndx = 0; // UNDEF
        align_vec(buf, 4);
        symtab_offset = static_cast<uint32_t>(buf.size());
        put_bytes(buf, syms, sizeof(syms));

        Elf32_Rel rel{};
        rel.r_offset = 0x20000008u; // 落在 PT_LOAD 段内
        rel.r_info = (1u << 8) | R_ARM_ABS32;
        align_vec(buf, 4);
        rel_offset = static_cast<uint32_t>(buf.size());
        put_bytes(buf, &rel, sizeof(rel));
    }

    // 节头表：0=NULL, 1=.shstrtab, [2=.aurora_manifest], [3=.symtab, 4=.strtab, 5=.rel.text]
    std::vector<Elf32_Shdr> shdrs;
    shdrs.push_back(Elf32_Shdr{}); // 0: NULL

    Elf32_Shdr sh_shstr{};
    sh_shstr.sh_name = shstr_shstrtab_off;
    sh_shstr.sh_type = SHT_STRTAB;
    sh_shstr.sh_offset = shstrtab_offset;
    sh_shstr.sh_size = static_cast<uint32_t>(shstrtab.size());
    shdrs.push_back(sh_shstr); // 1: .shstrtab

    if (manifest != nullptr) {
        Elf32_Shdr sh_m{};
        sh_m.sh_name = shstr_manifest_off;
        sh_m.sh_type = SHT_PROGBITS;
        sh_m.sh_offset = manifest_offset;
        sh_m.sh_size = sizeof(AppManifest);
        shdrs.push_back(sh_m);
    }

    if (undef_sym_name != nullptr) {
        const uint32_t strtab_sec_idx = static_cast<uint32_t>(shdrs.size() + 1u);
        Elf32_Shdr sh_sym{};
        sh_sym.sh_name = shstr_symtab_off;
        sh_sym.sh_type = SHT_SYMTAB;
        sh_sym.sh_offset = symtab_offset;
        sh_sym.sh_size = 2u * sizeof(Elf32_Sym);
        sh_sym.sh_link = strtab_sec_idx;
        shdrs.push_back(sh_sym);

        Elf32_Shdr sh_str{};
        sh_str.sh_name = shstr_strtab_off;
        sh_str.sh_type = SHT_STRTAB;
        sh_str.sh_offset = strtab_offset;
        sh_str.sh_size = strtab_size;
        shdrs.push_back(sh_str);

        Elf32_Shdr sh_rel{};
        sh_rel.sh_name = shstr_rel_off;
        sh_rel.sh_type = SHT_REL;
        sh_rel.sh_offset = rel_offset;
        sh_rel.sh_size = sizeof(Elf32_Rel);
        shdrs.push_back(sh_rel);
    }

    align_vec(buf, 4);
    const uint32_t shoff = static_cast<uint32_t>(buf.size());
    put_bytes(buf, shdrs.data(), shdrs.size() * sizeof(Elf32_Shdr));

    Elf32_Ehdr ehdr{};
    ehdr.e_ident[0] = ELFMAG0;
    ehdr.e_ident[1] = ELFMAG1;
    ehdr.e_ident[2] = ELFMAG2;
    ehdr.e_ident[3] = ELFMAG3;
    ehdr.e_type = 2; // ET_EXEC
    ehdr.e_machine = EM_ARM;
    ehdr.e_version = 1;
    ehdr.e_entry = 0x20000000u;
    ehdr.e_phoff = sizeof(Elf32_Ehdr);
    ehdr.e_shoff = shoff;
    ehdr.e_ehsize = sizeof(Elf32_Ehdr);
    ehdr.e_phentsize = sizeof(Elf32_Phdr);
    ehdr.e_phnum = 1;
    ehdr.e_shentsize = sizeof(Elf32_Shdr);
    ehdr.e_shnum = static_cast<uint16_t>(shdrs.size());
    ehdr.e_shstrndx = 1;
    std::memcpy(buf.data(), &ehdr, sizeof(ehdr));

    Elf32_Phdr phdr{};
    phdr.p_type = PT_LOAD;
    phdr.p_offset = seg_offset;
    phdr.p_vaddr = 0x20000000u;
    phdr.p_paddr = 0x20000000u;
    phdr.p_filesz = sizeof(code_payload);
    phdr.p_memsz = sizeof(code_payload);
    phdr.p_flags = PF_R | PF_X;
    phdr.p_align = 4;
    std::memcpy(buf.data() + sizeof(Elf32_Ehdr), &phdr, sizeof(phdr));

    return buf;
}

class DeepProcessIsolationTest : public ::testing::Test {
protected:
    void SetUp() override {
        Scheduler::instance().init();
        ProcessManager::instance().reset();
        ServiceManager::instance().reset();
        ServiceRegistry::instance().reset();
        ServiceCapBroker::instance().reset();
    }

    void TearDown() override {
        ServiceManager::instance().reset();
        ServiceRegistry::instance().reset();
        ServiceCapBroker::instance().reset();
        ProcessManager::instance().reset();
        Scheduler::instance().init();
    }

    alignas(4096) uint32_t stack_a_[1024]{};
    alignas(4096) uint32_t stack_b_[1024]{};
    alignas(4096) uint8_t data_a_[4096]{};
    alignas(4096) uint8_t data_b_[4096]{};
};

// ============================================================================
// Pillar 1: User-mode Signal Trampoline & SYS_SIGRETURN
// ============================================================================
TEST_F(DeepProcessIsolationTest, UserSigactionValidatesCodePtrAndDeliversViaTrampolineAndSigreturn) {
    TaskControlBlock* utask = nullptr;
    auto* proc = ProcessManager::instance().spawn_user_process(
        "sig_app", dummy_user_entry, stack_a_, sizeof(stack_a_), 12u, TaskPriority::Normal,
        reinterpret_cast<uintptr_t>(data_a_), sizeof(data_a_), 12u, 32768u, &utask);
    ASSERT_NE(proc, nullptr);
    ASSERT_NE(utask, nullptr);

    // 注册一块 32 位地址范围内的 ReadExecute 代码区（同时兼容 32/64 位宿主 InterruptFrame::pc）
    constexpr uintptr_t kUserCodeBase = 0x00401000u;
    ASSERT_TRUE(ProcessManager::instance().add_region(proc->pid, kUserCodeBase, 4096u, 12u,
                                                      ProcessRegionPerm::ReadExecute));

    // 同时创建另一个进程 B，用于验证跨进程代码指针拒绝
    TaskControlBlock* other_task = nullptr;
    auto* proc_b = ProcessManager::instance().spawn_user_process(
        "other_app", dummy_user_entry, stack_b_, sizeof(stack_b_), 12u, TaskPriority::Normal,
        reinterpret_cast<uintptr_t>(data_b_), sizeof(data_b_), 12u, 16384u, &other_task);
    ASSERT_NE(proc_b, nullptr);
    ASSERT_NE(other_task, nullptr);

    g_current_tcb_ptr = utask;

    // 1. validate_user_code_ptr 严格校验（全平台 32/64 位均生效）：
    //    - 自身可写数据区（违反 W^X）-> 拒绝
    //    - 自身私有栈（防栈 Shellcode）-> 拒绝
    //    - 其他进程数据区 -> 拒绝
    //    - 自身 ReadExecute 代码区 & 合法函数指针 -> 允许
    EXPECT_FALSE(SyscallValidator::validate_user_code_ptr(data_a_ + 64, utask));
    EXPECT_FALSE(SyscallValidator::validate_user_code_ptr(stack_a_ + 256, utask));
    EXPECT_FALSE(SyscallValidator::validate_user_code_ptr(data_b_ + 64, utask));
    EXPECT_TRUE(SyscallValidator::validate_user_code_ptr(reinterpret_cast<const void*>(kUserCodeBase + 0x10u), utask));
    EXPECT_TRUE(SyscallValidator::validate_user_code_ptr(reinterpret_cast<const void*>(&valid_user_sig_handler), utask));

#if UINTPTR_MAX == 0xFFFFFFFFu
    // 32 位地址空间下直接经 InterruptFrame 测试 SYS_SIGACTION 全路径
    SignalAction* user_act_slot = reinterpret_cast<SignalAction*>(data_a_ + 512);
    *user_act_slot = SignalAction{reinterpret_cast<SignalHandler>(data_a_ + 64), 0u, 0};
    InterruptFrame bad_frame{};
    bad_frame.arg0 = SIGUSR1;
    bad_frame.arg1 = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(user_act_slot));
    SyscallDispatcher::dispatch(&bad_frame, SYS_SIGACTION);
    EXPECT_EQ(bad_frame.arg0, static_cast<uint32_t>(-1));

    *user_act_slot = SignalAction{&valid_user_sig_handler, (1u << SIGINT), 0};
    InterruptFrame ok_frame{};
    ok_frame.arg0 = SIGUSR1;
    ok_frame.arg1 = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(user_act_slot));
    SyscallDispatcher::dispatch(&ok_frame, SYS_SIGACTION);
    EXPECT_EQ(ok_frame.arg0, 0u);
#else
    utask->security.sig_actions[SIGUSR1].sa_handler = &valid_user_sig_handler;
    utask->security.sig_actions[SIGUSR1].sa_mask = (1u << SIGINT);
    utask->security.sig_actions[SIGUSR1].sa_flags = 0;
#endif
    EXPECT_EQ(utask->security.sig_actions[SIGUSR1].sa_handler, &valid_user_sig_handler);

    // 2. 投递 SIGUSR1：dispatch_signals 仅安全暂存，不直接执行
    ASSERT_TRUE(Scheduler::instance().send_signal(utask->scheduler.id, SIGUSR1));
    Scheduler::instance().dispatch_signals(utask);
    EXPECT_EQ(utask->security.pending_user_sig, static_cast<uint8_t>(SIGUSR1));
    EXPECT_EQ(utask->security.active_sig_frame_sp, 0u);
    EXPECT_NE(utask->security.signal_mask & (1u << SIGUSR1), 0u);
    EXPECT_NE(utask->security.signal_mask & (1u << SIGINT), 0u);

    // 3. 异常返回路径通过 SignalTrampoline 压栈 UserSignalFrame 并改写 pc/lr/arg0
    InterruptFrame ret_frame{};
    const uint32_t orig_pc = static_cast<uint32_t>(kUserCodeBase + 0x20u);
    const uint32_t orig_lr = static_cast<uint32_t>(kUserCodeBase + 0x41u);
    const uint32_t orig_arg0 = 0xCAFEu;
    ret_frame.pc = orig_pc;
#if !defined(ARCH_RISCV32)
    ret_frame.lr = orig_lr;
#endif
    ret_frame.arg0 = orig_arg0;

    const uintptr_t user_sp = reinterpret_cast<uintptr_t>(stack_a_ + 900);
    ASSERT_TRUE(SignalTrampoline::deliver_pending_to_frame(utask, &ret_frame, user_sp));
    EXPECT_EQ(utask->security.pending_user_sig, 0u);
    EXPECT_NE(utask->security.active_sig_frame_sp, 0u);
    EXPECT_EQ(ret_frame.arg0, static_cast<decltype(ret_frame.arg0)>(SIGUSR1));

    // 校验用户栈上的 UserSignalFrame 完整性
    const auto* pushed = reinterpret_cast<const UserSignalFrame*>(utask->security.active_sig_frame_sp);
    EXPECT_EQ(pushed->magic, UserSignalFrame::MAGIC);
    EXPECT_EQ(pushed->signo, SIGUSR1);
    EXPECT_EQ(pushed->saved_signal_mask, 0u);
    EXPECT_EQ(pushed->saved_pc, static_cast<uintptr_t>(orig_pc));
    EXPECT_EQ(pushed->saved_arg0, static_cast<uintptr_t>(orig_arg0));

    // 4. 执行 SYS_SIGRETURN 恢复原始上下文与 signal_mask
    SyscallDispatcher::dispatch(&ret_frame, SYS_SIGRETURN);
    EXPECT_EQ(utask->security.active_sig_frame_sp, 0u);
    EXPECT_EQ(utask->security.signal_mask, 0u);
    EXPECT_EQ(ret_frame.pc, orig_pc);
#if !defined(ARCH_RISCV32)
    EXPECT_EQ(ret_frame.lr, orig_lr);
#endif
    EXPECT_EQ(ret_frame.arg0, orig_arg0);

    // 5. 重放/伪造 SYS_SIGRETURN 必须被拒绝
    InterruptFrame replay_frame{};
    SyscallDispatcher::dispatch(&replay_frame, SYS_SIGRETURN);
    EXPECT_EQ(replay_frame.arg0, static_cast<uint32_t>(-1));
}

TEST_F(DeepProcessIsolationTest, SignalTrampolineFailsClosedOnTamperedFrameOrSrdStack) {
    TaskControlBlock* utask = nullptr;
    auto* proc = ProcessManager::instance().spawn_user_process(
        "sig_tamper", dummy_user_entry, stack_a_, sizeof(stack_a_), 12u, TaskPriority::Normal,
        reinterpret_cast<uintptr_t>(data_a_), sizeof(data_a_), 12u, 16384u, &utask);
    ASSERT_NE(proc, nullptr);
    ASSERT_NE(utask, nullptr);
    g_current_tcb_ptr = utask;

    utask->security.sig_actions[SIGUSR1].sa_handler = &valid_user_sig_handler;
    ASSERT_TRUE(Scheduler::instance().send_signal(utask->scheduler.id, SIGUSR1));
    Scheduler::instance().dispatch_signals(utask);

    // 试图将信号帧压入 SRD 禁用的栈底哨兵子区 (< 512B) -> fail-closed 终止进程
    InterruptFrame bad_sp_frame{};
    const uintptr_t srd_sp = reinterpret_cast<uintptr_t>(stack_a_) + 256u;
    EXPECT_FALSE(SignalTrampoline::deliver_pending_to_frame(utask, &bad_sp_frame, srd_sp));
    EXPECT_EQ(proc->state, ProcessState::Faulted);
    EXPECT_EQ(utask->scheduler.state, TaskState::Terminated);
}

// ============================================================================
// Pillar 2: Isolated Service Processes (SensorService & DisplayService) + Caps
// ============================================================================
TEST_F(DeepProcessIsolationTest, SensorAndDisplayServicesRunAsIsolatedProcessesWithCapRevocationAndRestart) {
    ASSERT_TRUE(ServiceManager::instance().init_isolated_services());

    const auto* sensor_desc = ServiceManager::instance().get_service_descriptor(ServiceId::Sensor);
    const auto* display_desc = ServiceManager::instance().get_service_descriptor(ServiceId::UI);
    ASSERT_NE(sensor_desc, nullptr);
    ASSERT_NE(display_desc, nullptr);
    EXPECT_GT(sensor_desc->pid, 0u);
    EXPECT_GT(display_desc->pid, 0u);
    EXPECT_NE(sensor_desc->pid, display_desc->pid);
    ASSERT_NE(sensor_desc->endpoint, nullptr);
    ASSERT_NE(display_desc->endpoint, nullptr);
    EXPECT_NE(sensor_desc->endpoint, display_desc->endpoint);

    auto* sensor_proc = ProcessManager::instance().find_process(sensor_desc->pid);
    auto* display_proc = ProcessManager::instance().find_process(display_desc->pid);
    ASSERT_NE(sensor_proc, nullptr);
    ASSERT_NE(display_proc, nullptr);
    EXPECT_EQ(sensor_proc->privilege, TaskPrivilege::User);
    EXPECT_EQ(display_proc->privilege, TaskPrivilege::User);

    // 启动一个隔离客户端用户进程
    TaskControlBlock* client_task = nullptr;
    auto* client_proc = ProcessManager::instance().spawn_user_process(
        "watch_client", dummy_user_entry, stack_a_, sizeof(stack_a_), 12u, TaskPriority::Normal,
        reinterpret_cast<uintptr_t>(data_a_), sizeof(data_a_), 12u, 16384u, &client_task);
    ASSERT_NE(client_proc, nullptr);
    ASSERT_NE(client_task, nullptr);

    // 跨进程指针隔离：客户端严禁把 DisplayService 或 SensorService 的私有数据区当成自身缓冲区传入内核
    const uintptr_t disp_priv = ServiceManager::get_isolated_service_data_base(ServiceId::UI);
    const uintptr_t sens_priv = ServiceManager::get_isolated_service_data_base(ServiceId::Sensor);
    EXPECT_FALSE(SyscallValidator::validate_user_ptr(reinterpret_cast<const void*>(disp_priv), 64u, client_task, false));
    EXPECT_FALSE(SyscallValidator::validate_user_ptr(reinterpret_cast<const void*>(sens_priv), 64u, client_task, true));

    // 为客户端按最小权限铸造 SensorService 的 Endpoint 能力（badge = client_pid）
    const int sensor_slot = ServiceCapBroker::instance().grant_service_capability(
        ServiceId::Sensor, client_task, CAP_RIGHT_READ | CAP_RIGHT_WRITE, client_proc->pid);
    ASSERT_GE(sensor_slot, 0);

    // 真实 Endpoint IPC 往返验证（服务线程接收 -> 处理 -> 回复）
    TaskControlBlock* sensor_task = Scheduler::instance().get_task_by_id(sensor_proc->primary_task_id);
    ASSERT_NE(sensor_task, nullptr);

    uint32_t req_val = 0x12345678u;
    uint32_t rx_buf = 0u;
    uint32_t sender_id = 0u;
    uint32_t reply_in = 0x87654321u;
    uint32_t reply_out = 0u;

    // 服务端先进入非阻塞/等待接收，或客户端先发起非阻塞发送
    const Capability* client_cap = CSpace::cap_lookup(client_task, static_cast<uint32_t>(sensor_slot));
    ASSERT_NE(client_cap, nullptr);
    ASSERT_EQ(client_cap->badge, static_cast<uint32_t>(client_proc->pid));
    ASSERT_EQ(client_cap->object, sensor_desc->endpoint);

    ASSERT_EQ(sensor_desc->endpoint->call(client_task, &req_val, sizeof(req_val), &reply_out, sizeof(reply_out),
                                          IPC_NONBLOCK, client_cap->badge),
              IpcStatus::WouldBlock);
    // 阻塞入队后再由服务端接收（使用同步调用）
    ASSERT_EQ(sensor_desc->endpoint->call(client_task, &req_val, sizeof(req_val), &reply_out, sizeof(reply_out), 100u,
                                          client_cap->badge),
              IpcStatus::Blocked);
    ASSERT_EQ(sensor_desc->endpoint->receive(sensor_task, &rx_buf, sizeof(rx_buf), IPC_NONBLOCK), IpcStatus::Ok);
    sender_id = sensor_task->ipc.sender_id;
    EXPECT_EQ(rx_buf, req_val);
    EXPECT_EQ(sensor_task->ipc.badge, static_cast<uint32_t>(client_proc->pid));
    ASSERT_EQ(sensor_desc->endpoint->reply(sensor_task, sender_id, &reply_in, sizeof(reply_in)), IpcStatus::Ok);
    EXPECT_EQ(reply_out, reply_in);

    // 能力撤销：撤销 SensorService 的全部客户端能力后，客户端 CSpace 立即失效，服务自身槽位保留
    EXPECT_EQ(ServiceCapBroker::instance().revoke_service_capabilities(ServiceId::Sensor), 1u);
    EXPECT_EQ(CSpace::cap_lookup(client_task, static_cast<uint32_t>(sensor_slot)), nullptr);
    EXPECT_NE(CSpace::cap_lookup(sensor_task, 0u), nullptr);

    // 服务故障隔离与自愈重启：DisplayService 发生硬件 Fault，不影响 SensorService 与客户端
    const uint16_t old_display_pid = display_desc->pid;
    ProcessManager::instance().terminate_process(old_display_pid, -1, 0x92u);
    EXPECT_EQ(display_proc->state, ProcessState::Faulted);
    EXPECT_EQ(sensor_proc->state, ProcessState::Running);
    EXPECT_EQ(client_proc->state, ProcessState::Running);

    ASSERT_TRUE(ServiceManager::instance().restart_service(ServiceId::UI));
    const auto* restarted = ServiceManager::instance().get_service_descriptor(ServiceId::UI);
    ASSERT_NE(restarted, nullptr);
    EXPECT_EQ(restarted->state, ServiceState::Running);
    EXPECT_EQ(restarted->restart_count, 1u);
    auto* new_display_proc = ProcessManager::instance().find_process(restarted->pid);
    ASSERT_NE(new_display_proc, nullptr);
    EXPECT_EQ(new_display_proc->state, ProcessState::Running);
}

// ============================================================================
// Pillar 3: ELF Manifest Least-Privilege CSpace Granting & symbol_export Gating
// ============================================================================
TEST_F(DeepProcessIsolationTest, ElfManifestGrantsLeastPrivilegeCapsAndRestrictsSymbolExport) {
    alignas(4096) static uint8_t s_elf_pages[64 * 1024];
    PageAllocator::instance().init(s_elf_pages, sizeof(s_elf_pages));

    // 启动隔离服务以在 ServiceCapBroker 注册真实 Endpoint
    ASSERT_TRUE(ServiceManager::instance().init_isolated_services());

    // 挂载内存文件用于 ELF 加载
    RamFile manifest_elf_file;
    RamFile no_manifest_elf_file;
    RamFile blocked_sym_elf_file;

    VfsManager::instance().mount("/tmp/sensor_only.elf", &manifest_elf_file);
    VfsManager::instance().mount("/tmp/no_manifest.elf", &no_manifest_elf_file);
    VfsManager::instance().mount("/tmp/blocked_sym.elf", &blocked_sym_elf_file);

    // 1. 仅声明 AppCapability::Sensor 的 Manifest ELF -> 只获得 Sensor 的只读 Endpoint 能力
    AppManifest sensor_manifest{};
    std::strcpy(sensor_manifest.name, "sensor_reader");
    std::strcpy(sensor_manifest.version, "1.0");
    sensor_manifest.required_caps = static_cast<uint32_t>(AppCapability::Sensor);
    sensor_manifest.max_memory_bytes = 32768u;
    sensor_manifest.stack_size_pow2 = 12u;

    auto elf1 = build_manifest_elf(&sensor_manifest, "sys_print");
    ASSERT_EQ(manifest_elf_file.write(reinterpret_cast<const char*>(elf1.data()), static_cast<int>(elf1.size()), 0,
                                      nullptr),
              static_cast<int>(elf1.size()));

    const int before_tasks = Scheduler::instance().get_task_count();
    ASSERT_TRUE(ElfLoader::load_and_exec("/tmp/sensor_only.elf"));
    ASSERT_GT(Scheduler::instance().get_task_count(), before_tasks);

    TaskControlBlock* loaded_tcb = Scheduler::instance().get_task(Scheduler::instance().get_task_count() - 1);
    ASSERT_NE(loaded_tcb, nullptr);
    EXPECT_EQ(loaded_tcb->privilege, static_cast<uint32_t>(TaskPrivilege::User));
    EXPECT_GT(loaded_tcb->security.process_id, 0u);

    // 校验 CSpace：恰好获得 1 个指向 SensorService Endpoint 的只读能力，无写权限、无 UI 能力
    const auto* sensor_ep = ServiceCapBroker::instance().get_endpoint(ServiceId::Sensor);
    const auto* display_ep = ServiceCapBroker::instance().get_endpoint(ServiceId::UI);
    int cap_count = 0;
    bool has_sensor_ro = false;
    bool has_display = false;
    for (uint32_t s = 0; s < static_cast<uint32_t>(MAX_CSPACE_SLOTS); ++s) {
        const Capability* cap = CSpace::cap_lookup(loaded_tcb, s);
        if (!cap)
            continue;
        ++cap_count;
        if (cap->type == CapType::Endpoint && cap->object == sensor_ep) {
            has_sensor_ro = cap->rights.read && !cap->rights.write && !cap->rights.grant;
        }
        if (cap->type == CapType::Endpoint && cap->object == display_ep) {
            has_display = true;
        }
    }
    EXPECT_EQ(cap_count, 1);
    EXPECT_TRUE(has_sensor_ro);
    EXPECT_FALSE(has_display);

    // 2. 无 Manifest 的 ELF -> fail-closed 授予 0 个服务能力
    auto elf2 = build_manifest_elf(nullptr);
    ASSERT_EQ(no_manifest_elf_file.write(reinterpret_cast<const char*>(elf2.data()), static_cast<int>(elf2.size()), 0,
                                         nullptr),
              static_cast<int>(elf2.size()));
    ASSERT_TRUE(ElfLoader::load_and_exec("/tmp/no_manifest.elf"));
    TaskControlBlock* unmanifested_tcb = Scheduler::instance().get_task(Scheduler::instance().get_task_count() - 1);
    ASSERT_NE(unmanifested_tcb, nullptr);
    EXPECT_EQ(CSpace::get_occupied_mask(unmanifested_tcb), 0u);

    // 3. 携带无 Hardware 权限 Manifest 的 ELF 尝试直接绑定内核符号 "navigator_push" -> 被拒绝加载
    auto elf3 = build_manifest_elf(&sensor_manifest, "navigator_push");
    ASSERT_EQ(blocked_sym_elf_file.write(reinterpret_cast<const char*>(elf3.data()), static_cast<int>(elf3.size()), 0,
                                         nullptr),
              static_cast<int>(elf3.size()));
    EXPECT_FALSE(ElfLoader::load_and_exec("/tmp/blocked_sym.elf"));
}

// ============================================================================
// Pillar 4: Built-in User Process Spawning & Concurrent Isolation
// ============================================================================
TEST_F(DeepProcessIsolationTest, SpawnUserProcessCreatesIsolatedDomainsAndHandlesExit) {
    TaskControlBlock* ta = nullptr;
    TaskControlBlock* tb = nullptr;
    auto* pa = ProcessManager::instance().spawn_user_process(
        "builtin_app_a", dummy_user_entry, stack_a_, sizeof(stack_a_), 12u, TaskPriority::Normal,
        reinterpret_cast<uintptr_t>(data_a_), sizeof(data_a_), 12u, 16384u, &ta);
    auto* pb = ProcessManager::instance().spawn_user_process(
        "builtin_app_b", dummy_user_entry, stack_b_, sizeof(stack_b_), 12u, TaskPriority::Normal,
        reinterpret_cast<uintptr_t>(data_b_), sizeof(data_b_), 12u, 16384u, &tb);
    ASSERT_NE(pa, nullptr);
    ASSERT_NE(pb, nullptr);
    ASSERT_NE(ta, nullptr);
    ASSERT_NE(tb, nullptr);

    EXPECT_TRUE(SyscallValidator::validate_user_ptr(data_a_, 256u, ta, true));
    EXPECT_FALSE(SyscallValidator::validate_user_ptr(data_b_, 256u, ta, false));
    EXPECT_TRUE(SyscallValidator::validate_user_ptr(data_b_, 256u, tb, true));
    EXPECT_FALSE(SyscallValidator::validate_user_ptr(data_a_, 256u, tb, false));

    // 通过 SYS_PROC_EXIT 退出进程 A，进程 B 保持健康
    g_current_tcb_ptr = ta;
    InterruptFrame f{};
    f.arg0 = 7u;
    SyscallDispatcher::dispatch(&f, SYS_PROC_EXIT);
    EXPECT_EQ(pa->state, ProcessState::Terminated);
    EXPECT_EQ(pa->exit_code, 7);
    EXPECT_EQ(ta->scheduler.state, TaskState::Terminated);
    EXPECT_EQ(pb->state, ProcessState::Running);
    EXPECT_EQ(tb->scheduler.state, TaskState::Ready);
}

} // namespace
