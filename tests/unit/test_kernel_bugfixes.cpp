// =============================================================================
// tests/unit/test_kernel_bugfixes.cpp
//
// Regression tests covering kernel bug fixes across:
//   - TLSF KernelHeap (coalesce double-free, overflow/clamping, alignment)
//   - PageAllocator & MemoryPool (underflow, alignment, interior ptr)
//   - MMU / VASP (kernel region protection, partial OOM leak, range overflow)
//   - CSpace / SyscallValidator / SyscallDispatcher / DeviceRegistry
//   - Scheduler / Task lifecycle / Signals / FrameSchedulerV2
//   - IPC AwaitReply / stale msg_len / WaitQueue
//   - Mutex PIP/FIFO/IPC dual-channel, Semaphore overflow, MessageQueue, POSIX
//   - TimerManager & ProcessTimerManager 32-bit tick wraparound
//   - AuditEngine path_pattern & ring wraparound, WakeLockRegistry
// =============================================================================

#include <gtest/gtest.h>
#include <cstdint>
#include <cstring>

#define private public
#include "../../kernel/task/task.hpp"
#include "../../kernel/task/app_lifecycle.hpp"
#include "../../kernel/task/wait_queue.hpp"
#include "../../kernel/scheduler/frame_scheduler_v2.hpp"
#include "../../kernel/core/ipc.hpp"
#include "../../kernel/core/cspace.hpp"
#include "../../kernel/core/syscall_ipc.hpp"
#include "../../kernel/core/syscall_dispatcher.hpp"
#include "../../kernel/core/syscall_validator.hpp"
#include "../../kernel/core/device.hpp"
#include "../../kernel/core/mutex.hpp"
#include "../../kernel/core/semaphore.hpp"
#include "../../kernel/core/msg_queue.hpp"
#include "../../kernel/core/process_timer.hpp"
#include "../../kernel/core/posix.hpp"
#include "../../kernel/core/audit.hpp"
#include "../../kernel/core/power/wake_lock_registry.hpp"
#include "../../kernel/interrupt/timer.hpp"
#include "../../kernel/mm/memory.hpp"
#include "../../kernel/mm/memory_pool.hpp"
#include "../../kernel/mm/page_allocator.hpp"
#include "../../kernel/mm/mmu.hpp"
#include "../../arch/arm/cortex-a/mmu/mmu_manager.hpp"
#undef private

using namespace auroraos::kernel;

namespace {

void dummy_fn() {}

TaskControlBlock* make_test_task(TaskPriority prio = TaskPriority::Normal,
                                 TaskPrivilege priv = TaskPrivilege::Kernel,
                                 uint8_t size_pow2 = 0) {
    alignas(4096) static uint32_t stacks[16][1024];
    static int next_idx = 0;
    uint32_t* stk = stacks[next_idx % 16];
    next_idx++;
    return Scheduler::instance().create_task(dummy_fn, stk, sizeof(stacks[0]), prio, size_pow2, priv);
}

class DummyDevice : public CharDevice {
public:
    explicit DummyDevice(const char* name) : CharDevice(name) {}
    int ioctl(int req, void*, void*) override { return req + 1; }
};

} // namespace

// -----------------------------------------------------------------------------
// 1. TLSF KernelHeap fixes
// -----------------------------------------------------------------------------
TEST(KernelBugfixTest, TlsfDoubleFreeAfterBackwardCoalesceIsBlocked) {
    alignas(8) static uint8_t heap_buf[16 * 1024];
    KernelHeap& heap = KernelHeap::instance();
    heap.init(heap_buf, heap_buf + sizeof(heap_buf));

    const size_t initial_free = heap.get_free_memory();
    void* p1 = heap.allocate(64);
    void* p2 = heap.allocate(64);
    void* p3 = heap.allocate(64);
    ASSERT_NE(p1, nullptr);
    ASSERT_NE(p2, nullptr);
    ASSERT_NE(p3, nullptr);

    // Free p2, then p1 (p1 absorbs p2 via backward coalesce)
    heap.deallocate(p2);
    heap.deallocate(p1);
    const size_t free_after_merge = heap.get_free_memory();

    // Double-freeing absorbed interior pointer p2 must be rejected cleanly
    heap.deallocate(p2);
    EXPECT_EQ(heap.get_free_memory(), free_after_merge);
    EXPECT_EQ(heap.verify_integrity(), 0u);

    heap.deallocate(p3);
    EXPECT_EQ(heap.get_free_memory(), initial_free);
    EXPECT_EQ(heap.verify_integrity(), 0u);
}

