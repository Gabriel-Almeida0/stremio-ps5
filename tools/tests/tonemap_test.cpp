// HDR10 and HLG to SDR (src/yuv_convert.cpp) against a reference written here in double: the BT.2390 EETF on the PQ
// signal, from the video's peak to SDR white at 100 nits, then a 2.4 display gamma (BT.1886). The curve it replaced (Hable with a
// 2.5 gain) lifted shadows and flattened everything above about 400 nits: HDR films looked washed out on SDR
// screens. Also checks that SDR pictures convert exactly as before, times a 4K frame reduced to 1080p (the
// console's hardware decoder path) with the old and the new curve, follows the peak measured on the pictures (HdrPeak)
// through steady scenes, fades, cuts and flicker, checks the player's HDR brightness levels, and writes before/after PNGs:
//   tonemap_test <png folder> [--frame picture.yuv W H]   (picture: yuv420p10le, BT.2020 PQ)
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "yuv_convert.h"

// the library's own warnings under -Wextra (and sprintf on macOS) are not this test's
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#pragma GCC diagnostic pop

namespace {

// ---------------------------------------------------------------------------
// The reference, in double and nits

double pq_to_nits(double e) {
	const double m1 = 0.1593017578125, m2 = 78.84375, c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
	double p = std::pow(std::max(e, 0.0), 1.0 / m2);
	return 10000.0 * std::pow(std::max(p - c1, 0.0) / (c2 - c3 * p), 1.0 / m1);
}

double nits_to_pq(double l) {
	const double m1 = 0.1593017578125, m2 = 78.84375, c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
	double p = std::pow(std::clamp(l / 10000.0, 0.0, 1.0), m1);
	return std::pow((c1 + c2 * p) / (1.0 + c3 * p), m2);
}

const double kWhite = 100;  // nits shown as SDR white

double knee_nits(double peak) {
	double max_lum = nits_to_pq(kWhite) / nits_to_pq(peak);
	return pq_to_nits((1.5 * max_lum - 0.5) * nits_to_pq(peak));
}

// BT.2390: light in nits to SDR light, 1.0 = white
double ref_eetf(double l, double peak) {
	if (peak <= kWhite) return l / kWhite;
	double src = nits_to_pq(peak);
	double e = std::min(nits_to_pq(l) / src, 1.0);
	double max_lum = nits_to_pq(kWhite) / src, ks = 1.5 * max_lum - 0.5;
	if (e > ks) {
		double t = (e - ks) / (1 - ks), t2 = t * t, t3 = t2 * t;
		e = (2 * t3 - 3 * t2 + 1) * ks + (t3 - 2 * t2 + t) * (1 - ks) + (-2 * t3 + 3 * t2) * max_lum;
	}
	return pq_to_nits(e * src) / kWhite;
}

double ref_oetf(double l) {
	return std::pow(std::clamp(l, 0.0, 1.0), 1 / 2.4);
}

int ref_code(double nits, double peak) { return int(std::lround(ref_oetf(ref_eetf(nits, peak)) * 255)); }

// ---------------------------------------------------------------------------
// The curve before: Hable with kGain, copied from src/yuv_convert.cpp (version 1.6.1)

namespace old_curve {

const float kPeak = 10.0f;
const float kGain = 2.5f;
const int kOutLutSize = 4096;

float pq_eotf(float e) {
	const float m1 = 0.1593017578125f, m2 = 78.84375f, c1 = 0.8359375f, c2 = 18.8515625f, c3 = 18.6875f;
	float p = std::pow(std::max(e, 0.0f), 1.0f / m2);
	float l = std::pow(std::max(p - c1, 0.0f) / (c2 - c3 * p), 1.0f / m1);
	return l * 10000.0f / 100.0f;
}

float hable(float x) {
	const float a = 0.15f, b = 0.50f, c = 0.10f, d = 0.20f, e = 0.02f, f = 0.30f;
	return (x * (a * x + c * b) + d * e) / (x * (a * x + b) + d * f) - e / f;
}

float bt709_oetf(float l) {
	l = std::min(std::max(l, 0.0f), 1.0f);
	return l < 0.018f ? 4.5f * l : 1.099f * std::pow(l, 0.45f) - 0.099f;
}

float hlg_inverse_oetf(float e) {
	const float a = 0.17883277f, b = 0.28466892f, c = 0.55991073f;
	e = std::min(std::max(e, 0.0f), 1.0f);
	return e <= 0.5f ? e * e / 3.0f : (std::exp((e - c) / a) + b) / 12.0f;
}

struct Tables {
	float pq[1024], hlg[1024], hlg_ootf[1024];
	uint8_t out[kOutLutSize];
	float hable_norm;
	Tables() {
		for (int i = 0; i < 1024; i++) pq[i] = pq_eotf(i / 1023.0f);
		for (int i = 0; i < 1024; i++) hlg[i] = hlg_inverse_oetf(i / 1023.0f);
		for (int i = 0; i < 1024; i++) hlg_ootf[i] = std::pow(i / 1023.0f, 0.2f) * 10.0f;
		for (int i = 0; i < kOutLutSize; i++) {
			float s = i / float(kOutLutSize - 1);
			out[i] = uint8_t(std::lround(bt709_oetf(s * s) * 255.0f));
		}
		hable_norm = 1.0f / hable(kPeak);
	}
};

const Tables& tables() {
	static Tables t;
	return t;
}

inline uint8_t hdr_out(const Tables& t, float l) {
	if (l <= 0) return t.out[0];
	int i = int(std::sqrt(l) * (kOutLutSize - 1) + 0.5f);
	return t.out[i < kOutLutSize ? i : kOutLutSize - 1];
}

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

inline void tonemap_out(const Tables& t, uint8_t* o, float r, float g, float b) {
	float r7 = 1.6605f * r - 0.5876f * g - 0.0728f * b;
	float g7 = -0.1246f * r + 1.1329f * g - 0.0083f * b;
	float b7 = -0.0182f * r - 0.1006f * g + 1.1187f * b;
	float sig = std::max(std::max(r7, g7), std::max(b7, 1e-6f));
	float k = hable(sig) * t.hable_norm / sig;
	o[0] = hdr_out(t, r7 * k);
	o[1] = hdr_out(t, g7 * k);
	o[2] = hdr_out(t, b7 * k);
	o[3] = 255;
}

inline int sample(const YuvPicture& p, const uint8_t* row, int x) {
	return p.wide ? (reinterpret_cast<const uint16_t*>(row)[x] >> p.shift) & 1023 : row[x] << 2;
}

void yuv_to_rgba(const YuvPicture& p, bool hlg, int scale, uint8_t* out, int out_w, int row_begin, int row_end) {
	const Tables& t = tables();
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
			float rp, gp, bp;
			bt2020_rgb(yv, uv, vv, rp, gp, bp);
			if (!hlg) {
				tonemap_out(t, o, t.pq[code10(rp)] * kGain, t.pq[code10(gp)] * kGain, t.pq[code10(bp)] * kGain);
			} else {
				float r = t.hlg[code10(rp)], g = t.hlg[code10(gp)], b = t.hlg[code10(bp)];
				float ys = 0.2627f * r + 0.6780f * g + 0.0593f * b;
				float k = t.hlg_ootf[code10(ys)] * kGain;
				tonemap_out(t, o, r * k, g * k, b * k);
			}
		}
	}
}

}  // namespace old_curve

