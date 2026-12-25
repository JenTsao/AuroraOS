#include "gic.hpp"

namespace auroraos {
namespace kernel {
namespace gic {

uintptr_t GicV2::dist_base_ = 0;
uintptr_t GicV2::cpu_base_ = 0;

// Registers offset
constexpr uint32_t GICD_CTLR = 0x000;
constexpr uint32_t GICD_ISENABLER = 0x100;
constexpr uint32_t GICD_ITARGETSR = 0x800;
constexpr uint32_t GICC_CTLR = 0x0000;
constexpr uint32_t GICC_PMR = 0x0004;
constexpr uint32_t GICC_IAR = 0x000C;
constexpr uint32_t GICC_EOIR = 0x0010;

void GicV2::init(uintptr_t dist_base, uintptr_t cpu_base) {
    dist_base_ = dist_base;
    cpu_base_ = cpu_base;

    // Disable distributor
    *reinterpret_cast<volatile uint32_t*>(dist_base_ + GICD_CTLR) = 0;

    // Enable distributor
    *reinterpret_cast<volatile uint32_t*>(dist_base_ + GICD_CTLR) = 1;

    // Enable CPU interface and set priority mask to lowest
    *reinterpret_cast<volatile uint32_t*>(cpu_base_ + GICC_PMR) = 0xFF;
    *reinterpret_cast<volatile uint32_t*>(cpu_base_ + GICC_CTLR) = 1;
}

void GicV2::enable_interrupt(uint32_t int_id) {
    // SPIs (int_id >= 32) 必须配置 GICD_ITARGETSR 路由到 CPU0 (0x01)
    if (int_id >= 32u) {
        const uint32_t target_reg = (int_id / 4u) * 4u;
        const uint32_t byte_shift = (int_id % 4u) * 8u;
        volatile uint32_t* itarget = reinterpret_cast<volatile uint32_t*>(dist_base_ + GICD_ITARGETSR + target_reg);
        uint32_t val = *itarget;
        val &= ~(0xFFu << byte_shift);
        val |= (0x01u << byte_shift);
        *itarget = val;
    }
    uint32_t reg_offset = (int_id / 32u) * 4u;
    uint32_t bit = int_id % 32u;
    *reinterpret_cast<volatile uint32_t*>(dist_base_ + GICD_ISENABLER + reg_offset) = (1u << bit);
}

uint32_t GicV2::acknowledge_interrupt() {
    return *reinterpret_cast<volatile uint32_t*>(cpu_base_ + GICC_IAR);
}

void GicV2::end_of_interrupt(uint32_t int_id) {
    *reinterpret_cast<volatile uint32_t*>(cpu_base_ + GICC_EOIR) = int_id;
}

} // namespace gic
} // namespace kernel
} // namespace auroraos
