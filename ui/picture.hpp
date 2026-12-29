// The player's picture controls: brightness, contrast, saturation, gamma and colour temperature, each -50..50 in
// steps of 5 (brightness up to 100), 0 leaving the picture as it is. They act on the SDR picture as it is shown
// (display-referred, 2.4 gamma), in this order:
//
//   brightness   the light times 1.25^(v/25), the same as the tone mapping's SDR white 0.8^(v/25) does to an HDR
//                video's mid-tones, so the one slider means the same for both (x0.64 to x2.44)
//   temperature  red times 1 + v/500 and blue times 1 - v/500: warmer above 0, cooler below (+-10%)
//   contrast     the distance from mid grey (signal 0.5) times 1 + v/100 (0.5 to 1.5)
//   saturation   the distance from the grey of the same luma (BT.709) times 1 + v/50 (-50: black and white)
//   gamma        the signal to the power 2^(-v/100): above 0 the mid-tones lighten, black and white stay
//
// The first four are linear, so they make one 3x4 matrix; the GPU applies it, clamps, raises to the gamma and clamps
// again (gl/hdr_out.cpp). picture_apply() is the same in C++, for tools/tests/run_picture_test.sh.

#pragma once

#include <algorithm>
#include <cmath>

namespace sx
{

enum PictureControl
{
    kPictureBrightness,
    kPictureContrast,
    kPictureSaturation,
    kPictureGamma,
    kPictureTemperature,
    kPictureCount
};
constexpr int kPictureMin = -50, kPictureMax = 50, kPictureStep = 5;
// Brightness goes further up: on a dim screen +50 was not light enough.
constexpr int kPictureBrightnessMax = 100;

inline int picture_max(int control)
{
    return control == kPictureBrightness ? kPictureBrightnessMax : kPictureMax;
}

struct PictureAdjust
{
    int v[kPictureCount] = {};
    bool identity() const
    {
        return std::all_of(v, v + kPictureCount, [](int x) { return x == 0; });
    }
    bool operator==(const PictureAdjust &o) const
    {
        return std::equal(v, v + kPictureCount, o.v);
    }
};

// Into the control's range, at the nearest step.
inline int picture_clamp(long value, int control)
{
    const long stepped = (value >= 0 ? value + kPictureStep / 2 : value - kPictureStep / 2) / kPictureStep * kPictureStep;
    return static_cast<int>(std::clamp<long>(stepped, kPictureMin, picture_max(control)));
}

// out = clamp(m[i][0..2] . rgb + m[i][3]), then to the power gamma.
struct PictureMatrix
{
    float m[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    float gamma = 1.0f;
    bool identity = true; // nothing to do: the picture is shown as it is
};

// brightness_done: the brightness the picture already has (an HDR video is made SDR with it, in its tone curve);
// only the rest is applied here.
inline PictureMatrix picture_matrix(const PictureAdjust &a, int brightness_done = 0)
{
    PictureMatrix p;
    const int brightness = a.v[kPictureBrightness] - brightness_done;
    if (brightness == 0 && a.v[kPictureContrast] == 0 && a.v[kPictureSaturation] == 0 && a.v[kPictureGamma] == 0 &&
        a.v[kPictureTemperature] == 0)
        return p;
    p.identity = false;
    // light x1.25^(v/25) is the 2.4-gamma signal x1.25^(v/60)
    const float gain = std::pow(1.25f, static_cast<float>(brightness) / (25.0f * 2.4f));
    const float t = static_cast<float>(a.v[kPictureTemperature]) / 500.0f;
    const float warm[3] = {1.0f + t, 1.0f, 1.0f - t};
    const float f = 1.0f + static_cast<float>(a.v[kPictureContrast]) / 100.0f;
    const float s = 1.0f + static_cast<float>(a.v[kPictureSaturation]) / 50.0f;
    const float luma[3] = {0.2126f, 0.7152f, 0.0722f};
    // saturation (s I + (1 - s) 1 luma^T) after contrast and the per-channel gains; the contrast's offset is grey,
    // which saturation keeps as it is (the luma weights add up to 1)
    for (int i = 0; i < 3; ++i)
    {
        for (int j = 0; j < 3; ++j)
            p.m[i][j] = ((i == j ? s : 0.0f) + (1.0f - s) * luma[j]) * f * warm[j] * gain;
        p.m[i][3] = 0.5f * (1.0f - f);
    }
    p.gamma = std::pow(2.0f, -static_cast<float>(a.v[kPictureGamma]) / 100.0f);
    return p;
}

inline void picture_apply(const PictureMatrix &p, float rgb[3])
{
    if (p.identity)
        return;
    float out[3];
    for (int i = 0; i < 3; ++i)
    {
        const float c = p.m[i][0] * rgb[0] + p.m[i][1] * rgb[1] + p.m[i][2] * rgb[2] + p.m[i][3];
        out[i] = std::clamp(std::pow(std::clamp(c, 0.0f, 1.0f), p.gamma), 0.0f, 1.0f);
    }
    for (int i = 0; i < 3; ++i)
        rgb[i] = out[i];
}

} // namespace sx