// ---------------------------------------------------------------------------
// SDR as converted before, copied from src/yuv_convert.cpp: it must not change

namespace old_sdr {

void yuv_to_rgba(const YuvPicture& p, bool bt601, int scale, uint8_t* out, int out_w, int rows) {
	const int rv = bt601 ? 409 : 459, gu = bt601 ? 100 : 55, gv = bt601 ? 208 : 136, bu = bt601 ? 516 : 541;
	auto clamp8 = [](int v) { return uint8_t(v < 0 ? 0 : v > 255 ? 255 : v); };
	for (int oy = 0; oy < rows; oy++) {
		uint8_t* o = out + size_t(oy) * out_w * 4;
		int sy = scale == 2 ? oy * 2 : oy;
		const uint8_t* y0 = p.y + size_t(sy) * p.y_stride;
		const uint8_t* y1 = scale == 2 ? y0 + p.y_stride : y0;
		const uint8_t* cu = p.u + size_t(sy / 2) * p.c_stride;
		const uint8_t* cv = p.interleaved ? cu : p.v + size_t(sy / 2) * p.c_stride;
		for (int ox = 0; ox < out_w; ox++, o += 4) {
			using old_curve::sample;
			int x = scale == 2 ? ox * 2 : ox;
			int y10 = scale == 2
			              ? (sample(p, y0, x) + sample(p, y0, x + 1) + sample(p, y1, x) + sample(p, y1, x + 1) + 2) >> 2
			              : sample(p, y0, x);
			int cx = x / 2;
			int u10 = p.interleaved ? sample(p, cu, cx * 2) : sample(p, cu, cx);
			int v10 = p.interleaved ? sample(p, cv, cx * 2 + 1) : sample(p, cv, cx);
			int c = 298 * ((y10 >> 2) - 16) + 128;
			int u = (u10 >> 2) - 128, v = (v10 >> 2) - 128;
			o[0] = clamp8((c + rv * v) >> 8);
			o[1] = clamp8((c - gu * u - gv * v) >> 8);
			o[2] = clamp8((c + bu * u) >> 8);
			o[3] = 255;
		}
	}
}

}  // namespace old_sdr

