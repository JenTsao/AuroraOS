// =============================================================================
// drivers/rtc/pcf8563_driver.hpp
//
// NXP PCF8563TS Real-Time Clock I2C Driver (Magie S31 V2, default addr 0x51)
//
// Register map (NXP PCF8563 datasheet):
//   0x00 Control_status_1  (bit5 STOP: 0=RTC runs, 1=RTC stopped)
//   0x01 Control_status_2
//   0x02 VL_seconds        (bit7 VL: 1=clock integrity not guaranteed, [6:0] BCD sec)
//   0x03 Minutes           ([6:0] BCD min)
//   0x04 Hours             ([5:0] BCD hour 00-23)
//   0x05 Days              ([5:0] BCD day 01-31)
//   0x06 Weekdays          ([2:0] 0-6)
//   0x07 Century_months    (bit7 C: 0=2000..2099, 1=2100..2199, [4:0] BCD month 01-12)
//   0x08 Years             ([7:0] BCD year 00-99)
//
// Design principles (aligned with drivers/rtc/ds3231_driver.hpp):
//   - Implements auroraos::rtc::IRtcDriver, reusing rtc_driver.hpp calendar math
//   - Zero dynamic allocation, noexcept, hardware decoupled via II2cHal
//   - Fail-safe: VL bit set -> RtcError::kTimeNotValid; malformed BCD rejected
// =============================================================================

#ifndef AURORA_RTC_PCF8563_DRIVER_HPP
#define AURORA_RTC_PCF8563_DRIVER_HPP

#include <stddef.h>
#include <stdint.h>

#include "../../hal/i2c_hal.hpp"
#include "rtc_driver.hpp"

namespace auroraos {
namespace rtc {

class Pcf8563Driver final : public IRtcDriver {
public:
    static constexpr uint8_t kDefaultAddr = 0x51;
    static constexpr uint8_t kRegCtrlStatus1 = 0x00;
    static constexpr uint8_t kRegCtrlStatus2 = 0x01;
    static constexpr uint8_t kRegVlSeconds = 0x02;
    static constexpr size_t kTimeRegLen = 7;

    static constexpr uint8_t kCtrl1StopBit = 0x20;
    static constexpr uint8_t kSecondsVlBit = 0x80;
    static constexpr uint8_t kMonthCenturyBit = 0x80;

    void configure(hal::II2cHal* i2c, uint8_t addr = kDefaultAddr) noexcept {
        i2c_ = i2c;
        addr_ = addr;
        initialized_ = false;
    }

    RtcError init() noexcept override {
        initialized_ = false;
        if (!i2c_) {
            return RtcError::kNotPresent;
        }
        uint8_t ctrl1 = 0;
        if (!i2c_->read_reg(addr_, kRegCtrlStatus1, &ctrl1, 1)) {
            return RtcError::kNotPresent;
        }
        // Clear STOP bit if set so oscillator runs cleanly.
        if ((ctrl1 & kCtrl1StopBit) != 0u) {
            ctrl1 = static_cast<uint8_t>(ctrl1 & ~kCtrl1StopBit);
            if (!i2c_->write_reg(addr_, kRegCtrlStatus1, &ctrl1, 1)) {
                return RtcError::kBusError;
            }
        }
        initialized_ = true;
        return RtcError::kOk;
    }

    bool initialized() const noexcept override {
        return initialized_;
    }

