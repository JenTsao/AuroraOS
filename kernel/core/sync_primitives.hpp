#ifndef AURORA_SYNC_PRIMITIVES_HPP
#define AURORA_SYNC_PRIMITIVES_HPP

#include <stdint.h>
#include "mutex.hpp"
#include "semaphore.hpp"
#include "../task/wait_queue.hpp"
#include "../interrupt/timer.hpp"

namespace auroraos {
namespace kernel {

// =============================================================================
// EventFlags — 零堆 32 位事件标志组（支持 ISR 安全置位、wait_any / wait_all 与超时）
// =============================================================================
class EventFlags {
public:
    explicit constexpr EventFlags(uint32_t initial_bits = 0u) noexcept : bits_(initial_bits) {}

    uint32_t set(uint32_t mask, bool in_isr = false) noexcept {
        bool woke = false;
        uint32_t current_bits = 0;
        {
            IrqGuard guard;
            bits_ |= mask;
            current_bits = bits_;
            // 唤醒队列中的等待者，由各等待者在退出临界区后按自身掩码条件重新判定
            while (!wait_queue_.empty()) {
                TaskControlBlock* t = wait_queue_.dequeue();
                if (t && (t->scheduler.state == TaskState::Suspended || t->scheduler.state == TaskState::Sleeping)) {
                    t->scheduler.sleep_ticks = 0;
                    Scheduler::instance().set_task_state(t->scheduler.id, TaskState::Ready);
                    woke = true;
                }
            }
        }
        if (woke && !in_isr && !Arch::in_interrupt()) {
            Scheduler::instance().schedule();
        }
        return current_bits;
    }

    uint32_t clear(uint32_t mask) noexcept {
        IrqGuard guard;
        bits_ &= ~mask;
        return bits_;
    }

    uint32_t get() const noexcept {
        IrqGuard guard;
        return bits_;
    }

    // 等待 mask 中任意位被置位；若 clear_on_exit 为 true 则原子清除命中的位。
    // 返回命中的事件位，超时或被中断返回 0。
    uint32_t wait_any(uint32_t mask, uint32_t timeout_ticks = 0xFFFFFFFFu, bool clear_on_exit = true) noexcept {
        return wait_impl(mask, false, timeout_ticks, clear_on_exit);
    }

    // 等待 mask 中全部位同时置位；若 clear_on_exit 为 true 则原子清除 mask。
    uint32_t wait_all(uint32_t mask, uint32_t timeout_ticks = 0xFFFFFFFFu, bool clear_on_exit = true) noexcept {
        return wait_impl(mask, true, timeout_ticks, clear_on_exit);
    }

private:
    uint32_t wait_impl(uint32_t mask, bool require_all, uint32_t timeout_ticks, bool clear_on_exit) noexcept {
        if (mask == 0u) {
            return 0u;
        }
        TaskControlBlock* current = Scheduler::instance().get_current_tcb();
        const uint32_t start_tick = TimerManager::instance().get_current_tick();

        while (true) {
            {
                IrqGuard guard;
                const uint32_t matched = bits_ & mask;
                const bool satisfied = require_all ? (matched == mask) : (matched != 0u);
                if (satisfied) {
                    if (clear_on_exit) {
                        bits_ &= ~matched;
                    }
                    if (current) {
                        wait_queue_.remove(current);
                    }
                    return matched;
                }

                if (!current || timeout_ticks == 0u || Arch::in_interrupt()) {
                    return 0u;
                }
                if (current->scheduler.state == TaskState::Terminated ||
                    (current->security.pending_signals & (1U << SIGKILL)) != 0u) {
                    wait_queue_.remove(current);
                    return 0u;
                }

                const uint32_t elapsed = TimerManager::instance().get_current_tick() - start_tick;
                if (timeout_ticks != 0xFFFFFFFFu && elapsed >= timeout_ticks) {
                    wait_queue_.remove(current);
                    return 0u;
                }

                if (current->scheduler.waiting_queue != &wait_queue_) {
                    wait_queue_.enqueue(current);
                }
                if (timeout_ticks != 0xFFFFFFFFu) {
                    current->scheduler.sleep_ticks = timeout_ticks - elapsed;
                    Scheduler::instance().set_task_state(current->scheduler.id, TaskState::Sleeping);
                } else {
                    Scheduler::instance().set_task_state(current->scheduler.id, TaskState::Suspended);
                }
                Scheduler::instance().schedule();
            }
        }
    }

    volatile uint32_t bits_;
    WaitQueue wait_queue_;
};

// =============================================================================
// CondVar — 零堆条件变量（与 Mutex 配套使用，支持 notify_one / notify_all / 超时）
// =============================================================================
class CondVar {
public:
    constexpr CondVar() noexcept = default;

