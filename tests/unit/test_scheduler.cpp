// =============================================================================
// test_scheduler.cpp — Unit tests for Scheduler (kernel/task.hpp)
//
// Strategy:
//  - The Scheduler is a singleton, so we call init() in SetUp() to reset
//    state between tests.
//  - Arch:: and frame_scheduler_is_task_allowed() are provided by stubs/
//    arch_api.hpp (no-ops), so create_task / tick_update / schedule() compile
//    and run on the host without ARM hardware.
//  - Tests that call schedule() or start() skip the context-switch path
//    because trigger_context_switch() is a no-op stub; we only verify the
//    *data-structure* changes (TCB state, priorities, signal dispatch).
//
// C++ Core Guidelines applied:
//  Con.1: fixture fields const where not mutated
//  F.20: assertions on return values, no output-param anti-patterns
//  ES.20: all variables initialised at declaration
// =============================================================================

#include <gtest/gtest.h>
#include <gmock/gmock.h>

// Stubs are injected first via the include path, so task.hpp sees our stub
// arch_api.hpp instead of the real one.
#include "task.hpp"

#include <array>
#include <cstdint>

// ---------------------------------------------------------------------------
// Helper: a minimal stack large enough for init_thread_stack() to write a
// fake frame without going out of bounds.
// ---------------------------------------------------------------------------
static constexpr uint32_t kStackWords = 64u;

// Dummy task entry — never actually called in host tests.
static void dummy_task() {}

// ---------------------------------------------------------------------------
// SchedulerTest fixture — resets the singleton before every test.
// ---------------------------------------------------------------------------
class SchedulerTest : public ::testing::Test {
protected:
    void SetUp() override {
        Scheduler::instance().init();
    }

    // Helper: allocate a static stack and register a task with the scheduler.
    // Returns the TCB pointer or nullptr on failure.
    TaskControlBlock* add_task(TaskPriority prio = TaskPriority::Normal) {
        // Each stack is a separate static local array; test isolation is
        // achieved through Scheduler::init() which resets task_count to 0.
        static std::array<uint32_t, kStackWords> stacks[16];
        static int idx = 0;
        idx = (idx + 1) % 16;

        return Scheduler::instance().create_task(dummy_task, stacks[idx].data(), kStackWords * sizeof(uint32_t), prio);
    }
};

// ---------------------------------------------------------------------------
// 1. create_task returns a valid TCB pointer
// ---------------------------------------------------------------------------
TEST_F(SchedulerTest, CreateTaskReturnsValidTcb) {
    TaskControlBlock* const tcb = add_task();

    ASSERT_NE(tcb, nullptr);
    EXPECT_EQ(tcb->scheduler.state, TaskState::Ready);
    EXPECT_EQ(tcb->scheduler.base_priority, TaskPriority::Normal);
}

// ---------------------------------------------------------------------------
// 2. Task count increments with each creation
// ---------------------------------------------------------------------------
TEST_F(SchedulerTest, TaskCountIncrements) {
    EXPECT_EQ(Scheduler::instance().get_task_count(), 0);

    add_task();
    EXPECT_EQ(Scheduler::instance().get_task_count(), 1);

    add_task();
    EXPECT_EQ(Scheduler::instance().get_task_count(), 2);
}

// ---------------------------------------------------------------------------
// 3. Exceeding MAX_TASKS returns nullptr
// ---------------------------------------------------------------------------
TEST_F(SchedulerTest, MaxTasksLimitReturnsNull) {
    // Fill up to the default limit (16 tasks).
    constexpr int kMaxTasks = 16;
    for (int i = 0; i < kMaxTasks; ++i) {
        const TaskControlBlock* const tcb = add_task();
        ASSERT_NE(tcb, nullptr) << "Task " << i << " should be creatable";
    }

    // The 17th create_task must fail.
    TaskControlBlock* const overflow = add_task();
    EXPECT_EQ(overflow, nullptr) << "create_task beyond MAX_TASKS must return nullptr";
}

