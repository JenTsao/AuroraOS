#ifndef TASK_HPP
#define TASK_HPP

#include <stdint.h>
#include <stddef.h>
#include "../core/arch_api.hpp"        // 引入底层架构 HAL 接口
#include "../mm/memory_attributes.hpp" // 高速 RAM / DTCM / CCMRAM 属性
#include "../mm/mpu.hpp"
#include "../mm/vasp.hpp"
#include "../core/cspace.hpp"
#include "../core/ipc.hpp" // For SandboxDescriptor
#include "../core/kernel_object.hpp"
#include "../core/placement_new.hpp"

class Mutex; // 前向声明，用于优先级继承

extern "C" bool frame_scheduler_is_task_allowed(uint8_t priority);

// Weak default: no-op if watchdog_manager.hpp is not linked.
// Overridden by WatchdogManager::instance().on_schedule() when present.
void watchdog_feed(uint32_t task_priority);

// Weak default: no-op if process_timer.cpp is not linked.
// Overridden by ProcessTimerManager::instance().cleanup_task_timers() when present.
extern "C" void kernel_cleanup_task_timers(uint32_t task_id);

// Weak default: no-op if mutex subsystem is not linked.
// Overridden by kernel/core/mutex.cpp: force-releases all mutexes held by the
// task and detaches it from any mutex wait queue (termination safety cleanup).
extern "C" void kernel_release_task_mutexes(uint32_t task_id);

// Weak default: no-op if power/wakelock subsystem is not linked.
// Releases all WakeLocks held by a terminating task to prevent permanent sleep locks.
extern "C" void kernel_release_task_wakelocks(uint32_t task_id);

// Weak default: advances global tick_count / frame scheduler after Tickless sleep.
extern "C" void kernel_compensate_global_ticks(uint32_t skipped_ticks);

// Weak default: no-op if process isolation module is not linked.
// Overridden by kernel/task/process.cpp to detach exiting tasks and sync scheduler init.
extern "C" void kernel_process_on_task_exit(uint16_t pid, uint32_t task_id);
extern "C" void kernel_process_on_scheduler_init(void);

// ============================================================
// 1. 定义标准 RTOS 优先级阶梯 (0 ~ 31，数值越大，优先级越高)
//    遵循 C++ Core Guidelines Enum.3: 使用 enum class 强类型枚举
//    位图调度器单字 uint32_t 完美映射 32 级优先级，利用硬件 CLZ 单指令调度
// ============================================================
enum class TaskPriority : uint8_t {
    // ── 系统基础级 (0 ~ 7) ──────────────────────────────────
    Idle = 0,        // 最低优先级：仅供系统空闲进程与待机模式使用
    Background = 2,  // 后台低速计算、非关键日志写入、堆内存碎片整理
    Low = 4,         // 低优先级：后台扫描、离线指标汇总、数据预处理
    Maintenance = 6, // 系统维护：慢速 flash 磨损均衡、垃圾回收

    // ── 业务与交互级 (8 ~ 17) ────────────────────────────────
    Normal = 8,       // 默认业务优先级：普通前台应用、POSIX 进程、VFS 文件操作
    Service = 10,     // 系统后台服务：通知中心、电源策略管理、守护进程
    UI = 12,          // UI 渲染与图层合成：2D 渲染器、表盘动效驱动
    Interactive = 14, // 交互事件响应：触控手势滑动、按键消抖派发
    High = 16,        // 高优先级交互：Shell 终端命令行、OTA 固件通信通道

    // ── 实时驱动与外设流处理 (18 ~ 31，细分子系统硬实时响应) ─
    Net_TX = 18,  // 网络发送：lwIP 发送缓冲队列推进
    Net_RX = 20,  // 网络接收：网卡/BLE 接收数据包低延迟解包与分发
    Sensor = 24,  // 传感器采集：PPG 心率/IMU 计步/ECG/防跌倒高频流式算法
    Audio = 28,   // 音频实时流：语音采集/DAC 播报/抗爆音硬件 DMA 缓冲
    ISR_DPC = 30, // 中断延迟过程调用 (DPC) / 中断底半部快速任务化执行
    Realtime = 31 // 最高硬实时：关键安全监控 (SecurityMonitor)、系统硬实时看门狗
};

enum class TaskPrivilege : uint32_t {
    Kernel = 0,
    User = 1
};

enum class TaskState {
    Ready,
    // 保留但调度器从不赋值：运行中的任务保持 Ready 并通过「是否为
    // g_current_tcb_ptr」区分运行/就绪。仅为 procfs / security_monitor
    // 等读取方的兼容比较而保留，不要在调度逻辑中依赖该状态。
    Running,
    Sleeping,
    Blocked_On_Notify,
    Terminated,
    Suspended,
    Unallocated
};

// POSIX 标准信号定义
// 宿主环境（<signal.h>）会把这些名字定义为宏，导致 `constexpr int SIGINT = 2;`
// 被预处理器展开成 `constexpr int 2 = 2;` 语法错误，故先解除宏定义。
#ifdef SIGINT
#undef SIGINT
#endif
#ifdef SIGKILL
#undef SIGKILL
#endif
#ifdef SIGALRM
#undef SIGALRM
#endif
#ifdef SIGUSR1
#undef SIGUSR1
#endif
constexpr int SIGINT = 2;   // 中断信号 (Ctrl+C)
constexpr int SIGKILL = 9;  // 强制终止
constexpr int SIGALRM = 14; // 定时器超时报警
constexpr int SIGUSR1 = 10; // 用户自定义信号 1

using SignalHandler = void (*)(int sig);

// sigprocmask 操作常量
#ifdef SIG_BLOCK
#undef SIG_BLOCK
#endif
#ifdef SIG_UNBLOCK
#undef SIG_UNBLOCK
#endif
#ifdef SIG_SETMASK
#undef SIG_SETMASK
#endif
constexpr int SIG_BLOCK = 0;
constexpr int SIG_UNBLOCK = 1;
constexpr int SIG_SETMASK = 2;

// SA_flags (simplified for now)
// NOTE: glibc <signal.h> defines SA_RESETHAND / SA_NODEFER as macros; undefine them
// first so our own constants compile on host builds (where <signal.h> is pulled in).
#ifdef SA_RESETHAND
#undef SA_RESETHAND
#endif
#ifdef SA_NODEFER
#undef SA_NODEFER
#endif
constexpr int SA_RESETHAND = 1;
constexpr int SA_NODEFER = 2;

// NOTE: renamed from `sigaction` to avoid redefinition with the POSIX <signal.h>
// `struct sigaction` on host builds. This is our own simplified signal-action type.
struct SignalAction {
    SignalHandler sa_handler;
    uint32_t sa_mask;
    int sa_flags;
};

// 用户态信号跳板帧（压入用户态私有栈，由 SYS_SIGRETURN 校验并恢复上下文）
struct UserSignalFrame {
    static constexpr uint32_t MAGIC = 0x53494746u; // 'SIGF'
    uint32_t magic{MAGIC};
    int32_t signo{0};
    uint32_t saved_signal_mask{0};
    uintptr_t saved_pc{0};
    uintptr_t saved_lr{0};
    uintptr_t saved_arg0{0};
    uintptr_t saved_sp{0};
};

// 工具宏：用于快速操作信号掩码
#define sigaddset(mask_ptr, signo) (*(mask_ptr) |= (1U << (signo)))
#define sigdelset(mask_ptr, signo) (*(mask_ptr) &= ~(1U << (signo)))
#define sigemptyset(mask_ptr) (*(mask_ptr) = 0)
#define sigfillset(mask_ptr) (*(mask_ptr) = 0xFFFFFFFFU)
#define sigismember(mask_ptr, signo) (((*(mask_ptr)) & (1U << (signo))) != 0)

// TaskContext: Hardware & Task Execution State
struct TaskContext {
    uint32_t* stack_ptr;        // 任务当前栈顶指针（由 PendSV 保存/恢复）
    uint32_t privilege;         // 特权级 (0: Kernel, 1: User)
    void (*entry_point)();      // 任务入口函数
    int errno_val;              // 线程本地 errno
    uint32_t* stack_canary_ptr; // 指向栈底 word（stack_space[0]）
};