// ---------------------------------------------------------------------------
// Pictures

// A planar yuv420p10 picture that owns its planes
struct Planes {
	int w = 0, h = 0;
	std::vector<uint16_t> y, u, v;
	Planes(int w_, int h_) : w(w_), h(h_), y(size_t(w_) * h_), u(size_t(w_ / 2) * (h_ / 2)), v(u.size()) {}
	YuvPicture picture() const {
		YuvPicture p;
		p.y = reinterpret_cast<const uint8_t*>(y.data());
		p.u = reinterpret_cast<const uint8_t*>(u.data());
		p.v = reinterpret_cast<const uint8_t*>(v.data());
		p.y_stride = w * 2;
		p.c_stride = w / 2 * 2;
		p.wide = true;
		p.width = w;
		p.height = h;
		return p;
	}
};

uint16_t code(double v) { return uint16_t(std::clamp<long>(std::lround(v), 0, 1023)); }

// Non-linear BT.2020 R'G'B' to 10-bit studio-range Y'CbCr
void ycbcr(double r, double g, double b, uint16_t& y, uint16_t& cb, uint16_t& cr) {
	double l = 0.2627 * r + 0.6780 * g + 0.0593 * b;
	y = code(64 + 876 * l);
	cb = code(512 + 896 * (b - l) / 1.8814);
	cr = code(512 + 896 * (r - l) / 1.4746);
}

double hlg_oetf(double s) {
	const double a = 0.17883277, b = 0.28466892, c = 0.55991073;
	s = std::clamp(s, 0.0, 1.0);
	return s <= 1.0 / 12 ? std::sqrt(3 * s) : a * std::log(12 * s - b) + c;
}

// A grey ramp (0 to 4000 nits, or the whole HLG range, on a square-root scale) over saturated bars at three levels
// of light: red, green, blue, cyan, magenta, yellow and a skin tone.
Planes test_scene(bool hlg) {
	const int w = 1920, h = 1080;
	const double colours[7][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0, 1, 1}, {1, 0, 1}, {1, 1, 0}, {0.85, 0.55, 0.4}};
	const double levels[3] = {100, 400, 1000};  // nits; HLG: these over 1000, as scene light
	Planes s(w, h);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			double rgb[3];
			if (y < h / 4) {
				double t = double(x) / (w - 1);
				rgb[0] = rgb[1] = rgb[2] = hlg ? hlg_oetf(t * t) : nits_to_pq(t * t * 4000);
			} else {
				const double* c = colours[x * 7 / w];
				double level = levels[std::min((y - h / 4) * 3 / (h - h / 4), 2)];
				// BT.709 primaries to BT.2020, in light
				double lin[3] = {0.6274 * c[0] + 0.3293 * c[1] + 0.0433 * c[2], 0.0691 * c[0] + 0.9195 * c[1] + 0.0114 * c[2],
				                 0.0164 * c[0] + 0.0880 * c[1] + 0.8956 * c[2]};
				for (int i = 0; i < 3; i++) rgb[i] = hlg ? hlg_oetf(lin[i] * level / 1000) : nits_to_pq(lin[i] * level);
			}
			uint16_t yy, cb, cr;
			ycbcr(rgb[0], rgb[1], rgb[2], yy, cb, cr);
			s.y[size_t(y) * w + x] = yy;
			if (x % 2 == 0 && y % 2 == 0) {
				s.u[size_t(y / 2) * (w / 2) + x / 2] = cb;
				s.v[size_t(y / 2) * (w / 2) + x / 2] = cr;
			}
		}
	return s;
}

