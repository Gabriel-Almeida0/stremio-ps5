#include "yuv_convert.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>

namespace {

inline uint8_t clamp8(int v) { return uint8_t(v < 0 ? 0 : v > 255 ? 255 : v); }

// A 10-bit sample (8-bit samples are scaled up).
inline int sample(const YuvPicture& p, const uint8_t* row, int x) {
	return p.wide ? (reinterpret_cast<const uint16_t*>(row)[x] >> p.shift) & 1023 : row[x] << 2;
}

// ---------------------------------------------------------------------------
// SDR: integer studio-range matrices, x256, on 8-bit values

struct Matrix {
	int rv, gu, gv, bu;
};
const Matrix kBt709{459, 55, 136, 541}, kBt601{409, 100, 208, 516};

inline void put_sdr(uint8_t* o, int y10, int u10, int v10, const Matrix& m) {
	int c = 298 * ((y10 >> 2) - 16) + 128;
	int u = (u10 >> 2) - 128, v = (v10 >> 2) - 128;
	o[0] = clamp8((c + m.rv * v) >> 8);
	o[1] = clamp8((c - m.gu * u - m.gv * v) >> 8);
	o[2] = clamp8((c + m.bu * u) >> 8);
	o[3] = 255;
}

// ---------------------------------------------------------------------------
// HDR10

// The light shown as SDR white, in units of 100 nits: 100 nits, as FFmpeg's
// tonemap (npl=100) and Jellyfin convert. BT.2408's 203 nits came out about
// half as bright as the SDR version of the same video (Jellyfin's HDR10 and
// SDR test clips) and looked dark on the console. Lower is brighter.
const float kSdrWhite = 1.0f;
// The player's brightness (YuvPicture::brightness, -50..100 in steps of 5) takes
// the SDR white this much lower (brighter) or higher (darker) for every 25:
// about a third of a stop, -50 to 100 going from 156 to 41 nits.
const float kBrightnessStep = 0.8f;
const int kBrightnessLow = -10, kBrightnessHigh = 20;  // in steps of 5: -50, -45 .. 100
const int kBrightnessLevels = kBrightnessHigh - kBrightnessLow + 1;
// The SDR picture is written for a display with BT.1886's 2.4 gamma, as
// libplacebo does, not with the camera curve (BT.709 OETF), which darkened the
// mid-tones.
const float kDisplayGamma = 2.4f;
// Above this light (in SDR whites) colours go towards white, as FFmpeg's
// tonemap desat=2: bright highlights don't stay saturated blocks.
const float kDesat = 2.0f;
// The brightest light when the video does not say, in units of 100 nits: 1000
// nits, what HDR10 films and series are mastered for.
const float kDefaultPeak = 10.0f;
const int kOutLutSize = 4096;
const int kCurveSize = 4096;
// Tone curves go in steps of 1/128 of the PQ signal from 1000 nits (about 3%
// of light there, at most 2 of 255 apart in the output): a peak that changes
// from picture to picture (HdrPeak) moves through a few of them, each built
// once. Steps -31 to 32: about 101 to 10000 nits.
const int kPeakSteps = 128, kStepMin = -31, kStepMax = 32;
// HdrPeak: the measured light is smoothed over about a second, and a cut to a
// different scene (in the average or the peak, seen on two pictures in a row)
// is taken at once.
const float kPeakTime = 1.0f, kCutAvg = 0.06f, kCutPeak = 0.10f;

float pq_eotf(float e) {  // PQ code value (0..1) to light, units of 100 nits
	const float m1 = 0.1593017578125f, m2 = 78.84375f, c1 = 0.8359375f, c2 = 18.8515625f, c3 = 18.6875f;
	float p = std::pow(std::max(e, 0.0f), 1.0f / m2);
	float l = std::pow(std::max(p - c1, 0.0f) / (c2 - c3 * p), 1.0f / m1);
	return l * 10000.0f / 100.0f;
}

// HLG (ARIB STD-B67): signal to scene light 0..1 (the inverse OETF).
float hlg_inverse_oetf(float e) {
	const float a = 0.17883277f, b = 0.28466892f, c = 0.55991073f;
	e = std::min(std::max(e, 0.0f), 1.0f);
	return e <= 0.5f ? e * e / 3.0f : (std::exp((e - c) / a) + b) / 12.0f;
}

// PQ inverse EOTF: light as a fraction of 10000 nits to the PQ signal.
float pq_oetf(float l) {
	const float m1 = 0.1593017578125f, m2 = 78.84375f, c1 = 0.8359375f, c2 = 18.8515625f, c3 = 18.6875f;
	float p = std::pow(std::min(std::max(l, 0.0f), 1.0f), m1);
	return std::pow((c1 + c2 * p) / (1.0f + c3 * p), m2);
}

// The BT.2390 EETF on the PQ signal, as mpv/libplacebo and Kodi tone map:
// light l from a video whose brightest light is peak (both in units of 100
// nits) to SDR light, 1.0 at white (the SDR white). Below the knee the light stays as it
// is (contrast and mid-tones untouched); above it a Hermite spline brings the
// highlights down to white, reached at the peak. The Hable curve with a 2.5
// gain it replaced lifted the shadows and flattened everything above about 400
// nits: HDR films looked washed out (tools/tests/tonemap_test.cpp).
float bt2390(float l, float peak, float white) {
	if (peak <= white) return l / white;
	float src = pq_oetf(peak * 0.01f);
	float e = std::min(pq_oetf(l * 0.01f) / src, 1.0f);
	float max_lum = pq_oetf(white * 0.01f) / src, ks = 1.5f * max_lum - 0.5f;
	if (e <= ks) return l / white;
	float t = (e - ks) / (1.0f - ks), t2 = t * t, t3 = t2 * t;
	e = (2 * t3 - 3 * t2 + 1) * ks + (t3 - 2 * t2 + t) * (1 - ks) + (-2 * t3 + 3 * t2) * max_lum;
	return pq_eotf(e * src) / white;
}

// bt2390 for one peak and SDR white as a light scale, indexed by
// sqrt(light / peak): per pixel a square root and a table read, no pow.
struct ToneCurve {
	float peak, inv_peak, white;  // units of 100 nits
	float scale[kCurveSize];      // SDR light / light
	ToneCurve(float p, float w) : peak(p), inv_peak(1.0f / p), white(w) {
		scale[0] = 1.0f / white;  // the limit at no light
		for (int i = 1; i < kCurveSize; i++) {
			float s = i / float(kCurveSize - 1);
			float l = s * s * peak;
			scale[i] = bt2390(l, peak, white) / l;
		}
	}
};

float pq_1000() {
	static const float e = pq_oetf(0.1f);
	return e;
}

// The step (kPeakSteps) nearest to a PQ signal, and a step's peak in nits.
int peak_step(float signal) {
	return std::clamp(int(std::lround((signal - pq_1000()) * kPeakSteps)), kStepMin, kStepMax);
}

float step_nits(int step) {
	if (step == 0) return kDefaultPeak * 100.0f;  // exactly, as before the steps
	return pq_eotf(std::min(pq_1000() + step / float(kPeakSteps), 1.0f)) * 100.0f;
}

int nits_step(float nits) {
	return peak_step(pq_oetf((nits <= 0 ? kDefaultPeak * 100.0f : std::clamp(nits, 100.0f, 10000.0f)) * 0.0001f));
}

// The curve for a peak in nits (0: 1000), at its step, and a brightness
// (-50..100, to its step of 5), built the first time it is asked for and kept:
// 64 steps by 31 brightnesses at most, 16 KB each; a film visits a handful of
// peaks, at the few brightnesses tried on it. A curve never changes once
// built, as other threads may be reading it, and is never freed.
const ToneCurve& tone_curve(float peak_nits, int brightness) {
	static std::mutex mutex;
	static std::atomic<const ToneCurve*> curves[kStepMax - kStepMin + 1][kBrightnessLevels];
	const int step = nits_step(peak_nits);
	const int level = std::clamp(int(std::lround(brightness / 5.0)), kBrightnessLow, kBrightnessHigh);
	std::atomic<const ToneCurve*>& slot = curves[step - kStepMin][level - kBrightnessLow];
	if (const ToneCurve* c = slot.load(std::memory_order_acquire)) return *c;
	std::lock_guard<std::mutex> lock(mutex);
	if (!slot.load(std::memory_order_relaxed))
		slot.store(new ToneCurve(step_nits(step) * 0.01f, kSdrWhite * std::pow(kBrightnessStep, level / 5.0f)),
		           std::memory_order_release);
	return *slot.load(std::memory_order_relaxed);
}

struct HdrTables {
	float pq[1024];            // PQ code (10-bit) to light
	float hlg[1024];           // HLG code (10-bit) to scene light 0..1
	float hlg_pq[4096];        // HLG display light (0..0.1 of 10000 nits, indexed by sqrt) to the PQ signal
	float hlg_ootf[1024];      // HLG system gamma: scene luminance (index/1023) to a light scale, units of 100 nits
	uint8_t out[kOutLutSize];  // SDR light 0..1, indexed by sqrt(light), to 8-bit (2.4 gamma)
	HdrTables() {
		for (int i = 0; i < 1024; i++) pq[i] = pq_eotf(i / 1023.0f);
		for (int i = 0; i < 1024; i++) hlg[i] = hlg_inverse_oetf(i / 1023.0f);
		// OOTF for a 1000-nit display: light = Ys^0.2 * scene * 1000 nits (BT.2100); units of 100 nits
		for (int i = 0; i < 1024; i++) hlg_ootf[i] = std::pow(i / 1023.0f, 0.2f) * 10.0f;
		for (int i = 0; i < kOutLutSize; i++) {
			float s = i / float(kOutLutSize - 1);
			out[i] = uint8_t(std::lround(std::pow(s * s, 1.0f / kDisplayGamma) * 255.0f));
		}
		for (int i = 0; i < 4096; i++) {
			float s = i / 4095.0f;
			hlg_pq[i] = pq_oetf(s * s * 0.1f);
		}
	}
};

const HdrTables& hdr_tables() {
	static HdrTables* t = new HdrTables();  // built once, never freed
	return *t;
}

inline uint8_t hdr_out(const HdrTables& t, float l) {  // l: SDR light, 0..1
	if (l <= 0) return t.out[0];
	int i = int(std::sqrt(l) * (kOutLutSize - 1) + 0.5f);
	return t.out[i < kOutLutSize ? i : kOutLutSize - 1];
}

// R'G'B' (0..1, BT.2020) from 10-bit studio-range BT.2020 non-constant luminance YUV
inline void bt2020_rgb(int y10, int u10, int v10, float& rp, float& gp, float& bp) {
	float y = (y10 - 64) * (1.0f / 876.0f);
	float cb = (u10 - 512) * (1.0f / 896.0f), cr = (v10 - 512) * (1.0f / 896.0f);
	rp = y + 1.4746f * cr;
	gp = y - 0.16455f * cb - 0.57135f * cr;
	bp = y + 1.8814f * cb;
}

inline int code10(float e) {
	int i = int(e * 1023.0f + 0.5f);
	return i < 0 ? 0 : i > 1023 ? 1023 : i;
}

// r, g, b: BT.2020 light in units of 100 nits
inline void tonemap_out(const HdrTables& t, const ToneCurve& c, uint8_t* o, float r, float g, float b) {
	// BT.2020 to BT.709 primaries, in light
	float r7 = 1.6605f * r - 0.5876f * g - 0.0728f * b;
	float g7 = -0.1246f * r + 1.1329f * g - 0.0083f * b;
	float b7 = -0.0182f * r - 0.1006f * g + 1.1187f * b;
	// Highlights towards white, as FFmpeg's tonemap desat
	float y = 0.2126f * r7 + 0.7152f * g7 + 0.0722f * b7;
	if (y > kDesat * c.white) {
		float a = 1.0f - kDesat * c.white / y;
		r7 += (y - r7) * a;
		g7 += (y - g7) * a;
		b7 += (y - b7) * a;
	}
	// Colours outside BT.709 go towards grey at the same light until they fit,
	// instead of each channel being clipped at 0, which shifted their hue.
	float lo = std::min(std::min(r7, g7), b7);
	if (lo < 0 && y > 0) {
		float a = y / (y - lo);
		r7 = y + (r7 - y) * a;
		g7 = y + (g7 - y) * a;
		b7 = y + (b7 - y) * a;
	}
	// BT.2390 on the brightest channel, the same factor for all three (as
	// FFmpeg's tonemap filter): keeps hue and saturation.
	float sig = std::max(std::max(r7, g7), std::max(b7, 1e-6f));
	int i = int(std::sqrt(sig * c.inv_peak) * (kCurveSize - 1) + 0.5f);
	float k = c.scale[i < kCurveSize ? i : kCurveSize - 1];
	r7 *= k;
	g7 *= k;
	b7 *= k;
	o[0] = hdr_out(t, r7);
	o[1] = hdr_out(t, g7);
	o[2] = hdr_out(t, b7);
	o[3] = 255;
}

inline void put_hdr(const HdrTables& t, const ToneCurve& c, uint8_t* o, int y10, int u10, int v10) {
	float rp, gp, bp;
	bt2020_rgb(y10, u10, v10, rp, gp, bp);
	tonemap_out(t, c, o, t.pq[code10(rp)], t.pq[code10(gp)], t.pq[code10(bp)]);
}

inline void put_hlg(const HdrTables& t, const ToneCurve& c, uint8_t* o, int y10, int u10, int v10) {
	float rp, gp, bp;
	bt2020_rgb(y10, u10, v10, rp, gp, bp);
	float r = t.hlg[code10(rp)], g = t.hlg[code10(gp)], b = t.hlg[code10(bp)];
	// the HLG system gamma works on the scene luminance
	float ys = 0.2627f * r + 0.6780f * g + 0.0593f * b;
	float k = t.hlg_ootf[code10(ys)];
	tonemap_out(t, c, o, r * k, g * k, b * k);
}

}  // namespace

