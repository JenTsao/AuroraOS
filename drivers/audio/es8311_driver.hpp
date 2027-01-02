// =============================================================================
// drivers/audio/es8311_driver.hpp
//
// Everest Semiconductor ES8311 Audio Codec + NS4150B Class-D PA Driver
// (Magie S31 V2: I2C0 addr 0x18, I2S0 MCLK=256*Fs, PA_CTRL=GPIO44)
//
// Anti-pop power-amplifier sequencing:
//   - start_playback(): unmute ES8311 DAC (REG 0x31) FIRST, then assert PA_CTRL
//     HIGH so the speaker never receives a DAC power-on DC transient.
//   - stop_playback():  deassert PA_CTRL LOW FIRST, then mute ES8311 DAC so
//     the amplifier is shut down before DAC output collapses.
//
// Zero dynamic allocation; hardware decoupled via II2cHal + II2sHal + IGpioHal.
// =============================================================================

#ifndef AURORA_AUDIO_ES8311_DRIVER_HPP
#define AURORA_AUDIO_ES8311_DRIVER_HPP

#include <stddef.h>
#include <stdint.h>

#include "../../hal/gpio_hal.hpp"
#include "../../hal/i2c_hal.hpp"
#include "../../hal/i2s_hal.hpp"

namespace auroraos {
namespace audio {

class Es8311Driver {
public:
    static constexpr uint8_t kDefaultAddr = 0x18;
    static constexpr uint32_t kDefaultPaPin = 44u;
    static constexpr uint32_t kDefaultSampleRateHz = 16000u;

    // ES8311 register addresses
    static constexpr uint8_t kRegReset = 0x00;
    static constexpr uint8_t kRegClkMgr1 = 0x01;
    static constexpr uint8_t kRegSdpIn = 0x09;
    static constexpr uint8_t kRegSdpOut = 0x0A;
    static constexpr uint8_t kRegSys0D = 0x0D;
    static constexpr uint8_t kRegSys0E = 0x0E;
    static constexpr uint8_t kRegSys12 = 0x12;
    static constexpr uint8_t kRegSys14 = 0x14;
    static constexpr uint8_t kRegDacCtrl = 0x31;
    static constexpr uint8_t kRegDacVol = 0x32;
    static constexpr uint8_t kRegChipId1 = 0xFD;
    static constexpr uint8_t kRegChipId2 = 0xFE;

    static constexpr uint8_t kChipId1Expected = 0x83;
    static constexpr uint8_t kChipId2Expected = 0x11;
    static constexpr uint8_t kDacMuteMask = 0x60; // DAC_SOFTMUTE | DAC_DSMMUTE

    void configure(hal::II2cHal* i2c,
                   hal::II2sHal* i2s,
                   hal::IGpioHal* gpio,
                   uint32_t pa_pin = kDefaultPaPin,
                   uint8_t addr = kDefaultAddr) noexcept {
        i2c_ = i2c;
        i2s_ = i2s;
        gpio_ = gpio;
        pa_pin_ = pa_pin;
        addr_ = addr;
        initialized_ = false;
        playing_ = false;
        volume_pct_ = 70u;
    }

    bool init(uint32_t sample_rate_hz = kDefaultSampleRateHz) noexcept {
        initialized_ = false;
        playing_ = false;
        sample_rate_hz_ = (sample_rate_hz > 0u) ? sample_rate_hz : kDefaultSampleRateHz;

        // Keep NS4150B PA disabled throughout codec initialization
        if (gpio_) {
            gpio_->init_pin(pa_pin_, hal::GpioMode::Output, hal::GpioPull::None);
            gpio_->set_pin(pa_pin_, false);
        }

        if (!i2c_) {
            return false;
        }

        uint8_t id1 = 0u;
        uint8_t id2 = 0u;
        if (!i2c_->read_reg(addr_, kRegChipId1, &id1, 1u) || !i2c_->read_reg(addr_, kRegChipId2, &id2, 1u)) {
            return false;
        }
        if (id1 != kChipId1Expected || id2 != kChipId2Expected) {
            return false;
        }

        // Bring codec out of reset, enable clocks (MCLK=256*Fs), 16-bit I2S,
        // power up analog/DAC/ADC, and start with DAC muted.
        const uint8_t init_seq[][2] = {
            {kRegReset, 0x80u},   // CSM power on
            {kRegClkMgr1, 0x3Fu}, // Enable MCLK/BCLK/ADC/DAC clocks
            {kRegSdpIn, 0x0Cu},   // 16-bit I2S DAC input
            {kRegSdpOut, 0x0Cu},  // 16-bit I2S ADC output
            {kRegSys0D, 0x01u},   // Power up analog circuitry
            {kRegSys0E, 0x02u},   // Enable PGA & ADC modulator
            {kRegSys12, 0x00u},   // Enable DAC
            {kRegSys14, 0x1Au},   // Select analog mic PGA gain
            {kRegDacCtrl, kDacMuteMask},
        };
        for (size_t i = 0; i < sizeof(init_seq) / sizeof(init_seq[0]); ++i) {
            if (!i2c_->write_reg(addr_, init_seq[i][0], &init_seq[i][1], 1u)) {
                return false;
            }
        }

        if (i2s_ && !i2s_->configure(sample_rate_hz_, 16u, 1u)) {
            return false;
        }

        initialized_ = true;
        return set_volume(volume_pct_);
    }