TEST(KernelBugfixTest, TlsfRejectsOversizedAndUnalignedRequests) {
    alignas(8) static uint8_t heap_buf[16 * 1024];
    KernelHeap& heap = KernelHeap::instance();
    heap.init(heap_buf, heap_buf + sizeof(heap_buf));

    // Must never wrap or clamp FL down to return an undersized block
    EXPECT_EQ(heap.allocate(0xF8000000u), nullptr);
    EXPECT_EQ(heap.allocate(0x01F00001u), nullptr);
#if UINTPTR_MAX > 0xFFFFFFFFu
    EXPECT_EQ(heap.allocate(static_cast<size_t>(0x100000040ULL)), nullptr);
#endif

    void* p = heap.allocate(64);
    ASSERT_NE(p, nullptr);
    // Unaligned interior pointer must be ignored by deallocate and get_requested_size
    void* unaligned = static_cast<uint8_t*>(p) + 1;
    EXPECT_EQ(heap.get_requested_size(unaligned), 0u);
    const size_t free_before = heap.get_free_memory();
    heap.deallocate(unaligned);
    EXPECT_EQ(heap.get_free_memory(), free_before);
    heap.deallocate(p);
    EXPECT_EQ(heap.verify_integrity(), 0u);
}

// -----------------------------------------------------------------------------
// 2. PageAllocator & MemoryPool fixes
// -----------------------------------------------------------------------------
TEST(KernelBugfixTest, PageAllocatorInitDoesNotUnderflowOnSmallUnalignedRange) {
    alignas(16) uint8_t tiny[256];
    PageAllocator& pa = PageAllocator::instance();
    pa.init(tiny + 1, 100);
    EXPECT_EQ(pa.get_total_pages(), 0u);
    EXPECT_EQ(pa.get_free_pages(), 0u);
    EXPECT_EQ(pa.alloc_page(), nullptr);
}

TEST(KernelBugfixTest, MemoryPoolAlignsSmallTypesAndRejectsMisalignedDealloc) {
    struct Byte5 {
        uint8_t data[5];
    };
    MemoryPool<Byte5, 4> pool;
    Byte5* a = pool.allocate();
    Byte5* b = pool.allocate();
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(reinterpret_cast<uintptr_t>(a) % alignof(void*), 0u);
    EXPECT_EQ(reinterpret_cast<uintptr_t>(b) % alignof(void*), 0u);

    // Interior misaligned pointer must not corrupt pool state
    Byte5* interior = reinterpret_cast<Byte5*>(reinterpret_cast<uint8_t*>(a) + 1);
    pool.deallocate(interior);
    // Allocating 2 more exhausts the 4-slot pool (a was NOT freed by interior ptr)
    Byte5* c = pool.allocate();
    Byte5* d = pool.allocate();
    ASSERT_NE(c, nullptr);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(pool.allocate(), nullptr);

    pool.deallocate(a);
    pool.deallocate(b);
    pool.deallocate(c);
    pool.deallocate(d);
}

// -----------------------------------------------------------------------------
// 3. MMU / VASP fixes
// -----------------------------------------------------------------------------
TEST(KernelBugfixTest, MmuRejectsUserModificationOfKernelRegionsAndPartialOomLeak) {
    static uint8_t pool[4 * 1024 * 1024];
    Mmu& mmu = Mmu::instance();
    ASSERT_TRUE(mmu.init(pool, sizeof(pool)));

    TaskControlBlock task{};
    task.scheduler.id = 1;
    ASSERT_TRUE(mmu.create_task_vas(&task));

    // User memory helpers must refuse kernel RAM and MMIO ranges
    EXPECT_FALSE(mmu.protect_user_memory(&task, KERNEL_RAM_BASE, MMU_PAGE_SIZE, MapFlags::Read | MapFlags::Write));
    EXPECT_FALSE(mmu.unmap_user_memory(&task, KERNEL_RAM_BASE, MMU_PAGE_SIZE));
    EXPECT_FALSE(mmu.map_user_memory(&task, 0x09000000, 0x50000000, MMU_PAGE_SIZE, MapFlags::Read | MapFlags::Write));

    // Wraparound / non-page-aligned range must be rejected
    EXPECT_FALSE(task.memory.vasp->map_range(USER_SPACE_BASE, 0x50000000, 123, MapFlags::Read));
    EXPECT_FALSE(task.memory.vasp->map_range(UINTPTR_MAX - MMU_PAGE_SIZE + 1, 0x50000000, MMU_PAGE_SIZE * 2,
                                             MapFlags::Read));

    mmu.destroy_task_vas(&task);

    // Partial OOM during AArch64MmuManager::map must not leak intermediate L1/L2 tables
    alignas(4096) static uint8_t small_pool[3 * 4096]; // Only 3 pages: 1 for L0, 2 left (not enough for L1+L2+L3)
    PageAllocator::instance().init(small_pool, sizeof(small_pool));
    {
        auroraos::kernel::mmu::AArch64MmuManager mgr;
        const size_t free_before = PageAllocator::instance().get_free_pages();
        ASSERT_EQ(free_before, 2u);
        EXPECT_FALSE(mgr.map(USER_SPACE_BASE, 0x50000000, MapFlags::Read));
        EXPECT_EQ(PageAllocator::instance().get_free_pages(), free_before)
            << "Failed map() must roll back newly allocated L1/L2 tables";
    }
}

