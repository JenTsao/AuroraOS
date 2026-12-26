// =============================================================================
// kernel/core/device.cpp
//
// 设备对象注册表 (DeviceRegistry) 核心实现
// =============================================================================
#include "device.hpp"
#include "../task/task.hpp"
#include <string.h>

DeviceRegistry& DeviceRegistry::instance() {
    static DeviceRegistry registry;
    return registry;
}

DeviceRegistry::DeviceRegistry() : device_count_(0) {
    for (size_t i = 0; i < MAX_DEVICES; ++i) {
        entries_[i].name[0] = '\0';
        entries_[i].device = nullptr;
        entries_[i].default_rights = 0;
        entries_[i].in_use = false;
    }
}

bool DeviceRegistry::register_device(Device* dev, uint32_t default_rights) {
    if (!dev || !dev->get_name())
        return false;

    const char* name = dev->get_name();
    size_t name_len = 0;
    while (name_len < DeviceEntry::NAME_MAX_LEN && name[name_len]) {
        name_len++;
    }

    // 拒绝空名或超长名（>= NAME_MAX_LEN）：截断会导致注册名与查找/注销名失配。
    if (name_len == 0 || name_len >= DeviceEntry::NAME_MAX_LEN)
        return false;

    {
        // 使用 IrqGuard 而非阻塞 Mutex：SYS_DEV_REGISTER 在 SVC Handler 模式下调用，
        // 若持阻塞互斥锁发生竞争将因 PendSV 无法抢占 SVC 而永久死锁。
        IrqGuard guard;

        // 1. 检查是否重名
        for (size_t i = 0; i < MAX_DEVICES; ++i) {
            if (entries_[i].in_use && strncmp(entries_[i].name, name, DeviceEntry::NAME_MAX_LEN) == 0) {
                return false; // 重复注册
            }
        }

        // 2. 查找空闲槽位
        int free_slot = -1;
        for (size_t i = 0; i < MAX_DEVICES; ++i) {
            if (!entries_[i].in_use) {
                free_slot = static_cast<int>(i);
                break;
            }
        }

        if (free_slot < 0)
            return false; // 注册表已满

        // 3. 填充设备表条目
        for (size_t j = 0; j < name_len; ++j) {
            entries_[free_slot].name[j] = name[j];
        }
        entries_[free_slot].name[name_len] = '\0';
        entries_[free_slot].device = dev;
        entries_[free_slot].default_rights = default_rights;
        entries_[free_slot].in_use = true;
        device_count_++;

        // 增加设备内核对象引用计数
        dev->retain();
    }

    // 4. 将设备挂载到 VFS /dev/<name> 路径
    char* path = dev->vfs_path_storage();
    const int cap = dev->vfs_path_capacity();
    if (5 + static_cast<int>(name_len) + 1 <= cap) {
        path[0] = '/';
        path[1] = 'd';
        path[2] = 'e';
        path[3] = 'v';
        path[4] = '/';
        for (size_t j = 0; j < name_len; ++j) {
            path[5 + j] = name[j];
        }
        path[5 + name_len] = '\0';

        bool mounted = VfsManager::instance().mount(path, dev);
        dev->mark_registered(mounted);
    }

    return true;
}

bool DeviceRegistry::unregister_device(const char* name) {
    if (!name)
        return false;

    Device* dev = nullptr;
    {
        IrqGuard guard;
        for (size_t i = 0; i < MAX_DEVICES; ++i) {
            if (entries_[i].in_use && strncmp(entries_[i].name, name, DeviceEntry::NAME_MAX_LEN) == 0) {
                dev = entries_[i].device;
                entries_[i].name[0] = '\0';
                entries_[i].device = nullptr;
                entries_[i].default_rights = 0;
                entries_[i].in_use = false;
                if (device_count_ > 0) {
                    device_count_--;
                }
                break;
            }
        }
    }

    if (!dev)
        return false;

    // 必须先从 VFS 卸载 /dev/<name> 再 release()，避免 VFS 残留悬空 VNode* (UAF)
    if (const char* vfs_path = dev->get_vfs_path()) {
        VfsManager::instance().unmount(vfs_path);
    }
    dev->mark_registered(false);
    dev->release();
    return true;
}