    bool wait(Mutex& mutex, uint32_t timeout_ticks = 0xFFFFFFFFu) noexcept {
        TaskControlBlock* current = Scheduler::instance().get_current_tcb();
        if (!current || Arch::in_interrupt()) {
            return false;
        }
        const uint32_t start_tick = TimerManager::instance().get_current_tick();

        {
            IrqGuard guard;
            if (timeout_ticks == 0u) {
                return false;
            }
            wait_queue_.enqueue(current);
            if (timeout_ticks != 0xFFFFFFFFu) {
                current->scheduler.sleep_ticks = timeout_ticks;
                Scheduler::instance().set_task_state(current->scheduler.id, TaskState::Sleeping);
            } else {
                Scheduler::instance().set_task_state(current->scheduler.id, TaskState::Suspended);
            }
            // 在关中断保护下先完成入队置阻塞再释放互斥锁，消除 lost-wakeup 竞态
            mutex.unlock();
            Scheduler::instance().schedule();
        }

        bool timed_out = false;
        {
            IrqGuard guard;
            const bool still_queued = (current->scheduler.waiting_queue == &wait_queue_);
            if (still_queued) {
                wait_queue_.remove(current);
                const uint32_t elapsed = TimerManager::instance().get_current_tick() - start_tick;
                if (timeout_ticks != 0xFFFFFFFFu && elapsed >= timeout_ticks) {
                    timed_out = true;
                }
            }
        }

        const bool relocked = mutex.lock();
        return relocked && !timed_out && current->scheduler.state != TaskState::Terminated;
    }

    void notify_one(bool in_isr = false) noexcept {
        bool woke = false;
        {
            IrqGuard guard;
            while (!wait_queue_.empty()) {
                TaskControlBlock* t = wait_queue_.dequeue();
                if (t && (t->scheduler.state == TaskState::Suspended || t->scheduler.state == TaskState::Sleeping)) {
                    t->scheduler.sleep_ticks = 0;
                    Scheduler::instance().set_task_state(t->scheduler.id, TaskState::Ready);
                    woke = true;
                    break;
                }
            }
        }
        if (woke && !in_isr && !Arch::in_interrupt()) {
            Scheduler::instance().schedule();
        }
    }

    void notify_all(bool in_isr = false) noexcept {
        bool woke = false;
        {
            IrqGuard guard;
            while (!wait_queue_.empty()) {
                TaskControlBlock* t = wait_queue_.dequeue();
                if (t && (t->scheduler.state == TaskState::Suspended || t->scheduler.state == TaskState::Sleeping)) {
                    t->scheduler.sleep_ticks = 0;
                    Scheduler::instance().set_task_state(t->scheduler.id, TaskState::Ready);
                    woke = true;
                }
            }
        }
        if (woke && !in_isr && !Arch::in_interrupt()) {
            Scheduler::instance().schedule();
        }
    }

private:
    WaitQueue wait_queue_;
};

// =============================================================================
// RWLock — 零堆写者优先读写锁（防止高并发读者饿死写者）
// =============================================================================
class RWLock {
public:
    constexpr RWLock() noexcept = default;

    bool read_lock(uint32_t timeout_ticks = 0xFFFFFFFFu) noexcept {
        TaskControlBlock* current = Scheduler::instance().get_current_tcb();
        const uint32_t start_tick = TimerManager::instance().get_current_tick();

        while (true) {
            {
                IrqGuard guard;
                if (!writer_active_ && waiting_writers_ == 0u) {
                    ++active_readers_;
                    if (current) {
                        read_queue_.remove(current);
                    }
                    return true;
                }
                if (!current || timeout_ticks == 0u || Arch::in_interrupt()) {
                    return false;
                }
                if (current->scheduler.state == TaskState::Terminated ||
                    (current->security.pending_signals & (1U << SIGKILL)) != 0u) {
                    read_queue_.remove(current);
                    return false;
                }
                const uint32_t elapsed = TimerManager::instance().get_current_tick() - start_tick;
                if (timeout_ticks != 0xFFFFFFFFu && elapsed >= timeout_ticks) {
                    read_queue_.remove(current);
                    return false;
                }
                if (current->scheduler.waiting_queue != &read_queue_) {
                    read_queue_.enqueue(current);
                }
                if (timeout_ticks != 0xFFFFFFFFu) {
                    current->scheduler.sleep_ticks = timeout_ticks - elapsed;
                    Scheduler::instance().set_task_state(current->scheduler.id, TaskState::Sleeping);
                } else {
                    Scheduler::instance().set_task_state(current->scheduler.id, TaskState::Suspended);
                }
                Scheduler::instance().schedule();
            }
        }
    }

    void read_unlock() noexcept {
        bool woke = false;
        {
            IrqGuard guard;
            if (active_readers_ == 0u) {
                return;
            }
            --active_readers_;
            if (active_readers_ == 0u && !write_queue_.empty()) {
                TaskControlBlock* w = write_queue_.dequeue();
                if (w && (w->scheduler.state == TaskState::Suspended || w->scheduler.state == TaskState::Sleeping)) {
                    w->scheduler.sleep_ticks = 0;
                    Scheduler::instance().set_task_state(w->scheduler.id, TaskState::Ready);
                    woke = true;
                }
            }
        }
        if (woke && !Arch::in_interrupt()) {
            Scheduler::instance().schedule();
        }
    }