// -----------------------------------------------------------------------------
// 4. CSpace, SyscallValidator, SyscallDispatcher, DeviceRegistry fixes
// -----------------------------------------------------------------------------
TEST(KernelBugfixTest, CSpaceGrantRequiresGrantRightAndInsertRetainsBeforeRelease) {
    Scheduler::instance().init();
    TaskControlBlock* t1 = make_test_task();
    TaskControlBlock* t2 = make_test_task();
    ASSERT_NE(t1, nullptr);
    ASSERT_NE(t2, nullptr);

    Endpoint ep;
    Capability no_grant{CapType::Endpoint, {true, true, false, 0}, 1, &ep};
    ASSERT_TRUE(CSpace::cap_insert(t1, 0, no_grant));

    // Cross-task grant without CAP_RIGHT_GRANT must fail
    EXPECT_FALSE(CSpace::cap_grant(t1, t2, 0, 0, CAP_RIGHT_READ, 2));
    EXPECT_EQ(CSpace::cap_lookup(t2, 0), nullptr);

    // In-place cap_insert of same object must not drop refcount to 0 before retaining
    struct TrackedObj : public KernelObject {
        bool destroyed = false;
        TrackedObj() : KernelObject(ObjectType::Endpoint) {}
        void destroy() override { destroyed = true; }
    } obj;
    obj.release(); // Drop constructor's initial ref so cap_insert holds the sole ref
    obj.destroyed = false;
    Capability sole{CapType::Endpoint, {true, true, true, 0}, 10, &obj};
    ASSERT_TRUE(CSpace::cap_insert(t1, 1, sole));
    EXPECT_EQ(obj.get_ref_count(), 1u);
    ASSERT_TRUE(CSpace::cap_insert(t1, 1, sole));
    EXPECT_FALSE(obj.destroyed);
    EXPECT_EQ(obj.get_ref_count(), 1u);
    CSpace::cap_delete(t1, 1);
}

TEST(KernelBugfixTest, SyscallValidatorEnforcesUserSrdGuardSubregion) {
    Scheduler::instance().init();
    TaskControlBlock* user_task = make_test_task(TaskPriority::Normal, TaskPrivilege::User, 12);
    ASSERT_NE(user_task, nullptr);
    ASSERT_EQ(user_task->memory.subregion_disable, 0x01u); // Subregion 0 (first 512B) disabled

    uint8_t* base = reinterpret_cast<uint8_t*>(user_task->memory.stack_base);
    // Subregion 0 (0..511) must be rejected for User privilege
    EXPECT_FALSE(SyscallValidator::validate_user_ptr(base, 16, user_task, true));
    EXPECT_FALSE(SyscallValidator::validate_user_ptr(base + 500, 32, user_task, false));
    // Subregion 1+ (512..4095) must be accepted
    EXPECT_TRUE(SyscallValidator::validate_user_ptr(base + 512, 64, user_task, true));
}

TEST(KernelBugfixTest, SyscallDispatcherDevRegisterAndUserCapRestrictions) {
    Scheduler::instance().init();
    SyscallDispatcher::init();
    DeviceRegistry::instance().clear();

    TaskControlBlock* ktask = make_test_task(TaskPriority::Normal, TaskPrivilege::Kernel, 12);
    TaskControlBlock* utask = make_test_task(TaskPriority::Normal, TaskPrivilege::User, 12);
    ASSERT_NE(ktask, nullptr);
    ASSERT_NE(utask, nullptr);

    // 1. Kernel task registering a valid kernel Device* must SUCCEED (previously inverted!)
    static DummyDevice kdev("kdev0");
    g_current_tcb_ptr = ktask;
#if UINTPTR_MAX == 0xFFFFFFFFu
    InterruptFrame frame{};
    frame.arg0 = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&kdev));
    frame.arg1 = CAP_RIGHT_READ | CAP_RIGHT_WRITE;
    SyscallDispatcher::dispatch(&frame, SYS_DEV_REGISTER);
    EXPECT_EQ(frame.arg0, 0u);
    EXPECT_EQ(DeviceRegistry::instance().lookup_device("kdev0"), &kdev);