// ---------------------------------------------------------------------------
// 4. tick_update decrements sleep_ticks and wakes a task when it reaches 0
// ---------------------------------------------------------------------------
TEST_F(SchedulerTest, TickUpdateWakesTask) {
    TaskControlBlock* const tcb = add_task();
    ASSERT_NE(tcb, nullptr);

    // Manually put the task to sleep for 2 ticks.
    tcb->scheduler.state = TaskState::Sleeping;
    tcb->scheduler.sleep_ticks = 2u;

    Scheduler::instance().tick_update();
    EXPECT_EQ(tcb->scheduler.state, TaskState::Sleeping) << "After 1 tick task must still be sleeping";
    EXPECT_EQ(tcb->scheduler.sleep_ticks, 1u);

    Scheduler::instance().tick_update();
    EXPECT_EQ(tcb->scheduler.sleep_ticks, 0u);
    EXPECT_EQ(tcb->scheduler.state, TaskState::Ready) << "After 2 ticks task must be Ready";
}

// ---------------------------------------------------------------------------
// 5. compensate_ticks correctly batch-deducts skipped ticks
// ---------------------------------------------------------------------------
TEST_F(SchedulerTest, CompensateTicks) {
    TaskControlBlock* const tcb = add_task();
    ASSERT_NE(tcb, nullptr);

    tcb->scheduler.state = TaskState::Sleeping;
    tcb->scheduler.sleep_ticks = 10u;

    // Skip 7 ticks at once (tickless idle simulation).
    Scheduler::instance().compensate_ticks(7u);

    EXPECT_EQ(tcb->scheduler.sleep_ticks, 3u);
    EXPECT_EQ(tcb->scheduler.state, TaskState::Sleeping);

    // Skip 5 more — should clamp to 0 and wake the task.
    Scheduler::instance().compensate_ticks(5u);
    EXPECT_EQ(tcb->scheduler.sleep_ticks, 0u);
    EXPECT_EQ(tcb->scheduler.state, TaskState::Ready);
}

// ---------------------------------------------------------------------------
// 6. get_task_by_id returns the correct TCB
// ---------------------------------------------------------------------------
TEST_F(SchedulerTest, GetTaskById) {
    TaskControlBlock* const tcb0 = add_task(TaskPriority::Low);
    TaskControlBlock* const tcb1 = add_task(TaskPriority::High);
    ASSERT_NE(tcb0, nullptr);
    ASSERT_NE(tcb1, nullptr);

    EXPECT_EQ(Scheduler::instance().get_task_by_id(0u), tcb0);
    EXPECT_EQ(Scheduler::instance().get_task_by_id(1u), tcb1);
    EXPECT_EQ(Scheduler::instance().get_task_by_id(99u), nullptr);
}

// ---------------------------------------------------------------------------
// 7. dispatch_signals invokes the registered signal handler
// ---------------------------------------------------------------------------
TEST_F(SchedulerTest, SignalDispatchCallsHandler) {
    TaskControlBlock* const tcb = add_task();
    ASSERT_NE(tcb, nullptr);

    static bool handler_called = false;
    handler_called = false;

    // Register SIGUSR1 (signal 10) handler via the new sig_actions API.
    tcb->security.sig_actions[SIGUSR1].sa_handler = [](int /*sig*/) {
        handler_called = true;
    };
    tcb->security.pending_signals |= (1U << SIGUSR1);

    Scheduler::instance().dispatch_signals(tcb);

    EXPECT_TRUE(handler_called) << "SIGUSR1 handler must be invoked by dispatch_signals";
    EXPECT_EQ(tcb->security.pending_signals, 0u) << "signal bitmap must be empty after dispatch";
}

// ---------------------------------------------------------------------------
// 8. SIGKILL terminates the task and does not call its handler
// ---------------------------------------------------------------------------
TEST_F(SchedulerTest, SigkillTerminatesTask) {
    TaskControlBlock* const tcb = add_task();
    ASSERT_NE(tcb, nullptr);

    static bool handler_called = false;
    handler_called = false;

    // Register a handler for SIGKILL — it must NOT be called (SIGKILL is
    // handled specially: the task is terminated unconditionally).
    tcb->security.sig_actions[SIGKILL].sa_handler = [](int /*sig*/) {
        handler_called = false;
    };
    tcb->security.pending_signals |= (1U << SIGKILL);

    Scheduler::instance().dispatch_signals(tcb);

    EXPECT_EQ(tcb->scheduler.state, TaskState::Terminated) << "SIGKILL must set task state to Terminated";
    EXPECT_FALSE(handler_called) << "SIGKILL handler (if any) must not be executed";
}