// SchedulerContext: Scheduling & synchronization state
struct SchedulerContext {
    TaskState state;                            // 任务状态机
    uint32_t id;                                // 任务唯一 ID
    uint32_t sleep_ticks;                       // 剩余休眠 Tick 数
    TaskPriority base_priority;                 // 基础优先级
    TaskPriority current_priority;              // 动态优先级（用于优先级继承）
    int32_t next_ready;                         // 动态优先级队列: 下一个就绪任务索引
    int32_t prev_ready;                         // 动态优先级队列: 上一个就绪任务索引
    void* held_mutexes;                         // 持有的互斥锁链表头
    Mutex* waiting_on_mutex;                    // 当前正在等待的互斥锁
    auroraos::kernel::WaitQueue* waiting_queue; // 当前所在的统一等待队列（Mutex / Semaphore / Endpoint）
    uint32_t total_runtime_ticks;               // 累计运行时间片 (Ticks)
    uint32_t total_runtime_cycles;              // 累计运行 CPU 周期 (Cycles)
    uint32_t switch_count;                      // 被调度切换选中的总次数
    uint32_t last_dispatched_cycle;             // 上次被选入运行的起始周期
};

// MemoryContext: Memory isolation state
struct MemoryContext {
    uintptr_t stack_base;                        // 栈基址（用于 MPU/MMU/Sandbox）
    uint8_t size_pow2;                           // 栈大小的 2 的幂次方（用于 MPU）
    uint8_t subregion_disable;                   // MPU 子区域禁用掩码 (SRD)
    SandboxDescriptor mpu_sandbox;               // MPU Sandbox 描述符
    uintptr_t pgdir_base;                        // 页表根目录物理基址（用于 MMU TTBR0/satp）
    auroraos::kernel::VirtualAddressSpace* vasp; // 关联的虚拟地址空间对象
};

// IpcContext: Communication state
struct IpcContext {
    auroraos::kernel::IpcState state;
    auroraos::kernel::IpcStatus status; // IPC 操作结果状态 (Ok, Timeout, WouldBlock 等)
    TaskControlBlock* blocked_next;     // IPC 端点等待队列链表
    void* msg_buf;
    void* reply_buf;
    uint32_t msg_len;
    uint32_t max_len;
    uint32_t sender_id;
    uint32_t receiver_id;
    uint32_t badge;                               // seL4 风格权能 Badge 认证标记 (防伪造)
    uint32_t msg_type;                            // 消息 Label / Protocol Type ID
    uint32_t label_filter;                        // 接收端 Label 过滤器 (0 = 接收任意消息)
    uint32_t notify_value;                        // 32 位专有通知值
    bool notify_pending;                          // 是否有未处理的通知
    auroraos::kernel::Endpoint* waiting_endpoint; // 当前正在等待的端点 (用于超时/撤销清理)

    // 【阻塞 IPC 的返回值投递】任务在 SVC 内阻塞时 PendSV 还没执行，它的异常
    // 帧仍完整留在该任务自己的栈上。ipc_ret_slot 指向该帧内"系统调用返回值
    // 寄存器"槽（Cortex-M: 硬件压栈的 r0；RV32: 保存上下文中的 a0），由各自
    // 的 SVC/trap 入口装填；终态唤醒点经 Endpoint::finish_waiter 写回真实的
    // IpcStatus，被唤醒任务看到的才是最终结果而不是一直停在 Blocked。
    // 所有权: 指向被阻塞任务自身的栈内存，阻塞期间无人改写；投递完成或本次
    // 调用并未真正挂起时必须立即置空 (Endpoint::settle_ipc_return_slot)。
    uint32_t* ipc_ret_slot;
    // 阻塞路径下推迟写出的用户出参：sender_id/badge 只有唤醒时才正确
    uint32_t* pending_sender_id_out;
    uint32_t* pending_badge_out;
};

// SecurityContext: Capability & Signal state
struct SecurityContext {
    auroraos::kernel::Capability cspace[auroraos::kernel::MAX_CSPACE_SLOTS];
    uint16_t occupied_mask;       // 16 槽位占用位图 (bit i = 1 表示 slot i 已分配/非 Null)
    uint16_t process_id; // 所属进程 ID (0 = 内核/未绑定进程；复用原有 2 字节填充，TCB 零增量)
    uint32_t pending_signals;     // 待处理信号位图
    uint32_t signal_mask;         // 被屏蔽的信号位图
    SignalAction sig_actions[16]; // 信号配置表
    // 用户态信号跳板状态（位于 TaskContext 之后，不影响 PendSV 汇编偏移）
    uintptr_t active_sig_frame_sp;      // 当前用户栈信号帧地址（0 = 无）
    uint32_t pending_user_old_mask;     // 待跳板投递前保存的旧 signal_mask
    SignalHandler pending_user_handler; // 待在非特权态执行的信号处理函数
    uint8_t pending_user_sig;           // 待跳板投递的信号号（0 = 无）
};

// TaskControlBlock: composed from modular contexts, 8-byte aligned for Cortex-M LDRD/STRD and DTCM
//
// ⚠️ PendSV 汇编 ABI（cm0plus/cm3/cm4f/cm7 的切换代码均硬编码偏移）：
//    TaskContext 必须是第二个子对象（offset 12），即 [tcb+12]=stack_ptr、
//    [tcb+16]=privilege。原因：TCB 继承 KernelObject（多态，Thread 能力指向
//    TCB，见 wifi_monitor_task 的 cap_insert）→ 按 Itanium ABI 主基类规则，
//    动态基类 KernelObject 携带 vptr 占据 offset 0，非动态的 TaskContext 被
//    排在其后。历史包袱：旧汇编硬编码 [tcb+0]/[tcb+4]，恰逢把 vptr 当
//    stack_ptr 读、把 ObjectType 字节当 privilege 读——单任务路径（lm3s）
//    侥幸不崩，Cortex-M7 多任务轮转实测把虚表指针当栈顶恢复 → INVSTATE
//    HardFault。现由下方 static_assert 在编译期锁定该契约。
struct alignas(8) TaskControlBlock : public TaskContext, public auroraos::kernel::KernelObject {
    TaskControlBlock()
        : TaskContext{}, auroraos::kernel::KernelObject(auroraos::kernel::ObjectType::Task), scheduler{}, memory{},
          ipc{}, security{} {}

    SchedulerContext scheduler;
    MemoryContext memory;
    IpcContext ipc;
    SecurityContext security;

    static constexpr int NUM_SIG_ACTIONS = 16;

protected:
    void destroy() override;
};

// PendSV 汇编硬编码 [rN, #12] 读 stack_ptr、[rN, #16] 读 privilege（vptr+KernelObject 占据低 12 字节）；
#if !defined(ARCH_AARCH64) && !defined(AURORA_HOST_TEST)
static_assert(sizeof(uint32_t*) == 4, "PendSV requires 4-byte pointer at offset 0");
static_assert(offsetof(TaskContext, privilege) == 4, "TaskContext 内部: privilege 应位于 offset 4");
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof" // TCB 非标准布局，GCC 支持该 offsetof 用法
static_assert(offsetof(TaskControlBlock, stack_ptr) == 12,
              "PendSV LDR [rx, #12] expects stack_ptr at TCB offset 12 (vptr + KernelObject occupy the low bytes)");
static_assert(offsetof(TaskControlBlock, privilege) == 16, "PendSV LDR [rx, #16] expects privilege at TCB offset 16");
#pragma GCC diagnostic pop
#endif

// 前向声明：供 PendSV 汇编读取的两个全局 TCB 指针
// 遵循 I.2: 最小化非 const 全局变量，此处为架构必需
extern "C" {
extern TaskControlBlock* volatile g_current_tcb_ptr;
extern TaskControlBlock* volatile g_next_tcb_ptr;
extern volatile uint32_t g_switch_start_cycle;
}

// ============================================================
// RAII 临界区保护守卫 (IrqGuard)
// 在 Cortex-M3/M4/M4F 上利用 BASEPRI 进行阈值掩蔽 (仅屏蔽普通中断，保留硬实时中断)；
// 在 Cortex-M0+ 上利用 PRIMASK 全局关中断；在 RISC-V/AArch64 上利用 mstatus/daif 保存恢复。
// ============================================================
struct IrqGuard {
    uint32_t saved_flags_;

    IrqGuard() {
        saved_flags_ = Arch::irq_save();
    }

    ~IrqGuard() {
        Arch::irq_restore(saved_flags_);
    }

    IrqGuard(const IrqGuard&) = delete;
    IrqGuard& operator=(const IrqGuard&) = delete;
};