#endif

    // 2. Device ioctl requires CAP_RIGHT_WRITE
    ASSERT_TRUE(DeviceRegistry::instance().register_device(&kdev, CAP_RIGHT_READ | CAP_RIGHT_WRITE) ||
                DeviceRegistry::instance().lookup_device("kdev0") == &kdev);
    ASSERT_EQ(DeviceRegistry::instance().open_device(utask, "kdev0", 0, CAP_RIGHT_READ), 0);
    EXPECT_EQ(DeviceRegistry::instance().device_ioctl(utask, 0, 10, nullptr), -3);
    ASSERT_EQ(DeviceRegistry::instance().open_device(utask, "kdev0", 1, CAP_RIGHT_READ | CAP_RIGHT_WRITE), 0);
    EXPECT_EQ(DeviceRegistry::instance().device_ioctl(utask, 1, 10, nullptr), 11);

    // 3. Unregistering device unmounts it from VFS
    ASSERT_TRUE(DeviceRegistry::instance().unregister_device("kdev0"));
    EXPECT_LT(VfsManager::instance().open("/dev/kdev0", 0), 0);

    // 4. Oversized device name (>= 32 chars) rejected cleanly
    DummyDevice long_dev("01234567890123456789012345678901_too_long");
    EXPECT_FALSE(DeviceRegistry::instance().register_device(&long_dev));

    // 5. User task without grant right cannot SYS_CAP_REVOKE
    Endpoint ep;
    ASSERT_TRUE(CSpace::cap_insert(ktask, 2, Capability{CapType::Endpoint, {true, true, true, 0}, 0, &ep}));
    ASSERT_TRUE(CSpace::cap_insert(utask, 2, Capability{CapType::Endpoint, {true, true, false, 0}, 77, &ep}));
    g_current_tcb_ptr = utask;
    InterruptFrame rev_frame{};
    rev_frame.arg0 = 2;
    SyscallDispatcher::dispatch(&rev_frame, SYS_CAP_REVOKE);
    EXPECT_EQ(utask->scheduler.state, TaskState::Terminated);
    EXPECT_NE(CSpace::cap_lookup(ktask, 2), nullptr) << "Unprivileged client must not revoke server capability";
    g_current_tcb_ptr = nullptr;
}

// -----------------------------------------------------------------------------
// 5. Scheduler & IPC fixes
// -----------------------------------------------------------------------------
TEST(KernelBugfixTest, TerminatedTaskCannotBeResurrectedByAwaitReplyOrSetState) {
    Scheduler::instance().init();
    TaskControlBlock* sender = make_test_task(TaskPriority::Normal);
    TaskControlBlock* receiver = make_test_task(TaskPriority::Normal);
    ASSERT_NE(sender, nullptr);
    ASSERT_NE(receiver, nullptr);

    Endpoint ep;
    char req[] = "hi";
    char recv_buf[16] = {};
    char reply_buf[16] = {};
    char reply_msg[] = "ok";

    ASSERT_EQ(ep.receive(receiver, recv_buf, sizeof(recv_buf)), IpcStatus::Blocked);
    ASSERT_EQ(ep.call(sender, req, sizeof(req), reply_buf, sizeof(reply_buf), IPC_NONBLOCK), IpcStatus::Ok);
    EXPECT_EQ(sender->ipc.state, IpcState::AwaitReply);

    // Terminate sender; reply must return ReceiverDead and NEVER resurrect sender to Ready
    Scheduler::instance().terminate_task(sender->scheduler.id);
    EXPECT_EQ(sender->scheduler.state, TaskState::Terminated);
    EXPECT_EQ(Endpoint::reply(receiver, sender->scheduler.id, reply_msg, sizeof(reply_msg)), IpcStatus::ReceiverDead);
    EXPECT_EQ(sender->scheduler.state, TaskState::Terminated);

    // Direct set_task_state must also refuse resurrecting Terminated task
    Scheduler::instance().set_task_state(sender->scheduler.id, TaskState::Ready);
    EXPECT_EQ(sender->scheduler.state, TaskState::Terminated);
}

TEST(KernelBugfixTest, AwaitReplyDoesNotWakeSuspendedSenderOnReply) {
    Scheduler::instance().init();
    TaskControlBlock* sender = make_test_task(TaskPriority::Normal);
    TaskControlBlock* receiver = make_test_task(TaskPriority::Normal);
    ASSERT_NE(sender, nullptr);
    ASSERT_NE(receiver, nullptr);

    Endpoint ep;
    char req[] = "hi";
    char recv_buf[16] = {};
    char reply_buf[16] = {};
    char reply_msg[] = "ok";

    ASSERT_EQ(ep.receive(receiver, recv_buf, sizeof(recv_buf)), IpcStatus::Blocked);
    ASSERT_EQ(ep.call(sender, req, sizeof(req), reply_buf, sizeof(reply_buf), IPC_NONBLOCK), IpcStatus::Ok);
    ASSERT_EQ(sender->ipc.state, IpcState::AwaitReply);

    // Sender subsequently blocks on something else (e.g., Suspended)
    Scheduler::instance().set_task_state(sender->scheduler.id, TaskState::Suspended);
    ASSERT_EQ(Endpoint::reply(receiver, sender->scheduler.id, reply_msg, sizeof(reply_msg)), IpcStatus::Ok);
    EXPECT_STREQ(reply_buf, "ok");
    EXPECT_EQ(sender->scheduler.state, TaskState::Suspended)
        << "AwaitReply delivery must not hijack a non-IPC Suspended task";
}

