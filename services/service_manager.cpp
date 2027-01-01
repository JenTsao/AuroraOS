#include "service_manager.hpp"
#include "service_cap_broker.hpp"
#include "vfs/vfs_service.hpp"
#include "net/net_service.hpp"
#include "firewall/firewall_service.hpp"
#include "sensor/sensor_service.hpp"
#include "power/power_service.hpp"
#include "display/display_service.hpp"
#include "../kernel/task/process.hpp"
#include "../kernel/core/ipc.hpp"
#include "../kernel/core/cspace.hpp"
#include "../kernel/core/placement_new.hpp"
#include <string.h>

extern "C" void sensor_service_entry();

namespace {

// 独立隔离服务的静态不朽内核 Endpoint（placement-new 零堆存储）：
// 避免文件级全局 Endpoint 在进程退出阶段晚于函数内静态 Scheduler::instance() 析构，
// 导致 ~Endpoint()->cancel_all() 触发已析构 TaskControlBlock 的 UBSan 越界/vptr 违规。
auroraos::kernel::Endpoint& isolated_sensor_endpoint() noexcept {
    alignas(auroraos::kernel::Endpoint) static uint8_t storage[sizeof(auroraos::kernel::Endpoint)];
    static auroraos::kernel::Endpoint* ep = new (storage) auroraos::kernel::Endpoint();
    return *ep;
}

auroraos::kernel::Endpoint& isolated_display_endpoint() noexcept {
    alignas(auroraos::kernel::Endpoint) static uint8_t storage[sizeof(auroraos::kernel::Endpoint)];
    static auroraos::kernel::Endpoint* ep = new (storage) auroraos::kernel::Endpoint();
    return *ep;
}

alignas(4096) uint32_t g_isolated_sensor_stack[1024];
alignas(4096) uint8_t g_isolated_sensor_data[4096];

alignas(4096) uint32_t g_isolated_display_stack[1024];
alignas(4096) uint8_t g_isolated_display_data[4096];

void isolated_display_service_entry() {
    auroraos::display::DisplayServer::instance().run();
}

} // namespace

