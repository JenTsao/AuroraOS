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
#include "../../kernel/core/sync_primitives.hpp"
#include "../../kernel/core/process_timer.hpp"
#include "../../kernel/core/posix.hpp"
#include "../../kernel/core/audit.hpp"
#include "../../kernel/core/ota.hpp"
#include "../../kernel/core/watchdog_manager.hpp"
#include "../../kernel/core/power/wake_lock_registry.hpp"
#include "../../kernel/interrupt/irq.hpp"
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
    // 信号应被安全暂存供用户态 SignalTrampoline 投递，绝不直接在内核态调用
    EXPECT_EQ(utask->security.pending_user_sig, static_cast<uint8_t>(SIGUSR1));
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

// -----------------------------------------------------------------------------
// 10. P1 Fixes (IrqManager, SIGKILL+Suspended, WakeLock cleanup, Tickless,
//     Deferred VASP, Transitive IPC<->Mutex PIP, Aligned Heap/Telemetry,
//     PageAllocator multi-page, MemoryPool ISR-safe accounting)
// -----------------------------------------------------------------------------
TEST(KernelBugfixTest, IrqManagerRegisterDispatchAndUnregister) {
    auto& mgr = IrqManager::instance();
    mgr.clear();

    struct Ctx {
        uint32_t last_irq = 0;
        int calls = 0;
    } ctx;

    auto handler = [](uint32_t irq, void* arg) {
        auto* c = static_cast<Ctx*>(arg);
        c->last_irq = irq;
        c->calls++;
    };

    EXPECT_FALSE(mgr.register_irq(IrqManager::MAX_IRQS, handler, &ctx));
    EXPECT_FALSE(mgr.register_irq(33u, nullptr, &ctx));
    EXPECT_FALSE(mgr.dispatch(33u));

    ASSERT_TRUE(mgr.register_irq(33u, handler, &ctx));
    EXPECT_TRUE(mgr.is_registered(33u));
    EXPECT_TRUE(mgr.dispatch(33u));
    EXPECT_EQ(ctx.calls, 1);
    EXPECT_EQ(ctx.last_irq, 33u);

    ASSERT_TRUE(mgr.unregister_irq(33u));
    EXPECT_FALSE(mgr.is_registered(33u));
    EXPECT_FALSE(mgr.dispatch(33u));
    EXPECT_EQ(ctx.calls, 1);
}

TEST(KernelBugfixTest, SigkillWakesSuspendedWaiterAndReleasesWakeLocks) {
    Scheduler::instance().init();
    WakeLockRegistry::instance().reset();
    TaskControlBlock* t = make_test_task(TaskPriority::Normal);
    ASSERT_NE(t, nullptr);

    ASSERT_TRUE(WakeLockRegistry::instance().acquire(t->scheduler.id, WakeLockType::PARTIAL,
                                                     WakeLockRegistry::NO_TIMEOUT));
    ASSERT_TRUE(WakeLockRegistry::instance().is_held(t->scheduler.id));

    WaitQueue wq;
    wq.enqueue(t);
    Scheduler::instance().set_task_state(t->scheduler.id, TaskState::Suspended);
    ASSERT_EQ(t->scheduler.state, TaskState::Suspended);
    ASSERT_EQ(t->scheduler.waiting_queue, &wq);

    // SIGKILL must detach Suspended task from WaitQueue and wake it to Ready
    ASSERT_TRUE(Scheduler::instance().send_signal(t->scheduler.id, SIGKILL));
    EXPECT_EQ(t->scheduler.state, TaskState::Ready);
    EXPECT_EQ(t->scheduler.waiting_queue, nullptr);
    EXPECT_TRUE(wq.empty());

    // Dispatching SIGKILL terminates the task and releases its permanent WakeLock
    Scheduler::instance().dispatch_signals(t);
    EXPECT_EQ(t->scheduler.state, TaskState::Terminated);
    EXPECT_FALSE(WakeLockRegistry::instance().is_held(t->scheduler.id));
    WakeLockRegistry::instance().reset();
}