void yuv_to_rgba(const YuvPicture& p, YuvColors colors, int scale, uint8_t* out, int out_w, int row_begin,
                 int row_end) {
	const bool hlg = colors == YuvColors::Hlg;
	const HdrTables* t = (colors == YuvColors::Hdr10 || hlg) ? &hdr_tables() : nullptr;
	const ToneCurve* c = t ? &tone_curve(hlg ? kDefaultPeak * 100.0f : p.peak, p.brightness) : nullptr;  // HLG: for a 1000-nit display
	const Matrix& m = colors == YuvColors::Bt601 ? kBt601 : kBt709;
	for (int oy = row_begin; oy < row_end; oy++) {
		uint8_t* o = out + size_t(oy) * out_w * 4;
		int sy = scale == 2 ? oy * 2 : oy;
		const uint8_t* y0 = p.y + size_t(sy) * p.y_stride;
		const uint8_t* y1 = scale == 2 ? y0 + p.y_stride : y0;
		const uint8_t* cu = p.u + size_t(sy / 2) * p.c_stride;
		const uint8_t* cv = p.interleaved ? cu : p.v + size_t(sy / 2) * p.c_stride;
		for (int ox = 0; ox < out_w; ox++, o += 4) {
			int x = scale == 2 ? ox * 2 : ox;
			int yv = scale == 2
			             ? (sample(p, y0, x) + sample(p, y0, x + 1) + sample(p, y1, x) + sample(p, y1, x + 1) + 2) >> 2
			             : sample(p, y0, x);
			int cx = x / 2;
			int uv = p.interleaved ? sample(p, cu, cx * 2) : sample(p, cu, cx);
			int vv = p.interleaved ? sample(p, cv, cx * 2 + 1) : sample(p, cv, cx);
			if (t) hlg ? put_hlg(*t, *c, o, yv, uv, vv) : put_hdr(*t, *c, o, yv, uv, vv);
			else put_sdr(o, yv, uv, vv, m);
		}
	}
}