TEST(KernelBugfixTest, ReceiveWithZeroMaxLenDoesNotDereferenceStaleMsgBuf) {
    Scheduler::instance().init();
    TaskControlBlock* receiver = make_test_task(TaskPriority::Normal);
    ASSERT_NE(receiver, nullptr);
    Endpoint ep;
    ASSERT_TRUE(CSpace::cap_insert(receiver, 0, Capability{CapType::Endpoint, {true, true, true, 0}, 0, &ep}));

    // Simulate stale msg_len from a prior message
    receiver->ipc.msg_len = 64;
    void* invalid_ptr = reinterpret_cast<void*>(static_cast<uintptr_t>(0x1));
    int res = KernelIpc::sys_ipc_receive(receiver, 0, invalid_ptr, 0, nullptr, nullptr, IPC_TIMEOUT_INFINITE, 0);
    EXPECT_EQ(res, static_cast<int>(IpcStatus::Blocked));
    EXPECT_EQ(receiver->ipc.msg_len, 0u);
    ep.cancel_all(IpcStatus::Interrupted);
}

TEST(KernelBugfixTest, DispatchSignalsPrioritizesSigkillBeforeLowerSignals) {
    Scheduler::instance().init();
    TaskControlBlock* t = make_test_task(TaskPriority::Normal);
    ASSERT_NE(t, nullptr);

    static bool sigint_ran = false;
    sigint_ran = false;
    t->security.sig_actions[SIGINT].sa_handler = [](int) { sigint_ran = true; };

    ASSERT_TRUE(Scheduler::instance().send_signal(t->scheduler.id, SIGINT));
    ASSERT_TRUE(Scheduler::instance().send_signal(t->scheduler.id, SIGKILL));

    Scheduler::instance().dispatch_signals(t);
    EXPECT_EQ(t->scheduler.state, TaskState::Terminated);
    EXPECT_FALSE(sigint_ran) << "SIGKILL must terminate immediately before running SIGINT handler";
}

TEST(KernelBugfixTest, PushReadyIgnoresDuplicateInsertion) {
    Scheduler::instance().init();
    TaskControlBlock* a = make_test_task(TaskPriority::Normal);
    TaskControlBlock* b = make_test_task(TaskPriority::Normal);
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);

    // Duplicate push_ready(a) must not sever b from the ready ring
    Scheduler::instance().push_ready(a->scheduler.id);
    Scheduler::instance().set_task_state(a->scheduler.id, TaskState::Suspended);
    EXPECT_EQ(Scheduler::instance().get_highest_ready_priority(), static_cast<int32_t>(TaskPriority::Normal));
}

// -----------------------------------------------------------------------------
// 6. Mutex, Semaphore, MessageQueue, POSIX fixes
// -----------------------------------------------------------------------------
TEST(KernelBugfixTest, MutexPreservesIpcPipBoostAndInheritsFifoWaiter) {
    Scheduler::instance().init();
    TaskControlBlock* server = make_test_task(TaskPriority::Normal);
    TaskControlBlock* rt_client = make_test_task(TaskPriority::Realtime);
    ASSERT_NE(server, nullptr);
    ASSERT_NE(rt_client, nullptr);

    // Simulate active IPC ReplyBlocked from Realtime client to Normal server
    Endpoint ep;
    char msg[] = "req";
    char rbuf[8] = {};
    ASSERT_EQ(ep.receive(server, rbuf, sizeof(rbuf)), IpcStatus::Blocked);
    ASSERT_EQ(ep.call(rt_client, msg, sizeof(msg), nullptr, 0), IpcStatus::Blocked);
    ASSERT_EQ(server->scheduler.current_priority, TaskPriority::Realtime);

    // Server locks and unlocks a Mutex: must NOT lose its Realtime IPC PIP boost
    Mutex m;
    g_current_tcb_ptr = server;
    ASSERT_TRUE(m.lock());
    m.unlock();
    EXPECT_EQ(server->scheduler.current_priority, TaskPriority::Realtime);

    // Also test FIFO Mutex::lock() inherits priority from remaining waiters
    Mutex fifo_m(auroraos::kernel::WaitPolicy::Fifo);
    TaskControlBlock* t_low = make_test_task(TaskPriority::Low);
    ASSERT_NE(t_low, nullptr);
    // Enqueue rt_client as Suspended waiter on unlocked fifo_m (simulating post-unlock state)
    rt_client->scheduler.waiting_on_mutex = &fifo_m;
    Scheduler::instance().set_task_state(rt_client->scheduler.id, TaskState::Suspended);
    fifo_m.wait_queue().enqueue(rt_client);

    g_current_tcb_ptr = t_low;
    ASSERT_TRUE(fifo_m.lock());
    EXPECT_EQ(t_low->scheduler.current_priority, TaskPriority::Realtime);
    fifo_m.unlock();
    g_current_tcb_ptr = nullptr;
    ep.cancel_all(IpcStatus::Interrupted);
}

