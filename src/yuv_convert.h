// YUV 4:2:0 pictures to the RGBA frames the player shows, at the same size
// or exactly half (4K to the 1080p screen), with the right colours:
//
//   SDR: studio-range YUV with the BT.601 (SD) or BT.709 (HD) matrix;
//   HDR10 (PQ, BT.2020): the BT.2020 matrix, the PQ curve to light, BT.2020
//   to BT.709 primaries, tone mapping (the BT.2390 EETF on the PQ signal, as
//   mpv/libplacebo and Kodi do, from the video's peak to SDR white at 100
//   nits), then a 2.4 display gamma. Shown as plain SDR, HDR pictures looked
//   pale and purple (PS5 2026-10-06). The peak is measured on the pictures
//   being shown (HdrPeak), as mpv's hdr-compute-peak.
//
// Pure C++ with no FFmpeg or SDL, so it can be checked on a PC against
// FFmpeg's own conversion.
#pragma once

#include <cstdint>

struct YuvPicture {
	const uint8_t* y = nullptr;
	const uint8_t* u = nullptr;  // interleaved: the UV plane
	const uint8_t* v = nullptr;  // planar only
	int y_stride = 0, c_stride = 0;  // bytes
	bool interleaved = false;        // NV12-style UV plane
	bool wide = false;               // 16-bit samples
	int shift = 0;                   // wide: right shift to 10-bit values (0 low-aligned, 6 high-aligned)
	int width = 0, height = 0;
	float peak = 0;  // Hdr10: the brightest light in the video, in nits (0: 1000, what films are mastered for); ignored otherwise
	int brightness = 0;  // Hdr10 and Hlg: the player's brightness, -50 (darker) to 100 (brighter), SDR white 0.8^(v/25); ignored otherwise
};

enum class YuvColors { Bt601, Bt709, Hdr10, Hlg };  // Hlg: BT.2020 with the HLG curve, tone mapped like HDR10

// The same for the HDR output (colors must be Hdr10 or Hlg): no tone mapping. The picture stays BT.2020 PQ (HLG
// is converted to PQ, as BT.2100 describes) and each pixel is one 32-bit word, 10 bits per colour: R in bits 9-0,
// G in 19-10, B in 29-20, 3 in 31-30. That is what the HDR scanout and a GL_RGB10_A2 texture read.
void yuv_to_rgb10(const YuvPicture& pic, YuvColors colors, int scale, uint32_t* out, int out_w, int row_begin,
                  int row_end);

// Rows [row_begin, row_end) of the out_w x out_h RGBA output; out_w/out_h is
// the picture's size (scale 1) or half of it (scale 2). Safe to call from
// several threads on different rows.
void yuv_to_rgba(const YuvPicture& pic, YuvColors colors, int scale, uint8_t* out, int out_w, int row_begin,
                 int row_end);

// The tone curve yuv_to_rgba uses for an HDR10 picture with this peak (0: 1000; HLG: 1000) and brightness, for the GPU
// to apply the very same one (gl/video_gpu.cpp): 4096 factors, SDR light / light, indexed by sqrt(light / peak) as
// int(sqrt(light * inv_peak) * 4095 + 0.5), light in units of 100 nits; white is the SDR white in those units. Built
// once and never freed, like the CPU's own.
const float* hdr_tone_curve(float peak_nits, int brightness, float* inv_peak, float* white);

// The peak the tone curve really uses for a peak in nits (0: 1000): curves go in steps of 1/128 of the PQ signal
// from 1000 nits, 100 to 10000 nits.
float hdr_tone_peak(float nits);

// How bright an HDR10 picture is, on a 256 x 144 grid of its pixels: the 99.9th percentile and the average of the
// brightest of R', G' and B', as PQ signal (0..1). A few tenths of a millisecond on the console.
void hdr_measure(const YuvPicture& pic, float& peak_pq, float& avg_pq);

// The peak to tone map an HDR10 video from, followed over the pictures being shown, as mpv's hdr-compute-peak.
// Many streams carry no MaxCLL or mastering peak, and 1000 nits for a film whose scenes reach 300 compressed
// everything above 25 nits: films looked dark (PS5 2026-12-29). Smoothed over about a second, at once on a cut to
// another scene. One per playing video, on one thread.
class HdrPeak {
public:
	void reset() { started_ = false; }  // a new video, or a seek: the next picture sets the peak
	// One picture (hdr_measure) shown for `seconds`: the peak in nits, a step of hdr_tone_peak, never above
	// cap_nits (the video's MaxCLL or mastering peak, when it has one).
	float update(float peak_pq, float avg_pq, double seconds, float cap_nits = 10000);

private:
	bool started_ = false;
	float peak_ = 0, avg_ = 0, last_peak_ = 0, last_avg_ = 0;  // PQ signal
	int step_ = 0;
};
