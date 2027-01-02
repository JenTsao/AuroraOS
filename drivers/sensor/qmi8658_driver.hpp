// =============================================================================
// drivers/sensor/qmi8658_driver.hpp
//
// QST QMI8658A 6-Axis IMU I2C Driver (Magie S31 V2, default addr 0x6B)
//
// Hardware behavior aligned with No-Chicken/Magie official bsp_imu.c:
//   - Probe-confirmed I2C address 0x6B on Magie S31 V2.
//   - Ranges: +/-4g accelerometer, +/-512 dps gyroscope.
//   - Paired ODR rates: Low (31.25 Hz), Normal (62.5 Hz), High (125 Hz).
//   - Board-axis XY rotation sign (xy_sign = -1 on Magie S31 V2, rotated 180
//     degrees around Z).
//   - Zero dynamic allocation; integer millig / millidps scaling; II2cHal only.
// =============================================================================

#ifndef AURORA_SENSOR_QMI8658_DRIVER_HPP
#define AURORA_SENSOR_QMI8658_DRIVER_HPP

#include <stddef.h>
#include <stdint.h>

#include "../../hal/i2c_hal.hpp"

namespace auroraos {
namespace sensor {

enum class Qmi8658Rate : uint8_t {
    kLow31Hz = 0,
    kNormal62Hz = 1,
    kHigh125Hz = 2,
};

struct Qmi8658Sample {
    int16_t raw_ax = 0;
    int16_t raw_ay = 0;
    int16_t raw_az = 0;
    int16_t raw_gx = 0;
    int16_t raw_gy = 0;
    int16_t raw_gz = 0;

    // Scaled outputs: accelerometer in milli-g, gyroscope in milli-deg/s.
    int32_t accel_mg_x = 0;
    int32_t accel_mg_y = 0;
    int32_t accel_mg_z = 0;
    int32_t gyro_mdps_x = 0;
    int32_t gyro_mdps_y = 0;
    int32_t gyro_mdps_z = 0;
};

class Qmi8658Driver {
public:
    static constexpr uint8_t kDefaultAddr = 0x6B;
    static constexpr uint8_t kWhoAmIExpected = 0x05;

    static constexpr uint8_t kRegWhoAmI = 0x00;
    static constexpr uint8_t kRegCtrl1 = 0x02;
    static constexpr uint8_t kRegCtrl2 = 0x03;
    static constexpr uint8_t kRegCtrl3 = 0x04;
    static constexpr uint8_t kRegCtrl7 = 0x08;
    static constexpr uint8_t kRegAxL = 0x35;

    static constexpr uint8_t kCtrl1AutoInc = 0x40;
    // CTRL2: [6:4]=001 (+/-4g), [3:0]=ODR (0x07=31.25Hz, 0x06=62.5Hz, 0x05=125Hz)
    static constexpr uint8_t kAccelRange4g = 0x10;
    // CTRL3: [6:4]=101 (+/-512 dps), [3:0]=ODR
    static constexpr uint8_t kGyroRange512dps = 0x50;
    // CTRL7: bit0=aEN, bit1=gEN
    static constexpr uint8_t kCtrl7EnableBoth = 0x03;

    void configure(hal::II2cHal* i2c, uint8_t addr = kDefaultAddr, int8_t xy_sign = -1) noexcept {
        i2c_ = i2c;
        addr_ = addr;
        xy_sign_ = (xy_sign < 0) ? -1 : 1;
        initialized_ = false;
    }

    bool init(Qmi8658Rate rate = Qmi8658Rate::kNormal62Hz) noexcept {
        initialized_ = false;
        if (!i2c_) {
            return false;
        }

        uint8_t who = 0;
        if (!i2c_->read_reg(addr_, kRegWhoAmI, &who, 1) || who != kWhoAmIExpected) {
            return false;
        }

        const uint8_t ctrl1 = kCtrl1AutoInc;
        if (!i2c_->write_reg(addr_, kRegCtrl1, &ctrl1, 1)) {
            return false;
        }

        if (!apply_rate_regs(rate)) {
            return false;
        }

        const uint8_t ctrl7 = kCtrl7EnableBoth;
        if (!i2c_->write_reg(addr_, kRegCtrl7, &ctrl7, 1)) {
            return false;
        }

        initialized_ = true;
        return true;
    }