void yuv_to_rgb10(const YuvPicture& p, YuvColors colors, int scale, uint32_t* out, int out_w, int row_begin,
                  int row_end) {
	const HdrTables& t = hdr_tables();
	const bool hlg = colors == YuvColors::Hlg;
	for (int oy = row_begin; oy < row_end; oy++) {
		uint32_t* o = out + size_t(oy) * out_w;
		int sy = scale == 2 ? oy * 2 : oy;
		const uint8_t* y0 = p.y + size_t(sy) * p.y_stride;
		const uint8_t* y1 = scale == 2 ? y0 + p.y_stride : y0;
		const uint8_t* cu = p.u + size_t(sy / 2) * p.c_stride;
		const uint8_t* cv = p.interleaved ? cu : p.v + size_t(sy / 2) * p.c_stride;
		for (int ox = 0; ox < out_w; ox++) {
			int x = scale == 2 ? ox * 2 : ox;
			int yv = scale == 2
			             ? (sample(p, y0, x) + sample(p, y0, x + 1) + sample(p, y1, x) + sample(p, y1, x + 1) + 2) >> 2
			             : sample(p, y0, x);
			int cx = x / 2;
			int uv = p.interleaved ? sample(p, cu, cx * 2) : sample(p, cu, cx);
			int vv = p.interleaved ? sample(p, cv, cx * 2 + 1) : sample(p, cv, cx);
			float rp, gp, bp;
			bt2020_rgb(yv, uv, vv, rp, gp, bp);
			int r, g, b;
			if (!hlg) {  // HDR10: the signal is PQ already
				r = code10(rp);
				g = code10(gp);
				b = code10(bp);
			} else {
				float er = t.hlg[code10(rp)], eg = t.hlg[code10(gp)], eb = t.hlg[code10(bp)];
				float ys = 0.2627f * er + 0.6780f * eg + 0.0593f * eb;
				float k = t.hlg_ootf[code10(ys)] * 0.01f;  // system gamma, for a 1000-nit display, in 10000-nit units
				auto enc = [&](float e) {
					float d = std::min(e * k, 0.1f);
					int i = int(std::sqrt(d * 10.0f) * 4095.0f + 0.5f);
					return code10(t.hlg_pq[i < 4096 ? i : 4095]);
				};
				r = enc(er);
				g = enc(eg);
				b = enc(eb);
			}
			o[ox] = uint32_t(r) | (uint32_t(g) << 10) | (uint32_t(b) << 20) | (3u << 30);
		}
	}
}