Device* DeviceRegistry::lookup_device(const char* name) const {
    if (!name)
        return nullptr;

    IrqGuard guard;
    for (size_t i = 0; i < MAX_DEVICES; ++i) {
        if (entries_[i].in_use && strncmp(entries_[i].name, name, DeviceEntry::NAME_MAX_LEN) == 0) {
            return entries_[i].device;
        }
    }
    return nullptr;
}

size_t DeviceRegistry::get_device_count() const {
    IrqGuard guard;
    return device_count_;
}

Device* DeviceRegistry::get_device(size_t index) const {
    IrqGuard guard;
    size_t count = 0;
    for (size_t i = 0; i < MAX_DEVICES; ++i) {
        if (entries_[i].in_use) {
            if (count == index) {
                return entries_[i].device;
            }
            count++;
        }
    }
    return nullptr;
}

void DeviceRegistry::clear() {
    Device* to_release[MAX_DEVICES]{};
    size_t n = 0;
    {
        IrqGuard guard;
        for (size_t i = 0; i < MAX_DEVICES; ++i) {
            if (entries_[i].in_use) {
                to_release[n++] = entries_[i].device;
                entries_[i].name[0] = '\0';
                entries_[i].device = nullptr;
                entries_[i].default_rights = 0;
                entries_[i].in_use = false;
            }
        }
        device_count_ = 0;
    }

    for (size_t i = 0; i < n; ++i) {
        Device* dev = to_release[i];
        if (dev) {
            if (const char* vfs_path = dev->get_vfs_path()) {
                VfsManager::instance().unmount(vfs_path);
            }
            dev->mark_registered(false);
            dev->release();
        }
    }
}

int DeviceRegistry::open_device(TaskControlBlock* task, const char* name, uint32_t dst_slot,
                                uint32_t requested_rights) {
    if (!task || !name || !auroraos::kernel::CSpace::is_valid_slot(dst_slot)) {
        return -2; // 参数无效
    }

    const bool req_r = (requested_rights & auroraos::kernel::CAP_RIGHT_READ) != 0;
    const bool req_w = (requested_rights & auroraos::kernel::CAP_RIGHT_WRITE) != 0;
    const bool req_g = (requested_rights & auroraos::kernel::CAP_RIGHT_GRANT) != 0;

    Device* dev = nullptr;
    {
        // 使用 IrqGuard 而非阻塞 Mutex：SYS_DEV_OPEN 在 SVC Handler 模式下运行，
        // 阻塞等待互斥锁会永久锁死 CPU。
        IrqGuard guard;

        const DeviceEntry* entry = nullptr;
        for (size_t i = 0; i < MAX_DEVICES; ++i) {
            if (entries_[i].in_use && strncmp(entries_[i].name, name, DeviceEntry::NAME_MAX_LEN) == 0) {
                entry = &entries_[i];
                break;
            }
        }

        if (!entry || !entry->device) {
            return -1; // 设备未找到 (ENOENT)
        }

        // 权限校验：请求权限不得超过设备注册时的 default_rights
        const bool allow_r = (entry->default_rights & auroraos::kernel::CAP_RIGHT_READ) != 0;
        const bool allow_w = (entry->default_rights & auroraos::kernel::CAP_RIGHT_WRITE) != 0;
        const bool allow_g = (entry->default_rights & auroraos::kernel::CAP_RIGHT_GRANT) != 0;

        if ((req_r && !allow_r) || (req_w && !allow_w) || (req_g && !allow_g)) {
            return -3; // 权限不足/禁止提权 (EACCES)
        }

        dev = entry->device;
        dev->retain(); // 保护 dev->open() 期间不被并发 unregister 释放
    }

    // 3. 打开设备
    int open_res = dev->open();
    if (open_res != 0) {
        dev->release();
        return -4; // 设备初始化/打开失败 (EIO)
    }

    // 4. 通过 CSpace::cap_insert 在 IrqGuard 保护下原子铸造能力并同步 occupied_mask
    auroraos::kernel::Capability cap{};
    cap.type = auroraos::kernel::CapType::Device;
    cap.object = dev;
    cap.rights.read = req_r;
    cap.rights.write = req_w;
    cap.rights.grant = req_g;
    cap.badge = 0;

    bool inserted = auroraos::kernel::CSpace::cap_insert(task, dst_slot, cap);
    dev->release(); // 释放本次查找时的临时引用（cap_insert 已单独 retain）
    return inserted ? 0 : -2;
}

