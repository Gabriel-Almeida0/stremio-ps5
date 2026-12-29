// Video pictures made on the GPU at the video's own resolution, then brought down to the size they are shown at.
//
// The CPU used to make every picture at 1920 wide (src/yuv_convert.cpp, four threads), and the GPU stretched that to
// the screen: a 4K film on a 2560 x 1440 screen showed 1080p detail made soft (PS5 2026-12-29). Here the decoder's
// planes (as rectangle textures, hdr::planes_upload) go through one pass that does what yuv_to_rgba does, pixel for
// pixel, at the full size of the picture: the studio-range matrix (BT.709, BT.601, or BT.2020 with the PQ or HLG curve,
// the BT.2390 tone curve the CPU built for the measured peak and the brightness, highlight desaturation, the soft gamut
// clip and the 2.4 display gamma). Then two passes (across, then down) bring it to the size on screen with a
// Catmull-Rom filter widened by the ratio, so that 3840 -> 2560 does not alias the way plain bilinear sampling does.
#pragma once

#include "hdr_out.hpp"

#include <cstdint>

namespace sx::video
{

enum Colors
{
    kBt709 = 0,
    kBt601 = 1,
    kHdr10 = 2, // PQ, tone mapped
    kHlg = 3,   // HLG, tone mapped for a 1000-nit display
};

struct Input
{
    hdr::VideoPlanes planes; // uploaded already (y, uv, w, h, high_aligned, eight_bit)
    int colors = kBt709;
    // HDR10 and HLG: the tone curve the CPU uses (hdr_tone_curve, src/yuv_convert.h) and its two numbers
    const float *curve = nullptr;
    float inv_peak = 0, white = 1;
};

// The targets and the tone curve's texture, kept between pictures while the sizes stay.
struct State
{
    hdr::SdrTarget full, across, out;
    std::uint32_t curve = 0;
    const float *curve_sent = nullptr; // the curve in the texture (curves never change once built)
};

// The picture at out_w x out_h (no larger than the planes; equal: no filtering at all) as an RGBA8 texture that
// `state` owns, the top row first, as the toolkit's textures are. 0 if the driver refused something: *why then says
// which step (for the log), and the caller has the CPU make the pictures instead.
std::uint32_t render(State *state, const Input &in, int out_w, int out_h, const char **why);

// The colour pass alone, at the planes' size: the picture to compare with the CPU's (tools/preview).
std::uint32_t convert(State *state, const Input &in, const char **why);

void release(State *state);

} // namespace sx::video
