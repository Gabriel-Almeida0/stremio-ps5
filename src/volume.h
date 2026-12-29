// The player's volume, 0..200% in steps of 10, on the 16-bit stereo samples as they go out (pcm_out.cpp).
//
// At 100% the samples are not touched. Below, they are scaled. Above, x times the gain goes through a soft clip so
// that loud passages are rounded off instead of cut flat at full scale: linear up to a knee k, then a cubic
// (Hermite) from k to full scale that leaves the knee with slope 1 and reaches full scale, flat, where a full-scale
// sample lands (g). With k = max(0.5, 3 - 2g) the cubic's slope at the knee is m = (g - k) / (1 - k) in 1.5..3, where
// it rises all the way (m <= 3) and bends only down (m >= 1.5): the output never goes above x times the gain or
// above full scale, and near 100% the knee is near full scale, so 110% is not a different sound from 100%. No
// look-ahead and no state: a few multiplications a sample. Tested by tools/tests/run_volume_test.sh.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

constexpr int kVolumeMin = 0, kVolumeMax = 200, kVolumeStep = 10, kVolumeDefault = 100;

// Into the range, at the nearest step.
inline int volume_clamp(long percent) {
	const long stepped = (percent + kVolumeStep / 2) / kVolumeStep * kVolumeStep;
	return int(std::clamp<long>(percent < 0 ? 0 : stepped, kVolumeMin, kVolumeMax));
}

// One sample at gain g (g > 1: through the soft clip).
inline int volume_sample(int x, float g) {
	float y = float(x) * (1.0f / 32768.0f) * g;
	if (g > 1.0f) {
		const float a = std::fabs(y), k = std::max(0.5f, 3.0f - 2.0f * g);
		if (a > k) {
			const float m = (g - k) / (1.0f - k), t = std::min(1.0f, (a - k) / (g - k)), t2 = t * t, t3 = t2 * t;
			const float h = m * (t - 2.0f * t2 + t3) + 3.0f * t2 - 2.0f * t3;
			y = std::copysign(k + (1.0f - k) * h, y);
		}
	}
	return std::clamp(int(std::lround(y * 32768.0f)), -32768, 32767);
}

// The samples in place; 100% leaves them as they are.
inline void volume_apply(int16_t* s, size_t n, int percent) {
	if (percent == kVolumeDefault) return;
	const float g = float(percent) * 0.01f;
	for (size_t i = 0; i < n; ++i) s[i] = int16_t(volume_sample(s[i], g));
}
