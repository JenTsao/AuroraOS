#ifndef MUTEX_HPP
#define MUTEX_HPP

#include "../task/task.hpp"
#include "../task/wait_queue.hpp"
#include "syscall.hpp"
#include "../interrupt/timer.hpp"

class Mutex {
private:
    volatile bool locked_ = false;
    TaskControlBlock* owner_ = nullptr;
    uint32_t recursive_count_ = 0;
    Mutex* next_held_ = nullptr;
    auroraos::kernel::WaitQueue wait_queue_;
    TaskPriority ceiling_prio_ = TaskPriority::Idle;

    uint8_t get_highest_waiter() const {
        uint8_t max_prio = 0;
        for (const TaskControlBlock* t = wait_queue_.head(); t != nullptr; t = t->ipc.blocked_next) {
            // 仅统计仍真实阻塞在本锁上的任务：被信号唤醒/终止/超时离开的
            // 任务不得计入 PIP 恢复值，防止原拥有者带着不属于自己的高优先级继续运行。
            if (t->scheduler.waiting_on_mutex == this &&
                (t->scheduler.state == TaskState::Suspended || t->scheduler.state == TaskState::Sleeping)) {
                uint8_t prio = static_cast<uint8_t>(t->scheduler.current_priority);
                if (prio > max_prio) {
                    max_prio = prio;
                }
                if (wait_queue_.policy() == auroraos::kernel::WaitPolicy::Priority) {
                    // 优先级等待队列按 current_priority 降序排列，队首有效等待者即为最高优先级 (O(1))
                    break;
                }
            }
        }
        return max_prio;
    }

    // 跨任务死锁循环等待检测 (Wait-For Graph Cycle Detection)
    static bool check_deadlock(TaskControlBlock* current, Mutex* target_mutex) {
        if (!current || !target_mutex)
            return false;
        TaskControlBlock* check = target_mutex->owner_;
        int steps = 0;
        while (check && steps < Scheduler::get_max_tasks()) {
            if (check == current) {
                return true; // 发现循环等待闭环：死锁！
            }
            if (check->scheduler.waiting_on_mutex) {
                check = check->scheduler.waiting_on_mutex->owner_;
            } else {
                break;
            }
            steps++;
        }
        return false;
    }

    static void propagate_priority(TaskControlBlock* start_task) {
        TaskControlBlock* task = start_task;
        int steps = 0;
        while (task && steps < Scheduler::get_max_tasks()) {
            TaskControlBlock* next = nullptr;
            if (task->scheduler.waiting_on_mutex != nullptr) {
                next = task->scheduler.waiting_on_mutex->owner_;
            } else if (task->ipc.state == auroraos::kernel::IpcState::ReplyBlocked) {
                // 跨机制传递性 PIP（Mutex → IPC）：若锁持有者正阻塞在 IPC 服务端应答上，
                // 继续将优先级传递至 IPC 接收方，消除跨子系统优先级反转。
                next = Scheduler::instance().get_task_by_id(task->ipc.receiver_id);
            }
            if (!next || next == start_task || next == task)
                break;

            if (static_cast<uint8_t>(task->scheduler.current_priority) >
                static_cast<uint8_t>(next->scheduler.current_priority)) {
                Scheduler::instance().set_task_priority(next->scheduler.id, task->scheduler.current_priority);
                task = next;
            } else {
                break;
            }
            steps++;
        }
    }