class alignas(8) Scheduler {
public:
    // 栈水印哨兵值。0xDEADBEEF 是业界主流调试哨兵：字节序无关、人眼可识别、便于 Crash dump 判读
    static constexpr uint32_t STACK_CANARY = 0xDEADBEEFu;

#ifdef CONFIG_MAX_TASKS
    static constexpr int MAX_TASKS = CONFIG_MAX_TASKS;
#else
    static constexpr int MAX_TASKS = 16;
#endif

    // Mutex / Semaphore 的 wait_mask_ 是 uint32_t 位掩码，按 task id 索引
    // （见 kernel/core/mutex.hpp、kernel/core/semaphore.hpp 中的 `1U << id`）。
    // 超过 32 时移位将越出掩码宽度，导致优先级继承(PIP)计数被静默破坏。
    // Kconfig 中已用 range 1..32 约束；此处作为第二道防线，覆盖所有
    // 未经过 genconfig 的构建路径（外部 -D、手写测试编译等）。
    static_assert(MAX_TASKS <= 32, "MAX_TASKS must be <= 32: Mutex/Semaphore wait_mask_ is uint32_t");
    static_assert(MAX_TASKS >= 1, "MAX_TASKS must be >= 1");

#ifdef CONFIG_TICK_RATE_HZ
    static constexpr uint32_t TICK_RATE_HZ = CONFIG_TICK_RATE_HZ;
#else
    static constexpr uint32_t TICK_RATE_HZ = 1000;
#endif

    static constexpr int get_max_tasks() {
        return MAX_TASKS;
    }

    static constexpr uint32_t get_tick_rate_hz() {
        return TICK_RATE_HZ;
    }

    // 单例：遵循 I.3，避免多实例造成调度器状态不一致
    static Scheduler& instance() {
        static Scheduler sched;
        return sched;
    }

    void init() {
        task_count = 0;
        started_ = false;
        ready_bitmask = 0;
        for (uint32_t i = 0; i < NUM_PRIORITIES; i++)
            ready_head[i] = -1;
        for (int i = 0; i < MAX_TASKS; i++) {
            tasks[i].scheduler.next_ready = -1;
            tasks[i].scheduler.prev_ready = -1;
            tasks[i].scheduler.state = TaskState::Unallocated;
            tasks[i].scheduler.total_runtime_ticks = 0;
            tasks[i].scheduler.total_runtime_cycles = 0;
            tasks[i].scheduler.switch_count = 0;
            tasks[i].scheduler.last_dispatched_cycle = 0;
        }
        total_switches_ = 0;
        active_ticks_ = 0;
        idle_ticks_ = 0;
        // 复位当前/下一任务指针：init() 语义是回到未启动的初始态，此时不应存在
        // 「正在运行的任务」。若不清理，g_current_tcb_ptr 会残留上一个调度周期
        // 选中的 TCB 槽位地址；配合下面 tasks[] 被重置为 Unallocated，后续 schedule()
        // 会用这个悬空 id 参与任务选择，导致时间片轮转与切换计数出现非确定性偏差。
        // 目标侧 start() 会在跳转第一个任务前显式给这两个指针赋值，故此处清零安全。
        g_current_tcb_ptr = nullptr;
        g_next_tcb_ptr = nullptr;
        kernel_process_on_scheduler_init();
    }

    void push_ready(uint32_t task_index) {
        IrqGuard guard;
        if (task_index >= MAX_TASKS)
            return; // 运行时越界保护
        TaskControlBlock& tcb = tasks[task_index];
        // 防御重复入队：已在就绪链表中的任务再次 push_ready 会制造自环并截断同级队列。
        if (tcb.scheduler.next_ready != -1 || tcb.scheduler.prev_ready != -1)
            return;
        uint8_t prio = static_cast<uint8_t>(tcb.scheduler.current_priority);
        if (prio >= NUM_PRIORITIES) {
            prio = static_cast<uint8_t>(NUM_PRIORITIES - 1);
        }
        int32_t head = ready_head[prio];

        if (head == -1 || head < 0 || head >= MAX_TASKS) {
            ready_head[prio] = task_index;
            tcb.scheduler.next_ready = task_index;
            tcb.scheduler.prev_ready = task_index;
            ready_bitmask |= (1u << prio);
        } else {
            TaskControlBlock& head_tcb = tasks[head];
            int32_t tail = head_tcb.scheduler.prev_ready;
            // 防御：位图/链表头不一致时（prev_ready 失效）把队列重建为
            // [head, new_task] 两元素环，避免以 tasks[-1] 越界访问破坏内核内存。
            if (tail < 0 || tail >= MAX_TASKS) {
                head_tcb.scheduler.next_ready = static_cast<int32_t>(task_index);
                head_tcb.scheduler.prev_ready = static_cast<int32_t>(task_index);
                tcb.scheduler.prev_ready = static_cast<int32_t>(head);
                tcb.scheduler.next_ready = static_cast<int32_t>(head);
                return;
            }
            TaskControlBlock& tail_tcb = tasks[tail];

            tail_tcb.scheduler.next_ready = task_index;
            tcb.scheduler.prev_ready = tail;
            tcb.scheduler.next_ready = head;
            head_tcb.scheduler.prev_ready = task_index;
        }
    }

    void remove_ready(uint32_t task_index) {
        IrqGuard guard;
        if (task_index >= MAX_TASKS)
            return; // 运行时越界保护
        TaskControlBlock& tcb = tasks[task_index];
        uint8_t prio = static_cast<uint8_t>(tcb.scheduler.current_priority);
        if (prio >= NUM_PRIORITIES) {
            prio = static_cast<uint8_t>(NUM_PRIORITIES - 1);
        }

        if (tcb.scheduler.next_ready == -1)
            return; // Not in queue

        const int32_t prev = tcb.scheduler.prev_ready;
        const int32_t next = tcb.scheduler.next_ready;
        if (static_cast<uint32_t>(next) == task_index || next < 0 || next >= MAX_TASKS) {
            // Only element (or corrupt next_ready fallback)
            ready_head[prio] = -1;
            ready_bitmask &= ~(1u << prio);
        } else if (prev < 0 || prev >= MAX_TASKS) {
            // 防御（与 push_ready 对称）：prev_ready 越界时避免 tasks[prev] 越界写，
            // 按单元素环 [next] 重建兜底。
            tasks[next].scheduler.next_ready = next;
            tasks[next].scheduler.prev_ready = next;
            ready_head[prio] = next;
        } else {
            tasks[prev].scheduler.next_ready = next;
            tasks[next].scheduler.prev_ready = prev;
            if (ready_head[prio] == static_cast<int32_t>(task_index)) {
                ready_head[prio] = next;
            }
        }
        tcb.scheduler.next_ready = -1;
        tcb.scheduler.prev_ready = -1;
    }

    // 把任意 TaskPriority 钳制到 [0, NUM_PRIORITIES-1]，保证 current_priority
    // 与 ready_head[] / ready_bitmask 的桶索引恒等（push/remove_ready 也按此钳制）。
    static constexpr TaskPriority clamp_priority(TaskPriority prio) {
        return static_cast<uint8_t>(prio) >= NUM_PRIORITIES ? static_cast<TaskPriority>(NUM_PRIORITIES - 1) : prio;
    }

    void set_task_state(uint32_t id, TaskState new_state) {
        IrqGuard guard;
        if (id >= MAX_TASKS || id >= task_count)
            return;
        TaskControlBlock& tcb = tasks[id];
        if (tcb.scheduler.state == new_state)
            return;
        // 终态/未分配保护：严禁将已终止或未分配槽位复活回 Ready/Sleeping/Suspended，
        // 避免资源已释放的僵尸任务重新入队执行（UAF/状态机破坏）。
        if (tcb.scheduler.state == TaskState::Terminated || tcb.scheduler.state == TaskState::Unallocated)
            return;

        if (tcb.scheduler.state == TaskState::Ready) {
            remove_ready(id);
        }
        tcb.scheduler.state = new_state;
        if (new_state == TaskState::Ready) {
            push_ready(id);
        }
    }