TEST(KernelBugfixTest, CompensateTicksAdvancesGlobalTickCount) {
    extern volatile uint32_t tick_count;
    Scheduler::instance().init();
    const uint32_t before = tick_count;
    Scheduler::instance().compensate_ticks(42u);
    EXPECT_EQ(tick_count, before + 42u);
}

TEST(KernelBugfixTest, DeferredVaspReclamationAvoidsDeleteInsideTerminate) {
    static uint8_t pool[2 * 1024 * 1024];
    Mmu& mmu = Mmu::instance();
    ASSERT_TRUE(mmu.init(pool, sizeof(pool)));

    Scheduler::instance().init();
    Scheduler::instance().reclaim_deferred_vasp();
    ASSERT_EQ(Scheduler::instance().get_pending_deferred_vasp_count(), 0u);

    TaskControlBlock* t = make_test_task(TaskPriority::Normal);
    ASSERT_NE(t, nullptr);
    ASSERT_TRUE(mmu.create_task_vas(t));
    ASSERT_NE(t->memory.vasp, nullptr);

    const size_t free_while_alive = PageAllocator::instance().get_free_pages();
    Scheduler::instance().terminate_task(t->scheduler.id);
    EXPECT_EQ(t->memory.vasp, nullptr);
    EXPECT_EQ(Scheduler::instance().get_pending_deferred_vasp_count(), 1u);
    EXPECT_EQ(PageAllocator::instance().get_free_pages(), free_while_alive);

    // Reclaiming in non-ISR context deletes the VAS and returns its page-table pages
    Scheduler::instance().reclaim_deferred_vasp();
    EXPECT_EQ(Scheduler::instance().get_pending_deferred_vasp_count(), 0u);
    EXPECT_GT(PageAllocator::instance().get_free_pages(), free_while_alive);
}

TEST(KernelBugfixTest, TransitivePipPropagatesBetweenIpcAndMutex) {
    Scheduler::instance().init();
    TaskControlBlock* low_owner = make_test_task(TaskPriority::Low);
    TaskControlBlock* mid_server = make_test_task(TaskPriority::Normal);
    TaskControlBlock* hi_client = make_test_task(TaskPriority::Realtime);
    ASSERT_NE(low_owner, nullptr);
    ASSERT_NE(mid_server, nullptr);
    ASSERT_NE(hi_client, nullptr);

    // Case A (IPC -> Mutex): low_owner holds mutex m; mid_server waits on m;
    // hi_client sends IPC to mid_server -> mid_server AND low_owner must both inherit Realtime.
    Mutex m;
    g_current_tcb_ptr = low_owner;
    ASSERT_TRUE(m.lock());
    mid_server->scheduler.waiting_on_mutex = &m;
    m.wait_queue_.enqueue(mid_server);

    Endpoint ep;
    char req[] = "hi";
    char rbuf[8] = {};
    ASSERT_EQ(ep.receive(mid_server, rbuf, sizeof(rbuf)), IpcStatus::Blocked);
    ASSERT_EQ(ep.call(hi_client, req, sizeof(req), nullptr, 0), IpcStatus::Blocked);

    EXPECT_EQ(mid_server->scheduler.current_priority, TaskPriority::Realtime);
    EXPECT_EQ(low_owner->scheduler.current_priority, TaskPriority::Realtime)
        << "IPC PIP boost on receiver must transitively boost Mutex owner";

    // Cleanup Case A
    m.wait_queue_.remove(mid_server);
    mid_server->scheduler.waiting_on_mutex = nullptr;
    ASSERT_EQ(ep.reply(mid_server, hi_client->scheduler.id, nullptr, 0), IpcStatus::Ok);
    g_current_tcb_ptr = low_owner;
    m.unlock();
    EXPECT_EQ(low_owner->scheduler.current_priority, TaskPriority::Low);
    EXPECT_EQ(mid_server->scheduler.current_priority, TaskPriority::Normal);

    // Case B (Mutex -> IPC): mid_server holds m2 while ReplyBlocked waiting on low_owner (IPC server);
    // hi_client blocks on m2 -> propagate_priority must boost mid_server AND low_owner.
    Mutex m2;
    g_current_tcb_ptr = mid_server;
    ASSERT_TRUE(m2.lock());

    Endpoint ep2;
    ASSERT_EQ(ep2.receive(low_owner, rbuf, sizeof(rbuf)), IpcStatus::Blocked);
    ASSERT_EQ(ep2.call(mid_server, req, sizeof(req), nullptr, 0), IpcStatus::Blocked);
    ASSERT_EQ(mid_server->ipc.state, IpcState::ReplyBlocked);
    ASSERT_EQ(low_owner->scheduler.current_priority, TaskPriority::Normal);

    hi_client->scheduler.waiting_on_mutex = &m2;
    m2.wait_queue_.enqueue(hi_client);
    Mutex::propagate_from(hi_client);

    EXPECT_EQ(mid_server->scheduler.current_priority, TaskPriority::Realtime);
    EXPECT_EQ(low_owner->scheduler.current_priority, TaskPriority::Realtime)
        << "Mutex PIP boost on ReplyBlocked owner must transitively boost IPC receiver";

    // Cleanup Case B
    m2.wait_queue_.remove(hi_client);
    hi_client->scheduler.waiting_on_mutex = nullptr;
    ASSERT_EQ(ep2.reply(low_owner, mid_server->scheduler.id, nullptr, 0), IpcStatus::Ok);
    g_current_tcb_ptr = mid_server;
    m2.unlock();
    g_current_tcb_ptr = nullptr;
}