    static void recalculate_priority_chain(TaskControlBlock* start_task) {
        TaskControlBlock* task = start_task;
        int steps = 0;
        while (task && steps < Scheduler::get_max_tasks()) {
            uint8_t max_prio = static_cast<uint8_t>(task->scheduler.base_priority);
            Mutex* m = static_cast<Mutex*>(task->scheduler.held_mutexes);
            while (m) {
                // 1. 立即优先级天花板协议 (IPCP)
                if (static_cast<uint8_t>(m->ceiling_prio_) > max_prio) {
                    max_prio = static_cast<uint8_t>(m->ceiling_prio_);
                }
                // 2. 优先级继承协议 (PIP)
                uint8_t highest_waiter = m->get_highest_waiter();
                if (highest_waiter > max_prio) {
                    max_prio = highest_waiter;
                }
                m = m->next_held_;
            }

            // 3. IPC PIP 双通道合流：保留仍在等待本任务 reply 的发送方优先级贡献，
            // 避免服务端在处理高优 IPC 请求期间加解锁互斥锁把自身优先级打回 base。
            const int total_tasks = Scheduler::instance().get_task_count();
            for (int i = 0; i < total_tasks; ++i) {
                const TaskControlBlock* sender = Scheduler::instance().get_task(i);
                if (sender && sender->ipc.state == auroraos::kernel::IpcState::ReplyBlocked &&
                    sender->ipc.receiver_id == task->scheduler.id) {
                    const uint8_t sender_prio = static_cast<uint8_t>(sender->scheduler.current_priority);
                    if (sender_prio > max_prio) {
                        max_prio = sender_prio;
                    }
                }
            }

            if (max_prio != static_cast<uint8_t>(task->scheduler.current_priority)) {
                Scheduler::instance().set_task_priority(task->scheduler.id, static_cast<TaskPriority>(max_prio));
                if (task->scheduler.waiting_on_mutex && task->scheduler.waiting_on_mutex->owner_) {
                    task = task->scheduler.waiting_on_mutex->owner_;
                } else if (task->ipc.state == auroraos::kernel::IpcState::ReplyBlocked) {
                    task = Scheduler::instance().get_task_by_id(task->ipc.receiver_id);
                } else {
                    break;
                }
            } else {
                break;
            }
            steps++;
        }
    }

    // 从统一等待队列弹出并唤醒队首等待者（Priority 策略下为最高优先级且同级 FIFO；Fifo 策略下为纯先来后到）
    void wake_highest_waiter() {
        while (!wait_queue_.empty()) {
            TaskControlBlock* t = wait_queue_.dequeue();
            if (t && (t->scheduler.state == TaskState::Suspended || t->scheduler.state == TaskState::Sleeping)) {
                t->scheduler.sleep_ticks = 0;
                Scheduler::instance().set_task_state(t->scheduler.id, TaskState::Ready);
                break;
            }
        }
    }

public:
    constexpr Mutex(TaskPriority ceiling = TaskPriority::Idle,
                    auroraos::kernel::WaitPolicy policy = auroraos::kernel::WaitPolicy::Priority)
        : wait_queue_(policy), ceiling_prio_(ceiling) {}

    constexpr explicit Mutex(auroraos::kernel::WaitPolicy policy)
        : wait_queue_(policy), ceiling_prio_(TaskPriority::Idle) {}

    void set_wait_policy(auroraos::kernel::WaitPolicy policy) {
        IrqGuard guard;
        wait_queue_.set_policy(policy);
    }

    auroraos::kernel::WaitPolicy get_wait_policy() const {
        return wait_queue_.policy();
    }

    auroraos::kernel::WaitQueue& wait_queue() noexcept {
        return wait_queue_;
    }

    const auroraos::kernel::WaitQueue& wait_queue() const noexcept {
        return wait_queue_;
    }

    // 计算任务因其持有的互斥锁而应获得的优先级贡献：
    // max(各持锁的优先级天花板, 各持锁的最高真实等待者优先级)。
    // 供 IPC PIP（recalculate_receiver_priority）与锁 PIP 共用，
    // 防止两条 PIP 路径互相覆盖对方设置的提升值（IPC 应答恢复时
    // 曾把持有天花板锁的接收方优先级打回 base）。
    static uint8_t held_priority_contribution(TaskControlBlock* task) {
        if (!task)
            return 0;
        uint8_t max_prio = 0;
        Mutex* m = static_cast<Mutex*>(task->scheduler.held_mutexes);
        while (m) {
            if (static_cast<uint8_t>(m->ceiling_prio_) > max_prio)
                max_prio = static_cast<uint8_t>(m->ceiling_prio_);
            uint8_t hw = m->get_highest_waiter();
            if (hw > max_prio)
                max_prio = hw;
            m = m->next_held_;
        }
        return max_prio;
    }

    // 终止清理：把任务从本锁的等待队列中移除（不唤醒——任务状态由调用方负责），并同步恢复持锁者 PIP 优先级。
    void abandon_waiter(TaskControlBlock* task) {
        if (!task)
            return;
        IrqGuard guard;
        wait_queue_.remove(task);
        if (task->scheduler.waiting_on_mutex == this) {
            task->scheduler.waiting_on_mutex = nullptr;
        }
        if (owner_) {
            recalculate_priority_chain(owner_);
        }
    }

