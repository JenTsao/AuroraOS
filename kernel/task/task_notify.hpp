#ifndef AURORA_TASK_NOTIFY_HPP
#define AURORA_TASK_NOTIFY_HPP

#include "task.hpp"

class TaskNotify {
public:
    // 1. 发送通知 (极其适合在 SysTick 或网卡硬件中断 ISR 中极速调用！)
    static bool give(uint32_t target_task_id, uint32_t val = 1, bool yield = true) {
        bool need_schedule = false;
        {
            IrqGuard guard;
            TaskControlBlock* target = Scheduler::instance().get_task_by_id(target_task_id);
            if (!target) {
                return false;
            }
            // 与 send_signal 对称：向已终止/未分配槽位写通知没有消费者，
            // 返回 true 会误导调用方以为投递成功（且污染日后复用该槽位的新任务）。
            if (target->scheduler.state == TaskState::Terminated || target->scheduler.state == TaskState::Unallocated) {
                return false;
            }

            // 直接向 TCB 写入通知值，标记状态
            target->ipc.notify_value |= val;
            target->ipc.notify_pending = true;

            // 如果目标线程正处于等待通知的挂起状态，瞬间将它唤醒，拔高为 Ready！
            // 注意：若目标实际阻塞在 Endpoint IPC 上（waiting_endpoint 非空），
            // 直接唤醒会让它带着 Sending/Receiving 状态脱离端点队列继续运行，
            // 之后重入队会造成队列自环。通知保持 pending，等任务消费。
            if (target->scheduler.state == TaskState::Blocked_On_Notify && target->ipc.waiting_endpoint == nullptr) {
                Scheduler::instance().set_task_state(target->scheduler.id, TaskState::Ready);
                need_schedule = yield;
            }
        }

        // 在释放 IrqGuard 后再触发调度，与 Mutex::unlock / Semaphore::signal 一致，
        // 避免在关中断临界区内运行 schedule() -> dispatch_signals()。
        if (need_schedule) {
            Scheduler::instance().schedule();
        }
        return true;
    }

    // 2. 接收通知 (消费者调用)
    static uint32_t take(bool clear_on_exit = true) {
        TaskControlBlock* current = Scheduler::instance().get_current_tcb();
        if (!current) {
            return 0;
        }

        while (true) {
            {
                IrqGuard guard;
                // schedule() 内的 dispatch_signals 可能已因 SIGKILL 终止本任务；
                // 若随后 schedule() 返回（例如无其他可运行任务），不得再把已死任务
                // 迁入 Blocked_On_Notify，否则破坏 Terminated 终态。
                if (current->scheduler.state == TaskState::Terminated ||
                    current->scheduler.state == TaskState::Unallocated) {
                    return 0;
                }
                if (current->ipc.notify_pending) {
                    uint32_t val = current->ipc.notify_value;
                    if (clear_on_exit) {
                        current->ipc.notify_value = 0;
                        current->ipc.notify_pending = false;
                    }
                    return val; // 成功拿到 32 位通知值
                }

                // 没有收到通知，挂起当前任务自身，让出 CPU
                Scheduler::instance().set_task_state(current->scheduler.id, TaskState::Blocked_On_Notify);
            }

            Scheduler::instance().schedule();
        }
    }
};

#endif