namespace auroraos {
namespace services {

void ServiceManager::reset() {
    for (size_t i = 0; i < MAX_SERVICES; ++i) {
        services_[i].id = ServiceId::Unknown;
        services_[i].name[0] = '\0';
        services_[i].state = ServiceState::Stopped;
        services_[i].endpoint_cap = -1;
        services_[i].restart_count = 0;
        services_[i].pid = 0;
        services_[i].endpoint = nullptr;
    }
    service_count_ = 0;
    ServiceCapBroker::instance().reset();
}

void ServiceManager::init_all_services() {
    reset();

    // 1. 初始化底层服务端实例
    vfs::VfsServer::instance().init();
    net::NetServer::instance().init();
    firewall::FirewallServer::instance().init();
    sensor_service::SensorServer::instance().init();
    power_service::PowerServer::instance().init();
    display::DisplayServer::instance().init();

    // 2. 注册服务描述符并发布端点至 ServiceRegistry
    auto& reg = ServiceRegistry::instance();

    struct InitialService {
        ServiceId id;
        const char* name;
        int default_ep;
    };

    const InitialService init_list[] = {
        {ServiceId::Vfs, "VfsService", 5},
        {ServiceId::Net, "NetService", 2},
        {ServiceId::Firewall, "FirewallService", 4},
        {ServiceId::Sensor, "SensorService", 6},
        {ServiceId::Power, "PowerService", 7},
        {ServiceId::UI, "DisplayService", 8},
    };

    service_count_ = sizeof(init_list) / sizeof(init_list[0]);
    for (size_t i = 0; i < service_count_; ++i) {
        services_[i].id = init_list[i].id;
        strncpy(services_[i].name, init_list[i].name, sizeof(services_[i].name) - 1);
        services_[i].name[sizeof(services_[i].name) - 1] = '\0';
        services_[i].endpoint_cap = init_list[i].default_ep;
        services_[i].state = ServiceState::Running;
        services_[i].restart_count = 0;
        services_[i].pid = 0;
        services_[i].endpoint = nullptr;

        reg.register_service(init_list[i].id, init_list[i].default_ep, init_list[i].name);
    }
}

bool ServiceManager::spawn_isolated_service_process(ServiceDescriptor& desc) {
    void (*entry)(void) = nullptr;
    uint32_t* stack_ptr = nullptr;
    uint32_t stack_bytes = 0;
    uintptr_t data_base = 0;
    uint32_t data_bytes = 0;
    auroraos::kernel::Endpoint* ep = nullptr;

    if (desc.id == ServiceId::Sensor) {
        entry = &sensor_service_entry;
        stack_ptr = g_isolated_sensor_stack;
        stack_bytes = sizeof(g_isolated_sensor_stack);
        data_base = reinterpret_cast<uintptr_t>(g_isolated_sensor_data);
        data_bytes = sizeof(g_isolated_sensor_data);
        ep = &isolated_sensor_endpoint();
    } else if (desc.id == ServiceId::UI) {
        entry = &isolated_display_service_entry;
        stack_ptr = g_isolated_display_stack;
        stack_bytes = sizeof(g_isolated_display_stack);
        data_base = reinterpret_cast<uintptr_t>(g_isolated_display_data);
        data_bytes = sizeof(g_isolated_display_data);
        ep = &isolated_display_endpoint();
    } else {
        return false;
    }

    // 若旧进程已终态，先安全回收其槽位
    if (desc.pid != 0u) {
        auto& pm = auroraos::kernel::ProcessManager::instance();
        if (auto* old_proc = pm.find_process(desc.pid)) {
            if (old_proc->state == auroraos::kernel::ProcessState::Running ||
                old_proc->state == auroraos::kernel::ProcessState::Created) {
                pm.terminate_process(desc.pid, 0, 0u);
            }
            pm.reclaim_process(desc.pid);
        }
        desc.pid = 0u;
    }

    TaskControlBlock* svc_task = nullptr;
    auto* proc = auroraos::kernel::ProcessManager::instance().spawn_user_process(
        desc.name, entry, stack_ptr, stack_bytes, /*stack_size_pow2=*/12u, TaskPriority::Service, data_base, data_bytes,
        /*data_size_pow2=*/12u, /*mem_quota_bytes=*/16384u, &svc_task);
    if (!proc || !svc_task) {
        desc.state = ServiceState::Error;
        return false;
    }

    // 为服务进程自身 CSpace 槽位 0 授予其 Endpoint 的读写权能，用于接收客户端 IPC 请求
    const auroraos::kernel::Capability owner_cap(auroraos::kernel::CapType::Endpoint, {true, true, false, 0},
                                                 static_cast<uint32_t>(proc->pid), ep);
    if (!auroraos::kernel::CSpace::cap_insert(svc_task, 0u, owner_cap)) {
        auroraos::kernel::ProcessManager::instance().terminate_process(proc->pid, -1, 0u);
        auroraos::kernel::ProcessManager::instance().reclaim_process(proc->pid);
        desc.state = ServiceState::Error;
        return false;
    }

    desc.pid = proc->pid;
    desc.endpoint = ep;
    desc.state = ServiceState::Running;
    return ServiceCapBroker::instance().register_endpoint(desc.id, ep, proc->pid, svc_task->scheduler.id,
                                                          desc.endpoint_cap, desc.name);
}

bool ServiceManager::init_isolated_services() {
    init_all_services();
    bool ok = true;
    for (size_t i = 0; i < service_count_; ++i) {
        if (services_[i].id == ServiceId::Sensor || services_[i].id == ServiceId::UI) {
            if (!spawn_isolated_service_process(services_[i])) {
                ok = false;
            }
        }
    }
    return ok;
}

uintptr_t ServiceManager::get_isolated_service_data_base(ServiceId id) noexcept {
    if (id == ServiceId::Sensor) {
        return reinterpret_cast<uintptr_t>(g_isolated_sensor_data);
    }
    if (id == ServiceId::UI) {
        return reinterpret_cast<uintptr_t>(g_isolated_display_data);
    }
    return 0u;
}

uint32_t ServiceManager::get_isolated_service_data_size(ServiceId id) noexcept {
    if (id == ServiceId::Sensor) {
        return static_cast<uint32_t>(sizeof(g_isolated_sensor_data));
    }
    if (id == ServiceId::UI) {
        return static_cast<uint32_t>(sizeof(g_isolated_display_data));
    }
    return 0u;
}

bool ServiceManager::start_service(ServiceId id) {
    for (size_t i = 0; i < service_count_; ++i) {
        if (services_[i].id == id) {
            services_[i].state = ServiceState::Running;
            ServiceRegistry::instance().register_service(id, services_[i].endpoint_cap, services_[i].name);
            return true;
        }
    }
    return false;
}

bool ServiceManager::stop_service(ServiceId id) {
    for (size_t i = 0; i < service_count_; ++i) {
        if (services_[i].id == id) {
            services_[i].state = ServiceState::Stopped;
            ServiceRegistry::instance().unregister_service(id);
            return true;
        }
    }
    return false;
}

bool ServiceManager::restart_service(ServiceId id) {
    for (size_t i = 0; i < service_count_; ++i) {
        if (services_[i].id == id) {
            services_[i].restart_count++;
            if (services_[i].endpoint != nullptr) {
                return spawn_isolated_service_process(services_[i]);
            }
            services_[i].state = ServiceState::Running;
            ServiceRegistry::instance().register_service(id, services_[i].endpoint_cap, services_[i].name);
            return true;
        }
    }
    return false;
}

ServiceState ServiceManager::get_service_state(ServiceId id) const {
    for (size_t i = 0; i < service_count_; ++i) {
        if (services_[i].id == id) {
            return services_[i].state;
        }
    }
    return ServiceState::Stopped;
}

const ServiceDescriptor* ServiceManager::get_service_descriptor(ServiceId id) const {
    for (size_t i = 0; i < service_count_; ++i) {
        if (services_[i].id == id) {
            return &services_[i];
        }
    }
    return nullptr;
}

bool ServiceManager::health_check() const {
    if (service_count_ == 0) {
        return false;
    }
    for (size_t i = 0; i < service_count_; ++i) {
        if (services_[i].state != ServiceState::Running) {
            return false;
        }
        if (!ServiceRegistry::instance().is_service_available(services_[i].id)) {
            return false;
        }
    }
    return true;
}

size_t ServiceManager::get_active_service_count() const {
    size_t count = 0;
    for (size_t i = 0; i < service_count_; ++i) {
        if (services_[i].state == ServiceState::Running) {
            count++;
        }
    }
    return count;
}

} // namespace services
} // namespace auroraos