    void set_ceiling(TaskPriority ceiling) {
        IrqGuard guard;
        ceiling_prio_ = ceiling;
        if (locked_ && owner_) {
            recalculate_priority_chain(owner_);
        }
    }

    TaskPriority get_ceiling() const {
        return ceiling_prio_;
    }

    Mutex* get_next_held() const {
        return next_held_;
    }

    bool lock(uint32_t timeout_ticks = 0xFFFFFFFF) {
        TaskControlBlock* current = Scheduler::instance().get_current_tcb();
        uint32_t start_tick = TimerManager::instance().get_current_tick();

        {
            IrqGuard guard;
            if (!locked_) {
                locked_ = true;
                owner_ = current;
                recursive_count_ = 1;
                if (owner_) {
                    this->next_held_ = static_cast<Mutex*>(owner_->scheduler.held_mutexes);
                    owner_->scheduler.held_mutexes = this;
                    // 同时应用 IPCP 天花板与队列中已有等待者的 PIP 继承（涵盖 FIFO 策略与 barging）
                    recalculate_priority_chain(owner_);
                }
                return true;
            } else if (owner_ && owner_ == current) {
                recursive_count_++;
                return true;
            }

            if (!current || timeout_ticks == 0 || Arch::in_interrupt()) {
                // 调度器未启动、非阻塞尝试 (timeout_ticks == 0) 或异步中断上下文中严禁阻塞，
                // 避免无谓入队、提权 owner 或在 ISR 内触发非法调度。
                return false;
            }

            // 跨任务死锁闭环检测 (Deadlock Detection)
            if (check_deadlock(current, this)) {
                current->errno_val = 35; // EDEADLK
                return false;            // 检测到死锁，安全中止加锁并返回
            }

            uint8_t wait_prio = static_cast<uint8_t>(current->scheduler.current_priority);

            current->scheduler.waiting_on_mutex = this;
            wait_queue_.enqueue(current);
            // 优先级继承传播
            if (owner_ && wait_prio > static_cast<uint8_t>(owner_->scheduler.current_priority)) {
                propagate_priority(current);
            }
        }

        while (true) {
            {
                IrqGuard guard;
                if (!locked_) {
                    wait_queue_.remove(current);
                    current->scheduler.waiting_on_mutex = nullptr;
                    locked_ = true;
                    owner_ = current;
                    recursive_count_ = 1;
                    this->next_held_ = static_cast<Mutex*>(owner_->scheduler.held_mutexes);
                    owner_->scheduler.held_mutexes = this;
                    // 同时应用 IPCP 天花板与剩余等待者的 PIP 继承（涵盖 FIFO 策略）
                    recalculate_priority_chain(owner_);
                    return true;
                } else if (owner_ && owner_ == current) {
                    wait_queue_.remove(current);
                    current->scheduler.waiting_on_mutex = nullptr;
                    recursive_count_++;
                    return true;
                }

                // 若任务已被 SIGKILL 或终止唤醒，立即安全退出等待循环，防止死循环自锁
                if (current->scheduler.state == TaskState::Terminated ||
                    (current->security.pending_signals & (1U << SIGKILL)) != 0u) {
                    wait_queue_.remove(current);
                    current->scheduler.waiting_on_mutex = nullptr;
                    if (owner_)
                        recalculate_priority_chain(owner_);
                    return false;
                }

                uint32_t elapsed = TimerManager::instance().get_current_tick() - start_tick;
                if (timeout_ticks != 0xFFFFFFFF && elapsed >= timeout_ticks) {
                    wait_queue_.remove(current);
                    current->scheduler.waiting_on_mutex = nullptr;
                    if (owner_)
                        recalculate_priority_chain(owner_);
                    return false;
                }

                current->scheduler.waiting_on_mutex = this;
                if (current->scheduler.waiting_queue != &wait_queue_) {
                    wait_queue_.enqueue(current);
                }
                // PIP 补偿：首段 enqueue+propagate 与置睡眠态之间存在中断窗口，
                // 窗口内 recalculate_priority_chain 可能已把 owner 打回基础优先级
                // （彼时等待者仍是 Ready 态，被 get_highest_waiter 过滤掉）。
                // 因此无论是否刚入队，都重查优先级差并补传播，杜绝提权丢失。
                if (owner_ && static_cast<uint8_t>(current->scheduler.current_priority) >
                                  static_cast<uint8_t>(owner_->scheduler.current_priority)) {
                    propagate_priority(current);
                }
                if (timeout_ticks != 0xFFFFFFFF) {
                    current->scheduler.sleep_ticks = timeout_ticks - elapsed;
                    Scheduler::instance().set_task_state(current->scheduler.id, TaskState::Sleeping);
                } else {
                    Scheduler::instance().set_task_state(current->scheduler.id, TaskState::Suspended);
                }
                // 与 sleep_ms 一致：在临界区内提交状态迁移并悬挂 PendSV，避免解锁间隙
                // 被抢占/唤醒后回到本行对已 Ready 的自己执行多余轮转。
                Scheduler::instance().schedule();
            }
        }
    }