    void set_task_priority(uint32_t id, TaskPriority new_prio) {
        IrqGuard guard;
        if (id >= MAX_TASKS || id >= task_count)
            return;
        new_prio = clamp_priority(new_prio);
        TaskControlBlock& tcb = tasks[id];
        if (tcb.scheduler.current_priority == new_prio)
            return;

        bool was_ready = (tcb.scheduler.state == TaskState::Ready);
        if (was_ready) {
            remove_ready(id);
        }
        tcb.scheduler.current_priority = new_prio;
        // 只要任务仍链接在等待队列就重排（含 tick 超时置 Ready 但尚未摘链的
        // 残影条目）；重排幂等，宁可多排不可失序，否则 dequeue_matching_*
        // 可能按错误顺序取到任务。
        if (tcb.scheduler.waiting_queue != nullptr) {
            tcb.scheduler.waiting_queue->on_priority_changed(&tcb);
        }
        if (was_ready) {
            push_ready(id);
        }
    }

    // 创建任务时指定优先级（默认 Normal），遵循 F.15: 提供具名参数
    // 返回值：成功时返回新任务的 TCB 指针（供调用方获取其真实句柄，
    // 例如 lwIP sys_thread_new() 需要返回"新创建线程"而非当前线程的句柄）；
    // 任务表已满（达到 MAX_TASKS）时返回 nullptr，调用方必须检查该返回值，
    // 不能像过去那样静默吞掉创建失败。
    TaskControlBlock* create_task(void (*task_entry)(void), uint32_t* stack_space, uint32_t stack_size,
                                  TaskPriority prio = TaskPriority::Normal, uint8_t size_pow2 = 0,
                                  TaskPrivilege priv = TaskPrivilege::Kernel,
                                  uint8_t subregion_disable = 0) { // 默认为内核特权
        // 在开中断的线程上下文回收之前由 ISR/terminate_task 延迟排队的虚拟地址空间对象
        reclaim_deferred_vasp();

        IrqGuard guard;

        int free_idx = -1;
        for (int i = 0; i < MAX_TASKS; i++) {
            if (tasks[i].scheduler.state == TaskState::Unallocated) {
                free_idx = i;
                break;
            }
            // 惰性回收：终止路径（terminate_task）只做资源释放并保留
            // Terminated 状态供观察；槽位在此处真正回到可分配池。
            // 仅当 TCB 已无外部引用（ref_count 只剩调度器表自身持有的 1）时
            // 才可复用：其他任务的 Thread 能力仍指向该 TCB 时，placement new
            // 会把 ref_count 重置为 1 而丢失其记账，令这些能力在复用后指向
            // 一个毫不相关的新任务（UAF/权限混淆）。此类槽位保持 Terminated
            // 延迟回收，直至能力被撤销。
            if (tasks[i].scheduler.state == TaskState::Terminated && tasks[i].get_ref_count() <= 1) {
                free_task(&tasks[i]);
                free_idx = i;
                break;
            }
        }
        if (free_idx == -1)
            return nullptr; // No free slots

        if (static_cast<uint32_t>(free_idx) >= task_count) {
            task_count = free_idx + 1; // Update high-water mark
        }

        TaskControlBlock& tcb = tasks[free_idx];
        // Note: KernelObject ref_count is already 1 upon creation/allocation if we construct it,
        // but since this is a statically allocated array, we must re-initialize its KernelObject state.
        new (&tcb) TaskControlBlock();

        tcb.scheduler.id = free_idx;
        tcb.scheduler.state = TaskState::Ready;
        tcb.scheduler.sleep_ticks = 0;
        tcb.scheduler.base_priority = clamp_priority(prio);
        tcb.scheduler.current_priority = clamp_priority(prio);
        tcb.entry_point = task_entry;
        tcb.privilege = static_cast<uint32_t>(priv);
        tcb.memory.stack_base = reinterpret_cast<uintptr_t>(stack_space);
        tcb.memory.size_pow2 = size_pow2;

        // 如果未显式指定 SRD 掩码，且区域 >= 256 字节，自动计算最佳 SRD 子区掩码 (禁用底部 sub-region 0 充当硬件栈哨兵)
        if (subregion_disable == 0 && size_pow2 >= 8) {
            subregion_disable = MPU::calculate_stack_srd_mask(stack_size, size_pow2, /*enable_guard_subregion=*/true);
        }
        tcb.memory.subregion_disable = subregion_disable;
        tcb.memory.pgdir_base = 0;
        tcb.memory.vasp = nullptr;

        tcb.memory.mpu_sandbox.stack_base = tcb.memory.stack_base;
        tcb.memory.mpu_sandbox.size_pow2 = size_pow2;
        tcb.memory.mpu_sandbox.subregion_disable = subregion_disable;
        tcb.memory.mpu_sandbox.version = 1;
        tcb.memory.mpu_sandbox.seal();

        tcb.scheduler.next_ready = -1;
        tcb.scheduler.prev_ready = -1;
        tcb.scheduler.total_runtime_ticks = 0;
        tcb.scheduler.total_runtime_cycles = 0;
        tcb.scheduler.switch_count = 0;
        tcb.scheduler.last_dispatched_cycle = 0;

        // 初始化任务通知与信号管理
        tcb.ipc.notify_value = 0;
        tcb.ipc.notify_pending = false;

        tcb.security.pending_signals = 0;
        tcb.security.signal_mask = 0; // 默认不屏蔽
        tcb.security.active_sig_frame_sp = 0;
        tcb.security.pending_user_old_mask = 0;
        tcb.security.pending_user_handler = nullptr;
        tcb.security.pending_user_sig = 0;
        for (int i = 0; i < TaskControlBlock::NUM_SIG_ACTIONS; i++) {
            tcb.security.sig_actions[i].sa_handler = nullptr;
            tcb.security.sig_actions[i].sa_mask = 0;
            tcb.security.sig_actions[i].sa_flags = 0;
        }
        tcb.scheduler.held_mutexes = nullptr;
        tcb.scheduler.waiting_on_mutex = nullptr;
        tcb.scheduler.waiting_queue = nullptr;

        tcb.errno_val = 0; // 初始化线程本地 errno

        // 初始化 IPC 与 CSpace
        tcb.ipc.state = auroraos::kernel::IpcState::Ready;
        tcb.ipc.status = auroraos::kernel::IpcStatus::Ok;
        tcb.ipc.blocked_next = nullptr;
        tcb.ipc.waiting_endpoint = nullptr;
        // 复用槽位时必须丢弃上一个任务遗留的返回槽/出参指针，否则新任务会被
        // 写入前一个任务已失效的栈帧。
        tcb.ipc.ipc_ret_slot = nullptr;
        tcb.ipc.pending_sender_id_out = nullptr;
        tcb.ipc.pending_badge_out = nullptr;
        tcb.ipc.badge = 0;
        tcb.ipc.msg_type = 0; // raw/untyped
        tcb.ipc.label_filter = 0;
        tcb.security.occupied_mask = 0;
        tcb.security.process_id = 0;
        for (int i = 0; i < auroraos::kernel::MAX_CSPACE_SLOTS; i++) {
            tcb.security.cspace[i].type = auroraos::kernel::CapType::Null;
            tcb.security.cspace[i].rights = {0, 0, 0, 0};
            tcb.security.cspace[i].badge = 0;
            tcb.security.cspace[i].object = nullptr;
        }

        // 【栈水印】在栈底（数组首元素，栈向下增长所以首地址 = 最低地址）先写哨兵再发布指针
        if (stack_space != nullptr) {
            *stack_space = STACK_CANARY;
        }
        tcb.stack_canary_ptr = stack_space; // stack_space[0] = 栈底

        // 调用 HAL 接口完成 Cortex-M4 栈帧伪造，与具体架构解耦
        tcb.stack_ptr = Arch::init_thread_stack(task_entry, stack_space, stack_size);
        push_ready(free_idx);
        return &tcb;
    }

