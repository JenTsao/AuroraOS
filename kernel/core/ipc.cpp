// =============================================================================
// kernel/core/ipc.cpp
//
// 统一 IPC 端点消息传递、Badge 认证、Label 过滤、优先级队列与 PIP 优先级继承实现
// =============================================================================
#include "ipc.hpp"
#include "mutex.hpp"
#include "../task/task.hpp"

namespace auroraos {
namespace kernel {

static constexpr uint32_t MAX_IPC_MSG_SIZE = 4096; // 4KB 硬上限，防止长消息阻塞中断导致 DoS

void Endpoint::finish_waiter(TaskControlBlock* task, IpcStatus status) {
    if (!task)
        return;

    task->ipc.status = status;

    // 被唤醒的任务此刻不在运行，返回槽指向它阻塞时留在自己栈上的那份异常帧。
    // 必须在 set_task_state(Ready) 之前写完，否则任务可能在改写返回值的瞬间
    // 被重新调度并读到旧值。
    if (task->ipc.ipc_ret_slot != nullptr) {
        *task->ipc.ipc_ret_slot = static_cast<uint32_t>(status);
        task->ipc.ipc_ret_slot = nullptr;
    }
    // sender_id / badge 仅在成功接收 (Ok) 时回写，避免超时/错误唤醒把旧残值写进用户缓冲区。
    if (task->ipc.pending_sender_id_out != nullptr) {
        if (status == IpcStatus::Ok) {
            *task->ipc.pending_sender_id_out = task->ipc.sender_id;
        }
        task->ipc.pending_sender_id_out = nullptr;
    }
    if (task->ipc.pending_badge_out != nullptr) {
        if (status == IpcStatus::Ok) {
            *task->ipc.pending_badge_out = task->ipc.badge;
        }
        task->ipc.pending_badge_out = nullptr;
    }
}

void Endpoint::settle_ipc_return_slot(TaskControlBlock* task) {
    if (!task)
        return;
    // Blocked_On_Notify 是 IPC 挂起的唯一调度态；没挂起就说明本次调用已经就地
    // 拿到结果，刚装填的返回槽随之作废。
    if (task->scheduler.state != TaskState::Blocked_On_Notify) {
        task->ipc.ipc_ret_slot = nullptr;
        task->ipc.pending_sender_id_out = nullptr;
        task->ipc.pending_badge_out = nullptr;
    }
}

// 重新计算并同步接收方任务的动态优先级 (用于 PIP 释放)
static void recalculate_receiver_priority(TaskControlBlock* receiver) {
    if (!receiver)
        return;

    uint8_t max_prio = static_cast<uint8_t>(receiver->scheduler.base_priority);

    // 扫描所有等待本 receiver 应答的发送方 (处于 ReplyBlocked 状态)
    int total_tasks = Scheduler::instance().get_task_count();
    for (int i = 0; i < total_tasks; i++) {
        TaskControlBlock* t = Scheduler::instance().get_task(i);
        if (t && t->ipc.state == IpcState::ReplyBlocked && t->ipc.receiver_id == receiver->scheduler.id) {
            uint8_t sender_prio = static_cast<uint8_t>(t->scheduler.current_priority);
            if (sender_prio > max_prio) {
                max_prio = sender_prio;
            }
        }
    }

    // 【PIP 双通道合流】receiver 若持有互斥锁，其锁 PIP 贡献（天花板协议 +
    // 等待者继承）不得被 IPC 应答路径打回，否则高优先级锁等待者将失去保障。
    uint8_t mutex_prio = Mutex::held_priority_contribution(receiver);
    if (mutex_prio > max_prio) {
        max_prio = mutex_prio;
    }

    // 恢复/同步 receiver 的当前调度优先级
    Scheduler::instance().set_task_priority(receiver->scheduler.id, static_cast<TaskPriority>(max_prio));
}

IpcStatus Endpoint::call(TaskControlBlock* sender, void* msg, uint32_t len,
                         void* reply_buf, uint32_t max_reply_len,
                         uint32_t timeout_ticks, uint32_t badge) {
    if (!sender)
        return IpcStatus::Invalid;

    IrqGuard guard;

    sender->ipc.reply_buf = reply_buf;
    sender->ipc.max_len = max_reply_len;
    sender->ipc.status = IpcStatus::Ok;
    sender->ipc.badge = badge;

    if (len >= sizeof(auroraos::kernel::IpcRawMessage) && msg) {
        const auto* hdr = static_cast<const auroraos::kernel::IpcRawMessage*>(msg);
        sender->ipc.msg_type = static_cast<uint32_t>(hdr->msg_type);
    } else {
        sender->ipc.msg_type = 0;
    }

    // 1. 若已有匹配该消息 Label 的接收方在等待 (Fast-path 传递)
    TaskControlBlock* receiver = recv_queue_.dequeue_matching_receiver(sender->ipc.msg_type);
    if (receiver) {
        uint32_t copy_len = (len < receiver->ipc.max_len) ? len : receiver->ipc.max_len;
        if (copy_len > MAX_IPC_MSG_SIZE)
            copy_len = MAX_IPC_MSG_SIZE;

        bool did_copy = (copy_len > 0 && msg && receiver->ipc.msg_buf);
        if (did_copy) {
            char* src = static_cast<char*>(msg);
            char* dst = static_cast<char*>(receiver->ipc.msg_buf);
            for (uint32_t i = 0; i < copy_len; ++i)
                dst[i] = src[i];
        }

        receiver->ipc.msg_len = did_copy ? copy_len : 0;
        receiver->ipc.sender_id = sender->scheduler.id;
        receiver->ipc.badge = badge;                   // 传递 seL4 风格防伪 Badge
        receiver->ipc.msg_type = sender->ipc.msg_type; // 传递消息 Label / Type
        receiver->ipc.state = IpcState::Ready;
        receiver->ipc.waiting_endpoint = nullptr;
        receiver->scheduler.sleep_ticks = 0;
        // receiver 是本次调用之前就已经挂起的那个任务，必须把终态投递回它的
        // 系统调用返回槽，否则它醒来后仍然看到 Blocked 且拿不到 sender_id。
        finish_waiter(receiver, IpcStatus::Ok);

        sender->ipc.receiver_id = receiver->scheduler.id; // 记录由该 receiver 应答

        if (timeout_ticks == IPC_NONBLOCK) {
            // 非阻塞调用：消息已投递，发送方进入 AwaitReply——仍可被
            // Endpoint::reply 按 receiver_id 匹配并取回应答（旧实现置 Ready
            // 导致 reply 永远返回 Invalid，reply_buf 形同虚设）。
            sender->ipc.state = IpcState::AwaitReply;
            sender->ipc.status = IpcStatus::Ok;
            sender->ipc.waiting_endpoint = nullptr;
            sender->scheduler.sleep_ticks = 0;

            // 唤醒 receiver
            Scheduler::instance().set_task_state(receiver->scheduler.id, TaskState::Ready);
            return IpcStatus::Ok;
        }

        // 进入等待对端应答状态 (ReplyBlocked)，并从就绪队列摘除
        sender->ipc.state = IpcState::ReplyBlocked;
        sender->ipc.status = IpcStatus::Blocked;
        sender->ipc.waiting_endpoint = this;
        sender->scheduler.sleep_ticks = (timeout_ticks == IPC_TIMEOUT_INFINITE) ? 0 : timeout_ticks;
        Scheduler::instance().set_task_state(sender->scheduler.id, TaskState::Blocked_On_Notify);

        // 【PIP 优先级继承】若发送方优先级高于接收方，接收方继承发送方的动态优先级
        if (static_cast<uint8_t>(sender->scheduler.current_priority) >
            static_cast<uint8_t>(receiver->scheduler.current_priority)) {
            Scheduler::instance().set_task_priority(receiver->scheduler.id, sender->scheduler.current_priority);
        }

        // 唤醒 receiver
        Scheduler::instance().set_task_state(receiver->scheduler.id, TaskState::Ready);
        return IpcStatus::Blocked;
    }

    // 2. 若当前无匹配接收方在等待
    if (timeout_ticks == IPC_NONBLOCK) {
        // 非阻塞模式下立即返回 WouldBlock
        sender->ipc.state = IpcState::Ready;
        sender->ipc.status = IpcStatus::WouldBlock;
        sender->ipc.waiting_endpoint = nullptr;
        sender->scheduler.sleep_ticks = 0;
        return IpcStatus::WouldBlock;
    }

    // 阻塞 / 带超时按优先级入队等待接收方，并从就绪队列摘除
    sender->ipc.msg_buf = msg;
    sender->ipc.msg_len = len;
    sender->ipc.state = IpcState::Sending;
    sender->ipc.status = IpcStatus::Blocked;
    sender->ipc.waiting_endpoint = this;
    sender->scheduler.sleep_ticks = (timeout_ticks == IPC_TIMEOUT_INFINITE) ? 0 : timeout_ticks;
    send_queue_.enqueue(sender);
    Scheduler::instance().set_task_state(sender->scheduler.id, TaskState::Blocked_On_Notify);
    return IpcStatus::Blocked;
}

IpcStatus Endpoint::receive(TaskControlBlock* receiver, void* msg_buf, uint32_t max_len,
                            uint32_t timeout_ticks, uint32_t label_filter) {
    if (!receiver)
        return IpcStatus::Invalid;

    IrqGuard guard;

    receiver->ipc.msg_buf = msg_buf;
    receiver->ipc.max_len = max_len;
    receiver->ipc.msg_len = 0; // 清理上次接收遗留的 msg_len，防止阻塞路径下误解引用新 msg_buf
    receiver->ipc.status = IpcStatus::Ok;
    receiver->ipc.label_filter = label_filter;

    // 1. 若已有匹配 Label 过滤器的发送方在等待 (Fast-path 接收，优先选择最高优先级发送方)
    TaskControlBlock* sender = send_queue_.dequeue_matching_sender(label_filter);
    if (sender) {
        uint32_t copy_len = (sender->ipc.msg_len < max_len) ? sender->ipc.msg_len : max_len;
        if (copy_len > MAX_IPC_MSG_SIZE)
            copy_len = MAX_IPC_MSG_SIZE;

        bool did_copy = (copy_len > 0 && sender->ipc.msg_buf && msg_buf);
        if (did_copy) {
            char* src = static_cast<char*>(sender->ipc.msg_buf);
            char* dst = static_cast<char*>(msg_buf);
            for (uint32_t i = 0; i < copy_len; ++i)
                dst[i] = src[i];
        }

        receiver->ipc.msg_len = did_copy ? copy_len : 0;
        receiver->ipc.sender_id = sender->scheduler.id;
        receiver->ipc.badge = sender->ipc.badge;       // 传递发送方的 Badge 身份
        receiver->ipc.msg_type = sender->ipc.msg_type; // 传递发送方的消息 Label
        receiver->ipc.state = IpcState::Ready;
        receiver->ipc.status = IpcStatus::Ok;
        receiver->ipc.waiting_endpoint = nullptr;
        receiver->scheduler.sleep_ticks = 0;

        sender->ipc.receiver_id = receiver->scheduler.id;
        sender->ipc.state = IpcState::ReplyBlocked;
        sender->ipc.status = IpcStatus::Blocked;
        Scheduler::instance().set_task_state(sender->scheduler.id, TaskState::Blocked_On_Notify);

        // 【PIP 优先级继承】若发送方优先级高于接收方，接收方继承发送方的动态优先级
        if (static_cast<uint8_t>(sender->scheduler.current_priority) >
            static_cast<uint8_t>(receiver->scheduler.current_priority)) {
            Scheduler::instance().set_task_priority(receiver->scheduler.id, sender->scheduler.current_priority);
        }

        return IpcStatus::Ok;
    }

    // 2. 若当前无发送方在等待
    if (timeout_ticks == IPC_NONBLOCK) {
        receiver->ipc.state = IpcState::Ready;
        receiver->ipc.status = IpcStatus::WouldBlock;
        receiver->ipc.waiting_endpoint = nullptr;
        receiver->scheduler.sleep_ticks = 0;
        return IpcStatus::WouldBlock;
    }

    // 阻塞 / 带超时按优先级入队等待发送方，并从就绪队列摘除
    receiver->ipc.state = IpcState::Receiving;
    receiver->ipc.status = IpcStatus::Blocked;
    receiver->ipc.waiting_endpoint = this;
    receiver->scheduler.sleep_ticks = (timeout_ticks == IPC_TIMEOUT_INFINITE) ? 0 : timeout_ticks;
    recv_queue_.enqueue(receiver);
    Scheduler::instance().set_task_state(receiver->scheduler.id, TaskState::Blocked_On_Notify);
    return IpcStatus::Blocked;
}

IpcStatus Endpoint::reply(TaskControlBlock* receiver, uint32_t sender_id, void* reply_msg, uint32_t len) {
    if (!receiver)
        return IpcStatus::Invalid;

    IrqGuard guard;

    if (sender_id >= static_cast<uint32_t>(Scheduler::get_max_tasks()))
        return IpcStatus::ReceiverDead;

    TaskControlBlock* sender_ptr = Scheduler::instance().get_task_by_id(sender_id);
    if (!sender_ptr)
        return IpcStatus::ReceiverDead;

    TaskControlBlock& sender = *sender_ptr;
    // 禁止向已终止或未分配槽位投递应答，避免写入已失效 reply_buf (UAF) 或复活僵尸任务。
    if (sender.scheduler.state == TaskState::Terminated || sender.scheduler.state == TaskState::Unallocated) {
        return IpcStatus::ReceiverDead;
    }

    // ReplyBlocked：阻塞 call 等待应答；AwaitReply：非阻塞 call 已投递等待应答。
    const bool was_reply_blocked = (sender.ipc.state == IpcState::ReplyBlocked);
    const bool awaiting_reply = was_reply_blocked || (sender.ipc.state == IpcState::AwaitReply);
    if (awaiting_reply && sender.ipc.receiver_id == receiver->scheduler.id) {
        uint32_t copy_len = (len < sender.ipc.max_len) ? len : sender.ipc.max_len;
        if (copy_len > MAX_IPC_MSG_SIZE)
            copy_len = MAX_IPC_MSG_SIZE;

        bool did_copy = (copy_len > 0 && reply_msg && sender.ipc.reply_buf);
        if (did_copy) {
            char* src = static_cast<char*>(reply_msg);
            char* dst = static_cast<char*>(sender.ipc.reply_buf);
            for (uint32_t i = 0; i < copy_len; ++i)
                dst[i] = src[i];
        }

        sender.ipc.msg_len = did_copy ? copy_len : 0;
        sender.ipc.state = IpcState::Ready;
        sender.ipc.waiting_endpoint = nullptr;
        if (was_reply_blocked) {
            sender.scheduler.sleep_ticks = 0;
            // sender 早已从自己的 SVC 里让出，应答结果只能靠返回槽送达。
            finish_waiter(&sender, IpcStatus::Ok);
            // 仅对因 IPC 阻塞的 ReplyBlocked 发送方恢复 Ready；
            // AwaitReply 任务未阻塞在 IPC 上（可能正在运行或阻塞于互斥锁/信号量/sleep），
            // 强行置 Ready 会破坏其 WaitQueue 或提前破坏互斥。
            Scheduler::instance().set_task_state(sender.scheduler.id, TaskState::Ready);
        } else {
            sender.ipc.status = IpcStatus::Ok;
        }

        // 【PIP 恢复】应答完毕后，重新计算并恢复 receiver 的动态优先级
        recalculate_receiver_priority(receiver);

        return IpcStatus::Ok;
    }

    return IpcStatus::Invalid;
}

void Endpoint::cancel_waiter(TaskControlBlock* task, IpcStatus reason) {
    if (!task)
        return;

    IrqGuard guard;

    send_queue_.remove(task);
    recv_queue_.remove(task);

    uint32_t receiver_id = task->ipc.receiver_id;
    bool was_reply_blocked = (task->ipc.state == IpcState::ReplyBlocked);

    task->ipc.waiting_endpoint = nullptr;
    task->ipc.state = IpcState::Ready;
    task->scheduler.sleep_ticks = 0;
    finish_waiter(task, reason);

    Scheduler::instance().set_task_state(task->scheduler.id, TaskState::Ready);

    // 若被取消的任务曾阻塞等待某个 receiver 应答，重新计算该 receiver 的优先级
    if (was_reply_blocked && receiver_id < static_cast<uint32_t>(Scheduler::get_max_tasks())) {
        TaskControlBlock* receiver = Scheduler::instance().get_task_by_id(receiver_id);
        if (receiver) {
            recalculate_receiver_priority(receiver);
        }
    }
}

void Endpoint::cancel_all(IpcStatus reason) {
    IrqGuard guard;

    while (!send_queue_.empty()) {
        TaskControlBlock* sender = send_queue_.dequeue();
        if (sender) {
            sender->ipc.waiting_endpoint = nullptr;
            sender->ipc.state = IpcState::Ready;
            sender->ipc.blocked_next = nullptr;
            sender->scheduler.sleep_ticks = 0;
            finish_waiter(sender, reason);
            Scheduler::instance().set_task_state(sender->scheduler.id, TaskState::Ready);
        }
    }

    while (!recv_queue_.empty()) {
        TaskControlBlock* receiver = recv_queue_.dequeue();
        if (receiver) {
            receiver->ipc.waiting_endpoint = nullptr;
            receiver->ipc.state = IpcState::Ready;
            receiver->ipc.blocked_next = nullptr;
            receiver->scheduler.sleep_ticks = 0;
            finish_waiter(receiver, reason);
            Scheduler::instance().set_task_state(receiver->scheduler.id, TaskState::Ready);
            recalculate_receiver_priority(receiver);
        }
    }

    // 扫描可能处于 ReplyBlocked 等待本端点应答的任务
    int total_tasks = Scheduler::instance().get_task_count();
    for (int i = 0; i < total_tasks; i++) {
        TaskControlBlock* t = Scheduler::instance().get_task(i);
        if (t && t->ipc.waiting_endpoint == this) {
            uint32_t rec_id = t->ipc.receiver_id;
            t->ipc.waiting_endpoint = nullptr;
            t->ipc.state = IpcState::Ready;
            t->ipc.blocked_next = nullptr;
            t->scheduler.sleep_ticks = 0;
            finish_waiter(t, reason);
            Scheduler::instance().set_task_state(t->scheduler.id, TaskState::Ready);

            if (rec_id < static_cast<uint32_t>(Scheduler::get_max_tasks())) {
                TaskControlBlock* rec = Scheduler::instance().get_task_by_id(rec_id);
                if (rec) {
                    recalculate_receiver_priority(rec);
                }
            }
        }
    }
}

} // namespace kernel
} // namespace auroraos