    void unlock() {
        TaskControlBlock* current = Scheduler::instance().get_current_tcb();
        bool trigger_schedule = false;

        {
            IrqGuard guard;
            if (locked_ && owner_ == current) {
                recursive_count_--;
                if (recursive_count_ == 0) {
                    // 从持有的锁链表中移除自身
                    if (owner_) {
                        Mutex** curr_ptr = reinterpret_cast<Mutex**>(&owner_->scheduler.held_mutexes);
                        while (*curr_ptr) {
                            if (*curr_ptr == this) {
                                *curr_ptr = this->next_held_;
                                break;
                            }
                            curr_ptr = &(*curr_ptr)->next_held_;
                        }
                    }
                    this->next_held_ = nullptr;

                    TaskControlBlock* old_owner = owner_;
                    owner_ = nullptr;
                    locked_ = false;

                    // 重新计算原拥有者的优先级并恢复
                    if (old_owner) {
                        recalculate_priority_chain(old_owner);
                    }

                    // 唤醒最高优先级的等待者
                    wake_highest_waiter();

                    trigger_schedule = true;
                }
            }
        }

        if (trigger_schedule) {
            Scheduler::instance().schedule();
        }
    }

    void force_unlock(TaskControlBlock* target_owner) {
        IrqGuard guard;
        if (locked_ && owner_ == target_owner) {
            if (owner_) {
                Mutex** curr_ptr = reinterpret_cast<Mutex**>(&owner_->scheduler.held_mutexes);
                while (*curr_ptr) {
                    if (*curr_ptr == this) {
                        *curr_ptr = this->next_held_;
                        break;
                    }
                    curr_ptr = &(*curr_ptr)->next_held_;
                }
            }
            this->next_held_ = nullptr;

            owner_ = nullptr;
            locked_ = false;
            recursive_count_ = 0;

            if (target_owner) {
                recalculate_priority_chain(target_owner);
            }
            wake_highest_waiter();
        }
    }

    // 供 IPC 子系统调用的传递性 PIP 桥接入口（IPC → Mutex / 嵌套 IPC）
    static void propagate_from(TaskControlBlock* task) {
        if (!task) {
            return;
        }
        IrqGuard guard;
        propagate_priority(task);
    }

    static void recalculate_from(TaskControlBlock* task) {
        if (!task) {
            return;
        }
        IrqGuard guard;
        recalculate_priority_chain(task);
    }
};

// CP.20: Use RAII, never plain lock()/unlock()
struct LockGuard {
    Mutex& m_;

    explicit LockGuard(Mutex& m) : m_(m) {
        m_.lock();
    }

    ~LockGuard() {
        m_.unlock();
    }

    LockGuard(const LockGuard&) = delete;
    LockGuard& operator=(const LockGuard&) = delete;
};

struct UniqueLock {
    Mutex& m_;
    bool owns_lock_;

    explicit UniqueLock(Mutex& m, uint32_t timeout_ticks = 0xFFFFFFFF) : m_(m) {
        owns_lock_ = m_.lock(timeout_ticks);
    }

    ~UniqueLock() {
        if (owns_lock_) {
            m_.unlock();
        }
    }

    bool owns_lock() const {
        return owns_lock_;
    }

    UniqueLock(const UniqueLock&) = delete;
    UniqueLock& operator=(const UniqueLock&) = delete;
};

#endif