    bool initialized() const noexcept {
        return initialized_;
    }

    bool is_playing() const noexcept {
        return playing_;
    }

    uint8_t volume_percent() const noexcept {
        return volume_pct_;
    }

    bool set_volume(uint8_t pct) noexcept {
        if (pct > 100u) {
            pct = 100u;
        }
        volume_pct_ = pct;
        if (!initialized_ || !i2c_) {
            return false;
        }
        const uint8_t reg_val = static_cast<uint8_t>((static_cast<uint16_t>(pct) * 255u) / 100u);
        return i2c_->write_reg(addr_, kRegDacVol, &reg_val, 1u);
    }

    // Anti-pop enable: unmute DAC before powering up NS4150B PA.
    bool start_playback() noexcept {
        if (!initialized_ || !i2c_) {
            return false;
        }
        const uint8_t unmute = 0x00u;
        if (!i2c_->write_reg(addr_, kRegDacCtrl, &unmute, 1u)) {
            return false;
        }
        if (gpio_) {
            gpio_->set_pin(pa_pin_, true);
        }
        playing_ = true;
        return true;
    }

    // Anti-pop disable: shut down NS4150B PA before muting DAC.
    bool stop_playback() noexcept {
        if (gpio_) {
            gpio_->set_pin(pa_pin_, false);
        }
        playing_ = false;
        if (!initialized_ || !i2c_) {
            return false;
        }
        const uint8_t mute = kDacMuteMask;
        return i2c_->write_reg(addr_, kRegDacCtrl, &mute, 1u);
    }

    size_t play_pcm(const int16_t* samples, size_t count) noexcept {
        if (!initialized_ || !i2s_ || !samples || count == 0u) {
            return 0u;
        }
        if (!playing_ && !start_playback()) {
            return 0u;
        }
        return i2s_->write_pcm(samples, count);
    }

    size_t record_pcm(int16_t* samples, size_t count) const noexcept {
        if (!initialized_ || !i2s_ || !samples || count == 0u) {
            return 0u;
        }
        return i2s_->read_pcm(samples, count);
    }

    // Zero-heap square-wave UI feedback tone generator.
    bool play_beep(uint16_t freq_hz, uint16_t duration_ms) noexcept {
        if (!initialized_ || !i2s_ || freq_hz == 0u || duration_ms == 0u) {
            return false;
        }
        if (!start_playback()) {
            return false;
        }

        const uint32_t total_samples = (sample_rate_hz_ * duration_ms) / 1000u;
        uint32_t half_period = sample_rate_hz_ / (static_cast<uint32_t>(freq_hz) * 2u);
        if (half_period == 0u) {
            half_period = 1u;
        }

        int16_t chunk[64];
        uint32_t emitted = 0u;
        constexpr int16_t kAmplitude = 6000;
        while (emitted < total_samples) {
            const uint32_t rem = total_samples - emitted;
            const size_t n = (rem < 64u) ? static_cast<size_t>(rem) : 64u;
            for (size_t i = 0; i < n; ++i) {
                const bool high = (((emitted + i) / half_period) & 1u) == 0u;
                chunk[i] = high ? kAmplitude : static_cast<int16_t>(-kAmplitude);
            }
            if (i2s_->write_pcm(chunk, n) == 0u) {
                stop_playback();
                return false;
            }
            emitted += static_cast<uint32_t>(n);
        }

        return stop_playback();
    }

private:
    hal::II2cHal* i2c_ = nullptr;
    hal::II2sHal* i2s_ = nullptr;
    hal::IGpioHal* gpio_ = nullptr;
    uint32_t pa_pin_ = kDefaultPaPin;
    uint8_t addr_ = kDefaultAddr;
    uint32_t sample_rate_hz_ = kDefaultSampleRateHz;
    uint8_t volume_pct_ = 70u;
    bool initialized_ = false;
    bool playing_ = false;
};

} // namespace audio
} // namespace auroraos

#endif // AURORA_AUDIO_ES8311_DRIVER_HPP