TEST(KernelBugfixTest, SemaphoreOverflowGuardAndPosixSemValidation) {
    Semaphore s(0x7FFFFFFF);
    s.signal(/*in_isr=*/true);
    EXPECT_EQ(s.get_count(), 0x7FFFFFFF);
    EXPECT_TRUE(s.try_wait());

    // POSIX sem_init rejects value > INT_MAX
    sem_t bad_sem = nullptr;
    EXPECT_EQ(sem_init(&bad_sem, 0, 0x80000000u), -1);

    // Destroyed handle is rejected by sem_trywait / sem_post
    sem_t good_sem = nullptr;
    ASSERT_EQ(sem_init(&good_sem, 0, 1), 0);
    void* stale_copy = good_sem;
    ASSERT_EQ(sem_destroy(&good_sem), 0);
    EXPECT_EQ(sem_trywait(&stale_copy), -1);
    EXPECT_EQ(sem_post(&stale_copy), -1);
}

TEST(KernelBugfixTest, MessageQueueDoesNotCorruptWhenSchedulerNotStarted) {
    Scheduler::instance().init();
    g_current_tcb_ptr = nullptr;
    MessageQueue<int, 2> q;
    q.push(10);
    q.push(20);
    // Queue is full and current_tcb == nullptr; push(30) must be a safe no-op
    q.push(30);
    int out = 0;
    EXPECT_TRUE(q.try_pop(out));
    EXPECT_EQ(out, 10);
    EXPECT_TRUE(q.try_pop(out));
    EXPECT_EQ(out, 20);
    EXPECT_FALSE(q.try_pop(out));
}

// -----------------------------------------------------------------------------
// 7. Timer wraparound & ProcessTimer fixes
// -----------------------------------------------------------------------------
TEST(KernelBugfixTest, ProcessTimerLargeDelayAndWraparoundDoNotFirePrematurely) {
    Scheduler::instance().init();
    ProcessTimerManager::instance().init();
    TaskControlBlock* idle = make_test_task(TaskPriority::Idle);
    TaskControlBlock* task = make_test_task(TaskPriority::Normal);
    ASSERT_NE(idle, nullptr);
    ASSERT_NE(task, nullptr);

    // Set global tick near 32-bit rollover (0xFFFFFFFA)
    TimerManager::instance().current_tick_ = 0xFFFFFFFAu;

    ProcessTimerDesc desc{};
    desc.flags = TimerFlags::OneShot | TimerFlags::Relative | TimerFlags::NotifySignal;
    desc.initial_delay_ms = 10; // Expires at 0x00000004 (wraps across 0)
    desc.notify_param = 14;
    int tid = ProcessTimerManager::instance().create_timer(task, &desc);
    ASSERT_GE(tid, 0);

    // Next 9 ticks must NOT fire prematurely across wraparound
    for (int i = 0; i < 9; ++i) {
        TimerManager::instance().on_tick();
    }
    EXPECT_EQ(task->security.pending_signals & (1U << 14), 0u);

    // 10th tick fires cleanly
    TimerManager::instance().on_tick();
    EXPECT_NE(task->security.pending_signals & (1U << 14), 0u);

    // Large delay > 71.6 min (4,300,000 ms) must not saturate to UINT32_MAX and fire immediately
    task->security.pending_signals = 0;
    desc.initial_delay_ms = 4300000u;
    int tid_long = ProcessTimerManager::instance().create_timer(task, &desc);
    ASSERT_GE(tid_long, 0);
    TimerManager::instance().on_tick();
    EXPECT_EQ(task->security.pending_signals & (1U << 14), 0u);

    // Reset tick back to small value for subsequent tests
    TimerManager::instance().current_tick_ = 0;
}

