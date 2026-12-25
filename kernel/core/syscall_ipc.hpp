// =============================================================================
// kernel/core/syscall_ipc.hpp
//
// IPC 系统调用内核态分发与处理实现 (KernelIpc)
// 包含权限校验、Badge 身份传递、Label 过滤、超时与非阻塞支持
// =============================================================================
#ifndef SYSCALL_IPC_HPP
#define SYSCALL_IPC_HPP

#include <stdint.h>
#include "ipc.hpp"
#include "cspace.hpp"
#include "../task/task.hpp"

namespace auroraos {
namespace kernel {

class KernelIpc {
public:
    // 用户态 sys_ipc_call 系统调用处理接口 (支持 Badge 传递、超时与非阻塞)
    static int sys_ipc_call(TaskControlBlock* task, uint32_t cap_slot, void* msg, uint32_t len,
                            void* reply_buf, uint32_t max_reply_len,
                            uint32_t timeout_ticks = IPC_TIMEOUT_INFINITE) {
        Capability* cap = CSpace::cap_lookup(task, cap_slot);
        if (!cap || cap->type != CapType::Endpoint || !cap->rights.write) {
            return static_cast<int>(IpcStatus::NoPermission);
        }
        Endpoint* ep = static_cast<Endpoint*>(cap->object);
        if (!ep)
            return static_cast<int>(IpcStatus::Invalid);

        // 提取该能力槽位绑定的 Badge 凭证
        uint32_t badge = cap->badge;

        IpcStatus st = ep->call(task, msg, len, reply_buf, max_reply_len, timeout_ticks, badge);

        if (st == IpcStatus::WouldBlock) {
            return static_cast<int>(IpcStatus::WouldBlock);
        }

        if (len >= sizeof(auroraos::kernel::IpcRawMessage) && msg) {
            const auto* hdr = static_cast<const auroraos::kernel::IpcRawMessage*>(msg);
            task->ipc.msg_type = static_cast<uint32_t>(hdr->msg_type);
        }

        if (task->ipc.state == auroraos::kernel::IpcState::Sending ||
            task->ipc.state == auroraos::kernel::IpcState::ReplyBlocked) {
            Scheduler::instance().schedule(); // 阻塞并触发调度
        }
        return static_cast<int>(task->ipc.status);
    }

    // 用户态 sys_ipc_receive 系统调用处理接口 (重载：兼容旧调用签名)
    static int sys_ipc_receive(TaskControlBlock* task, uint32_t cap_slot, void* msg_buf, uint32_t max_len,
                               uint32_t* out_sender_id, uint32_t timeout_ticks) {
        return sys_ipc_receive(task, cap_slot, msg_buf, max_len, out_sender_id, nullptr, timeout_ticks, 0);
    }

    // 用户态 sys_ipc_receive 系统调用处理接口 (支持 Badge 接收、Label 过滤、超时与非阻塞)
    static int sys_ipc_receive(TaskControlBlock* task, uint32_t cap_slot, void* msg_buf, uint32_t max_len,
                               uint32_t* out_sender_id = nullptr,
                               uint32_t* out_badge = nullptr,
                               uint32_t timeout_ticks = IPC_TIMEOUT_INFINITE,
                               uint32_t label_filter = 0) {
        Capability* cap = CSpace::cap_lookup(task, cap_slot);
        if (!cap || cap->type != CapType::Endpoint || !cap->rights.read) {
            return static_cast<int>(IpcStatus::NoPermission);
        }
        Endpoint* ep = static_cast<Endpoint*>(cap->object);
        if (!ep)
            return static_cast<int>(IpcStatus::Invalid);

        IpcStatus st = ep->receive(task, msg_buf, max_len, timeout_ticks, label_filter);
        if (st == IpcStatus::WouldBlock) {
            return static_cast<int>(IpcStatus::WouldBlock);
        }

        if (st == IpcStatus::Blocked) {
            // 本次调用确实把任务挂起了。注意 schedule() 只是选定下一个任务并挂起
            // PendSV，切换要等本 SVC 返回后才发生，所以此刻 ipc.sender_id 仍是上一
            // 次等待留下的残值——出参和返回值都必须推迟到 Endpoint::finish_waiter
            // 真正唤醒该任务时再写。在 IrqGuard 下安装出参指针防止抢占竞态。
            {
                IrqGuard guard;
                if (task->ipc.state == auroraos::kernel::IpcState::Receiving) {
                    task->ipc.pending_sender_id_out = out_sender_id;
                    task->ipc.pending_badge_out = out_badge;
                }
            }
            Scheduler::instance().schedule(); // 阻塞并等待发送方唤醒
            return static_cast<int>(task->ipc.status);
        }

        // 仅在消息已成功投递且 max_len 覆盖消息头时才读取 msg_buf，
        // 避免 max_len == 0 时通过旧 msg_len 解引用未经校验的用户指针。
        if (st == IpcStatus::Ok && max_len >= sizeof(auroraos::kernel::IpcRawMessage) &&
            task->ipc.msg_len >= sizeof(auroraos::kernel::IpcRawMessage) && task->ipc.msg_buf) {
            const auto* hdr = static_cast<const auroraos::kernel::IpcRawMessage*>(task->ipc.msg_buf);
            task->ipc.msg_type = static_cast<uint32_t>(hdr->msg_type);
        }

        if (st == IpcStatus::Ok) {
            if (out_sender_id) {
                *out_sender_id = task->ipc.sender_id;
            }
            if (out_badge) {
                *out_badge = task->ipc.badge;
            }
        }
        return static_cast<int>(task->ipc.status);
    }

    // 用户态 sys_ipc_reply 系统调用处理接口
    static int sys_ipc_reply(TaskControlBlock* task, uint32_t sender_id, void* reply_msg, uint32_t len) {
        IpcStatus st = Endpoint::reply(task, sender_id, reply_msg, len);
        Scheduler::instance().schedule();
        return static_cast<int>(st);
    }
};

} // namespace kernel
} // namespace auroraos

#endif // SYSCALL_IPC_HPP