TEST(KernelBugfixTest, KernelHeapAlignedAllocAndTelemetryStats) {
    alignas(8) static uint8_t heap_buf[16 * 1024];
    KernelHeap& heap = KernelHeap::instance();
    heap.init(heap_buf, heap_buf + sizeof(heap_buf));

    const size_t initial_free = heap.get_free_memory();
    EXPECT_EQ(heap.get_high_water_mark(), 0u);
    EXPECT_EQ(heap.get_largest_free_block(), initial_free);

    void* a64 = heap.allocate_aligned(100, 64);
    void* a256 = heap.allocate_aligned(128, 256);
    ASSERT_NE(a64, nullptr);
    ASSERT_NE(a256, nullptr);
    EXPECT_EQ(reinterpret_cast<uintptr_t>(a64) % 64u, 0u);
    EXPECT_EQ(reinterpret_cast<uintptr_t>(a256) % 256u, 0u);
    EXPECT_GT(heap.get_high_water_mark(), 228u);
    EXPECT_LT(heap.get_largest_free_block(), initial_free);

    // Invalid non-power-of-2 alignment rejected
    EXPECT_EQ(heap.allocate_aligned(32, 48), nullptr);

    const size_t peak = heap.get_high_water_mark();
    heap.deallocate(a64);
    // Double-free on aligned pointer must be ignored
    const size_t free_after_first = heap.get_free_memory();
    heap.deallocate(a64);
    EXPECT_EQ(heap.get_free_memory(), free_after_first);

    heap.deallocate(a256);
    EXPECT_EQ(heap.get_free_memory(), initial_free);
    EXPECT_EQ(heap.get_largest_free_block(), initial_free);
    EXPECT_EQ(heap.get_high_water_mark(), peak);
    EXPECT_EQ(heap.verify_integrity(), 0u);
}

TEST(KernelBugfixTest, PageAllocatorMultiPageAndO1DoubleFree) {
    alignas(4096) static uint8_t pool[8 * PageAllocator::PAGE_SIZE];
    auto& pa = PageAllocator::instance();
    pa.init(pool, sizeof(pool));
    ASSERT_EQ(pa.get_total_pages(), 8u);

    // Allocate 3 contiguous pages
    void* run3 = pa.alloc_pages(3);
    ASSERT_NE(run3, nullptr);
    EXPECT_EQ(reinterpret_cast<uintptr_t>(run3) % PageAllocator::PAGE_SIZE, 0u);
    EXPECT_EQ(pa.get_free_pages(), 5u);

    // Requesting 6 contiguous pages when only 5 remain must fail cleanly
    EXPECT_EQ(pa.alloc_pages(6), nullptr);
    EXPECT_EQ(pa.get_free_pages(), 5u);

    // Double-freeing a page inside the run must be rejected in O(1)
    pa.free_pages(run3, 3);
    EXPECT_EQ(pa.get_free_pages(), 8u);
    pa.free_page(run3);
    EXPECT_EQ(pa.get_free_pages(), 8u);
}