float hdr_tone_peak(float nits) { return step_nits(nits_step(nits)); }

const float* hdr_tone_curve(float peak_nits, int brightness, float* inv_peak, float* white) {
	const ToneCurve& c = tone_curve(peak_nits, brightness);
	*inv_peak = c.inv_peak;
	*white = c.white;
	return c.scale;
}

void hdr_measure(const YuvPicture& p, float& peak_pq, float& avg_pq) {
	const int cols = 256, rows = 144, n = cols * rows;
	int hist[1024] = {};
	long sum = 0;
	for (int j = 0; j < rows; j++) {
		const int y = (j * p.height / rows + p.height / (2 * rows)) & ~1;  // the middle of each cell
		const uint8_t* yr = p.y + size_t(y) * p.y_stride;
		const uint8_t* ur = p.u + size_t(y / 2) * p.c_stride;
		const uint8_t* vr = p.interleaved ? ur : p.v + size_t(y / 2) * p.c_stride;
		for (int i = 0; i < cols; i++) {
			const int x = (i * p.width / cols + p.width / (2 * cols)) & ~1, cx = x / 2;
			const int u = p.interleaved ? sample(p, ur, cx * 2) : sample(p, ur, cx);
			const int v = p.interleaved ? sample(p, vr, cx * 2 + 1) : sample(p, vr, cx);
			float r, g, b;
			bt2020_rgb(sample(p, yr, x), u, v, r, g, b);
			const int c = code10(std::max(std::max(r, g), b));
			hist[c]++;
			sum += c;
		}
	}
	// The 99.9th percentile: the brightest 36 samples are left out, so that a
	// few bright specks do not set the peak (on Jellyfin's test clip it keeps
	// about 250 nits where the brightest sample is up to 500, and gives the
	// best match to the clip's SDR version).
	int c = 1023;
	for (int above = hist[c]; c > 0 && above <= n / 1000; above += hist[--c]) {}
	peak_pq = c / 1023.0f;
	avg_pq = float(sum) / (float(n) * 1023.0f);
}