// -----------------------------------------------------------------------------
// 8. AuditEngine & WakeLockRegistry fixes
// -----------------------------------------------------------------------------
TEST(KernelBugfixTest, AuditPathPatternDoesNotMatchNonPathEventsAndReadGuardsBounds) {
    AuditEngine& audit = AuditEngine::instance();
    audit.clear_rules();

    AuditRule r{};
    r.event_filter = 0xFF;
    std::strncpy(r.path_pattern, "/etc/secret*", sizeof(r.path_pattern) - 1);
    r.action = 1; // Alert
    ASSERT_TRUE(audit.add_rule(r));

    const uint32_t before = audit.get_total_records();
    // Non-path event must NOT match path_pattern rule (so only +1 record, no alert)
    audit.record(AuditEvent::SysYield, 0, 0, 0);
    EXPECT_EQ(audit.get_total_records(), before + 1);

    // Matching path event triggers alert (+2 records)
    audit.record_path(AuditEvent::FileOpen, 0, 1, 0, "/etc/secret.key");
    EXPECT_EQ(audit.get_total_records(), before + 3);
    audit.clear_rules();

    // AuditLogNode::read guards null/zero/negative bounds
    AuditLogNode node;
    node.set_buffer(audit.ring_buffer_, AuditEngine::kRingCapacity, &audit.write_count_);
    char canary = 0x5A;
    EXPECT_EQ(node.read(nullptr, 32, 0, nullptr), -1);
    EXPECT_EQ(node.read(&canary, 0, 0, nullptr), 0);
    EXPECT_EQ(canary, 0x5A);
    EXPECT_EQ(node.read(&canary, 1, -1, nullptr), 0);
}

TEST(KernelBugfixTest, WakeLockNestedShortAcquireDoesNotShortenPermanentLock) {
    WakeLockRegistry& reg = WakeLockRegistry::instance();
    reg.reset();
    ASSERT_TRUE(reg.acquire(77, WakeLockType::PARTIAL, WakeLockRegistry::NO_TIMEOUT));
    // Nested acquire with short 100ms timeout must NOT clobber NO_TIMEOUT
    ASSERT_TRUE(reg.acquire(77, WakeLockType::PARTIAL, 100));
    EXPECT_EQ(reg.on_tick(500), 0);
    EXPECT_TRUE(reg.is_held(77));
    reg.reset();
}

// -----------------------------------------------------------------------------
// 9. P0 Security & Isolation Fixes (CDT, Self-Grant, User Signals, Safe Copy, SYS_EXIT)
// -----------------------------------------------------------------------------
TEST(KernelBugfixTest, CdtRevokeProtectsParentAndSiblingsAndReparentsOnDelete) {
    Scheduler::instance().init();
    TaskControlBlock* root = make_test_task();
    TaskControlBlock* child_a = make_test_task();
    TaskControlBlock* sibling_b = make_test_task();
    TaskControlBlock* grandchild = make_test_task();
    ASSERT_NE(root, nullptr);
    ASSERT_NE(child_a, nullptr);
    ASSERT_NE(sibling_b, nullptr);
    ASSERT_NE(grandchild, nullptr);

    Endpoint ep;
    ASSERT_TRUE(CSpace::cap_insert(root, 0, Capability{CapType::Endpoint, {true, true, true, 0}, 0, &ep}));
    ASSERT_TRUE(CSpace::cap_grant(root, child_a, 0, 1, CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT, 10));
    ASSERT_TRUE(CSpace::cap_grant(root, sibling_b, 0, 2, CAP_RIGHT_READ | CAP_RIGHT_WRITE, 20));
    ASSERT_TRUE(CSpace::cap_grant(child_a, grandchild, 1, 3, CAP_RIGHT_READ, 30));

    // Derived child_a revoking must ONLY revoke its own descendant (grandchild),
    // never its parent (root) or unrelated sibling (sibling_b).
    ASSERT_TRUE(CSpace::cap_revoke(child_a, 1));
    EXPECT_NE(CSpace::cap_lookup(root, 0), nullptr);
    EXPECT_NE(CSpace::cap_lookup(child_a, 1), nullptr);
    EXPECT_NE(CSpace::cap_lookup(sibling_b, 2), nullptr);
    EXPECT_EQ(CSpace::cap_lookup(grandchild, 3), nullptr);

    // Re-grant grandchild from child_a, then delete intermediate node child_a:
    // grandchild must be reparented to root so root's cap_revoke still revokes it.
    ASSERT_TRUE(CSpace::cap_grant(child_a, grandchild, 1, 3, CAP_RIGHT_READ, 31));
    ASSERT_TRUE(CSpace::cap_delete(child_a, 1));
    EXPECT_NE(CSpace::cap_lookup(grandchild, 3), nullptr);

    ASSERT_TRUE(CSpace::cap_revoke(root, 0));
    EXPECT_NE(CSpace::cap_lookup(root, 0), nullptr);
    EXPECT_EQ(CSpace::cap_lookup(sibling_b, 2), nullptr);
    EXPECT_EQ(CSpace::cap_lookup(grandchild, 3), nullptr);
}