TEST(KernelBugfixTest, MemoryPoolIsrSafeUsageAccounting) {
    MemoryPool<uint64_t, 4> pool;
    EXPECT_EQ(pool.get_capacity(), 4u);
    EXPECT_EQ(pool.get_used_count(), 0u);
    EXPECT_EQ(pool.get_free_count(), 4u);

    uint64_t* a = pool.allocate();
    uint64_t* b = pool.allocate();
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(pool.get_used_count(), 2u);
    EXPECT_EQ(pool.get_free_count(), 2u);

    pool.deallocate(a);
    EXPECT_EQ(pool.get_used_count(), 1u);
    // Double-free must not underflow used_count_
    pool.deallocate(a);
    EXPECT_EQ(pool.get_used_count(), 1u);
    pool.deallocate(b);
    EXPECT_EQ(pool.get_used_count(), 0u);
    EXPECT_EQ(pool.get_free_count(), 4u);
}

// -----------------------------------------------------------------------------
// 11. P2 Fixes (SYS_IPC_NOTIFY, SYS_DEV_CLOSE, EventFlags/CondVar/RWLock,
//     MessageQueue, ProcessTimer safety, Watchdog starvation, Audit, OTA)
// -----------------------------------------------------------------------------
TEST(KernelBugfixTest, SysIpcNotifyAndSysDevCloseDispatch) {
    Scheduler::instance().init();
    SyscallDispatcher::init();
    DeviceRegistry::instance().clear();

    TaskControlBlock* sender = make_test_task(TaskPriority::Normal, TaskPrivilege::User, 12);
    TaskControlBlock* target = make_test_task(TaskPriority::Normal, TaskPrivilege::User, 12);
    ASSERT_NE(sender, nullptr);
    ASSERT_NE(target, nullptr);

    // Put target into Blocked_On_Notify (no endpoint)
    Scheduler::instance().set_task_state(target->scheduler.id, TaskState::Blocked_On_Notify);

    // 1. Unprivileged sender without Thread Write cap cannot notify target
    g_current_tcb_ptr = sender;
    InterruptFrame nf{};
    nf.arg0 = target->scheduler.id;
    nf.arg1 = 0x5Au;
    SyscallDispatcher::dispatch(&nf, SYS_IPC_NOTIFY);
    EXPECT_EQ(nf.arg0, static_cast<uint32_t>(-1));
    EXPECT_EQ(target->scheduler.state, TaskState::Blocked_On_Notify);

    // 2. With Thread Write capability, SYS_IPC_NOTIFY wakes target and delivers bits
    ASSERT_TRUE(CSpace::cap_insert(sender, 0, Capability{CapType::Thread, {true, true, false, 0}, 0, target}));
    nf.arg0 = target->scheduler.id;
    nf.arg1 = 0x5Au;
    SyscallDispatcher::dispatch(&nf, SYS_IPC_NOTIFY);
    EXPECT_EQ(nf.arg0, 0u);
    EXPECT_EQ(target->scheduler.state, TaskState::Ready);
    EXPECT_TRUE(target->ipc.notify_pending);
    EXPECT_EQ(target->ipc.notify_value, 0x5Au);

    // 3. SYS_DEV_CLOSE closes device capability and frees CSpace slot
    static DummyDevice p2_dev("p2dev0");
    ASSERT_TRUE(DeviceRegistry::instance().register_device(&p2_dev, CAP_RIGHT_READ | CAP_RIGHT_WRITE));
    ASSERT_EQ(DeviceRegistry::instance().open_device(sender, "p2dev0", 3, CAP_RIGHT_READ), 0);
    ASSERT_NE(CSpace::cap_lookup(sender, 3), nullptr);

    InterruptFrame cf{};
    cf.arg0 = 3;
    SyscallDispatcher::dispatch(&cf, SYS_DEV_CLOSE);
    EXPECT_EQ(cf.arg0, 0u);
    EXPECT_EQ(CSpace::cap_lookup(sender, 3), nullptr);

    DeviceRegistry::instance().unregister_device("p2dev0");
    g_current_tcb_ptr = nullptr;
}

