#ifndef AURORA_KERNEL_IRQ_HPP
#define AURORA_KERNEL_IRQ_HPP

#include <stdint.h>
#include <stddef.h>
#include "../core/arch_api.hpp"

namespace auroraos {
namespace kernel {

// 轻量零堆静态中断注册与分发框架：
// 支持按 IRQ 编号注册/注销处理回调，适用于 AArch64 GIC、RISC-V PLIC 与 Cortex-M NVIC 外设中断。
using IrqHandler = void (*)(uint32_t irq, void* ctx);

class IrqManager {
public:
    static constexpr size_t MAX_IRQS = 64u;

    static IrqManager& instance() noexcept {
        static IrqManager mgr;
        return mgr;
    }

    bool register_irq(uint32_t irq, IrqHandler handler, void* ctx = nullptr) noexcept {
        if (irq >= MAX_IRQS || !handler) {
            return false;
        }
        const uint32_t flags = Arch::irq_save();
        entries_[irq].handler = handler;
        entries_[irq].ctx = ctx;
        Arch::irq_restore(flags);
        return true;
    }

    bool unregister_irq(uint32_t irq) noexcept {
        if (irq >= MAX_IRQS) {
            return false;
        }
        const uint32_t flags = Arch::irq_save();
        entries_[irq].handler = nullptr;
        entries_[irq].ctx = nullptr;
        Arch::irq_restore(flags);
        return true;
    }

    bool is_registered(uint32_t irq) const noexcept {
        if (irq >= MAX_IRQS) {
            return false;
        }
        return entries_[irq].handler != nullptr;
    }

    // 在中断上下文调用：若已注册处理函数则分发并返回 true，否则返回 false。
    bool dispatch(uint32_t irq) noexcept {
        if (irq >= MAX_IRQS) {
            return false;
        }
        const IrqHandler fn = entries_[irq].handler;
        void* const ctx = entries_[irq].ctx;
        if (!fn) {
            return false;
        }
        fn(irq, ctx);
        return true;
    }

    void clear() noexcept {
        const uint32_t flags = Arch::irq_save();
        for (size_t i = 0; i < MAX_IRQS; ++i) {
            entries_[i].handler = nullptr;
            entries_[i].ctx = nullptr;
        }
        Arch::irq_restore(flags);
    }

private:
    struct Entry {
        IrqHandler handler = nullptr;
        void* ctx = nullptr;
    };

    IrqManager() = default;
    Entry entries_[MAX_IRQS]{};
};

} // namespace kernel
} // namespace auroraos

#endif // AURORA_KERNEL_IRQ_HPP