    // ========================================================
    // 【核心改造】调度器在任务切换时，自动检查并分发待处理信号
    // ========================================================
    void dispatch_signals(TaskControlBlock* tcb) {
        if (!tcb || tcb->security.pending_signals == 0)
            return;

        IrqGuard guard; // 防止与 ISR / 重入的 schedule() 对信号队列的并发访问

        if (tcb->scheduler.state == TaskState::Terminated || tcb->scheduler.state == TaskState::Unallocated)
            return;

        // SIGKILL 具有最高优先级且不可屏蔽：必须优先于 1..8 号信号处理，
        // 防止 SIGINT 等自定义 handler 阻塞/死循环导致 SIGKILL 被绕过或丢失。
        if (tcb->security.pending_signals & (1U << SIGKILL)) {
            tcb->security.pending_signals &= ~(1U << SIGKILL);
            terminate_task(tcb->scheduler.id);
            return;
        }

        // 快速检测：是否有未屏蔽的可处理信号
        uint32_t actionable = tcb->security.pending_signals & ~(tcb->security.signal_mask);
        if (!actionable)
            return;

        // 逐位消费而非一次性清零 pending_signals：开中断执行 handler 期间
        // 新到达或尚未处理的信号仍保留在位图中，不因嵌套调度/终止而丢失。
        for (int sig = 1; sig < TaskControlBlock::NUM_SIG_ACTIONS; sig++) {
            if (tcb->scheduler.state == TaskState::Terminated || tcb->scheduler.state == TaskState::Unallocated)
                return;
            if (tcb->security.pending_signals & (1U << SIGKILL)) {
                tcb->security.pending_signals &= ~(1U << SIGKILL);
                terminate_task(tcb->scheduler.id);
                return;
            }
            if (!(tcb->security.pending_signals & (1U << sig)))
                continue;
            if (sigismember(&tcb->security.signal_mask, sig))
                continue;

            tcb->security.pending_signals &= ~(1U << sig);

            SignalAction action = tcb->security.sig_actions[sig];
            if (action.sa_handler) {
                uint32_t old_mask = tcb->security.signal_mask;
                tcb->security.signal_mask |= action.sa_mask;

                if (!(action.sa_flags & SA_NODEFER)) {
                    sigaddset(&tcb->security.signal_mask, sig);
                }

                if (action.sa_flags & SA_RESETHAND) {
                    tcb->security.sig_actions[sig].sa_handler = nullptr;
                }

                // 纵深防御（P0）：dispatch_signals 运行在特权/Handler 上下文，
                // 绝不允许直接以特权态调用 User 任务的任意函数指针。
                // 对 User 任务仅安全暂存待投递信号信息，由异常/SVC 返回路径经
                // SignalTrampoline 压入用户栈并在非特权态执行 + SYS_SIGRETURN 恢复。
                if (tcb->privilege == static_cast<uint32_t>(TaskPrivilege::User)) {
                    if (tcb->security.active_sig_frame_sp == 0u && tcb->security.pending_user_sig == 0u) {
                        tcb->security.pending_user_sig = static_cast<uint8_t>(sig);
                        tcb->security.pending_user_handler = action.sa_handler;
                        tcb->security.pending_user_old_mask = old_mask;
                        // 一次仅暂存一个用户态信号，其余信号保留在 pending_signals 待 sigreturn 后继续投递
                        return;
                    }
                    // 当前已在用户态信号执行中：放回 pending_signals 并恢复掩码，待 sigreturn 后投递
                    tcb->security.pending_signals |= (1U << sig);
                    tcb->security.signal_mask = old_mask;
                    return;
                }

                // 调用 handler 时开中断，执行完毕后恢复中断
                Arch::irq_restore(guard.saved_flags_);
                action.sa_handler(sig);
                guard.saved_flags_ = Arch::irq_save();

                // handler 执行期间任务可能已被终止或槽位回收，不得再改写其 signal_mask
                if (tcb->scheduler.state == TaskState::Terminated || tcb->scheduler.state == TaskState::Unallocated)
                    return;

                tcb->security.signal_mask = old_mask;
            }
        }
    }

    void signal_dispatch(TaskControlBlock* tcb) {
        dispatch_signals(tcb);
    }

    bool send_signal(uint32_t target_id, int sig) {
        // 信号位图处理范围与 dispatch_signals / sig_actions[16] 对齐：
        // 16..31 的信号无处理槽位，置位后会被 dispatch 整体清空而静默丢失。
        if (target_id >= task_count || sig <= 0 || sig >= 16)
            return false;
        IrqGuard guard;
        TaskControlBlock& target = tasks[target_id];
        if (target.scheduler.state == TaskState::Terminated || target.scheduler.state == TaskState::Unallocated)
            return false;

        target.security.pending_signals |= (1U << sig);
        if (target.scheduler.state == TaskState::Sleeping) {
            target.scheduler.sleep_ticks = 0;
            set_task_state(target.scheduler.id, TaskState::Ready);
        } else if (target.scheduler.state == TaskState::Suspended && sig == SIGKILL) {
            // SIGKILL 必须能终止无限期阻塞在 Mutex/Semaphore 等 WaitQueue 上的 Suspended 任务：
            // 先从等待队列安全解链，再唤醒进入 Ready 让 dispatch_signals 执行终止与资源清理。
            if (target.scheduler.waiting_queue != nullptr) {
                target.scheduler.waiting_queue->remove(&target);
                target.scheduler.waiting_queue = nullptr;
            }
            target.scheduler.waiting_on_mutex = nullptr;
            set_task_state(target.scheduler.id, TaskState::Ready);
        } else if (target.scheduler.state == TaskState::Blocked_On_Notify) {
            if (target.ipc.waiting_endpoint != nullptr) {
                // 任务正阻塞在 Endpoint 等待队列上：必须经由 cancel_waiter
                // 摘除队列节点并复位 ipc 状态，否则产生幽灵队列条目
                // （重入队自环 → cancel_all 死循环），且调用方拿到错误状态。
                // 信号保持 pending，任务恢复运行后由 dispatch_signals 处理。
                target.ipc.waiting_endpoint->cancel_waiter(&target, auroraos::kernel::IpcStatus::Interrupted);
            } else {
                // 纯任务通知等待（TaskNotify::take），无端点状态需要清理
                set_task_state(target.scheduler.id, TaskState::Ready);
            }
        }
        return true;
    }

    // =========================================================================
    // 任务自愿降级（进入用户态）
    // 关闭中断，原子更新 TCB 记录与硬件 CONTROL 寄存器，然后恢复中断。
    // 消除上下文切换时的竞争状态。
    // =========================================================================
    void drop_self_privilege() {
        {
            IrqGuard guard;
            if (!g_current_tcb_ptr)
                return;
            g_current_tcb_ptr->privilege = 1; // 1 = User privilege
        }
        // 必须在 IrqGuard 恢复 BASEPRI/PRIMASK 后再执行 CONTROL.nPRIV=1：
        // ARMv6-M/ARMv7-M 在非特权线程态写 BASEPRI/PRIMASK 会被硬件静默忽略，
        // 在临界区内降权会导致系统中断永久锁死。若两步之间发生 PendSV 切换，
        // 恢复时 PendSV 会按 tcb.privilege=1 进入非特权态，随后的 msr 为无害 NOP。
        Arch::set_privilege(1);
    }