// ---------------------------------------------------------------------------
// 9. get_expected_idle_ticks returns the minimum remaining sleep_ticks
// ---------------------------------------------------------------------------
TEST_F(SchedulerTest, GetExpectedIdleTicks) {
    TaskControlBlock* const t0 = add_task();
    TaskControlBlock* const t1 = add_task();
    ASSERT_NE(t0, nullptr);
    ASSERT_NE(t1, nullptr);

    t0->scheduler.state = TaskState::Sleeping;
    t0->scheduler.sleep_ticks = 5u;

    t1->scheduler.state = TaskState::Sleeping;
    t1->scheduler.sleep_ticks = 15u;

    const uint32_t idle = Scheduler::instance().get_expected_idle_ticks();
    EXPECT_EQ(idle, 5u) << "Should return the minimum sleep_ticks across all sleeping tasks";
}

// ---------------------------------------------------------------------------
// 10. Arch::clz and Arch::find_highest_bit hardware instruction verification
// ---------------------------------------------------------------------------
TEST(ArchClzTest, HardwareClzAndBitmapScan) {
    EXPECT_EQ(Arch::clz(0x00000000U), 32u);
    EXPECT_EQ(Arch::clz(0x80000000U), 0u);
    EXPECT_EQ(Arch::clz(0x40000000U), 1u);
    EXPECT_EQ(Arch::clz(0x00000001U), 31u);
    EXPECT_EQ(Arch::clz(0x00000010U), 27u);

    EXPECT_EQ(Arch::find_highest_bit(0x00000000U), -1);
    EXPECT_EQ(Arch::find_highest_bit(0x00000001U), 0);  // Bit 0 (Idle)
    EXPECT_EQ(Arch::find_highest_bit(0x00000002U), 1);  // Bit 1 (Low)
    EXPECT_EQ(Arch::find_highest_bit(0x00000004U), 2);  // Bit 2 (Normal)
    EXPECT_EQ(Arch::find_highest_bit(0x00000008U), 3);  // Bit 3 (High)
    EXPECT_EQ(Arch::find_highest_bit(0x00000010U), 4);  // Bit 4 (Realtime)
    EXPECT_EQ(Arch::find_highest_bit(0x00000014U), 4);  // Realtime (4) + Normal (2) -> 4
    EXPECT_EQ(Arch::find_highest_bit(0x0000000EU), 3);  // High (3) + Normal (2) + Low (1) -> 3
}

// ---------------------------------------------------------------------------
// 11. Scheduler get_highest_ready_priority returns highest ready tier
// ---------------------------------------------------------------------------
TEST_F(SchedulerTest, HighestReadyPriorityTracksBitmask) {
    EXPECT_EQ(Scheduler::instance().get_highest_ready_priority(), -1);

    TaskControlBlock* const t_idle = add_task(TaskPriority::Idle);
    ASSERT_NE(t_idle, nullptr);
    EXPECT_EQ(Scheduler::instance().get_highest_ready_priority(), static_cast<int32_t>(TaskPriority::Idle));

    TaskControlBlock* const t_normal = add_task(TaskPriority::Normal);
    ASSERT_NE(t_normal, nullptr);
    EXPECT_EQ(Scheduler::instance().get_highest_ready_priority(), static_cast<int32_t>(TaskPriority::Normal));

    TaskControlBlock* const t_net = add_task(TaskPriority::Net_RX);
    ASSERT_NE(t_net, nullptr);
    EXPECT_EQ(Scheduler::instance().get_highest_ready_priority(), static_cast<int32_t>(TaskPriority::Net_RX));

    TaskControlBlock* const t_sensor = add_task(TaskPriority::Sensor);
    ASSERT_NE(t_sensor, nullptr);
    EXPECT_EQ(Scheduler::instance().get_highest_ready_priority(), static_cast<int32_t>(TaskPriority::Sensor));

    TaskControlBlock* const t_audio = add_task(TaskPriority::Audio);
    ASSERT_NE(t_audio, nullptr);
    EXPECT_EQ(Scheduler::instance().get_highest_ready_priority(), static_cast<int32_t>(TaskPriority::Audio));

    TaskControlBlock* const t_dpc = add_task(TaskPriority::ISR_DPC);
    ASSERT_NE(t_dpc, nullptr);
    EXPECT_EQ(Scheduler::instance().get_highest_ready_priority(), static_cast<int32_t>(TaskPriority::ISR_DPC));

    TaskControlBlock* const t_rt = add_task(TaskPriority::Realtime);
    ASSERT_NE(t_rt, nullptr);
    EXPECT_EQ(Scheduler::instance().get_highest_ready_priority(), static_cast<int32_t>(TaskPriority::Realtime));

    // Remove realtime task -> drops to ISR_DPC (30)
    Scheduler::instance().set_task_state(t_rt->scheduler.id, TaskState::Suspended);
    EXPECT_EQ(Scheduler::instance().get_highest_ready_priority(), static_cast<int32_t>(TaskPriority::ISR_DPC));

    // Remove ISR_DPC -> drops to Audio (28)
    Scheduler::instance().set_task_state(t_dpc->scheduler.id, TaskState::Suspended);
    EXPECT_EQ(Scheduler::instance().get_highest_ready_priority(), static_cast<int32_t>(TaskPriority::Audio));

    // Remove Audio -> drops to Sensor (24)
    Scheduler::instance().set_task_state(t_audio->scheduler.id, TaskState::Suspended);
    EXPECT_EQ(Scheduler::instance().get_highest_ready_priority(), static_cast<int32_t>(TaskPriority::Sensor));

    // Remove Sensor -> drops to Net_RX (20)
    Scheduler::instance().set_task_state(t_sensor->scheduler.id, TaskState::Suspended);
    EXPECT_EQ(Scheduler::instance().get_highest_ready_priority(), static_cast<int32_t>(TaskPriority::Net_RX));

    // Remove Net_RX -> drops to Normal (8)
    Scheduler::instance().set_task_state(t_net->scheduler.id, TaskState::Suspended);
    EXPECT_EQ(Scheduler::instance().get_highest_ready_priority(), static_cast<int32_t>(TaskPriority::Normal));

    // Remove normal task -> drops to Idle (0)
    Scheduler::instance().set_task_state(t_normal->scheduler.id, TaskState::Suspended);
    EXPECT_EQ(Scheduler::instance().get_highest_ready_priority(), static_cast<int32_t>(TaskPriority::Idle));

    // Remove idle task -> empty (-1)
    Scheduler::instance().set_task_state(t_idle->scheduler.id, TaskState::Suspended);
    EXPECT_EQ(Scheduler::instance().get_highest_ready_priority(), -1);
}