int DeviceRegistry::device_read(TaskControlBlock* task, uint32_t cap_slot, char* buf, int len, int offset) {
    if (!task || !buf || len <= 0)
        return -2;

    Device* dev = nullptr;
    {
        IrqGuard guard;
        auroraos::kernel::Capability* cap = auroraos::kernel::CSpace::cap_lookup(task, cap_slot);
        if (!cap || cap->type != auroraos::kernel::CapType::Device || !cap->object) {
            return -1; // 无效能力槽位或非设备能力
        }
        if (!cap->rights.read) {
            return -3; // 无读权限
        }
        dev = static_cast<Device*>(cap->object);
        dev->retain();
    }

    int res = dev->read(buf, len, offset, nullptr);
    dev->release();
    return res;
}

int DeviceRegistry::device_write(TaskControlBlock* task, uint32_t cap_slot, const char* buf, int len, int offset) {
    if (!task || !buf || len <= 0)
        return -2;

    Device* dev = nullptr;
    {
        IrqGuard guard;
        auroraos::kernel::Capability* cap = auroraos::kernel::CSpace::cap_lookup(task, cap_slot);
        if (!cap || cap->type != auroraos::kernel::CapType::Device || !cap->object) {
            return -1; // 无效能力槽位或非设备能力
        }
        if (!cap->rights.write) {
            return -3; // 无写权限
        }
        dev = static_cast<Device*>(cap->object);
        dev->retain();
    }

    int res = dev->write(buf, len, offset, nullptr);
    dev->release();
    return res;
}

int DeviceRegistry::device_ioctl(TaskControlBlock* task, uint32_t cap_slot, int request, void* arg) {
    if (!task)
        return -2;

    Device* dev = nullptr;
    {
        IrqGuard guard;
        auroraos::kernel::Capability* cap = auroraos::kernel::CSpace::cap_lookup(task, cap_slot);
        if (!cap || cap->type != auroraos::kernel::CapType::Device || !cap->object) {
            return -1; // 无效能力槽位或非设备能力
        }
        // 设备控制（ioctl）可修改硬件状态，必须具备写权限（CAP_RIGHT_WRITE）
        if (!cap->rights.write) {
            return -3; // 无控制/写权限
        }
        dev = static_cast<Device*>(cap->object);
        dev->retain();
    }

    int res = dev->ioctl(request, arg, nullptr);
    dev->release();
    return res;
}

int DeviceRegistry::device_close(TaskControlBlock* task, uint32_t cap_slot) {
    if (!task || !auroraos::kernel::CSpace::is_valid_slot(cap_slot))
        return -2;

    Device* dev = nullptr;
    {
        IrqGuard guard;
        auroraos::kernel::Capability* cap = auroraos::kernel::CSpace::cap_lookup(task, cap_slot);
        if (!cap || cap->type != auroraos::kernel::CapType::Device) {
            return -1;
        }
        dev = static_cast<Device*>(cap->object);
        if (dev) {
            dev->retain();
        }
        auroraos::kernel::CSpace::cap_delete(task, cap_slot);
    }

    if (dev) {
        dev->close();
        dev->release();
    }
    return 0;
}
