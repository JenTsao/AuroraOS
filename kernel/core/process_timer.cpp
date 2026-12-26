#include "process_timer.hpp"
#include "../interrupt/timer.hpp"

namespace auroraos::kernel {

static inline bool tick_reached(uint32_t now, uint32_t target) noexcept {
    return static_cast<int32_t>(now - target) >= 0;
}

static inline uint32_t ms_to_ticks(uint32_t ms, bool is_relative = true) {
    if (ms == 0)
        return 0;
    // 64 位中间运算：避免 1000Hz 下 71.6 分钟即提前溢出饱和；
    // 相对延时夹取到 INT32_MAX (约 24.8 天 @1kHz)，保证 32 位模差比较永不回绕误触发。
    uint64_t ticks64 = (static_cast<uint64_t>(ms) * Scheduler::TICK_RATE_HZ + 999ULL) / 1000ULL;
    const uint64_t max_ticks = is_relative ? 0x7FFFFFFFULL : 0xFFFFFFFFULL;
    if (ticks64 > max_ticks) {
        ticks64 = max_ticks;
    }
    return (ticks64 == 0) ? 1u : static_cast<uint32_t>(ticks64);
}

static inline uint32_t ticks_to_ms(uint32_t ticks) {
    uint64_t ms64 = (static_cast<uint64_t>(ticks) * 1000ULL) / Scheduler::TICK_RATE_HZ;
    return (ms64 > UINT32_MAX) ? UINT32_MAX : static_cast<uint32_t>(ms64);
}

static ProcessTimerManager s_mgr_instance;

ProcessTimerManager& ProcessTimerManager::instance() {
    return s_mgr_instance;
}

// 撤销全系统中所有指向该定时器的权能（含属主已先删除自身槽位但仍存在跨任务授予副本的情况）。
// 必须在清除 owner_task_id / allocated 之前调用，否则槽位复用后
// 旧权能持有者将能操作新属主的定时器（权能混淆）。
static void revoke_timer_caps(ProcessTimer* timer) {
    if (!timer) {
        return;
    }
    const int total_tasks = Scheduler::instance().get_task_count();
    for (int i = 0; i < total_tasks; ++i) {
        TaskControlBlock* t = Scheduler::instance().get_task(i);
        if (!t) {
            continue;
        }
        for (uint32_t s = 0; s < static_cast<uint32_t>(MAX_CSPACE_SLOTS); ++s) {
            Capability* c = CSpace::cap_lookup(t, s);
            if (c && c->type == CapType::Timer && c->object == timer) {
                CSpace::cap_delete(t, s);
            }
        }
    }
}

void ProcessTimerManager::init() {
    IrqGuard guard;
    for (size_t i = 0; i < MAX_TIMERS; i++) {
        timers_[i].allocated = false;
        timers_[i].active = false;
        timers_[i].owner_task_id = 0;
        timers_[i].timer_id = static_cast<uint32_t>(i);
        timers_[i].flags = 0;
        timers_[i].expire_tick = 0;
        timers_[i].period_ticks = 0;
        timers_[i].notify_param = 0;
    }
}

int ProcessTimerManager::create_timer(TaskControlBlock* owner, const ProcessTimerDesc* desc) {
    if (!owner || !desc) {
        return -1;
    }

    IrqGuard guard;
    for (size_t i = 0; i < MAX_TIMERS; i++) {
        if (!timers_[i].allocated) {
            timers_[i].reset_ref_count(1u);
            timers_[i].allocated = true;
            timers_[i].owner_task_id = owner->scheduler.id;
            timers_[i].timer_id = static_cast<uint32_t>(i);
            timers_[i].flags = desc->flags;
            timers_[i].notify_param = desc->notify_param;
            timers_[i].period_ticks = ms_to_ticks(desc->interval_ms);

            uint32_t cur_tick = TimerManager::instance().get_current_tick();
            if (desc->flags & TimerFlags::Absolute) {
                timers_[i].expire_tick = ms_to_ticks(desc->initial_delay_ms, false);
            } else {
                timers_[i].expire_tick = cur_tick + ms_to_ticks(desc->initial_delay_ms, true);
            }

            // 若初始延时 > 0 或指定了绝对时间，则自动激活
            if (desc->initial_delay_ms > 0 || (desc->flags & TimerFlags::Absolute)) {
                timers_[i].active = true;
            } else {
                timers_[i].active = false;
            }

            return static_cast<int>(i);
        }
    }
    return -2; // 槽位耗尽 (ENOSPC)
}

int ProcessTimerManager::start_timer(TaskControlBlock* owner, uint32_t timer_id, const ProcessTimerDesc* desc) {
    if (!owner || timer_id >= MAX_TIMERS) {
        return -1;
    }

    IrqGuard guard;
    if (!timers_[timer_id].allocated || timers_[timer_id].owner_task_id != owner->scheduler.id) {
        return -1; // 无权限或未分配
    }

    if (desc) {
        timers_[timer_id].flags = desc->flags;
        timers_[timer_id].notify_param = desc->notify_param;
        timers_[timer_id].period_ticks = ms_to_ticks(desc->interval_ms);

        uint32_t cur_tick = TimerManager::instance().get_current_tick();
        if (desc->flags & TimerFlags::Absolute) {
            timers_[timer_id].expire_tick = ms_to_ticks(desc->initial_delay_ms, false);
        } else {
            timers_[timer_id].expire_tick = cur_tick + ms_to_ticks(desc->initial_delay_ms, true);
        }
    }

    timers_[timer_id].active = true;
    return 0;
}

int ProcessTimerManager::stop_timer(TaskControlBlock* owner, uint32_t timer_id) {
    if (!owner || timer_id >= MAX_TIMERS) {
        return -1;
    }

    IrqGuard guard;
    if (!timers_[timer_id].allocated || timers_[timer_id].owner_task_id != owner->scheduler.id) {
        return -1;
    }

    timers_[timer_id].active = false;
    return 0;
}

int ProcessTimerManager::delete_timer(TaskControlBlock* owner, uint32_t timer_id) {
    if (!owner || timer_id >= MAX_TIMERS) {
        return -1;
    }

    IrqGuard guard;
    if (!timers_[timer_id].allocated || timers_[timer_id].owner_task_id != owner->scheduler.id) {
        return -1;
    }

    // 先撤销全部指向该定时器的权能，再释放槽位，防止陈旧权能复用
    revoke_timer_caps(&timers_[timer_id]);

    timers_[timer_id].allocated = false;
    timers_[timer_id].active = false;
    timers_[timer_id].owner_task_id = 0;
    timers_[timer_id].flags = 0;
    timers_[timer_id].expire_tick = 0;
    timers_[timer_id].period_ticks = 0;
    timers_[timer_id].notify_param = 0;
    return 0;
}

int ProcessTimerManager::get_time(TaskControlBlock* owner, uint32_t timer_id, uint32_t* out_remaining_ms) {
    if (!owner || timer_id >= MAX_TIMERS || !out_remaining_ms) {
        return -1;
    }

    IrqGuard guard;
    if (!timers_[timer_id].allocated || timers_[timer_id].owner_task_id != owner->scheduler.id) {
        return -1;
    }

    if (!timers_[timer_id].active) {
        *out_remaining_ms = 0;
        return 0;
    }

    uint32_t cur_tick = TimerManager::instance().get_current_tick();
    uint32_t rem_ticks =
        tick_reached(cur_tick, timers_[timer_id].expire_tick) ? 0u : (timers_[timer_id].expire_tick - cur_tick);
    *out_remaining_ms = ticks_to_ms(rem_ticks);
    return 0;
}

int ProcessTimerManager::create_timer_cap(TaskControlBlock* owner, const ProcessTimerDesc* desc, int dst_slot) {
    if (!owner || !desc) {
        return -1;
    }

    // 定时器创建与 CSpace 槽位铸造置于同一 IrqGuard 临界区，防止创建后、
    // 槽位插入失败前被 SysTick 抢占触发幽灵信号/事件。
    IrqGuard guard;

    int slot = dst_slot;
    if (slot < 0) {
        slot = CSpace::cap_alloc_slot(owner);
        if (slot < 0) {
            return -2; // CSpace full
        }
    } else if (!CSpace::is_valid_slot(static_cast<uint32_t>(slot))) {
        return -3;
    }

    int timer_id = create_timer(owner, desc);
    if (timer_id < 0) {
        return timer_id;
    }

    Capability cap;
    cap.type = CapType::Timer;
    cap.rights = {true, true, true, 0}; // Read, Write, Grant
    cap.badge = static_cast<uint32_t>(timer_id);
    cap.object = &timers_[timer_id];

    if (!CSpace::cap_insert(owner, static_cast<uint32_t>(slot), cap)) {
        delete_timer(owner, static_cast<uint32_t>(timer_id));
        return -3;
    }

    return slot;
}

ProcessTimer* ProcessTimerManager::get_timer_by_cap(TaskControlBlock* owner, uint32_t cap_slot, uint32_t required_rights) {
    if (!owner) {
        return nullptr;
    }

    Capability* cap = CSpace::cap_lookup(owner, cap_slot);
    if (!cap || cap->type != CapType::Timer || !cap->object) {
        return nullptr;
    }

    if ((required_rights & CAP_RIGHT_READ) && !cap->rights.read) {
        return nullptr;
    }
    if ((required_rights & CAP_RIGHT_WRITE) && !cap->rights.write) {
        return nullptr;
    }

    ProcessTimer* timer = static_cast<ProcessTimer*>(cap->object);
    // 纵深防御：即使权能因某种路径未被撤销（如任务回收顺序异常），
    // 也不允许通过陈旧权能访问已释放或已改属主的定时器。
    if (!timer->allocated || timer->owner_task_id != owner->scheduler.id) {
        return nullptr;
    }
    return timer;
}

void ProcessTimerManager::delete_timer_by_ptr(ProcessTimer* timer) {
    if (!timer) {
        return;
    }

    IrqGuard guard;
    // 撤销全系统中所有指向该定时器的权能（包含 Task 0 持有的定时器）
    revoke_timer_caps(timer);
    timer->allocated = false;
    timer->active = false;
    timer->owner_task_id = 0;
    timer->flags = 0;
    timer->expire_tick = 0;
    timer->period_ticks = 0;
    timer->notify_param = 0;
}

void ProcessTimerManager::cleanup_task_timers(uint32_t task_id) {
    IrqGuard guard;
    // 任务终止回收：先撤销权能再释放定时器槽位
    for (size_t i = 0; i < MAX_TIMERS; i++) {
        if (timers_[i].allocated && timers_[i].owner_task_id == task_id) {
            revoke_timer_caps(&timers_[i]);
            timers_[i].allocated = false;
            timers_[i].active = false;
            timers_[i].owner_task_id = 0;
            timers_[i].flags = 0;
            timers_[i].expire_tick = 0;
            timers_[i].period_ticks = 0;
            timers_[i].notify_param = 0;
        }
    }
}

void ProcessTimerManager::on_tick() {
    IrqGuard guard;
    uint32_t cur_tick = TimerManager::instance().get_current_tick();

    for (size_t i = 0; i < MAX_TIMERS; i++) {
        if (!timers_[i].allocated || !timers_[i].active) {
            continue;
        }

        if (tick_reached(cur_tick, timers_[i].expire_tick)) {
            uint32_t owner_id = timers_[i].owner_task_id;
            uint32_t flags = timers_[i].flags;
            uint32_t param = timers_[i].notify_param;

            // 1. 发送通知
            if (flags & TimerFlags::NotifySignal) {
                uint32_t signo = (param != 0) ? param : 14; // SIGALRM 默认为 14
                Scheduler::instance().send_signal(owner_id, signo);
            } else if (flags & TimerFlags::NotifyIpc) {
                TaskControlBlock* target = Scheduler::instance().get_task_by_id(owner_id);
                if (target && target->scheduler.state != TaskState::Terminated &&
                    target->scheduler.state != TaskState::Unallocated) {
                    target->ipc.notify_pending = true;
                    target->ipc.notify_value |= (1U << (param & 31));
                    // 仅唤醒等待通知（Blocked_On_Notify 无端点）或未挂在任何 WaitQueue 的 Suspended 任务，
                    // 绝不劫持处于 sleep_ms() 或阻塞于 Mutex/Semaphore 等待队列的任务。
                    const bool waiting_notify = (target->scheduler.state == TaskState::Blocked_On_Notify &&
                                                 target->ipc.waiting_endpoint == nullptr);
                    const bool plain_suspended =
                        (target->scheduler.state == TaskState::Suspended && target->scheduler.waiting_queue == nullptr);
                    if (waiting_notify || plain_suspended) {
                        target->scheduler.sleep_ticks = 0;
                        Scheduler::instance().set_task_state(target->scheduler.id, TaskState::Ready);
                    }
                }
            } else if (flags & TimerFlags::NotifyEvent) {
                TaskControlBlock* target = Scheduler::instance().get_task_by_id(owner_id);
                if (target && target->scheduler.state != TaskState::Terminated &&
                    target->scheduler.state != TaskState::Unallocated) {
                    target->ipc.notify_pending = true;
                    target->ipc.notify_value |= (param ? param : (1U << i));
                    const bool waiting_notify = (target->scheduler.state == TaskState::Blocked_On_Notify &&
                                                 target->ipc.waiting_endpoint == nullptr);
                    const bool plain_suspended =
                        (target->scheduler.state == TaskState::Suspended && target->scheduler.waiting_queue == nullptr);
                    if (waiting_notify || plain_suspended) {
                        target->scheduler.sleep_ticks = 0;
                        Scheduler::instance().set_task_state(target->scheduler.id, TaskState::Ready);
                    }
                }
            } else {
                // 默认行为：发送 SIGALRM
                Scheduler::instance().send_signal(owner_id, 14);
            }

            // 2. 周期重装或单次停止（使用模差比较兼容 32 位 tick 回绕）
            if ((flags & TimerFlags::Periodic) && timers_[i].period_ticks > 0) {
                timers_[i].expire_tick += timers_[i].period_ticks;
                // 防止由于系统长时间延迟导致过期时间严重滞后
                if (tick_reached(cur_tick, timers_[i].expire_tick)) {
                    timers_[i].expire_tick = cur_tick + timers_[i].period_ticks;
                }
            } else {
                timers_[i].active = false;
            }
        }
    }
}

uint32_t ProcessTimerManager::get_next_expire_ticks() const {
    IrqGuard guard;
    uint32_t min_ticks = 0xFFFFFFFF;
    uint32_t cur_tick = TimerManager::instance().get_current_tick();

    for (size_t i = 0; i < MAX_TIMERS; i++) {
        if (timers_[i].allocated && timers_[i].active) {
            uint32_t remaining =
                tick_reached(cur_tick, timers_[i].expire_tick) ? 0u : (timers_[i].expire_tick - cur_tick);
            if (remaining < min_ticks) {
                min_ticks = remaining;
            }
        }
    }
    return min_ticks;
}

void ProcessTimerManager::fast_forward_ticks(uint32_t skipped_ticks) {
    (void)skipped_ticks;
    on_tick();
}

void process_timer_on_tick() {
    ProcessTimerManager::instance().on_tick();
}

void process_timer_fast_forward(uint32_t ticks) {
    ProcessTimerManager::instance().fast_forward_ticks(ticks);
}

uint32_t process_timer_get_next_expire_ticks() {
    return ProcessTimerManager::instance().get_next_expire_ticks();
}

extern "C" void kernel_cleanup_task_timers(uint32_t task_id) {
    ProcessTimerManager::instance().cleanup_task_timers(task_id);
}

} // namespace auroraos::kernel
