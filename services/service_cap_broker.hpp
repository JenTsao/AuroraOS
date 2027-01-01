// =============================================================================
// services/service_cap_broker.hpp
//
// 内核侧服务能力与 Endpoint 代理中心（不进入 SDK 镜像，仅供服务层与加载器使用）
// 核心职责：
//   1. 将 ServiceId 绑定到真实内核 Endpoint 对象与隔离服务进程 PID
//   2. 按最小权限为客户端任务铸造带 Badge 的 CapType::Endpoint 能力槽位
//   3. 支持按服务粒度跨全部任务即时撤销客户端能力（保留服务自身拥有者槽位）
// =============================================================================
#ifndef AURORAOS_SERVICE_CAP_BROKER_HPP
#define AURORAOS_SERVICE_CAP_BROKER_HPP

#include "service_registry.hpp"
#include "../kernel/core/cspace.hpp"
#include "../kernel/core/ipc.hpp"
#include "../kernel/task/task.hpp"

namespace auroraos {
namespace services {

class ServiceCapBroker {
public:
    static constexpr size_t MAX_ENTRIES = static_cast<size_t>(ServiceId::MaxServices);

    struct Binding {
        ServiceId id{ServiceId::Unknown};
        auroraos::kernel::Endpoint* endpoint{nullptr};
        uint16_t service_pid{0};
        uint32_t owner_task_id{0xFFFFFFFFu};
        int default_cap_slot{-1};
        bool active{false};
    };

    static ServiceCapBroker& instance() noexcept {
        static ServiceCapBroker broker;
        return broker;
    }

    void reset() noexcept {
        for (size_t i = 0; i < MAX_ENTRIES; ++i) {
            bindings_[i] = Binding{};
        }
    }

    bool register_endpoint(ServiceId id, auroraos::kernel::Endpoint* ep, uint16_t service_pid, uint32_t owner_task_id,
                           int default_cap_slot, const char* name) noexcept {
        const size_t idx = static_cast<size_t>(id);
        if (id == ServiceId::Unknown || idx >= MAX_ENTRIES || ep == nullptr || default_cap_slot < 0) {
            return false;
        }
        bindings_[idx].id = id;
        bindings_[idx].endpoint = ep;
        bindings_[idx].service_pid = service_pid;
        bindings_[idx].owner_task_id = owner_task_id;
        bindings_[idx].default_cap_slot = default_cap_slot;
        bindings_[idx].active = true;

        return ServiceRegistry::instance().register_service(id, default_cap_slot, name);
    }

    void unregister_endpoint(ServiceId id) noexcept {
        const size_t idx = static_cast<size_t>(id);
        if (idx < MAX_ENTRIES) {
            bindings_[idx] = Binding{};
        }
        ServiceRegistry::instance().unregister_service(id);
    }

    [[nodiscard]] auroraos::kernel::Endpoint* get_endpoint(ServiceId id) const noexcept {
        const size_t idx = static_cast<size_t>(id);
        if (idx >= MAX_ENTRIES || !bindings_[idx].active) {
            return nullptr;
        }
        return bindings_[idx].endpoint;
    }

    [[nodiscard]] uint16_t get_service_pid(ServiceId id) const noexcept {
        const size_t idx = static_cast<size_t>(id);
        if (idx >= MAX_ENTRIES || !bindings_[idx].active) {
            return 0u;
        }
        return bindings_[idx].service_pid;
    }

    // 按最小权限向客户端任务 CSpace 授予指定服务的 Endpoint 能力（带不可伪造 badge）
    // 返回新分配的 CSpace 槽位号 [0..MAX_CSPACE_SLOTS-1]，失败返回 -1。
    [[nodiscard]] int grant_service_capability(ServiceId id, TaskControlBlock* client_task, uint32_t rights,
                                               uint32_t badge) const noexcept {
        if (!client_task) {
            return -1;
        }
        auroraos::kernel::Endpoint* ep = get_endpoint(id);
        if (!ep) {
            return -1;
        }
        const int slot = auroraos::kernel::CSpace::cap_alloc_slot(client_task);
        if (slot < 0) {
            return -1;
        }
        auroraos::kernel::CapRights cap_rights{};
        cap_rights.read = (rights & auroraos::kernel::CAP_RIGHT_READ) != 0u;
        cap_rights.write = (rights & auroraos::kernel::CAP_RIGHT_WRITE) != 0u;
        cap_rights.grant = (rights & auroraos::kernel::CAP_RIGHT_GRANT) != 0u;
        cap_rights.rsvd = 0u;

        const auroraos::kernel::Capability cap(auroraos::kernel::CapType::Endpoint, cap_rights, badge, ep);
        if (!auroraos::kernel::CSpace::cap_insert(client_task, static_cast<uint32_t>(slot), cap)) {
            return -1;
        }
        return slot;
    }

    // 跨全部任务撤销指向该服务 Endpoint 的全部客户端能力（保留服务自身拥有者任务的槽位）
    uint32_t revoke_service_capabilities(ServiceId id) const noexcept {
        const size_t idx = static_cast<size_t>(id);
        if (idx >= MAX_ENTRIES || !bindings_[idx].active || !bindings_[idx].endpoint) {
            return 0u;
        }
        const auroraos::kernel::Endpoint* target_ep = bindings_[idx].endpoint;
        const uint32_t owner_tid = bindings_[idx].owner_task_id;

        uint32_t revoked = 0u;
        Scheduler& sched = Scheduler::instance();
        const int count = sched.get_task_count();
        for (int t = 0; t < count; ++t) {
            TaskControlBlock* task = sched.get_task(t);
            if (!task || task->scheduler.state == TaskState::Unallocated || task->scheduler.id == owner_tid) {
                continue;
            }
            const uint16_t mask = auroraos::kernel::CSpace::get_occupied_mask(task);
            if (mask == 0u) {
                continue;
            }
            for (uint32_t s = 0; s < static_cast<uint32_t>(auroraos::kernel::MAX_CSPACE_SLOTS); ++s) {
                if ((mask & (1u << s)) == 0u) {
                    continue;
                }
                const auroraos::kernel::Capability* cap = auroraos::kernel::CSpace::cap_lookup(task, s);
                if (cap && cap->type == auroraos::kernel::CapType::Endpoint && cap->object == target_ep) {
                    if (auroraos::kernel::CSpace::cap_delete(task, s)) {
                        ++revoked;
                    }
                }
            }
        }
        return revoked;
    }

private:
    ServiceCapBroker() noexcept = default;
    Binding bindings_[MAX_ENTRIES]{};
};

} // namespace services
} // namespace auroraos

#endif // AURORAOS_SERVICE_CAP_BROKER_HPP