TEST(KernelBugfixTest, SyncPrimitivesEventFlagsRWLockAndCondVar) {
    Scheduler::instance().init();
    TaskControlBlock* t = make_test_task(TaskPriority::Normal);
    ASSERT_NE(t, nullptr);
    g_current_tcb_ptr = t;

    // EventFlags: wait_any / wait_all / clear_on_exit / timeout=0
    EventFlags ef;
    EXPECT_EQ(ef.wait_any(0x03u, 0u), 0u);
    ef.set(0x01u);
    EXPECT_EQ(ef.wait_all(0x03u, 0u), 0u);
    EXPECT_EQ(ef.wait_any(0x03u, 0u, false), 0x01u);
    EXPECT_EQ(ef.get(), 0x01u);
    ef.set(0x02u);
    EXPECT_EQ(ef.wait_all(0x03u, 0u, true), 0x03u);
    EXPECT_EQ(ef.get(), 0u);

    // RWLock: concurrent readers + exclusive writer
    RWLock rw;
    ASSERT_TRUE(rw.read_lock(0u));
    ASSERT_TRUE(rw.read_lock(0u));
    EXPECT_EQ(rw.get_active_readers(), 2u);
    EXPECT_FALSE(rw.write_lock(0u)); // Writer blocked while readers active
    rw.read_unlock();
    rw.read_unlock();
    EXPECT_EQ(rw.get_active_readers(), 0u);

    {
        WriteLockGuard wg(rw);
        EXPECT_TRUE(rw.is_write_locked());
        EXPECT_FALSE(rw.read_lock(0u)); // Reader blocked while writer active
    }
    EXPECT_FALSE(rw.is_write_locked());
    {
        ReadLockGuard rg(rw);
        EXPECT_EQ(rw.get_active_readers(), 1u);
    }
    EXPECT_EQ(rw.get_active_readers(), 0u);

    // CondVar: notify_one wakes suspended waiter
    CondVar cv;
    TaskControlBlock* waiter = make_test_task(TaskPriority::Normal);
    ASSERT_NE(waiter, nullptr);
    cv.wait_queue_.enqueue(waiter);
    Scheduler::instance().set_task_state(waiter->scheduler.id, TaskState::Suspended);
    cv.notify_one(/*in_isr=*/true);
    EXPECT_EQ(waiter->scheduler.state, TaskState::Ready);
    g_current_tcb_ptr = nullptr;
}

TEST(KernelBugfixTest, MessageQueueExplicitBoolPushPopAndTimeout) {
    Scheduler::instance().init();
    MessageQueue<int, 2> q;
    q.init();
    g_current_tcb_ptr = nullptr; // Non-blocking failure path when scheduler inactive

    EXPECT_TRUE(q.push(0));
    EXPECT_TRUE(q.push(42));
    EXPECT_FALSE(q.push(99)); // Full: returns false instead of silently dropping

    int out = -1;
    ASSERT_TRUE(q.pop(out));
    EXPECT_EQ(out, 0); // Distinguishes valid 0 from empty failure
    ASSERT_TRUE(q.pop(out));
    EXPECT_EQ(out, 42);
    EXPECT_FALSE(q.pop(out));
}

