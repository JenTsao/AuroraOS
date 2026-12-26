#include "cspace.hpp"
#include "task.hpp"

namespace auroraos {
namespace kernel {

namespace {

constexpr uint16_t kCdtNoParent = 0u;

static_assert(sizeof(Capability) == (sizeof(void*) == 4u ? 12u : 16u),
              "Capability::cdt_parent must fit in alignment padding with zero RAM overhead");

inline uint16_t encode_cdt_parent(uint32_t task_id, uint32_t slot_id) noexcept {
    return static_cast<uint16_t>(((task_id + 1u) << 4) | (slot_id & 0xFu));
}

inline uint32_t decode_cdt_task(uint16_t code) noexcept {
    return static_cast<uint32_t>(code >> 4) - 1u;
}

inline uint32_t decode_cdt_slot(uint16_t code) noexcept {
    return static_cast<uint32_t>(code & 0xFu);
}

// seL4 CDT 删除语义：删除中间节点时，将其直接子能力重新挂接到被删节点的父节点上，
// 保持派生链不断裂；若被删节点是根节点，其直接子能力提升为新根。
inline void reparent_cdt_children(uint16_t old_parent, uint16_t new_parent) noexcept {
    const int total_tasks = Scheduler::instance().get_task_count();
    for (int i = 0; i < total_tasks; ++i) {
        TaskControlBlock* t = Scheduler::instance().get_task(i);
        if (!t)
            continue;
        for (int j = 0; j < MAX_CSPACE_SLOTS; ++j) {
            Capability& c = t->security.cspace[j];
            if (c.type != CapType::Null && c.cdt_parent == old_parent) {
                c.cdt_parent = new_parent;
            }
        }
    }
}

} // namespace

bool CSpace::is_valid_slot(uint32_t slot_id) {
    return slot_id < static_cast<uint32_t>(MAX_CSPACE_SLOTS);
}

bool CSpace::is_slot_occupied(TaskControlBlock* task, uint32_t slot_id) {
    if (!task || !is_valid_slot(slot_id))
        return false;
    return (task->security.occupied_mask & (1u << slot_id)) != 0;
}

uint16_t CSpace::get_occupied_mask(TaskControlBlock* task) {
    return task ? task->security.occupied_mask : 0;
}

int CSpace::cap_alloc_slot(TaskControlBlock* task) {
    if (!task)
        return -1;

    // 硬件位图一次性寻找最低空闲槽位 (Single CTZ instruction)
    uint32_t free_mask = (~static_cast<uint32_t>(task->security.occupied_mask)) & ((1u << MAX_CSPACE_SLOTS) - 1u);
    if (free_mask == 0)
        return -1; // CSpace 已满

    return Arch::find_lowest_bit(free_mask);
}

bool CSpace::cap_insert(TaskControlBlock* task, uint32_t slot_id, const Capability& cap) {
    if (!task || !is_valid_slot(slot_id) || cap.type == CapType::Null)
        return false;

    // cspace 槽位与 occupied_mask 的修改必须原子于中断：
    // SysTick 路径（cancel_waiter → recalculate_receiver_priority）可能并发
    // 观测/修复位图，delete-then-write 中间态会造成位图与槽位不一致。
    IrqGuard guard;

    // 先 retain 新对象再 cap_delete 旧槽位：若原位替换同一对象的唯一引用，
    // 先 release 会把 ref_count 降至 0 并触发 destroy()，随后 retain 造成 UAF。
    if (cap.object) {
        cap.object->retain();
    }
    cap_delete(task, slot_id);

    task->security.cspace[slot_id] = cap;
    task->security.cspace[slot_id].cdt_parent = kCdtNoParent;
    task->security.occupied_mask |= (1u << slot_id);
    return true;
}

Capability* CSpace::cap_lookup(TaskControlBlock* task, uint32_t slot_id) {
    if (!task || !is_valid_slot(slot_id))
        return nullptr;

    // cap_lookup 带有 occupied_mask 修复副作用，且调用方随后会解引用返回的
    // Capability；SysTick 触发的 cancel_waiter 等中断路径可能并发改动 cspace。
    IrqGuard guard;

    Capability* cap = &task->security.cspace[slot_id];
    if (cap->type == CapType::Null) {
        task->security.occupied_mask &= ~(1u << slot_id);
        return nullptr;
    }

    // 确保位图状态与实际槽位一致
    task->security.occupied_mask |= (1u << slot_id);
    return cap;
}

bool CSpace::cap_delete(TaskControlBlock* task, uint32_t slot_id) {
    if (!task || !is_valid_slot(slot_id))
        return false;

    IrqGuard guard;

    Capability& cap = task->security.cspace[slot_id];
    const uint16_t deleted_code = encode_cdt_parent(task->scheduler.id, slot_id);
    const uint16_t inherited_parent = cap.cdt_parent;
    if (cap.type != CapType::Null) {
        reparent_cdt_children(deleted_code, inherited_parent);
    }
    if (cap.type != CapType::Null && cap.object) {
        if (cap.type == CapType::Endpoint) {
            Endpoint* ep = static_cast<Endpoint*>(cap.object);
            if (task->ipc.waiting_endpoint == ep) {
                ep->cancel_waiter(task, IpcStatus::NoPermission);
            }
        }
        cap.object->release();
    }
    cap.type = CapType::Null;
    cap.rights = {0, 0, 0, 0};
    cap.cdt_parent = kCdtNoParent;
    cap.badge = 0;
    cap.object = nullptr;
    task->security.occupied_mask &= ~(1u << slot_id);
    return true;
}

bool CSpace::cap_derive_internal(TaskControlBlock* task, uint32_t src_slot, uint32_t dst_slot, uint32_t rights,
                                 uint32_t badge) {
    if (!task)
        return false;

    if (!is_valid_slot(src_slot) || !is_valid_slot(dst_slot))
        return false;

    // 派生/铸造到源槽位自身会先 cap_delete 源能力再从已置空的源引用拷贝，
    // 产生"已占用但 Null"的幻影槽位；显式拒绝。
    if (src_slot == dst_slot)
        return false;

    // cspace 检查与修改必须全部处于同一 IrqGuard 内，避免检查与拷贝之间
    // src_slot 被异步撤销/删除导致写入 Null 幻影槽位（TOCTOU）。
    IrqGuard guard;

    const Capability& src_cap = task->security.cspace[src_slot];
    if (src_cap.type == CapType::Null)
        return false;

    bool req_r = rights & CAP_RIGHT_READ;
    bool req_w = rights & CAP_RIGHT_WRITE;
    bool req_g = rights & CAP_RIGHT_GRANT;

    // Privilege escalation check: requested rights must be a subset of source rights
    if ((req_r && !src_cap.rights.read) || (req_w && !src_cap.rights.write) || (req_g && !src_cap.rights.grant)) {
        return false;
    }

    // Retain before cap_delete(dst) in case dst held the only other reference to the same object
    KernelObject* obj = src_cap.object;
    const CapType src_type = src_cap.type;
    if (obj) {
        obj->retain();
    }

    // Before overwriting dst_cap, release if it holds something
    cap_delete(task, dst_slot);

    Capability& dst_cap = task->security.cspace[dst_slot];
    dst_cap.type = src_type;
    dst_cap.object = obj;
    dst_cap.rights.read = req_r;
    dst_cap.rights.write = req_w;
    dst_cap.rights.grant = req_g;
    dst_cap.cdt_parent = encode_cdt_parent(task->scheduler.id, src_slot);
    dst_cap.badge = badge; // derive: inherit, mint: new value
    task->security.occupied_mask |= (1u << dst_slot);
    return true;
}

bool CSpace::cap_derive(TaskControlBlock* task, uint32_t src_slot, uint32_t dst_slot, uint32_t rights) {
    if (!task || !is_valid_slot(src_slot))
        return false;

    IrqGuard guard;
    return cap_derive_internal(task, src_slot, dst_slot, rights, task->security.cspace[src_slot].badge);
}

bool CSpace::cap_mint(TaskControlBlock* task, uint32_t src_slot, uint32_t dst_slot, uint32_t rights, uint32_t badge) {
    return cap_derive_internal(task, src_slot, dst_slot, rights, badge);
}

bool CSpace::cap_revoke(TaskControlBlock* task, uint32_t slot_id) {
    if (!task || !is_valid_slot(slot_id))
        return false;

    // 全任务×全槽位扫描 + 位图同步必须原子于中断（DS-04/CC-08）。
    IrqGuard guard;

    Capability* src_cap = cap_lookup(task, slot_id);
    if (!src_cap || src_cap->object == nullptr)
        return false;

    KernelObject* target_obj = src_cap->object;
    const bool caller_is_root = (src_cap->cdt_parent == kCdtNoParent);
    const uint16_t root_code = encode_cdt_parent(task->scheduler.id, slot_id);
    const int total_tasks = Scheduler::instance().get_task_count();

    // 同步全部任务的位图状态，同时收集待撤销集合（零堆分配栈上位图）
    uint16_t revoke_mask[Scheduler::MAX_TASKS] = {};
    for (int i = 0; i < total_tasks && i < Scheduler::MAX_TASKS; ++i) {
        TaskControlBlock* t = Scheduler::instance().get_task(i);
        if (!t)
            continue;
        for (int j = 0; j < MAX_CSPACE_SLOTS; ++j) {
            if (t->security.cspace[j].type != CapType::Null) {
                t->security.occupied_mask |= (1u << j);
                // 种子集合：
                // 1) 任何以 (task, slot_id) 为直接父节点的派生能力；
                // 2) 若调用方自身为根能力，兼容内核直接 cap_insert 同对象的兄弟副本。
                // 若调用方为派生/被授予的子能力，严禁反向撤销父节点或无派生关系的兄弟能力。
                const Capability& c = t->security.cspace[j];
                if (c.object == target_obj && !(t == task && static_cast<uint32_t>(j) == slot_id)) {
                    if (c.cdt_parent == root_code || (caller_is_root && c.cdt_parent == kCdtNoParent)) {
                        revoke_mask[i] |= static_cast<uint16_t>(1u << j);
                    }
                }
            } else {
                t->security.occupied_mask &= ~(1u << j);
            }
        }
    }

    // 沿 CDT 向下做有界不动点传递闭包，找出全部多级后代能力
    bool changed = true;
    while (changed) {
        changed = false;
        for (int i = 0; i < total_tasks && i < Scheduler::MAX_TASKS; ++i) {
            TaskControlBlock* t = Scheduler::instance().get_task(i);
            if (!t)
                continue;
            uint32_t mask = t->security.occupied_mask & static_cast<uint32_t>(~revoke_mask[i]);
            if (t == task) {
                mask &= ~(1u << slot_id);
            }
            while (mask != 0) {
                int j = Arch::find_lowest_bit(mask);
                mask &= ~(1u << j);
                const Capability& c = t->security.cspace[j];
                if (c.object == target_obj && c.cdt_parent != kCdtNoParent) {
                    const uint32_t pt = decode_cdt_task(c.cdt_parent);
                    const uint32_t ps = decode_cdt_slot(c.cdt_parent);
                    if (pt < static_cast<uint32_t>(total_tasks) && pt < static_cast<uint32_t>(Scheduler::MAX_TASKS) &&
                        ps < static_cast<uint32_t>(MAX_CSPACE_SLOTS) &&
                        (revoke_mask[pt] & static_cast<uint16_t>(1u << ps)) != 0u) {
                        revoke_mask[i] |= static_cast<uint16_t>(1u << j);
                        changed = true;
                    }
                }
            }
        }
    }

    // 撤销全部标记槽位（保留调用方自身槽位）
    for (int i = 0; i < total_tasks && i < Scheduler::MAX_TASKS; ++i) {
        TaskControlBlock* t = Scheduler::instance().get_task(i);
        if (!t)
            continue;
        uint32_t rmask = revoke_mask[i];
        if (t == task) {
            rmask &= ~(1u << slot_id);
        }
        while (rmask != 0) {
            int j = Arch::find_lowest_bit(rmask);
            rmask &= ~(1u << j);

            Capability& c = t->security.cspace[j];
            if (c.type == CapType::Endpoint && c.object) {
                Endpoint* ep = static_cast<Endpoint*>(c.object);
                if (t->ipc.waiting_endpoint == ep) {
                    ep->cancel_waiter(t, IpcStatus::NoPermission);
                }
            }
            if (c.object) {
                c.object->release();
            }
            c.type = CapType::Null;
            c.rights = {0, 0, 0, 0};
            c.cdt_parent = kCdtNoParent;
            c.badge = 0;
            c.object = nullptr;
            t->security.occupied_mask &= ~(1u << j);
        }
    }
    return true;
}

bool CSpace::cap_grant(TaskControlBlock* src_task, TaskControlBlock* dst_task, uint32_t src_slot, uint32_t dst_slot,
                       uint32_t new_rights, uint32_t badge) {
    if (!src_task || !dst_task)
        return false;

    if (!is_valid_slot(src_slot) || !is_valid_slot(dst_slot))
        return false;

    // 同任务内跨槽授予到源槽位自身同 cap_derive_internal：先删后拷会产生
    // 幻影槽位。跨任务授予时 src/dst 分属两个 cspace，数值相等是合法的。
    if (src_task == dst_task && src_slot == dst_slot)
        return false;

    // cspace 检查与修改原子于中断，消除 TOCTOU。
    IrqGuard guard;

    const Capability& src_cap = src_task->security.cspace[src_slot];
    if (src_cap.type == CapType::Null)
        return false;

    // 转让（含同任务自授）必须持有 CAP_RIGHT_GRANT 权限：禁止绕过 grant 权限转发或改铸 badge。
    if (!src_cap.rights.grant) {
        return false;
    }

    bool req_r = new_rights & CAP_RIGHT_READ;
    bool req_w = new_rights & CAP_RIGHT_WRITE;
    bool req_g = new_rights & CAP_RIGHT_GRANT;

    // Privilege escalation check
    if ((req_r && !src_cap.rights.read) || (req_w && !src_cap.rights.write) || (req_g && !src_cap.rights.grant)) {
        return false;
    }

    KernelObject* obj = src_cap.object;
    const CapType src_type = src_cap.type;
    if (obj) {
        obj->retain();
    }

    cap_delete(dst_task, dst_slot);

    Capability& dst_cap = dst_task->security.cspace[dst_slot];
    dst_cap.type = src_type;
    dst_cap.object = obj;
    dst_cap.rights.read = req_r;
    dst_cap.rights.write = req_w;
    dst_cap.rights.grant = req_g;
    dst_cap.cdt_parent = encode_cdt_parent(src_task->scheduler.id, src_slot);
    dst_cap.badge = badge;
    dst_task->security.occupied_mask |= (1u << dst_slot);
    return true;
}

} // namespace kernel
} // namespace auroraos