    // =========================================================================
    // 基于优先级的抢占式调度算法 — O(1) 动态优先级队列
    //
    // 阶段一: 从 ready_bitmask 快速定位最高优先级
    // 阶段二: 时间片轮转
    // 阶段三: 发起上下文切换
    // =========================================================================
    void schedule() {
        if (!started_ || task_count <= 1)
            return;

        g_switch_start_cycle = Arch::get_cycle();

        uint32_t current_task_id = g_current_tcb_ptr ? g_current_tcb_ptr->scheduler.id : 0;

        // 【安全信号拦截点】
        dispatch_signals(&tasks[current_task_id]);

        // 将“队首轮转 + 最高优先级检索 + Ready 状态校验 + 运行周期记账 + PendSV 悬挂”
        // 纳入同一个临界区，防止 Thread-mode 调用者在多段锁间隙被 SysTick 抢占后，
        // 恢复时仍携带陈旧的 next_task 触发对已睡眠/已终止任务的错误切换。
        uint32_t watchdog_prio = 0;
        {
            IrqGuard guard;

            // 【修复 BUG #3】检查当前任务是否已被 dispatch_signals 终止（如 SIGKILL）。
            // 若已终止，跳过时间片轮转（轮转会访问已终止任务的链表指针，虽然不会崩溃但
            // 属于不安全的代码路径），直接进入任务选择。
            bool current_terminated = (tasks[current_task_id].scheduler.state == TaskState::Terminated);

            if (!current_terminated) {
                // ── 时间片轮转：如果当前任务仍然就绪且处于队首，将其移至队尾
                if (tasks[current_task_id].scheduler.state == TaskState::Ready) {
                    uint8_t p = static_cast<uint8_t>(tasks[current_task_id].scheduler.current_priority);
                    if (ready_head[p] == static_cast<int32_t>(current_task_id)) {
                        ready_head[p] = tasks[current_task_id].scheduler.next_ready;
                    }
                }
            }

            // ── O(1) 寻找最高可运行优先级（硬件 CLZ 指令加速） ──
            uint32_t next_task = current_task_id;
            bool found_allowed = false;
            uint32_t mask = ready_bitmask;
            while (mask != 0) {
                int p = Arch::find_highest_bit(mask);
                // 队头一致性校验：位图置位但队头无效（历史撕裂残留/越界）时跳过
                // 该优先级。g_next_tcb_ptr 会被 PendSV 原样加载 [tcb+12] 当作 PSP，
                // 野索引意味着任意内存破坏，宁可本轮不切换也不能选中野 TCB。
                const int32_t head = ready_head[p];
                if (head >= 0 && static_cast<uint32_t>(head) < task_count &&
                    tasks[head].scheduler.state == TaskState::Ready && frame_scheduler_is_task_allowed(p)) {
                    next_task = static_cast<uint32_t>(head);
                    found_allowed = true;
                    break;
                }
                mask &= ~(1u << p);
            }

            // ── 一级兜底：若帧感知拦截了所有优先级（含当前低优任务自身被拦截或已阻塞），退回到 Idle ──
            const bool current_disallowed = !found_allowed && !frame_scheduler_is_task_allowed(static_cast<uint8_t>(
                                                                  tasks[current_task_id].scheduler.current_priority));
            if (!found_allowed && (tasks[current_task_id].scheduler.state != TaskState::Ready || current_disallowed)) {
                const int32_t idle_head = ready_head[0];
                if ((ready_bitmask & (1u << 0)) && idle_head >= 0 && static_cast<uint32_t>(idle_head) < task_count &&
                    tasks[idle_head].scheduler.state == TaskState::Ready) {
                    next_task = static_cast<uint32_t>(idle_head);
                }
            }

            // ── 【修复 BUG #2】二级兜底：确保选中的任务确实处于 Ready 状态 ──
            if (tasks[next_task].scheduler.state != TaskState::Ready) {
                uint32_t mask_fallback = ready_bitmask;
                while (mask_fallback != 0) {
                    int p = Arch::find_highest_bit(mask_fallback);
                    // 验证该优先级的队首任务确实处于 Ready
                    uint32_t candidate = ready_head[p];
                    // 防御：位图与队头失配（candidate 无效）时跳过该优先级，
                    // 避免下方 tasks[candidate] 越界访问。
                    if (candidate >= static_cast<uint32_t>(task_count)) {
                        mask_fallback &= ~(1u << p);
                        continue;
                    }
                    if (candidate < task_count && tasks[candidate].scheduler.state == TaskState::Ready) {
                        next_task = candidate;
                        goto found_ready; // 跳出双层搜索
                    }
                    // 队头不可用，扫描该优先级链表。
                    // next_ready 为 int32_t：被破坏为 -2 等负值时转为 uint32_t 不等于
                    // 0xFFFFFFFF，故必须显式校验 iter < task_count 防越界；另以
                    // MAX_TASKS 步数上限防御不经过队头的损坏子环导致的死循环。
                    if (tasks[candidate].scheduler.next_ready != -1) {
                        uint32_t iter = static_cast<uint32_t>(tasks[candidate].scheduler.next_ready);
                        uint32_t steps = 0;
                        while (iter < task_count && iter != static_cast<uint32_t>(ready_head[p]) &&
                               steps < static_cast<uint32_t>(MAX_TASKS)) {
                            if (tasks[iter].scheduler.state == TaskState::Ready) {
                                next_task = iter;
                                goto found_ready;
                            }
                            iter = static_cast<uint32_t>(tasks[iter].scheduler.next_ready);
                            ++steps;
                        }
                    }
                    mask_fallback &= ~(1u << p);
                }
            found_ready:;
            }

            // 确保被选中的任务处于就绪态；如果当前任务已阻塞且无可用任务，尝试切换至 Idle 任务
            if (tasks[next_task].scheduler.state != TaskState::Ready) {
                if (task_count > 0 && tasks[0].scheduler.state == TaskState::Ready) {
                    next_task = 0;
                }
            }

            // ── 上下文切换与运行周期记账（无符号模减天然兼容 32 位 DWT_CYCCNT 回绕）──
            uint32_t now_cycle = Arch::get_cycle();
            if (g_current_tcb_ptr && g_current_tcb_ptr->scheduler.last_dispatched_cycle != 0) {
                g_current_tcb_ptr->scheduler.total_runtime_cycles +=
                    (now_cycle - g_current_tcb_ptr->scheduler.last_dispatched_cycle);
            }

            if (next_task != current_task_id) {
                tasks[next_task].scheduler.switch_count++;
                tasks[next_task].scheduler.last_dispatched_cycle = now_cycle;
                total_switches_++;
                g_next_tcb_ptr = &tasks[next_task];
#if !defined(ARCH_AARCH64)
                // AArch64 在 irq_handler_c/svc_handler_c 切换帧返回前统一调用
                // Mmu::instance().switch_vas(g_current_tcb_ptr)，避免在保存旧任务
                // 上下文前过早改写 TTBR0_EL1。
                if (tasks[next_task].memory.pgdir_base != 0) {
                    Arch::switch_address_space(tasks[next_task].memory.pgdir_base);
                }
#endif
                Arch::trigger_context_switch();
            } else {
                // 若此前已悬挂 PendSV 指向其他任务（但本轮重新裁定继续运行当前任务），
                // 必须同步回写 g_next_tcb_ptr，避免 PendSV 切入陈旧/已挂起的 TCB。
                if (g_next_tcb_ptr != nullptr && g_next_tcb_ptr != &tasks[current_task_id]) {
                    g_next_tcb_ptr = &tasks[current_task_id];
                }
                tasks[current_task_id].scheduler.last_dispatched_cycle = now_cycle;
            }

            watchdog_prio = static_cast<uint32_t>(tasks[current_task_id].scheduler.current_priority);
        }

        // 心跳喂狗：每次调度都喂，卡死时 SysTick 停止触发自然超时复位
        watchdog_feed(watchdog_prio);
    }

    // 主动休眠：将当前任务挂起，立刻调度次高优先级任务接管 CPU
    void sleep_ms(uint32_t ms) {
        // 将“写入 sleep_ticks + 置 Sleeping + schedule 触发 PendSV”放入同一临界区，
        // 避免在状态更新与切出之间被 SysTick 抢占，导致唤醒后的无效或错配切换。
        IrqGuard guard;
        TaskControlBlock* current = get_current_tcb();
        if (!current) {
            return;
        }
        if (ms == 0) {
            schedule();
            return;
        }
        // 转换 ms → ticks，向上取整避免 sleep_ms(1) 在低 tick 频率下变成 0 tick，并饱和防 32 位回绕
        uint64_t ticks64 = (static_cast<uint64_t>(ms) * TICK_RATE_HZ + 999u) / 1000u;
        current->scheduler.sleep_ticks = (ticks64 > 0xFFFFFFFFULL) ? 0xFFFFFFFFu : static_cast<uint32_t>(ticks64);
        set_task_state(current->scheduler.id, TaskState::Sleeping);
        schedule(); // 状态更新后立即让出 CPU
    }

