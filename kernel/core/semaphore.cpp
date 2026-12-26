#include "semaphore.hpp"
#include "../interrupt/timer.hpp"

bool Semaphore::wait(uint32_t timeout_ticks) {
    TaskControlBlock* current = Scheduler::instance().get_current_tcb();

    {
        IrqGuard guard;
        if (count_ > 0) {
            count_--;
            if (current && current->scheduler.waiting_queue == &wait_queue_) {
                wait_queue_.remove(current);
            }
            return true;
        }
    }

    if (!current)
        return false;

    uint32_t start_tick = TimerManager::instance().get_current_tick();

    while (true) {
        {
            IrqGuard guard;
            if (count_ > 0) {
                count_--;
                wait_queue_.remove(current);
                return true;
            }

            // SIGKILL / 终止唤醒必须立即退出阻塞循环，防止被杀任务永久停留在 wait()
            if (current->scheduler.state == TaskState::Terminated ||
                (current->security.pending_signals & (1U << SIGKILL)) != 0u) {
                wait_queue_.remove(current);
                return false;
            }

            uint32_t elapsed = TimerManager::instance().get_current_tick() - start_tick;
            if (timeout_ticks != 0xFFFFFFFF && elapsed >= timeout_ticks) {
                wait_queue_.remove(current);
                return false;
            }

            if (current->scheduler.waiting_queue != &wait_queue_) {
                wait_queue_.enqueue(current);
            }
            if (timeout_ticks != 0xFFFFFFFF) {
                current->scheduler.sleep_ticks = timeout_ticks - elapsed;
                Scheduler::instance().set_task_state(current->scheduler.id, TaskState::Sleeping);
            } else {
                Scheduler::instance().set_task_state(current->scheduler.id, TaskState::Suspended);
            }
            Scheduler::instance().schedule();
        }
    }
}

bool Semaphore::try_wait() {
    IrqGuard guard;
    if (count_ > 0) {
        count_--;
        return true;
    }
    return false;
}

void Semaphore::signal(bool in_isr) {
    bool trigger_reschedule = false;
    {
        IrqGuard guard;
        // 防止有符号 int 溢出回绕为 INT_MIN 导致信号量永久死锁
        if (count_ < 0x7FFFFFFF) {
            count_++;
        }
        while (!wait_queue_.empty()) {
            TaskControlBlock* t = wait_queue_.dequeue();
            if (t && (t->scheduler.state == TaskState::Suspended || t->scheduler.state == TaskState::Sleeping)) {
                t->scheduler.sleep_ticks = 0;
                Scheduler::instance().set_task_state(t->scheduler.id, TaskState::Ready);
                trigger_reschedule = true;
                break;
            }
        }
    }

    // 中断上下文不直接调度：除显式 in_isr 参数外，通过 Arch::in_interrupt()
    // 自动兜底检测硬件中断态，防止误忘传参导致在 ISR 中非法触发 schedule()。
    if (trigger_reschedule && !in_isr && !Arch::in_interrupt()) {
        Scheduler::instance().schedule();
    }
}
