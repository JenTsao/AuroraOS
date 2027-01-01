#ifndef AURORAOS_SERVICE_MANAGER_HPP
#define AURORAOS_SERVICE_MANAGER_HPP

#include "service_registry.hpp"
#include <stdint.h>
#include <stddef.h>

namespace auroraos {
namespace kernel {
class Endpoint;
}
} // namespace auroraos

namespace auroraos {
namespace services {

// 服务运行生命周期状态
enum class ServiceState : uint8_t {
    Stopped = 0,
    Starting,
    Running,
    Error
};

struct ServiceDescriptor {
    ServiceId id = ServiceId::Unknown;
    char name[16] = {0};
    ServiceState state = ServiceState::Stopped;
    int endpoint_cap = -1;
    uint32_t restart_count = 0;
    uint16_t pid = 0;
    auroraos::kernel::Endpoint* endpoint = nullptr;
};

// 集中式微服务生命周期与健康监控管理器
class ServiceManager {
public:
    static constexpr size_t MAX_SERVICES = 8;

    static ServiceManager& instance() {
        static ServiceManager manager;
        return manager;
    }

    void init_all_services();
    // 启动隔离模式微服务：将 SensorService / DisplayService 拆分为独立 User 进程、
    // 独立 MPU 保护域与真实内核 Endpoint 能力对象。
    bool init_isolated_services();
    bool start_service(ServiceId id);
    bool stop_service(ServiceId id);
    bool restart_service(ServiceId id);

    ServiceState get_service_state(ServiceId id) const;
    const ServiceDescriptor* get_service_descriptor(ServiceId id) const;

    // 全系统服务健康诊断
    bool health_check() const;

    size_t get_active_service_count() const;
    void reset();

    // 查询隔离服务私有数据区基址与大小（供测试验证跨进程指针隔离）
    static uintptr_t get_isolated_service_data_base(ServiceId id) noexcept;
    static uint32_t get_isolated_service_data_size(ServiceId id) noexcept;

private:
    ServiceManager() {
        reset();
    }

    bool spawn_isolated_service_process(ServiceDescriptor& desc);

    ServiceDescriptor services_[MAX_SERVICES];
    size_t service_count_ = 0;
};

} // namespace services
} // namespace auroraos

#endif // AURORAOS_SERVICE_MANAGER_HPP
