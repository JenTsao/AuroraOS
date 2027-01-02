// =============================================================================
// drivers/power/axp2101_driver.hpp
//
// X-Powers AXP2101 / TG28-ESP PMIC I2C Driver (Magie S31 V2, default addr 0x34)
//
// Hardware behavior aligned with No-Chicken/Magie official bsp_pmic.cpp:
//   - Deliberately does NOT modify DCDC/ALDO rails (bootloader brings them up
//     for SoC, AMOLED panel, and audio codec).
//   - Enables battery detection and VBAT/VBUS/VSYS ADC channels on init().
//   - Reads STATUS1 (0x00) and STATUS2 (0x01) in a single 2-byte burst and
//     separates VBUS_GOOD (STATUS1[5]) from VINDPM (STATUS2[3]) so input
//     voltage regulation under charging load is never misreported as unplug.
//   - Zero dynamic allocation; hardware accessed strictly via II2cHal.
// =============================================================================

#ifndef AURORA_POWER_AXP2101_DRIVER_HPP
#define AURORA_POWER_AXP2101_DRIVER_HPP

#include <stddef.h>
#include <stdint.h>

#include "../../hal/i2c_hal.hpp"

namespace auroraos {
namespace power {

enum class Axp2101ChargeState : uint8_t {
    kNone = 0,
    kTrickle,
    kPreCharge,
    kConstantCurrent,
    kConstantVoltage,
    kDone,
};

struct Axp2101Status {
    bool vbus_good = false;
    bool vindpm_active = false;
    bool battery_present = false;
    Axp2101ChargeState charge_state = Axp2101ChargeState::kNone;
};

class Axp2101Driver {
public:
    static constexpr uint8_t kDefaultAddr = 0x34;
    static constexpr uint8_t kRegStatus1 = 0x00;
    static constexpr uint8_t kRegStatus2 = 0x01;
    static constexpr uint8_t kRegIcType = 0x03;
    static constexpr uint8_t kRegAdcCtrl = 0x30;
    static constexpr uint8_t kRegVbatHi = 0x34;
    static constexpr uint8_t kRegVbusHi = 0x38;
    static constexpr uint8_t kRegVsysHi = 0x3A;
    static constexpr uint8_t kRegBatDetCtrl = 0x68;
    static constexpr uint8_t kRegBatPercent = 0xA4;

    static constexpr uint8_t kChipIdMask = 0xCF;
    static constexpr uint8_t kChipIdExpected = 0x4A;

    static constexpr uint8_t kStatus1VbusGoodBit = 0x20;
    static constexpr uint8_t kStatus1BattPresentBit = 0x08;
    static constexpr uint8_t kStatus2VindpmBit = 0x08;
    static constexpr uint8_t kStatus2ChgStateMask = 0x07;

    static constexpr uint8_t kAdcBatVoltBit = 0x01;
    static constexpr uint8_t kAdcVbusVoltBit = 0x04;
    static constexpr uint8_t kAdcVsysVoltBit = 0x08;

    void configure(hal::II2cHal* i2c, uint8_t addr = kDefaultAddr) noexcept {
        i2c_ = i2c;
        addr_ = addr;
        initialized_ = false;
        chip_id_ = 0;
    }

    bool init() noexcept {
        initialized_ = false;
        if (!i2c_) {
            return false;
        }

        uint8_t id = 0;
        if (!i2c_->read_reg(addr_, kRegIcType, &id, 1)) {
            return false;
        }
        if ((id & kChipIdMask) != kChipIdExpected) {
            return false;
        }
        chip_id_ = id;

        // Enable battery detection (REG 0x68 bit0).
        uint8_t bat_det = 0;
        if (!i2c_->read_reg(addr_, kRegBatDetCtrl, &bat_det, 1)) {
            return false;
        }
        bat_det |= 0x01u;
        if (!i2c_->write_reg(addr_, kRegBatDetCtrl, &bat_det, 1)) {
            return false;
        }

        // Enable VBAT, VBUS, and VSYS ADC measurement channels (REG 0x30).
        uint8_t adc_ctrl = 0;
        if (!i2c_->read_reg(addr_, kRegAdcCtrl, &adc_ctrl, 1)) {
            return false;
        }
        adc_ctrl |= static_cast<uint8_t>(kAdcBatVoltBit | kAdcVbusVoltBit | kAdcVsysVoltBit);
        if (!i2c_->write_reg(addr_, kRegAdcCtrl, &adc_ctrl, 1)) {
            return false;
        }

        initialized_ = true;
        return true;
    }

    bool initialized() const noexcept {
        return initialized_;
    }

    uint8_t chip_id() const noexcept {
        return chip_id_;
    }

    bool read_status(Axp2101Status& out) const noexcept {
        if (!initialized_ || !i2c_) {
            return false;
        }
        uint8_t status[2] = {0, 0};
        if (!i2c_->read_reg(addr_, kRegStatus1, status, sizeof(status))) {
            return false;
        }
        out.vbus_good = (status[0] & kStatus1VbusGoodBit) != 0u;
        out.battery_present = (status[0] & kStatus1BattPresentBit) != 0u;
        out.vindpm_active = (status[1] & kStatus2VindpmBit) != 0u;
        out.charge_state = decode_charge_state(static_cast<uint8_t>(status[1] & kStatus2ChgStateMask));
        return true;
    }

    bool read_vbat_mv(uint16_t& mv) const noexcept {
        return read_adc_14bit_mv(kRegVbatHi, mv);
    }

    bool read_vbus_mv(uint16_t& mv) const noexcept {
        return read_adc_14bit_mv(kRegVbusHi, mv);
    }

    bool read_vsys_mv(uint16_t& mv) const noexcept {
        return read_adc_14bit_mv(kRegVsysHi, mv);
    }

    bool read_battery_percent(uint8_t& pct) const noexcept {
        if (!initialized_ || !i2c_) {
            return false;
        }
        uint8_t raw = 0;
        if (!i2c_->read_reg(addr_, kRegBatPercent, &raw, 1)) {
            return false;
        }
        pct = (raw > 100u) ? 100u : raw;
        return true;
    }

private:
    static constexpr Axp2101ChargeState decode_charge_state(uint8_t raw) noexcept {
        switch (raw) {
        case 0u:
            return Axp2101ChargeState::kTrickle;
        case 1u:
            return Axp2101ChargeState::kPreCharge;
        case 2u:
            return Axp2101ChargeState::kConstantCurrent;
        case 3u:
            return Axp2101ChargeState::kConstantVoltage;
        case 4u:
            return Axp2101ChargeState::kDone;
        case 5u:
        default:
            return Axp2101ChargeState::kNone;
        }
    }

    bool read_adc_14bit_mv(uint8_t reg_hi, uint16_t& mv) const noexcept {
        if (!initialized_ || !i2c_) {
            return false;
        }
        uint8_t raw[2] = {0, 0};
        if (!i2c_->read_reg(addr_, reg_hi, raw, sizeof(raw))) {
            return false;
        }
        mv = static_cast<uint16_t>((static_cast<uint16_t>(raw[0] & 0x3Fu) << 8) | raw[1]);
        return true;
    }

    hal::II2cHal* i2c_ = nullptr;
    uint8_t addr_ = kDefaultAddr;
    uint8_t chip_id_ = 0;
    bool initialized_ = false;
};

} // namespace power
} // namespace auroraos

#endif // AURORA_POWER_AXP2101_DRIVER_HPP
