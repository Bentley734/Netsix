// Movie PCM volume. Keep amplification within the signed 16-bit output range.
#pragma once
#include <stdint.h>

#define PV_VOLUME_DEFAULT 50u
#define PV_VOLUME_MAX 100u
#define PV_VOLUME_STEP 5u

static inline int16_t pv_scale_pcm(int16_t sample, unsigned volume) {
    int32_t value = (int32_t)sample * (int32_t)volume / 100;
    if (value > INT16_MAX) return INT16_MAX;
    if (value < INT16_MIN) return INT16_MIN;
    return (int16_t)value;
}