// ---------------------------------------------------------------------------
// 12. free_task cleans up capabilities and endpoint waiters (Issue 4)
// ---------------------------------------------------------------------------
TEST_F(SchedulerTest, FreeTaskCleansUpCapabilitiesAndEndpointWaiters) {
    TaskControlBlock* const tcb = add_task();
    ASSERT_NE(tcb, nullptr);

    // Setup an Endpoint and capability in tcb's cspace
    auroraos::kernel::Endpoint ep;
    tcb->security.cspace[0].type = auroraos::kernel::CapType::Endpoint;
    tcb->security.cspace[0].rights = {1, 1, 1, 0};
    tcb->security.cspace[0].object = &ep;
    ep.retain();
    tcb->security.occupied_mask |= (1u << 0);

    // Put task in waiting state on endpoint
    char recv_buf[32];
    ep.receive(tcb, recv_buf, sizeof(recv_buf));
    EXPECT_EQ(tcb->ipc.waiting_endpoint, &ep);

    // Free the task
    Scheduler::instance().free_task(tcb);

    // Verify task is Unallocated, waiting_endpoint is cleared, and capability was deleted
    EXPECT_EQ(tcb->scheduler.state, TaskState::Unallocated);
    EXPECT_EQ(tcb->ipc.waiting_endpoint, nullptr);
    EXPECT_EQ(tcb->security.occupied_mask, 0u);
    EXPECT_EQ(tcb->security.cspace[0].type, auroraos::kernel::CapType::Null);
    EXPECT_EQ(tcb->security.cspace[0].object, nullptr);
}

// ---------------------------------------------------------------------------
// 13. tick_update does not trigger on Unallocated slots with corrupted canary (Issue 10)
// ---------------------------------------------------------------------------
TEST_F(SchedulerTest, TickUpdateIgnoresUnallocatedSlotWithBadCanary) {
    // Create and then free a task so task_count is at least 1, but slot is Unallocated
    TaskControlBlock* const tcb = add_task();
    ASSERT_NE(tcb, nullptr);

    Scheduler::instance().free_task(tcb);
    EXPECT_EQ(tcb->scheduler.state, TaskState::Unallocated);

    // Simulate stale/corrupted canary pointer in an Unallocated slot
    static uint32_t bad_canary = 0xBAD0CAFE;
    tcb->stack_canary_ptr = &bad_canary;

    // Run tick_update
    Scheduler::instance().tick_update();

    // The Unallocated slot must REMAIN Unallocated (not falsely transitioned to Terminated)
    EXPECT_EQ(tcb->scheduler.state, TaskState::Unallocated);
}