bool write_png(const std::string& path, const std::vector<uint8_t>& rgba, int w, int h) {
	bool ok = stbi_write_png(path.c_str(), w, h, 4, rgba.data(), w * 4) != 0;
	printf("  %s %s\n", ok ? "wrote" : "could not write", path.c_str());
	return ok;
}

bool before_after(const std::string& dir, const std::string& name, const Planes& s, bool hlg) {
	YuvPicture p = s.picture();
	p.peak = 1000;
	std::vector<uint8_t> before(size_t(s.w) * s.h * 4), after(before.size());
	old_curve::yuv_to_rgba(p, hlg, 1, before.data(), s.w, 0, s.h);
	yuv_to_rgba(p, hlg ? YuvColors::Hlg : YuvColors::Hdr10, 1, after.data(), s.w, 0, s.h);
	bool a = write_png(dir + "/before_" + name + ".png", before, s.w, s.h);
	bool b = write_png(dir + "/after_" + name + ".png", after, s.w, s.h);
	return a && b;
}

}  // namespace

int main(int argc, char** argv) {
	if (argc < 2) {
		fprintf(stderr, "usage: %s <png folder> [--frame picture.yuv W H]\n", argv[0]);
		return 2;
	}
	const std::string dir = argv[1];
	bool ok = true;
	auto check = [&](bool good, const char* what) {
		printf("  %-62s %s\n", what, good ? "ok" : "FAILED");
		ok = ok && good;
	};

	// Every 10-bit grey: Y 64 (black) to 940 (10000 nits), one per column, no colour
	const int first = 64, last = 940, n = last - first + 1;
	Planes grey(n + 1, 2);
	for (int y = 0; y < 2; y++)
		for (int x = 0; x <= n; x++) grey.y[size_t(y) * grey.w + x] = uint16_t(first + std::min(x, n - 1));
	std::fill(grey.u.begin(), grey.u.end(), 512);
	std::fill(grey.v.begin(), grey.v.end(), 512);
	std::vector<double> nits(n);
	for (int i = 0; i < n; i++) {
		// the light the converter sees: the signal rounded to a 10-bit PQ code, as it reads its table
		int c = int(float(i) * (1.0f / 876.0f) * 1023.0f + 0.5f);
		nits[i] = pq_to_nits(c / 1023.0);
	}
	auto nearest = [&](double l) {
		int best = 0;
		for (int i = 0; i < n; i++)
			if (std::abs(nits[i] - l) < std::abs(nits[best] - l)) best = i;
		return best;
	};
	std::vector<uint8_t> old_out(size_t(grey.w) * 2 * 4);
	old_curve::yuv_to_rgba(grey.picture(), false, 1, old_out.data(), grey.w, 0, 2);

	const double table_nits[] = {0, 0.1, 1, 5, 10, 36.5, 50, 100, 203, 300, 400, 600, 1000, 2000, 4000, 10000};
	const float peaks[] = {400, 1000, 0, 4000};
	for (float peak : peaks) {
		const double p_nits = hdr_tone_peak(peak);  // the step of the curves nearest to it
		YuvPicture p = grey.picture();
		p.peak = peak;
		std::vector<uint8_t> out(size_t(grey.w) * 2 * 4);
		yuv_to_rgba(p, YuvColors::Hdr10, 1, out.data(), grey.w, 0, 2);
		printf("\nHDR10 grey, peak %g nits%s, curve at %.1f (knee at %.1f nits)\n", peak, peak > 0 ? "" : " (0: 1000)", p_nits, knee_nits(p_nits));
		printf("  %8s  %5s  %5s  %9s\n", "nits", "old", "new", "reference");
		for (double l : table_nits) {
			int i = nearest(l);
			printf("  %8.2f  %5d  %5d  %9d\n", nits[i], old_out[i * 4 + 1], out[i * 4 + 1], ref_code(nits[i], p_nits));
		}
		int worst = 0, worst_at = 0;
		bool rising = true, top = true, linear = true;
		for (int i = 0; i < n; i++) {
			const uint8_t* o = &out[size_t(i) * 4];
			int ref = ref_code(nits[i], p_nits);
			for (int c = 0; c < 3; c++) {
				if (std::abs(o[c] - ref) > worst) {
					worst = std::abs(o[c] - ref);
					worst_at = i;
				}
				if (i > 0 && o[c] < out[size_t(i - 1) * 4 + c]) rising = false;
			}
			if (nits[i] >= p_nits && std::max({o[0], o[1], o[2]}) != 255) top = false;
			if (nits[i] < knee_nits(p_nits) && std::abs(o[1] - int(std::lround(ref_oetf(nits[i] / kWhite) * 255))) > 1)
				linear = false;
		}
		printf("  largest difference vs reference: %d of 255 (at %.2f nits)\n", worst, nits[worst_at]);
		check(worst <= 1, "within 1 of 255 of the reference (SC-001)");
		check(out[1] == 0 && out[0] == 0 && out[2] == 0, "0 nits -> 0");
		check(rising && top, "never darker for more light; the peak and above -> 255");
		check(linear, "below the knee: light/100 through a 2.4 gamma, +-1 (SC-002)");
	}

	// SDR: byte for byte as before, 8 and 10-bit, planar and NV12-style, same size and half
	{
		std::mt19937 rng(7);
		const int w = 64, h = 32;
		std::vector<uint16_t> y16(w * h), c16(w * h);
		std::vector<uint8_t> y8(w * h), c8(w * h);
		for (auto& v : y16) v = uint16_t(rng() % 1024);
		for (auto& v : c16) v = uint16_t(rng() % 1024);
		for (auto& v : y8) v = uint8_t(rng() % 256);
		for (auto& v : c8) v = uint8_t(rng() % 256);
		bool same = true;
		for (int wide = 0; wide < 2; wide++)
			for (int inter = 0; inter < 2; inter++)
				for (int scale = 1; scale <= 2; scale++)
					for (int bt601 = 0; bt601 < 2; bt601++) {
						YuvPicture p;
						p.wide = wide;
						p.interleaved = inter;
						p.width = w;
						p.height = h;
						p.y = wide ? reinterpret_cast<const uint8_t*>(y16.data()) : y8.data();
						p.u = wide ? reinterpret_cast<const uint8_t*>(c16.data()) : c8.data();
						p.v = p.u + (wide ? w : w / 2);  // planar: V after U on the same rows
						p.y_stride = wide ? w * 2 : w;
						p.c_stride = p.y_stride;
						p.peak = 4000;  // must not matter
						const int ow = w / scale, oh = h / scale;
						std::vector<uint8_t> a(size_t(ow) * oh * 4), b(a.size());
						old_sdr::yuv_to_rgba(p, bt601, scale, a.data(), ow, oh);
						yuv_to_rgba(p, bt601 ? YuvColors::Bt601 : YuvColors::Bt709, scale, b.data(), ow, 0, oh);
						if (a != b) same = false;
					}
		printf("\nSDR\n");
		check(same, "BT.601 and BT.709, 8 and 10-bit: identical to before (SC-005)");
	}

	// The peak followed over the pictures, at 24 frames a second: what HdrPeak gives for measured peaks and averages
	{
		const double dt = 1.0 / 24;
		auto pq = [](double nits) { return float(nits_to_pq(nits)); };
		auto near = [](double a, double b, double within) { return std::abs(a / b - 1) <= within; };
		printf("\nPeak followed over the pictures (HdrPeak, 24 fps)\n");

		HdrPeak e;
		float first = e.update(pq(400), 0.45f, dt);
		float at3 = 0, last = 0;
		bool steady = true;
		for (int i = 1; i <= 8 * 24; i++) {
			float v = e.update(pq(300), 0.45f, dt);
			if (i == 3 * 24) at3 = v;
			if (i > 3 * 24 && v != at3) steady = false;
			last = v;
		}
		printf("  steady scene, 400 then 300 nits: %.0f at once, %.0f after 3 s, %.0f after 8 s\n", first, at3, last);
		check(near(first, 400, 0.03) && near(at3, 300, 0.05) && steady, "steady scene: within 5% in 3 s, then no change (SC-002)");

		e.reset();
		bool falling = true;
		float prev = e.update(pq(600), 0.50f, dt);
		for (int i = 1; i <= 5 * 24; i++) {  // fades from 600 to 150 nits over 2 s, then stays
			double t = std::min(1.0, i / 48.0);
			float v = e.update(pq(600 + (150 - 600) * t), float(0.50 + (0.38 - 0.50) * t), dt);
			if (v > prev) falling = false;
			prev = v;
		}
		printf("  fade from 600 to 150 nits in 2 s: %.0f nits 3 s later\n", prev);
		check(falling && near(prev, 150, 0.10), "darker scene: the peak goes down with it, never up");

		e.reset();
		for (int i = 0; i < 48; i++) e.update(pq(1000), 0.55f, dt);
		float cut[4];
		for (float& v : cut) v = e.update(pq(150), 0.35f, dt);
		printf("  cut from 1000 to 150 nits: %.0f, %.0f, %.0f, %.0f\n", cut[0], cut[1], cut[2], cut[3]);
		check(near(cut[3], 150, 0.10), "cut to a dark scene: within 10% in 4 pictures (SC-003)");

		e.reset();
		float lo = 1e9f, hi = 0;
		int changes = 0;
		prev = 0;
		for (int i = 0; i < 10 * 24; i++) {  // light and dark pictures in turn
			float v = i % 2 ? e.update(pq(800), 0.55f, dt) : e.update(pq(250), 0.40f, dt);
			if (i >= 3 * 24) {
				lo = std::min(lo, v);
				hi = std::max(hi, v);
				if (v != prev) changes++;
			}
			prev = v;
		}
		std::mt19937 rng(3);
		e.reset();
		int noisy_changes = 0;
		prev = 0;
		for (int i = 0; i < 10 * 24; i++) {  // a steady 400 nits measured with +-5% of noise
			float v = e.update(pq(400 * (0.95 + 0.1 * (rng() % 1000) / 1000.0)), 0.45f, dt);
			if (i > 0 && v != prev) noisy_changes++;
			prev = v;
		}
		printf("  250 and 800 nits in turn: %.0f to %.0f nits after 3 s, %d changes; 400 +-5%%: %d changes in 10 s\n", lo, hi,
		       changes, noisy_changes);
		check(hi / lo < 1.15 && changes <= 2 && noisy_changes <= 2, "flicker and noise: no pumping, no change every picture (SC-004)");

		e.reset();
		float capped = e.update(pq(2000), 0.5f, dt, 500);
		e.reset();
		float floor = e.update(pq(20), 0.1f, dt);
		e.reset();
		float again = e.update(pq(700), 0.5f, dt);
		printf("  2000 nits with MaxCLL 500: %.0f; 20 nits: %.0f; after a reset, 700 nits: %.0f\n", capped, floor, again);
		check(capped <= 500 && floor >= 100 && floor < 105 && near(again, 700, 0.03), "never above the video's own peak, never below 100 nits, reset");

		// the steps between curves: neighbours at most 2 of 255 apart anywhere on the grey ramp
		std::vector<float> steps;
		for (float n = 100; n <= 10000; n *= 1.005f)
			if (steps.empty() || hdr_tone_peak(n) != steps.back()) steps.push_back(hdr_tone_peak(n));
		int step_diff = 0;
		std::vector<uint8_t> a(size_t(grey.w) * 2 * 4), b(a.size());
		for (size_t k = 0; k + 1 < steps.size(); k++) {
			YuvPicture p = grey.picture();
			p.peak = steps[k];
			yuv_to_rgba(p, YuvColors::Hdr10, 1, a.data(), grey.w, 0, 2);
			p.peak = steps[k + 1];
			yuv_to_rgba(p, YuvColors::Hdr10, 1, b.data(), grey.w, 0, 2);
			for (size_t i = 0; i < a.size(); i++) step_diff = std::max(step_diff, std::abs(a[i] - b[i]));
		}
		printf("  %zu curve steps from %.0f to %.0f nits; neighbours differ by %d of 255 at most\n", steps.size(), steps.front(),
		       steps.back(), step_diff);
		check(steps.size() == 64 && step_diff <= 2, "64 steps of curves, neighbours within 2 of 255");

		// the measurement: a flat grey picture at 300 nits
		Planes flat(640, 360);
		uint16_t fy, fcb, fcr;
		ycbcr(nits_to_pq(300), nits_to_pq(300), nits_to_pq(300), fy, fcb, fcr);
		std::fill(flat.y.begin(), flat.y.end(), fy);
		std::fill(flat.u.begin(), flat.u.end(), fcb);
		std::fill(flat.v.begin(), flat.v.end(), fcr);
		float mp, ma;
		hdr_measure(flat.picture(), mp, ma);
		printf("  measured on a flat 300-nit picture: peak %.0f nits, average %.0f nits\n", pq_to_nits(mp), pq_to_nits(ma));
		check(near(pq_to_nits(mp), 300, 0.03) && near(pq_to_nits(ma), 300, 0.03), "the measurement of a flat picture");
	}

	// The player's brightness: -50 to 100 always lighter at every step of 5, 0 the curve as it is, values between
	// steps on the nearest one
	{
		bool rising = true, zero_same = true, lighter = true, stepped = true;
		for (int hlg = 0; hlg < 2; hlg++)
			for (float peak : {300.0f, 1000.0f}) {
				YuvPicture p = grey.picture();
				p.peak = peak;
				std::vector<uint8_t> plain(size_t(grey.w) * 2 * 4), out[31], between(plain.size());
				const YuvColors colors = hlg ? YuvColors::Hlg : YuvColors::Hdr10;
				yuv_to_rgba(p, colors, 1, plain.data(), grey.w, 0, 2);
				for (int level = -10; level <= 20; level++) {
					p.brightness = level * 5;
					out[level + 10].resize(plain.size());
					yuv_to_rgba(p, colors, 1, out[level + 10].data(), grey.w, 0, 2);
				}
				p.brightness = 23;
				yuv_to_rgba(p, colors, 1, between.data(), grey.w, 0, 2);
				if (between != out[15]) stepped = false;
				if (out[10] != plain) zero_same = false;
				for (int l = 0; l < 30; l++) {
					bool more = false;
					for (size_t i = 0; i < plain.size(); i++) {
						if (out[l + 1][i] < out[l][i]) rising = false;
						if (out[l + 1][i] > out[l][i]) more = true;
					}
					if (!more) lighter = false;
				}
				const int mid = nearest(20) * 4 + 1;  // a 20-nit grey
				printf("\n%s, peak %g: 20 nits at brightness -50 -25 0 25 50 100: %d %d %d %d %d %d", hlg ? "HLG" : "HDR10", peak,
				       out[0][mid], out[5][mid], out[10][mid], out[15][mid], out[20][mid], out[30][mid]);
			}
		printf("\nSDR white at brightness 100: %.1f nits (100 x 0.8^4)\n", 100.0 * std::pow(0.8, 4));
		check(rising && lighter, "brightness -50..100: lighter at every step, never darker anywhere");
		check(zero_same, "brightness 0: the same as without it");
		check(stepped, "brightness 23: the curve of 25");
	}

	// Time: a 4K NV12-style 10-bit frame to 1080p, as from the console's hardware decoder
	{
		const int w = 3840, h = 2160, ow = w / 2, oh = h / 2;
		std::vector<uint16_t> y(size_t(w) * h), uv(size_t(w) * h / 2);
		for (int j = 0; j < h; j++)
			for (int i = 0; i < w; i++) y[size_t(j) * w + i] = uint16_t(64 + (i * 7 + j * 3) % 877);
		for (int j = 0; j < h / 2; j++)
			for (int i = 0; i < w; i++) uv[size_t(j) * w + i] = uint16_t(312 + (i * 5 + j * 11) % 400);
		YuvPicture p;
		p.y = reinterpret_cast<const uint8_t*>(y.data());
		p.u = reinterpret_cast<const uint8_t*>(uv.data());
		p.y_stride = p.c_stride = w * 2;
		p.interleaved = p.wide = true;
		p.width = w;
		p.height = h;
		p.peak = 1000;
		std::vector<uint8_t> out(size_t(ow) * oh * 4);
		auto run = [&](bool old_one) {
			auto t0 = std::chrono::steady_clock::now();
			if (old_one) old_curve::yuv_to_rgba(p, false, 2, out.data(), ow, 0, oh);
			else yuv_to_rgba(p, YuvColors::Hdr10, 2, out.data(), ow, 0, oh);
			return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
		};
		run(true);
		run(false);
		const int reps = 30;
		double old_ms = 0, new_ms = 0;
		for (int r = 0; r < reps; r++) {  // taken in turns, so that a busy moment costs both alike
			old_ms += run(true);
			new_ms += run(false);
		}
		old_ms /= reps;
		new_ms /= reps;
		printf("\n4K -> 1080p HDR10 frame, one thread, average of %d: old %.2f ms, new %.2f ms (%.0f%%)\n", reps, old_ms,
		       new_ms, new_ms / old_ms * 100);
		// This picture's random colours are nearly all outside BT.709, the worst case for the gamut step (a division
		// per pixel): about twice the old time here. Film frames cost 25-40% more, a few ms on the four threads.
		check(new_ms <= old_ms * 2.5, "new no slower than 250% of the old on this worst case (SC-004)");

		// With the peak measured on every picture (as the player does it) and a brightness, against the fixed peak
		HdrPeak e;
		auto dynamic = [&] {
			auto t0 = std::chrono::steady_clock::now();
			float mp, ma;
			hdr_measure(p, mp, ma);
			YuvPicture d = p;
			d.peak = e.update(mp, ma, 1.0 / 24);
			d.brightness = 25;
			yuv_to_rgba(d, YuvColors::Hdr10, 2, out.data(), ow, 0, oh);
			return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
		};
		dynamic();
		double fixed_ms = 0, dynamic_ms = 0;
		for (int r = 0; r < reps; r++) {
			fixed_ms += run(false);
			dynamic_ms += dynamic();
		}
		fixed_ms /= reps;
		dynamic_ms /= reps;
		printf("  measured peak: %.2f ms against %.2f ms with the fixed peak (%.0f%%)\n", dynamic_ms, fixed_ms,
		       dynamic_ms / fixed_ms * 100);
		check(dynamic_ms <= fixed_ms * 1.10, "measured peak no more than 10% slower than the fixed one (SC-006)");
	}

	printf("\nPNGs\n");
	check(before_after(dir, "ramp", test_scene(false), false), "before/after ramp and bars, HDR10");
	check(before_after(dir, "hlg", test_scene(true), true), "before/after ramp and bars, HLG");

	if (argc >= 6 && std::strcmp(argv[2], "--frame") == 0) {
		const int w = std::atoi(argv[4]), h = std::atoi(argv[5]);
		Planes f(w, h);
		FILE* file = fopen(argv[3], "rb");
		bool read = file && fread(f.y.data(), 2, f.y.size(), file) == f.y.size() &&
		            fread(f.u.data(), 2, f.u.size(), file) == f.u.size() && fread(f.v.data(), 2, f.v.size(), file) == f.v.size();
		if (file) fclose(file);
		check(read && before_after(dir, "frame", f, false), "before/after frame");
		if (read) {
			// the peak the player would settle on for this picture, held for a few seconds
			float mp, ma, peak = 0;
			hdr_measure(f.picture(), mp, ma);
			HdrPeak e;
			for (int i = 0; i < 120; i++) peak = e.update(mp, ma, 1.0 / 24);
			YuvPicture p = f.picture();
			p.peak = peak;
			std::vector<uint8_t> out(size_t(w) * h * 4);
			yuv_to_rgba(p, YuvColors::Hdr10, 1, out.data(), w, 0, h);
			printf("  measured: peak %.0f nits, average %.0f nits; tone mapped from %.0f nits\n", pq_to_nits(mp), pq_to_nits(ma), peak);
			check(write_png(dir + "/dynamic_frame.png", out, w, h), "frame with the measured peak");
		}
	}

	puts(ok ? "tonemap OK" : "tonemap FAILED");
	return ok ? 0 : 1;
}