float HdrPeak::update(float peak_pq, float avg_pq, double seconds, float cap_nits) {
	const float cap = pq_oetf(std::clamp(cap_nits, 100.0f, 10000.0f) * 0.0001f);
	const float m = std::clamp(peak_pq, pq_oetf(0.01f), cap);
	// A cut: far from what is being shown, and the picture before said the
	// same. A flash, or light and dark pictures in turn, are only smoothed.
	const bool far = std::abs(avg_pq - avg_) > kCutAvg || std::abs(m - peak_) > kCutPeak;
	const bool agree = std::abs(avg_pq - last_avg_) < kCutAvg / 2 && std::abs(m - last_peak_) < kCutPeak / 2;
	last_avg_ = avg_pq;
	last_peak_ = m;
	if (!started_ || (far && agree)) {
		started_ = true;
		peak_ = m;
		avg_ = avg_pq;
		step_ = peak_step(m);
	} else {
		const float a = 1.0f - std::exp(-float(std::clamp(seconds, 0.001, 0.25)) / kPeakTime);
		peak_ += (m - peak_) * a;
		avg_ += (avg_pq - avg_) * a;
		// a new step only well past the middle between two, so that it does not
		// go back and forth on a smoothed peak sitting between them
		if (std::abs((peak_ - pq_1000()) * kPeakSteps - float(step_)) > 0.75f) step_ = peak_step(peak_);
	}
	const int top = std::max(kStepMin, int(std::floor((cap - pq_1000()) * kPeakSteps + 1e-3f)));
	return step_nits(std::min(step_, top));
}