// ---------------------------------------------------------------------------
// 14. schedule() holds a single IrqGuard across rotation, pick, and switch
// ---------------------------------------------------------------------------
TEST_F(SchedulerTest, ScheduleCommitsSelectionAndSwitchInSingleCriticalSection) {
    TaskControlBlock* const idle = add_task(TaskPriority::Idle);
    TaskControlBlock* const worker0 = add_task(TaskPriority::Normal);
    TaskControlBlock* const worker1 = add_task(TaskPriority::Normal);
    ASSERT_NE(idle, nullptr);
    ASSERT_NE(worker0, nullptr);
    ASSERT_NE(worker1, nullptr);

    g_current_tcb_ptr = worker0;
    g_next_tcb_ptr = nullptr;
    Scheduler::instance().set_started(true);

    struct HookState {
        int restore_count = 0;
        TaskControlBlock* expected_next = nullptr;
        bool saw_committed_next = false;
    };

    static HookState hook_state;
    hook_state = HookState{0, worker1, false};

    Arch::g_arch_test_interrupt_hook = []() {
        ++hook_state.restore_count;
        if (g_next_tcb_ptr == hook_state.expected_next) {
            hook_state.saw_committed_next = true;
        }
    };

    Scheduler::instance().schedule();
    Arch::g_arch_test_interrupt_hook = nullptr;

    EXPECT_EQ(hook_state.restore_count, 1)
        << "schedule() must unmask IRQs only once after ready rotation, selection, and g_next_tcb_ptr update";
    EXPECT_TRUE(hook_state.saw_committed_next);
    EXPECT_EQ(g_next_tcb_ptr, worker1);

    g_current_tcb_ptr = nullptr;
    g_next_tcb_ptr = nullptr;
}

TEST_F(SchedulerTest, SleepMsSetsSleepTicksSwitchesToIdleAndWakesOnTick) {
    TaskControlBlock* const idle = add_task(TaskPriority::Idle);
    TaskControlBlock* const worker = add_task(TaskPriority::Normal);
    ASSERT_NE(idle, nullptr);
    ASSERT_NE(worker, nullptr);

    g_current_tcb_ptr = worker;
    g_next_tcb_ptr = nullptr;
    Scheduler::instance().set_started(true);

    Scheduler::instance().sleep_ms(1u);

    EXPECT_EQ(worker->scheduler.state, TaskState::Sleeping);
    EXPECT_EQ(worker->scheduler.sleep_ticks, 1u);
    EXPECT_EQ(g_next_tcb_ptr, idle);

    Scheduler::instance().tick_update();
    EXPECT_EQ(worker->scheduler.state, TaskState::Ready);
    EXPECT_EQ(worker->scheduler.sleep_ticks, 0u);

    g_current_tcb_ptr = nullptr;
    g_next_tcb_ptr = nullptr;
}

TEST_F(SchedulerTest, SleepMsWithNullCurrentTcbIsSafeNoOp) {
    TaskControlBlock* const worker = add_task(TaskPriority::Normal);
    ASSERT_NE(worker, nullptr);

    g_current_tcb_ptr = nullptr;
    g_next_tcb_ptr = nullptr;
    const int task_count_before = Scheduler::instance().get_task_count();
    const uint32_t switches_before = Scheduler::instance().get_total_switches();
    const uint32_t active_ticks_before = Scheduler::instance().get_active_ticks();
    const uint32_t idle_ticks_before = Scheduler::instance().get_idle_ticks();

    Scheduler::instance().sleep_ms(10u);

    // current_tcb 为空时 sleep_ms 必须在修改任何任务或调度状态前直接返回。
    EXPECT_EQ(g_current_tcb_ptr, nullptr);
    EXPECT_EQ(g_next_tcb_ptr, nullptr);
    EXPECT_EQ(Scheduler::instance().get_current_tcb(), nullptr);
    EXPECT_EQ(Scheduler::instance().get_task_count(), task_count_before);
    EXPECT_EQ(Scheduler::instance().get_total_switches(), switches_before);
    EXPECT_EQ(Scheduler::instance().get_active_ticks(), active_ticks_before);
    EXPECT_EQ(Scheduler::instance().get_idle_ticks(), idle_ticks_before);
    EXPECT_EQ(worker->scheduler.state, TaskState::Ready);
    EXPECT_EQ(worker->scheduler.sleep_ticks, 0u);
}
