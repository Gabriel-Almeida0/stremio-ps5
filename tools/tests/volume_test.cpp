// The player's volume (src/volume.h): 100% leaves every sample as it is, 0% is silence, and above 100% the soft
// clip never goes past full scale, on every one of the 65536 samples.
#undef NDEBUG
#include "volume.h"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <vector>

int main()
{
	std::vector<int16_t> all(65536), s(65536);
	for (int i = 0; i < 65536; ++i) all[i] = int16_t(i - 32768);

	s = all;
	volume_apply(s.data(), s.size(), 100);
	assert(s == all);  // 100%: bit for bit
	s = all;
	volume_apply(s.data(), s.size(), 0);
	for (int16_t x : s) assert(x == 0);  // 0%: silence

	std::vector<int> before(65536, 0);
	for (int v = kVolumeMin; v <= kVolumeMax; v += kVolumeStep) {
		const float g = v * 0.01f;
		int prev = -32769;
		for (int i = 0; i < 65536; ++i) {
			const int x = i - 32768, y = volume_sample(x, g);
			assert(y >= -32768 && y <= 32767);
			assert(y >= prev);                                       // rises with the sample
			assert(std::abs(y) <= std::abs(x) * g + 1.0f);           // never louder than the gain
			if (v >= 100) assert(std::abs(y) >= std::abs(x));               // boosted is never quieter than 100%
			if (v > 0) assert(y >= before[i] || x < 0);              // a louder volume is never quieter
			if (v > 0) assert(y <= before[i] || x > 0);
			prev = y;
			before[i] = y;
		}
		if (v > 100) {
			assert(volume_sample(32767, g) == 32767 && volume_sample(-32768, g) == -32768);  // full scale, not past it
			for (int x = -8192; x <= 8192; ++x) assert(volume_sample(x, g) == int(std::lround(x * g)));  // quiet: the whole gain
		}
		if (v == 200 || v == 150 || v == 110)
			std::printf("volume %d%%: 0.25 -> %.4f, 0.5 -> %.4f, 0.75 -> %.4f, 1.0 -> %.4f of full scale\n", v,
			            volume_sample(8192, g) / 32768.0, volume_sample(16384, g) / 32768.0, volume_sample(24576, g) / 32768.0,
			            volume_sample(32767, g) / 32768.0);
	}
	// the curve's slope never jumps: no step from one sample to the next bigger than the gain's
	for (int v = 110; v <= kVolumeMax; v += kVolumeStep)
		for (int x = -32768; x < 32767; ++x) assert(volume_sample(x + 1, v * 0.01f) - volume_sample(x, v * 0.01f) <= int(v * 0.01f) + 2);

	assert(volume_clamp(-5) == 0 && volume_clamp(999) == 200 && volume_clamp(104) == 100 && volume_clamp(105) == 110);
	assert(volume_clamp(0) == 0 && volume_clamp(200) == 200 && volume_clamp(-1000) == 0);
	std::puts("volume OK");
	return 0;
}