    bool initialized() const noexcept {
        return initialized_;
    }

    bool set_rate(Qmi8658Rate rate) noexcept {
        if (!initialized_ || !i2c_) {
            return false;
        }
        return apply_rate_regs(rate);
    }

    bool read_sample(Qmi8658Sample& out) const noexcept {
        if (!initialized_ || !i2c_) {
            return false;
        }
        uint8_t buf[12] = {};
        if (!i2c_->read_reg(addr_, kRegAxL, buf, sizeof(buf))) {
            return false;
        }

        const int16_t ax = apply_sign(decode_i16_le(buf[0], buf[1]), xy_sign_);
        const int16_t ay = apply_sign(decode_i16_le(buf[2], buf[3]), xy_sign_);
        const int16_t az = decode_i16_le(buf[4], buf[5]);
        const int16_t gx = apply_sign(decode_i16_le(buf[6], buf[7]), xy_sign_);
        const int16_t gy = apply_sign(decode_i16_le(buf[8], buf[9]), xy_sign_);
        const int16_t gz = decode_i16_le(buf[10], buf[11]);

        out.raw_ax = ax;
        out.raw_ay = ay;
        out.raw_az = az;
        out.raw_gx = gx;
        out.raw_gy = gy;
        out.raw_gz = gz;

        // +/-4g full scale: 4000 / 32768 == 125 / 1024 mg/LSB (overflow-free in int32_t)
        out.accel_mg_x = (static_cast<int32_t>(ax) * 125) / 1024;
        out.accel_mg_y = (static_cast<int32_t>(ay) * 125) / 1024;
        out.accel_mg_z = (static_cast<int32_t>(az) * 125) / 1024;

        // +/-512 dps full scale: 512000 / 32768 == 1000 / 64 mdps/LSB (overflow-free in int32_t)
        out.gyro_mdps_x = (static_cast<int32_t>(gx) * 1000) / 64;
        out.gyro_mdps_y = (static_cast<int32_t>(gy) * 1000) / 64;
        out.gyro_mdps_z = (static_cast<int32_t>(gz) * 1000) / 64;
        return true;
    }

private:
    static constexpr uint8_t odr_bits(Qmi8658Rate rate) noexcept {
        switch (rate) {
        case Qmi8658Rate::kLow31Hz:
            return 0x07u;
        case Qmi8658Rate::kHigh125Hz:
            return 0x05u;
        case Qmi8658Rate::kNormal62Hz:
        default:
            return 0x06u;
        }
    }

    static constexpr int16_t decode_i16_le(uint8_t lo, uint8_t hi) noexcept {
        return static_cast<int16_t>((static_cast<uint16_t>(hi) << 8) | lo);
    }

    static constexpr int16_t apply_sign(int16_t v, int8_t sign) noexcept {
        if (sign >= 0) {
            return v;
        }
        return (v == -32768) ? 32767 : static_cast<int16_t>(-v);
    }

    bool apply_rate_regs(Qmi8658Rate rate) noexcept {
        const uint8_t odr = odr_bits(rate);
        const uint8_t ctrl2 = static_cast<uint8_t>(kAccelRange4g | odr);
        const uint8_t ctrl3 = static_cast<uint8_t>(kGyroRange512dps | odr);
        return i2c_->write_reg(addr_, kRegCtrl2, &ctrl2, 1) &&
               i2c_->write_reg(addr_, kRegCtrl3, &ctrl3, 1);
    }

    hal::II2cHal* i2c_ = nullptr;
    uint8_t addr_ = kDefaultAddr;
    int8_t xy_sign_ = -1;
    bool initialized_ = false;
};

} // namespace sensor
} // namespace auroraos

#endif // AURORA_SENSOR_QMI8658_DRIVER_HPP