TEST(KernelBugfixTest, SelfGrantRequiresGrantRight) {
    Scheduler::instance().init();
    TaskControlBlock* utask = make_test_task(TaskPriority::Normal, TaskPrivilege::User, 12);
    ASSERT_NE(utask, nullptr);

    Endpoint ep;
    // Capability without CAP_RIGHT_GRANT must NOT be grantable even to self
    ASSERT_TRUE(CSpace::cap_insert(utask, 0, Capability{CapType::Endpoint, {true, true, false, 0}, 42, &ep}));
    EXPECT_FALSE(CSpace::cap_grant(utask, utask, 0, 1, CAP_RIGHT_READ, 999));
    EXPECT_EQ(CSpace::cap_lookup(utask, 1), nullptr);
}

TEST(KernelBugfixTest, DispatchSignalsNeverExecutesUserHandlerInPrivilegedContext) {
    Scheduler::instance().init();
    TaskControlBlock* utask = make_test_task(TaskPriority::Normal, TaskPrivilege::User, 12);
    ASSERT_NE(utask, nullptr);

    static bool user_handler_ran = false;
    user_handler_ran = false;
    utask->security.sig_actions[SIGUSR1].sa_handler = [](int) { user_handler_ran = true; };
    ASSERT_TRUE(Scheduler::instance().send_signal(utask->scheduler.id, SIGUSR1));

    Scheduler::instance().dispatch_signals(utask);
    EXPECT_FALSE(user_handler_ran) << "User signal handler must never execute directly in privileged kernel context";
    EXPECT_EQ(utask->security.sig_actions[SIGUSR1].sa_handler, nullptr);
}

TEST(KernelBugfixTest, CopyFromUserToUserAndStrEnforceIsolation) {
    Scheduler::instance().init();
    TaskControlBlock* utask = make_test_task(TaskPriority::Normal, TaskPrivilege::User, 12);
    ASSERT_NE(utask, nullptr);

    // Valid region inside user stack (above 512B SRD guard subregion 0)
    uint8_t* user_buf = reinterpret_cast<uint8_t*>(utask->memory.stack_base) + 512;
    const char src_msg[] = "aurora_p0";
    ASSERT_TRUE(SyscallValidator::copy_to_user(user_buf, src_msg, sizeof(src_msg), utask));

    char dst_msg[32] = {};
    ASSERT_TRUE(SyscallValidator::copy_str_from_user(dst_msg, sizeof(dst_msg),
                                                     reinterpret_cast<const char*>(user_buf), utask));
    EXPECT_STREQ(dst_msg, "aurora_p0");

    // Truncated max_len without NUL terminator must fail
    char tiny[4] = {};
    EXPECT_FALSE(SyscallValidator::copy_str_from_user(tiny, sizeof(tiny),
                                                      reinterpret_cast<const char*>(user_buf), utask));

    // Accessing disabled SRD guard subregion 0 must fail for User task
    uint8_t* guard_ptr = reinterpret_cast<uint8_t*>(utask->memory.stack_base);
    uint8_t byte = 0xAB;
    EXPECT_FALSE(SyscallValidator::copy_to_user(guard_ptr, &byte, 1, utask));
    EXPECT_FALSE(SyscallValidator::copy_from_user(&byte, guard_ptr, 1, utask));

    // Accessing kernel-owned static memory must fail for User task
    static uint8_t kernel_secret[16] = {1, 2, 3, 4};
    uint8_t leaked[16] = {};
    EXPECT_FALSE(SyscallValidator::copy_from_user(leaked, kernel_secret, sizeof(leaked), utask));

    // Cross-task copy_between_tasks copies payload cleanly
    TaskControlBlock* other = make_test_task(TaskPriority::Normal, TaskPrivilege::User, 12);
    ASSERT_NE(other, nullptr);
    uint8_t* other_buf = reinterpret_cast<uint8_t*>(other->memory.stack_base) + 512;
    ASSERT_TRUE(SyscallValidator::copy_between_tasks(other, other_buf, utask, user_buf, sizeof(src_msg)));
    EXPECT_STREQ(reinterpret_cast<const char*>(other_buf), "aurora_p0");
}

TEST(KernelBugfixTest, SysExitTerminatesCurrentTask) {
    Scheduler::instance().init();
    SyscallDispatcher::init();
    TaskControlBlock* t = make_test_task(TaskPriority::Normal, TaskPrivilege::User, 12);
    ASSERT_NE(t, nullptr);

    g_current_tcb_ptr = t;
    InterruptFrame frame{};
    SyscallDispatcher::dispatch(&frame, SYS_EXIT);
    EXPECT_EQ(t->scheduler.state, TaskState::Terminated);
    g_current_tcb_ptr = nullptr;
}