    // 由 SysTick 中断调用：滴答计数器驱动唤醒逻辑
    void tick_update() {
        IrqGuard guard; // 防止更高优先级外设 ISR 抢占 SysTick 造成 sleep_ticks 竞态下溢
        if (g_current_tcb_ptr && g_current_tcb_ptr->scheduler.state != TaskState::Unallocated) {
            g_current_tcb_ptr->scheduler.total_runtime_ticks++;
            if (g_current_tcb_ptr->scheduler.id == 0) {
                idle_ticks_++;
            } else {
                active_ticks_++;
            }
        }

        for (uint32_t i = 0; i < task_count; i++) {
            // 【栈水印检测】先验哨兵再处理休眠（仅对有效已分配且未终止任务检测）
            if (tasks[i].scheduler.state != TaskState::Unallocated &&
                tasks[i].scheduler.state != TaskState::Terminated && tasks[i].stack_canary_ptr != nullptr &&
                *tasks[i].stack_canary_ptr != STACK_CANARY) {
                // 栈底哨兵被覆盖 — 立即终止该任务，防止内核数据被破坏。
                // 必须走统一终止路径：仅改状态会泄漏互斥锁、残留 Endpoint 等待
                // 节点、冻结等待本任务 reply 的发送方并泄漏 CSpace/VASP。
                terminate_task(i);
                continue;
            }

            if (tasks[i].scheduler.state == TaskState::Sleeping) {
                if (tasks[i].scheduler.sleep_ticks > 0) {
                    tasks[i].scheduler.sleep_ticks--;
                }
                if (tasks[i].scheduler.sleep_ticks == 0) {
                    set_task_state(i, TaskState::Ready);
                }
            } else if (tasks[i].ipc.state == auroraos::kernel::IpcState::Sending ||
                       tasks[i].ipc.state == auroraos::kernel::IpcState::Receiving ||
                       tasks[i].ipc.state == auroraos::kernel::IpcState::ReplyBlocked) {
                if (tasks[i].scheduler.sleep_ticks > 0) {
                    tasks[i].scheduler.sleep_ticks--;
                    if (tasks[i].scheduler.sleep_ticks == 0) {
                        if (tasks[i].ipc.waiting_endpoint != nullptr) {
                            tasks[i].ipc.waiting_endpoint->cancel_waiter(&tasks[i]);
                        } else {
                            tasks[i].ipc.state = auroraos::kernel::IpcState::Ready;
                            auroraos::kernel::Endpoint::finish_waiter(&tasks[i], auroraos::kernel::IpcStatus::Timeout);
                            set_task_state(i, TaskState::Ready);
                        }
                    }
                }
            }
        }
    }

    // 1. 预测未来：扫描所有休眠/等待超时中的任务，找出最快要醒来的那个时间差
    uint32_t get_expected_idle_ticks() {
        IrqGuard guard;
        uint32_t min_ticks = 0xFFFFFFFF; // 初始设为无限大

        for (uint32_t i = 0; i < task_count; i++) {
            const bool is_timed_waiter = (tasks[i].scheduler.state == TaskState::Sleeping) ||
                                         (tasks[i].ipc.state == auroraos::kernel::IpcState::Sending ||
                                          tasks[i].ipc.state == auroraos::kernel::IpcState::Receiving ||
                                          tasks[i].ipc.state == auroraos::kernel::IpcState::ReplyBlocked);
            if (is_timed_waiter && tasks[i].scheduler.sleep_ticks > 0 && tasks[i].scheduler.sleep_ticks < min_ticks) {
                min_ticks = tasks[i].scheduler.sleep_ticks;
            }
        }
        return min_ticks;
    }

    // 2. 补偿跳过的时间：Tickless 睡眠醒来后，批量扣除休眠任务与 IPC 超时任务的等待时间
    void compensate_ticks(uint32_t skipped_ticks) {
        IrqGuard guard;
        for (uint32_t i = 0; i < task_count; i++) {
            if (tasks[i].scheduler.state == TaskState::Sleeping && tasks[i].scheduler.sleep_ticks > 0) {
                if (tasks[i].scheduler.sleep_ticks > skipped_ticks) {
                    tasks[i].scheduler.sleep_ticks -= skipped_ticks;
                } else {
                    tasks[i].scheduler.sleep_ticks = 0;
                    set_task_state(i, TaskState::Ready);
                }
            } else if ((tasks[i].ipc.state == auroraos::kernel::IpcState::Sending ||
                        tasks[i].ipc.state == auroraos::kernel::IpcState::Receiving ||
                        tasks[i].ipc.state == auroraos::kernel::IpcState::ReplyBlocked) &&
                       tasks[i].scheduler.sleep_ticks > 0) {
                if (tasks[i].scheduler.sleep_ticks > skipped_ticks) {
                    tasks[i].scheduler.sleep_ticks -= skipped_ticks;
                } else {
                    tasks[i].scheduler.sleep_ticks = 0;
                    if (tasks[i].ipc.waiting_endpoint != nullptr) {
                        tasks[i].ipc.waiting_endpoint->cancel_waiter(&tasks[i]);
                    } else {
                        tasks[i].ipc.state = auroraos::kernel::IpcState::Ready;
                        auroraos::kernel::Endpoint::finish_waiter(&tasks[i], auroraos::kernel::IpcStatus::Timeout);
                        set_task_state(i, TaskState::Ready);
                    }
                }
            }
        }
        // 同步补偿全局 tick_count、软件周期计数与帧调度器
        kernel_compensate_global_ticks(skipped_ticks);
    }

    // 遵循 F.16: 返回裸指针仅表示非所有权观察（调度器拥有 TCB 数组）
    TaskControlBlock* get_current_tcb() {
        return g_current_tcb_ptr;
    }

    int get_task_count() const {
        return task_count;
    }

    TaskControlBlock* get_task(int index) {
        if (index >= 0 && static_cast<uint32_t>(index) < task_count)
            return &tasks[index];
        return nullptr;
    }

    TaskControlBlock* get_task_by_id(uint32_t id) {
        if (id < task_count)
            return &tasks[id];
        return nullptr;
    }

    // =====================================================================
    // 任务终止/回收的资源释放核心（terminate_task 与 free_task 共用）。
    // 必须在状态迁移前调用，保证：不残留 Endpoint 幽灵队列条目、
    // 不泄漏已持有的互斥锁（否则其他任务永久死锁 + TCB 复用后 owner 悬垂）、
    // 等待本任务 reply 的发送方被及时唤醒而不是永久冻结。
    // =====================================================================
    void release_task_resources(TaskControlBlock* tcb, auroraos::kernel::IpcStatus endpoint_reason) {
        if (!tcb)
            return;

        // 1. 如果该任务正挂在某个 Endpoint 的等待队列上，将其安全移除
        if (tcb->ipc.waiting_endpoint != nullptr) {
            tcb->ipc.waiting_endpoint->cancel_waiter(tcb, endpoint_reason);
            tcb->ipc.waiting_endpoint = nullptr;
        }
        // 无论是否挂在端点队列上（含 AwaitReply 非阻塞调用），必须彻底清理自身 IPC 状态，
        // 避免终态任务收到迟到 Endpoint::reply() 触发写坏 reply_buf 或复活僵尸任务。
        tcb->ipc.state = auroraos::kernel::IpcState::Ready;
        tcb->ipc.msg_buf = nullptr;
        tcb->ipc.reply_buf = nullptr;
        tcb->ipc.ipc_ret_slot = nullptr;
        tcb->ipc.pending_sender_id_out = nullptr;
        tcb->ipc.pending_badge_out = nullptr;

        // 2. 唤醒所有处于 ReplyBlocked 且等待本任务应答的发送方，并清理 AwaitReply 发送方：
        //    它们已不在端点队列中，若不显式清理，本任务消亡或槽位复用后会产生冻结/误投递。
        for (uint32_t i = 0; i < task_count; ++i) {
            TaskControlBlock& t = tasks[i];
            if (&t == tcb || t.scheduler.state == TaskState::Unallocated)
                continue;
            if (t.ipc.state == auroraos::kernel::IpcState::ReplyBlocked && t.ipc.receiver_id == tcb->scheduler.id &&
                t.ipc.waiting_endpoint != nullptr) {
                t.ipc.waiting_endpoint->cancel_waiter(&t, auroraos::kernel::IpcStatus::ReceiverDead);
            } else if (t.ipc.state == auroraos::kernel::IpcState::AwaitReply &&
                       t.ipc.receiver_id == tcb->scheduler.id) {
                t.ipc.state = auroraos::kernel::IpcState::Ready;
                t.ipc.status = auroraos::kernel::IpcStatus::ReceiverDead;
                t.ipc.reply_buf = nullptr;
            }
        }

        // 3. 强制释放该任务持有的所有互斥锁，并从其等待的互斥锁队列摘除
        //    （弱符号：mutex 子系统未链接时为空操作）
        kernel_release_task_mutexes(tcb->scheduler.id);

        // 3b. 统一等待队列兜底清理：若任务阻塞在 Semaphore 或其他 WaitQueue 上消亡，安全解链
        if (tcb->scheduler.waiting_queue != nullptr) {
            tcb->scheduler.waiting_queue->remove(tcb);
            tcb->scheduler.waiting_queue = nullptr;
        }

        // 4. Clean up allocated timers and WakeLocks for this task
        kernel_cleanup_task_timers(tcb->scheduler.id);
        kernel_release_task_wakelocks(tcb->scheduler.id);

        // 5. 释放该任务 CSpace 中的所有能力对象引用
        for (uint32_t i = 0; i < static_cast<uint32_t>(auroraos::kernel::MAX_CSPACE_SLOTS); ++i) {
            auroraos::kernel::CSpace::cap_delete(tcb, i);
        }
        tcb->security.occupied_mask = 0;
        tcb->security.pending_signals = 0;
        tcb->security.active_sig_frame_sp = 0;
        tcb->security.pending_user_old_mask = 0;
        tcb->security.pending_user_handler = nullptr;
        tcb->security.pending_user_sig = 0;
        tcb->scheduler.sleep_ticks = 0;

        // 5b. 进程解绑：先保存并清零 process_id 再通知 ProcessManager，避免递归重入。
        //     进程级共享的 VirtualAddressSpace 归 ProcessManager 统一延迟回收，
        //     避免同一进程内多线程退出时对共享 vasp 双重释放。
        const uint16_t owning_pid = tcb->security.process_id;
        tcb->security.process_id = 0;
        if (owning_pid != 0u) {
            tcb->memory.vasp = nullptr;
            tcb->memory.pgdir_base = 0;
            kernel_process_on_task_exit(owning_pid, tcb->scheduler.id);
        }

        // 6. 延迟回收虚拟地址空间对象：release_task_resources 可能运行在 IrqGuard
        //    或 SysTick/MemManage ISR 内，严禁在此直接调用堆 delete（AGENTS.md §12/§16）。
        if (tcb->memory.vasp) {
            if (deferred_vasp_count_ < MAX_TASKS) {
                deferred_vasp_[deferred_vasp_count_++] = tcb->memory.vasp;
            }
            tcb->memory.vasp = nullptr;
            tcb->memory.pgdir_base = 0;
        }
    }

