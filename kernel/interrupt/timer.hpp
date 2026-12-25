#ifndef AURORA_TIMER_HPP
#define AURORA_TIMER_HPP

#include <stdint.h>
#include "../task/task.hpp"
#include "../core/semaphore.hpp"

namespace auroraos::kernel {
void process_timer_on_tick();
void process_timer_fast_forward(uint32_t ticks);
uint32_t process_timer_get_next_expire_ticks();
}

// 定时器工作模式
enum class TimerType {
    OneShot, // 单次触发
    Periodic // 周期性触发
};

// 定时器回调函数签名，允许携带一个自定义的透传参数
using TimerCallback = void (*)(void* arg);

struct SoftwareTimer {
    bool active;
    TimerType type;
    uint32_t expire_tick;  // 绝对到期时间 (系统的全局 tick 值)
    uint32_t period_ticks; // 周期时间
    TimerCallback callback;
    void* arg;
};

class TimerManager {
private:
    static constexpr int MAX_TIMERS = 8;
    SoftwareTimer timers_[MAX_TIMERS];

    // 用于唤醒守护线程的二值信号量（配合 wakeup_signaled_ 避免重复累加）
    Semaphore wakeup_sem_{0};
    volatile bool wakeup_signaled_ = false;
    volatile uint32_t current_tick_ = 0;

    static inline bool tick_reached(uint32_t now, uint32_t target) noexcept {
        return static_cast<int32_t>(now - target) >= 0;
    }

    TimerManager() {
        for (int i = 0; i < MAX_TIMERS; i++)
            timers_[i].active = false;
    }

public:
    static TimerManager& instance() {
        static TimerManager mgr;
        return mgr;
    }

    uint32_t get_current_tick() const {
        return current_tick_;
    }

    // 获取下一个最早到期定时器的剩余时间 (Tickless Idle 预测)
    uint32_t get_next_expire_ticks() const {
        uint32_t min_ticks = 0xFFFFFFFF;
        {
            IrqGuard guard;
            const uint32_t now = current_tick_;
            for (int i = 0; i < MAX_TIMERS; i++) {
                if (timers_[i].active) {
                    const uint32_t remaining =
                        tick_reached(now, timers_[i].expire_tick) ? 0u : (timers_[i].expire_tick - now);
                    if (remaining < min_ticks)
                        min_ticks = remaining;
                }
            }
        }
        uint32_t proc_min = auroraos::kernel::process_timer_get_next_expire_ticks();
        if (proc_min < min_ticks) {
            min_ticks = proc_min;
        }
        return min_ticks;
    }

    // Tickless 休眠唤醒后的时间补偿
    void fast_forward_ticks(uint32_t ticks) {
        bool need_wakeup = false;
        {
            IrqGuard guard;
            current_tick_ += ticks;
            const uint32_t now = current_tick_;
            for (int i = 0; i < MAX_TIMERS; i++) {
                if (timers_[i].active && tick_reached(now, timers_[i].expire_tick)) {
                    if (!wakeup_signaled_) {
                        wakeup_signaled_ = true;
                        need_wakeup = true;
                    }
                    break;
                }
            }
        }
        if (need_wakeup) {
            wakeup_sem_.signal(/*in_isr=*/true);
        }
        auroraos::kernel::process_timer_fast_forward(ticks);
    }

    // 1. 供应用层调用的 API：创建并启动定时器
    int start_timer(uint32_t period_ticks, TimerType type, TimerCallback cb, void* arg = nullptr) {
        // 周期 0 会使 daemon_task 的 Periodic 重装路径（expire += 0）永真，
        // 造成守护线程死循环；超过半周期 (INT32_MAX) 会使模差比较立即误判到期。
        if (period_ticks == 0 || period_ticks > 0x7FFFFFFFu) {
            return -2;
        }
        IrqGuard guard;
        for (int i = 0; i < MAX_TIMERS; i++) {
            if (!timers_[i].active) {
                timers_[i].period_ticks = period_ticks;
                timers_[i].type = type;
                timers_[i].callback = cb;
                timers_[i].arg = arg;
                timers_[i].expire_tick = current_tick_ + period_ticks;
                timers_[i].active = true;

                return i; // 返回定时器 ID
            }
        }
        return -1; // 定时器槽位已满
    }

    void stop_timer(int id) {
        if (id >= 0 && id < MAX_TIMERS) {
            IrqGuard guard;
            timers_[id].active = false;
        }
    }

    // 2. 供 SysTick 中断调用的极简硬件钩子
    void on_tick() {
        bool need_wakeup = false;
        {
            IrqGuard guard;
            current_tick_++;
            const uint32_t now = current_tick_;
            for (int i = 0; i < MAX_TIMERS; i++) {
                // 模差比较：安全跨越 32 位 tick 回绕
                if (timers_[i].active && tick_reached(now, timers_[i].expire_tick)) {
                    if (!wakeup_signaled_) {
                        wakeup_signaled_ = true;
                        need_wakeup = true;
                    }
                    break;
                }
            }
        }

        // 如果有定时器到期，立刻发送信号量唤醒后台的 C++ 守护线程
        // （本函数由 SysTick ISR 调用：in_isr=true，不在此处直接调度）
        if (need_wakeup) {
            wakeup_sem_.signal(/*in_isr=*/true);
        }

        auroraos::kernel::process_timer_on_tick();
    }

    // 3. 定时器守护线程 (Timer Daemon) 的执行中枢
    void daemon_task() {
        while (true) {
            // 绝大多数时间，这个线程都在这里 0 功耗休眠阻塞
            wakeup_sem_.wait();
            {
                IrqGuard guard;
                wakeup_signaled_ = false;
            }

            // 【修复 BUG #6】循环检查定时器，直到所有到期定时器都被处理。
            // 原实现只扫描一次，若回调执行期间有新的定时器到期则跳过。
            bool has_expired = true;
            while (has_expired) {
                has_expired = false;
                uint32_t tick_now;
                {
                    IrqGuard guard;
                    tick_now = current_tick_;
                }

                for (int i = 0; i < MAX_TIMERS; i++) {
                    TimerCallback cb = nullptr;
                    void* arg = nullptr;

                    {
                        IrqGuard guard;
                        if (timers_[i].active && tick_reached(tick_now, timers_[i].expire_tick)) {
                            cb = timers_[i].callback;
                            arg = timers_[i].arg;

                            // b. 根据模式决定是自动重启还是销毁
                            if (timers_[i].type == TimerType::Periodic) {
                                timers_[i].expire_tick += timers_[i].period_ticks; // 避免时钟漂移
                                // 如果重置后 tick 已经过了新的到期时间，下一轮需再次处理
                                if (tick_reached(tick_now, timers_[i].expire_tick)) {
                                    has_expired = true;
                                }
                            } else {
                                timers_[i].active = false;
                            }
                        }
                    }

                    // a. 真正执行用户的耗时回调（脱离了中断上下文，极其安全！）
                    if (cb) {
                        cb(arg);
                        has_expired = true; // 回调可能耗时，重新检查是否还有到期定时器
                    }
                }
            }
        }
    }
};

#endif