TEST(KernelBugfixTest, ProcessTimerNotifyProtectsWaitQueueAndResetsRefCount) {
    Scheduler::instance().init();
    ProcessTimerManager::instance().init();
    TimerManager::instance().current_tick_ = 0;

    TaskControlBlock* t = make_test_task(TaskPriority::Normal);
    ASSERT_NE(t, nullptr);

    // Task is sleeping in sleep_ms() with sleep_ticks = 100
    t->scheduler.sleep_ticks = 100;
    Scheduler::instance().set_task_state(t->scheduler.id, TaskState::Sleeping);

    ProcessTimerDesc desc{};
    desc.flags = TimerFlags::OneShot | TimerFlags::Relative | TimerFlags::NotifyEvent;
    desc.initial_delay_ms = 2;
    desc.notify_param = 0x10u;
    int tid = ProcessTimerManager::instance().create_timer(t, &desc);
    ASSERT_GE(tid, 0);

    TimerManager::instance().on_tick();
    TimerManager::instance().on_tick();
    // Notify value delivered, but Sleeping task's sleep_ms() was NOT hijacked
    EXPECT_EQ(t->ipc.notify_value, 0x10u);
    EXPECT_EQ(t->scheduler.state, TaskState::Sleeping);
    EXPECT_EQ(t->scheduler.sleep_ticks, 100u);

    // Slot reuse resets ref_count_ to 1 even after a prior cap release dropped it to 0
    ProcessTimer* pt = &ProcessTimerManager::instance().timers_[tid];
    pt->release();
    EXPECT_EQ(pt->get_ref_count(), 0u);
    int tid2 = ProcessTimerManager::instance().create_timer(t, &desc);
    ASSERT_EQ(tid2, tid);
    EXPECT_EQ(ProcessTimerManager::instance().timers_[tid2].get_ref_count(), 1u);
}

TEST(KernelBugfixTest, WatchdogStarvationThresholdAuditMappingAndOtaAntiRollback) {
    class MockWdt : public WatchdogDriver {
    public:
        int kicks = 0;
        bool init(uint32_t, WatchdogMode = WatchdogMode::Reset) override {
            return true;
        }
        void kick() override {
            ++kicks;
        }
        void disable() override {}
        uint32_t get_remaining() const override {
            return 0u;
        }
    } wdt;

    auto& wm = WatchdogManager::instance();
    wm.init(&wdt, 10); // 80% threshold = 8 consecutive busy ticks

    // 7 busy ticks still kick
    for (int i = 0; i < 7; ++i) {
        wm.on_schedule(8);
    }
    EXPECT_EQ(wdt.kicks, 7);

    // 8th and 9th busy ticks exceed threshold -> stop kicking so WDT resets starved system
    wm.on_schedule(8);
    wm.on_schedule(8);
    EXPECT_EQ(wdt.kicks, 7);

    // Idle task running (prio 0) resets starvation counter and resumes kicking
    wm.on_schedule(0);
    EXPECT_EQ(wdt.kicks, 8);
    wm.init(nullptr, 0);

    // AuditEngine SVC mapping & socket connect port preservation
    auto& audit = AuditEngine::instance();
    audit.clear_rules();
    auto last_entry = [&]() -> const AuditEntry& {
        return audit.ring_buffer_[(audit.write_count_ - 1u) % AuditEngine::kRingCapacity];
    };

    audit.record_svc(SYS_CAP_MINT, 0);
    EXPECT_EQ(last_entry().event, static_cast<uint8_t>(AuditEvent::SysCapMint));

    audit.record_svc(SYS_CAP_DERIVE, 0);
    EXPECT_EQ(last_entry().event, static_cast<uint8_t>(AuditEvent::SysCapDerive));

    audit.record_svc(SYS_DEV_CLOSE, 0);
    EXPECT_EQ(last_entry().event, static_cast<uint8_t>(AuditEvent::SysDev));

    audit.record_socket_connect(3, 0x7F000001u, 443u);
    EXPECT_EQ(last_entry().arg0, 443u);
    EXPECT_EQ(last_entry().arg1, 0x7F000001u);

    // OtaManager anti-rollback version check
    aurora::OtaManager ota;
    ota.set_min_version(5u);
    EXPECT_EQ(ota.get_min_version(), 5u);
    EXPECT_FALSE(ota.check_anti_rollback(4u));
    EXPECT_TRUE(ota.check_anti_rollback(5u));
    EXPECT_TRUE(ota.check_anti_rollback(6u));
}