    // 在开中断的线程上下文回收延迟释放的 VirtualAddressSpace 对象
    void reclaim_deferred_vasp() {
        while (true) {
            auroraos::kernel::VirtualAddressSpace* vasp = nullptr;
            {
                IrqGuard guard;
                if (deferred_vasp_count_ == 0) {
                    break;
                }
                vasp = deferred_vasp_[--deferred_vasp_count_];
                deferred_vasp_[deferred_vasp_count_] = nullptr;
            }
            delete vasp;
        }
    }

    uint32_t get_pending_deferred_vasp_count() const noexcept {
        return deferred_vasp_count_;
    }

    // =====================================================================
    // 统一任务终止入口：SIGKILL / 非法系统调用 / 安全监控超时等所有
    // "任务非自愿消亡"路径必须经由本函数，而不是直接 set_task_state(Terminated)。
    // 终止后 TCB 保留 Terminated 状态供观察，槽位由 create_task 惰性回收。
    // =====================================================================
    void terminate_task(uint32_t id) {
        IrqGuard guard;
        if (id >= MAX_TASKS || id >= task_count)
            return;
        TaskControlBlock& tcb = tasks[id];
        if (tcb.scheduler.state == TaskState::Unallocated)
            return;

        release_task_resources(&tcb, auroraos::kernel::IpcStatus::NoPermission);
        set_task_state(id, TaskState::Terminated);
    }

    void free_task(TaskControlBlock* tcb) {
        {
            IrqGuard guard;
            if (!tcb)
                return;

            release_task_resources(tcb, auroraos::kernel::IpcStatus::ReceiverDead);

            // Remove from ready queues if needed
            if (tcb->scheduler.state == TaskState::Ready) {
                remove_ready(tcb->scheduler.id);
            }

            // Update state to Unallocated so it can be recycled
            tcb->scheduler.state = TaskState::Unallocated;
        }
        // 在退出 IrqGuard 后的非临界区回收虚拟地址空间（避免在关中断下调用堆 delete）
        reclaim_deferred_vasp();
    }

    // Testing hook
    void set_started(bool s) {
        started_ = s;
    }

    /// 利用硬件 CLZ 指令 O(1) 获取当前就绪队列中最高优先级，若无就绪任务返回 -1
    int32_t get_highest_ready_priority() const noexcept {
        return Arch::find_highest_bit(ready_bitmask);
    }

    struct TaskMetrics {
        uint32_t task_id;
        TaskPriority priority;
        TaskState state;
        uint32_t runtime_ticks;
        uint32_t runtime_cycles;
        uint32_t switch_count;
    };

    bool get_task_metrics(uint32_t id, TaskMetrics& out) const {
        if (id >= task_count)
            return false;
        const TaskControlBlock& tcb = tasks[id];
        if (tcb.scheduler.state == TaskState::Unallocated)
            return false;
        out.task_id = tcb.scheduler.id;
        out.priority = tcb.scheduler.current_priority;
        out.state = tcb.scheduler.state;
        out.runtime_ticks = tcb.scheduler.total_runtime_ticks;
        out.runtime_cycles = tcb.scheduler.total_runtime_cycles;
        out.switch_count = tcb.scheduler.switch_count;
        return true;
    }

    uint32_t get_cpu_load() const {
        // 使用 64 位中间值防止 active*100 与 active+idle 溢出（长时间运行后计数值很大）。
        // 仅在 procfs 读取路径调用，非热路径，64 位除法可接受。
        uint64_t total = static_cast<uint64_t>(active_ticks_) + idle_ticks_;
        if (total == 0)
            return 0;
        return static_cast<uint32_t>((static_cast<uint64_t>(active_ticks_) * 100u) / total);
    }

    uint32_t get_total_switches() const {
        return total_switches_;
    }

    uint32_t get_active_ticks() const {
        return active_ticks_;
    }

    uint32_t get_idle_ticks() const {
        return idle_ticks_;
    }

    // =========================================================================
    // start(): 从特权 main 上下文启动调度器，跳入第一个任务
    // 架构相关的 PSP/CONTROL 切换与栈帧恢复已封装在 Arch::start_first_task()
    // 中，调度器逻辑层不再感知具体异常返回码或内联汇编
    // =========================================================================
    [[noreturn]] void start() {
        started_ = true;
        g_current_tcb_ptr = &tasks[0];
        g_next_tcb_ptr = &tasks[0];
        tasks[0].scheduler.last_dispatched_cycle = Arch::get_cycle();
        tasks[0].scheduler.switch_count = 1;
        total_switches_ = 1;

        if (tasks[0].memory.pgdir_base != 0) {
            Arch::switch_address_space(tasks[0].memory.pgdir_base);
        }

        // 配置 SysTick 系统心跳（默认 1000Hz → 每 1ms 一次中断）
        // 必须在 start_first_task() 内部的 cpsie i 之前完成：
        // 此时全局中断仍关闭，配置安全；开中断后 SysTick 立即开始产生周期心跳
        Arch::systick_init(TICK_RATE_HZ);

        Arch::start_first_task(g_current_tcb_ptr->stack_ptr, tasks[0].entry_point, tasks[0].privilege);
#if defined(__GNUC__) || defined(__clang__)
        __builtin_unreachable();
#endif
    }

private:
    Scheduler() {
        for (uint32_t i = 0; i < NUM_PRIORITIES; i++)
            ready_head[i] = -1;
        for (int i = 0; i < MAX_TASKS; i++) {
            tasks[i].scheduler.state = TaskState::Unallocated;
        }
    }

    ~Scheduler() {
        // 纵深防御：在 tasks[] 成员析构之前先归零 task_count，防止进程退出阶段
        // 若有更早构造的全局 Endpoint 执行 cancel_all() 时触碰已析构的 TaskControlBlock。
        task_count = 0;
        g_current_tcb_ptr = nullptr;
        g_next_tcb_ptr = nullptr;
    }

    TaskControlBlock tasks[MAX_TASKS]{};
    uint32_t task_count = 0;
    bool started_ = false;

    static constexpr uint32_t NUM_PRIORITIES = 32;
    int32_t ready_head[NUM_PRIORITIES]; // Head of ready list for each priority level (0-31)
    uint32_t ready_bitmask = 0;         // 32-bit bitmask of priorities that have ready tasks
    uint32_t total_switches_ = 0;
    uint32_t active_ticks_ = 0;
    uint32_t idle_ticks_ = 0;
    auroraos::kernel::VirtualAddressSpace* deferred_vasp_[MAX_TASKS]{};
    uint8_t deferred_vasp_count_ = 0;
};

inline void TaskControlBlock::destroy() {
    Scheduler::instance().free_task(this);
}

#endif // TASK_HPP