    RtcError get_time(BrokenDownTime& out) const noexcept override {
        if (!initialized_ || !i2c_) {
            return RtcError::kNotInitialized;
        }
        uint8_t raw[kTimeRegLen] = {};
        if (!i2c_->read_reg(addr_, kRegVlSeconds, raw, kTimeRegLen)) {
            return RtcError::kBusError;
        }
        if ((raw[0] & kSecondsVlBit) != 0u) {
            return RtcError::kTimeNotValid;
        }

        uint8_t sec = 0;
        uint8_t min = 0;
        uint8_t hour = 0;
        uint8_t day = 0;
        uint8_t month = 0;
        uint8_t year_off = 0;
        if (!bcd_to_bin(static_cast<uint8_t>(raw[0] & 0x7Fu), sec) ||
            !bcd_to_bin(static_cast<uint8_t>(raw[1] & 0x7Fu), min) ||
            !bcd_to_bin(static_cast<uint8_t>(raw[2] & 0x3Fu), hour) ||
            !bcd_to_bin(static_cast<uint8_t>(raw[3] & 0x3Fu), day) ||
            !bcd_to_bin(static_cast<uint8_t>(raw[5] & 0x1Fu), month) ||
            !bcd_to_bin(raw[6], year_off)) {
            return RtcError::kTimeNotValid;
        }

        const uint16_t century_base = ((raw[5] & kMonthCenturyBit) != 0u) ? 2100u : 2000u;
        BrokenDownTime candidate{};
        candidate.year = static_cast<uint16_t>(century_base + year_off);
        candidate.month = month;
        candidate.day = day;
        candidate.hour = hour;
        candidate.minute = min;
        candidate.second = sec;
        if (!validate_broken_down(candidate)) {
            return RtcError::kTimeNotValid;
        }
        candidate.weekday = weekday_from_civil(candidate.year, candidate.month, candidate.day);
        out = candidate;
        return RtcError::kOk;
    }

    RtcError set_time(const BrokenDownTime& t) noexcept override {
        if (!initialized_ || !i2c_) {
            return RtcError::kNotInitialized;
        }
        if (!validate_broken_down(t)) {
            return RtcError::kInvalidArgument;
        }

        const bool next_century = (t.year >= 2100u);
        const uint8_t year_off = static_cast<uint8_t>(t.year - (next_century ? 2100u : 2000u));
        const uint8_t iso_wd = weekday_from_civil(t.year, t.month, t.day);
        // PCF8563 weekday convention: 0=Sun, 1=Mon..6=Sat.
        const uint8_t pcf_wd = (iso_wd == 7u) ? 0u : iso_wd;

        uint8_t raw[kTimeRegLen] = {};
        // Bit7 of VL_seconds written as 0 clears the VL (voltage-low) flag.
        raw[0] = static_cast<uint8_t>(bin_to_bcd(t.second) & 0x7Fu);
        raw[1] = bin_to_bcd(t.minute);
        raw[2] = bin_to_bcd(t.hour);
        raw[3] = bin_to_bcd(t.day);
        raw[4] = static_cast<uint8_t>(pcf_wd & 0x07u);
        raw[5] = static_cast<uint8_t>(bin_to_bcd(t.month) | (next_century ? kMonthCenturyBit : 0u));
        raw[6] = bin_to_bcd(year_off);

        if (!i2c_->write_reg(addr_, kRegVlSeconds, raw, kTimeRegLen)) {
            return RtcError::kBusError;
        }
        return RtcError::kOk;
    }

    bool oscillator_running() const noexcept override {
        if (!initialized_ || !i2c_) {
            return false;
        }
        uint8_t sec = 0;
        if (!i2c_->read_reg(addr_, kRegVlSeconds, &sec, 1)) {
            return false;
        }
        return (sec & kSecondsVlBit) == 0u;
    }

    RtcError get_temperature_c_x4(int16_t& out) const noexcept override {
        (void)out;
        return RtcError::kUnsupported;
    }

    const char* name() const noexcept override {
        return "pcf8563";
    }

private:
    static constexpr bool bcd_to_bin(uint8_t bcd, uint8_t& out) noexcept {
        const uint8_t hi = static_cast<uint8_t>(bcd >> 4);
        const uint8_t lo = static_cast<uint8_t>(bcd & 0x0Fu);
        if (hi > 9u || lo > 9u) {
            return false;
        }
        out = static_cast<uint8_t>(hi * 10u + lo);
        return true;
    }

    static constexpr uint8_t bin_to_bcd(uint8_t val) noexcept {
        return static_cast<uint8_t>(((val / 10u) << 4) | (val % 10u));
    }

    hal::II2cHal* i2c_ = nullptr;
    uint8_t addr_ = kDefaultAddr;
    bool initialized_ = false;
};

} // namespace rtc
} // namespace auroraos

#endif // AURORA_RTC_PCF8563_DRIVER_HPP