    bool write_lock(uint32_t timeout_ticks = 0xFFFFFFFFu) noexcept {
        TaskControlBlock* current = Scheduler::instance().get_current_tcb();
        const uint32_t start_tick = TimerManager::instance().get_current_tick();
        bool counted = false;

        while (true) {
            {
                IrqGuard guard;
                if (!writer_active_ && active_readers_ == 0u) {
                    if (counted && waiting_writers_ > 0u) {
                        --waiting_writers_;
                    }
                    writer_active_ = true;
                    writer_owner_ = current;
                    if (current) {
                        write_queue_.remove(current);
                    }
                    return true;
                }
                if (!current || timeout_ticks == 0u || Arch::in_interrupt()) {
                    if (counted && waiting_writers_ > 0u) {
                        --waiting_writers_;
                    }
                    return false;
                }
                if (current->scheduler.state == TaskState::Terminated ||
                    (current->security.pending_signals & (1U << SIGKILL)) != 0u) {
                    write_queue_.remove(current);
                    if (counted && waiting_writers_ > 0u) {
                        --waiting_writers_;
                    }
                    return false;
                }
                const uint32_t elapsed = TimerManager::instance().get_current_tick() - start_tick;
                if (timeout_ticks != 0xFFFFFFFFu && elapsed >= timeout_ticks) {
                    write_queue_.remove(current);
                    if (counted && waiting_writers_ > 0u) {
                        --waiting_writers_;
                    }
                    return false;
                }
                if (!counted) {
                    ++waiting_writers_;
                    counted = true;
                }
                if (current->scheduler.waiting_queue != &write_queue_) {
                    write_queue_.enqueue(current);
                }
                if (timeout_ticks != 0xFFFFFFFFu) {
                    current->scheduler.sleep_ticks = timeout_ticks - elapsed;
                    Scheduler::instance().set_task_state(current->scheduler.id, TaskState::Sleeping);
                } else {
                    Scheduler::instance().set_task_state(current->scheduler.id, TaskState::Suspended);
                }
                Scheduler::instance().schedule();
            }
        }
    }

    void write_unlock() noexcept {
        bool woke = false;
        {
            IrqGuard guard;
            if (!writer_active_) {
                return;
            }
            writer_active_ = false;
            writer_owner_ = nullptr;
            // 写者优先：若仍有等待写者则唤醒队首写者，否则唤醒全部等待读者
            if (!write_queue_.empty()) {
                TaskControlBlock* w = write_queue_.dequeue();
                if (w && (w->scheduler.state == TaskState::Suspended || w->scheduler.state == TaskState::Sleeping)) {
                    w->scheduler.sleep_ticks = 0;
                    Scheduler::instance().set_task_state(w->scheduler.id, TaskState::Ready);
                    woke = true;
                }
            } else {
                while (!read_queue_.empty()) {
                    TaskControlBlock* r = read_queue_.dequeue();
                    if (r &&
                        (r->scheduler.state == TaskState::Suspended || r->scheduler.state == TaskState::Sleeping)) {
                        r->scheduler.sleep_ticks = 0;
                        Scheduler::instance().set_task_state(r->scheduler.id, TaskState::Ready);
                        woke = true;
                    }
                }
            }
        }
        if (woke && !Arch::in_interrupt()) {
            Scheduler::instance().schedule();
        }
    }

    uint32_t get_active_readers() const noexcept {
        IrqGuard guard;
        return active_readers_;
    }

    bool is_write_locked() const noexcept {
        IrqGuard guard;
        return writer_active_;
    }

private:
    uint32_t active_readers_{0};
    uint32_t waiting_writers_{0};
    bool writer_active_{false};
    TaskControlBlock* writer_owner_{nullptr};
    WaitQueue read_queue_;
    WaitQueue write_queue_;
};

struct ReadLockGuard {
    RWLock& lock_;

    explicit ReadLockGuard(RWLock& lock) noexcept : lock_(lock) {
        lock_.read_lock();
    }

    ~ReadLockGuard() noexcept {
        lock_.read_unlock();
    }

    ReadLockGuard(const ReadLockGuard&) = delete;
    ReadLockGuard& operator=(const ReadLockGuard&) = delete;
};

struct WriteLockGuard {
    RWLock& lock_;

    explicit WriteLockGuard(RWLock& lock) noexcept : lock_(lock) {
        lock_.write_lock();
    }

    ~WriteLockGuard() noexcept {
        lock_.write_unlock();
    }

    WriteLockGuard(const WriteLockGuard&) = delete;
    WriteLockGuard& operator=(const WriteLockGuard&) = delete;
};

} // namespace kernel
} // namespace auroraos

#endif // AURORA_SYNC_PRIMITIVES_HPP
