#ifndef AURORA_HAL_I2S_HAL_HPP
#define AURORA_HAL_I2S_HAL_HPP

#include <stddef.h>
#include <stdint.h>

namespace auroraos {
namespace hal {

class II2sHal {
public:
    virtual ~II2sHal() = default;

    // Configure sample rate (Hz), bits per sample (e.g. 16), and channels (1/2)
    virtual bool configure(uint32_t sample_rate_hz, uint8_t bits_per_sample, uint8_t channels) = 0;

    // Write signed 16-bit PCM frames; returns number of samples written
    virtual size_t write_pcm(const int16_t* samples, size_t sample_count) = 0;

    // Read signed 16-bit PCM frames (MEMS microphone); returns number of samples read
    virtual size_t read_pcm(int16_t* samples, size_t sample_count) = 0;
};

// Board-provided I2S HAL instance
II2sHal* get_i2s_hal(int bus_id);

} // namespace hal
} // namespace auroraos

#endif // AURORA_HAL_I2S_HAL_HPP
