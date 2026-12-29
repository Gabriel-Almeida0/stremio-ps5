// "gpuconv": the GPU's video pictures (gl/video_gpu.cpp) against the CPU's (src/yuv_convert.cpp), on synthetic
// pictures in every format the player hands over and on real frames, and a picture of how sharp a 4K frame comes out
// on a 2560 x 1440 screen, before (CPU at 1920, then stretched bilinearly) and now (straight from 4K on the GPU).
// Frames are read from $FRAMES (default /frames): hdr_5/15/24.yuv (1920x1080 yuv420p10le, PQ) with sdr_N.png, the
// SDR version of the same frames; hdr4k.yuv (3840x2160), hdr1440.yuv (2560x1440); detail4k.yuv (3840x2160 yuv420p).
#include "gpu_conv.hpp"

#include "video_gpu.hpp"
#include "yuv_convert.h"

#include "stb_image.h"
#include "../../third_party/hui/third_party/stb/stb_image_write.h"

#include <GL/glcorearb.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <tuple>
#include <vector>

namespace sx::preview
{

namespace
{

// A picture as the player hands it to the GPU: the Y plane, then the UV plane (interleaved), 16-bit words (10 bits low
// or high) or bytes.
struct Planes
{
    int w = 0, h = 0;
    bool eight = false, high = false;
    std::vector<std::uint16_t> y16, uv16;
    std::vector<std::uint8_t> y8, uv8;
    Planes(int w_, int h_, bool eight_, bool high_) : w(w_), h(h_), eight(eight_), high(high_)
    {
        if (eight)
        {
            y8.resize(size_t(w) * h);
            uv8.resize(size_t(w) * (h / 2));
        }
        else
        {
            y16.resize(size_t(w) * h);
            uv16.resize(size_t(w) * (h / 2));
        }
    }
    // v: a 10-bit value (8-bit pictures keep its top 8 bits)
    void set_y(int x, int yy, int v)
    {
        if (eight)
            y8[size_t(yy) * w + x] = std::uint8_t(v >> 2);
        else
            y16[size_t(yy) * w + x] = std::uint16_t(high ? v << 6 : v);
    }
    void set_uv(int cx, int cy, int u, int v)
    {
        const size_t i = size_t(cy) * w + size_t(cx) * 2;
        if (eight)
        {
            uv8[i] = std::uint8_t(u >> 2);
            uv8[i + 1] = std::uint8_t(v >> 2);
        }
        else
        {
            uv16[i] = std::uint16_t(high ? u << 6 : u);
            uv16[i + 1] = std::uint16_t(high ? v << 6 : v);
        }
    }
    YuvPicture picture() const
    {
        YuvPicture p;
        p.y = eight ? y8.data() : reinterpret_cast<const std::uint8_t *>(y16.data());
        p.u = eight ? uv8.data() : reinterpret_cast<const std::uint8_t *>(uv16.data());
        p.y_stride = p.c_stride = w * (eight ? 1 : 2);
        p.interleaved = true;
        p.wide = !eight;
        p.shift = high ? 6 : 0;
        p.width = w;
        p.height = h;
        return p;
    }
};

// yuv420p10le (or yuv420p) from a file, as planes_from_av makes it
bool read_frame(const std::string &path, Planes &f)
{
    FILE *file = std::fopen(path.c_str(), "rb");
    if (!file)
        return false;
    const size_t n = size_t(f.w) * f.h, c = n / 4, bytes = f.eight ? 1 : 2;
    std::vector<std::uint8_t> raw((n + 2 * c) * bytes);
    const bool ok = std::fread(raw.data(), 1, raw.size(), file) == raw.size();
    std::fclose(file);
    if (!ok)
        return false;
    auto at = [&](size_t i) { return f.eight ? int(raw[i]) << 2 : int(raw[2 * i] | (raw[2 * i + 1] << 8)); };
    for (int y = 0; y < f.h; ++y)
        for (int x = 0; x < f.w; ++x)
            f.set_y(x, y, at(size_t(y) * f.w + x));
    for (int y = 0; y < f.h / 2; ++y)
        for (int x = 0; x < f.w / 2; ++x)
            f.set_uv(x, y, at(n + size_t(y) * (f.w / 2) + x), at(n + c + size_t(y) * (f.w / 2) + x));
    return true;
}

std::vector<std::uint8_t> read_target(const hdr::SdrTarget &t)
{
    std::vector<std::uint8_t> px(size_t(t.w) * t.h * 4);
    glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, t.w, t.h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return px;
}

const hdr::SdrTarget &target_of(const video::State &s, std::uint32_t tex)
{
    return tex == s.out.texture ? s.out : tex == s.across.texture ? s.across : s.full;
}

struct Result
{
    bool ok = false;
    int worst = 0;
    double off = 0; // share of channels that differ at all
    std::vector<std::uint8_t> gpu, cpu;
};

// The colour pass on the GPU and yuv_to_rgba on the CPU, at the picture's size.
Result compare(video::State &s, const Planes &f, YuvColors colors, float peak, int brightness)
{
    Result r;
    hdr::VideoPlanes planes;
    if (!hdr::planes_upload(&planes, f.w, f.h, f.eight ? (const void *)f.y8.data() : f.y16.data(),
                            f.eight ? (const void *)f.uv8.data() : f.uv16.data(), f.eight))
        return r;
    planes.high_aligned = f.high;
    video::Input in;
    in.planes = planes;
    in.colors = colors == YuvColors::Bt601 ? video::kBt601 : colors == YuvColors::Hdr10 ? video::kHdr10
              : colors == YuvColors::Hlg  ? video::kHlg
                                          : video::kBt709;
    if (in.colors >= video::kHdr10)
        in.curve = hdr_tone_curve(colors == YuvColors::Hlg ? 1000.0f : peak, brightness, &in.inv_peak, &in.white);
    const char *why = "";
    if (video::convert(&s, in, &why) == 0)
    {
        std::printf("  the GPU refused: %s\n", why);
        return r;
    }
    r.gpu = read_target(s.full);
    const GLuint old[2] = {planes.y, planes.uv};
    glDeleteTextures(2, old);
    YuvPicture p = f.picture();
    p.peak = peak;
    p.brightness = brightness;
    r.cpu.resize(r.gpu.size());
    yuv_to_rgba(p, colors, 1, r.cpu.data(), f.w, 0, f.h);
    long differ = 0;
    for (size_t i = 0; i < r.cpu.size(); i += 4)
        for (int k = 0; k < 3; ++k)
        {
            const int d = std::abs(int(r.gpu[i + k]) - int(r.cpu[i + k]));
            r.worst = std::max(r.worst, d);
            differ += d != 0;
        }
    r.off = double(differ) / double(r.cpu.size() / 4 * 3);
    r.ok = true;
    return r;
}

double psnr(const std::vector<std::uint8_t> &a, const std::uint8_t *rgba_b, size_t pixels)
{
    double se = 0;
    for (size_t i = 0; i < pixels; ++i)
        for (int k = 0; k < 3; ++k)
        {
            const double d = double(a[i * 4 + k]) - double(rgba_b[i * 4 + k]);
            se += d * d;
        }
    const double mse = se / double(pixels * 3);
    return mse <= 0 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 / mse);
}

// A separable Lanczos-3 reduction in doubles: the reference "ideal" picture for the sharpness comparison.
std::vector<std::uint8_t> lanczos(const std::vector<std::uint8_t> &src, int sw, int sh, int dw, int dh)
{
    auto pass = [](const std::vector<double> &in, int w, int h, int n, bool down) {
        const int len = down ? h : w, other = down ? w : h;
        std::vector<double> out(size_t(down ? w : n) * (down ? n : h) * 3);
        const double r = double(len) / n, support = 3.0 * std::max(1.0, r);
        for (int o = 0; o < other; ++o)
            for (int d = 0; d < n; ++d)
            {
                const double c = (d + 0.5) * r - 0.5;
                double sum[3] = {0, 0, 0}, ws = 0;
                for (int i = int(std::floor(c - support)) + 1; i <= int(std::floor(c + support)); ++i)
                {
                    const double x = (i - c) / std::max(1.0, r);
                    const double wgt = x == 0 ? 1 : std::fabs(x) >= 3 ? 0 : 3 * std::sin(M_PI * x) * std::sin(M_PI * x / 3) / (M_PI * M_PI * x * x);
                    const int k = std::clamp(i, 0, len - 1);
                    const size_t at = down ? (size_t(k) * w + o) * 3 : (size_t(o) * w + k) * 3;
                    for (int ch = 0; ch < 3; ++ch)
                        sum[ch] += wgt * in[at + ch];
                    ws += wgt;
                }
                const size_t to = down ? (size_t(d) * w + o) * 3 : (size_t(o) * n + d) * 3;
                for (int ch = 0; ch < 3; ++ch)
                    out[to + ch] = sum[ch] / ws;
            }
        return out;
    };
    std::vector<double> a(size_t(sw) * sh * 3);
    for (size_t i = 0; i < size_t(sw) * sh; ++i)
        for (int k = 0; k < 3; ++k)
            a[i * 3 + k] = src[i * 4 + k];
    const std::vector<double> b = pass(pass(a, sw, sh, dw, false), dw, sh, dh, true);
    std::vector<std::uint8_t> out(size_t(dw) * dh * 4, 255);
    for (size_t i = 0; i < size_t(dw) * dh; ++i)
        for (int k = 0; k < 3; ++k)
            out[i * 4 + k] = std::uint8_t(std::clamp(std::lround(b[i * 3 + k]), 0L, 255L));
    return out;
}

// Bilinear sampling of an RGBA picture at another size, as the GPU draws a texture into a larger rectangle.
std::vector<std::uint8_t> bilinear(const std::vector<std::uint8_t> &src, int sw, int sh, int dw, int dh)
{
    std::vector<std::uint8_t> out(size_t(dw) * dh * 4, 255);
    for (int y = 0; y < dh; ++y)
        for (int x = 0; x < dw; ++x)
        {
            const float fx = std::clamp((x + 0.5f) * sw / dw - 0.5f, 0.0f, float(sw - 1)),
                        fy = std::clamp((y + 0.5f) * sh / dh - 0.5f, 0.0f, float(sh - 1));
            const int x0 = int(fx), y0 = int(fy), x1 = std::min(x0 + 1, sw - 1), y1 = std::min(y0 + 1, sh - 1);
            const float ax = fx - x0, ay = fy - y0;
            for (int k = 0; k < 3; ++k)
            {
                auto at = [&](int xx, int yy) { return float(src[(size_t(yy) * sw + xx) * 4 + k]); };
                const float v = (at(x0, y0) * (1 - ax) + at(x1, y0) * ax) * (1 - ay) + (at(x0, y1) * (1 - ax) + at(x1, y1) * ax) * ay;
                out[(size_t(y) * dw + x) * 4 + k] = std::uint8_t(std::lround(v));
            }
        }
    return out;
}

// How much fine detail a picture keeps: the mean squared difference between neighbours (luma).
double detail(const std::vector<std::uint8_t> &px, int w, int h)
{
    double sum = 0;
    for (int y = 0; y + 1 < h; ++y)
        for (int x = 0; x + 1 < w; ++x)
        {
            auto luma = [&](int xx, int yy) {
                const std::uint8_t *p = &px[(size_t(yy) * w + xx) * 4];
                return 0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2];
            };
            const double dx = luma(x + 1, y) - luma(x, y), dy = luma(x, y + 1) - luma(x, y);
            sum += dx * dx + dy * dy;
        }
    return sum / (double(w - 1) * (h - 1));
}

bool write(const std::string &path, const std::vector<std::uint8_t> &px, int w, int h)
{
    const bool ok = stbi_write_png(path.c_str(), w, h, 4, px.data(), w * 4) != 0;
    std::printf("  wrote %s\n", path.c_str());
    return ok;
}

} // namespace

int run_gpuconv(const std::string &out)
{
    stbi_flip_vertically_on_write(0); // these pictures are read top row first
    const char *env = std::getenv("FRAMES");
    const std::string frames = env ? env : "/frames";
    bool ok = true;
    video::State s;

    // 1. Synthetic pictures: every format the player hands over, every colour mode, values over the whole 10-bit
    // range (out-of-range and noisy chroma too), each at a few peaks and brightnesses.
    std::printf("synthetic pictures, GPU vs CPU (largest difference of 255; share of channels off by any)\n");
    std::mt19937 rng(5);
    for (int fmt = 0; fmt < 3; ++fmt)
    {
        const bool eight = fmt == 0, high = fmt == 2;
        Planes f(318, 178, eight, high); // even, not a multiple of 4: rows of odd byte counts
        for (int y = 0; y < f.h; ++y)
            for (int x = 0; x < f.w; ++x)
                f.set_y(x, y, (x < f.w / 2) ? 64 + (x * 876) / (f.w / 2) : int(rng() % 1024));
        for (int y = 0; y < f.h / 2; ++y)
            for (int x = 0; x < f.w / 2; ++x)
            {
                const int bar = (x * 8) / (f.w / 2);
                const int u = y < f.h / 4 ? 64 + bar * 120 : int(rng() % 1024), v = y < f.h / 4 ? 960 - bar * 110 : int(rng() % 1024);
                f.set_uv(x, y, u, v);
            }
        const char *name = eight ? "8-bit" : high ? "10-bit high" : "10-bit low";
        for (YuvColors c : {YuvColors::Bt709, YuvColors::Bt601})
        {
            const Result r = compare(s, f, c, 0, 0);
            std::printf("  %-11s %s: %d (%.4f%%)\n", name, c == YuvColors::Bt709 ? "BT.709" : "BT.601", r.worst, r.off * 100);
            ok = ok && r.ok && r.worst <= 1;
        }
        for (float peak : {300.0f, 1000.0f, 4000.0f})
            for (int b : {-50, 0, 100})
            {
                const Result r = compare(s, f, YuvColors::Hdr10, peak, b);
                std::printf("  %-11s HDR10 peak %4.0f brightness %+4d: %d (%.4f%%)\n", name, peak, b, r.worst, r.off * 100);
                ok = ok && r.ok && r.worst <= 2;
            }
        for (int b : {-50, 0, 100})
        {
            const Result r = compare(s, f, YuvColors::Hlg, 0, b);
            std::printf("  %-11s HLG brightness %+4d: %d (%.4f%%)\n", name, b, r.worst, r.off * 100);
            ok = ok && r.ok && r.worst <= 2;
        }
    }

    // 2. Real HDR10 frames with the peak the player settles on, and how close each comes to the SDR version.
    std::printf("real HDR10 frames (1920x1080), tone mapped from the measured peak\n");
    for (int n : {5, 15, 24})
    {
        Planes f(1920, 1080, false, false);
        if (!read_frame(frames + "/hdr_" + std::to_string(n) + ".yuv", f))
        {
            std::printf("  hdr_%d.yuv: not found in %s\n", n, frames.c_str());
            ok = false;
            continue;
        }
        float mp, ma, peak = 0;
        hdr_measure(f.picture(), mp, ma);
        HdrPeak e;
        for (int i = 0; i < 120; i++)
            peak = e.update(mp, ma, 1.0 / 24);
        const Result r = compare(s, f, YuvColors::Hdr10, peak, 0);
        int w = 0, h = 0, comp = 0;
        unsigned char *ref = stbi_load((frames + "/sdr_" + std::to_string(n) + ".png").c_str(), &w, &h, &comp, 4);
        if (r.ok && ref && w == f.w && h == f.h)
        {
            const double pg = psnr(r.gpu, ref, size_t(w) * h), pc = psnr(r.cpu, ref, size_t(w) * h);
            std::printf("  hdr_%d: peak %.0f nits, GPU vs CPU %d (%.4f%%); PSNR against sdr_%d.png: GPU %.2f dB, CPU %.2f dB\n", n,
                        peak, r.worst, r.off * 100, n, pg, pc);
            ok = ok && r.worst <= 2 && pg >= pc - 0.1;
        }
        else
        {
            std::printf("  hdr_%d: %s\n", n, r.ok ? "sdr png missing" : "GPU failed");
            ok = false;
        }
        if (ref)
            stbi_image_free(ref);
        if (n == 5 && r.ok)
            write(out + "/gpuconv_hdr_5.png", r.gpu, f.w, f.h);
    }

    // 3. Other sizes: 4K, and 2560x1440 (which swscale used to show untoned).
    for (const auto &[file, w, h] : {std::tuple<const char *, int, int>{"hdr4k.yuv", 3840, 2160}, {"hdr1440.yuv", 2560, 1440}})
    {
        Planes f(w, h, false, false);
        if (!read_frame(frames + "/" + file, f))
        {
            std::printf("  %s: not found\n", file);
            ok = false;
            continue;
        }
        float mp, ma;
        hdr_measure(f.picture(), mp, ma);
        HdrPeak e;
        const float peak = e.update(mp, ma, 1.0 / 24);
        const Result r = compare(s, f, YuvColors::Hdr10, peak, 0);
        std::printf("  %s (%dx%d) HDR10: GPU vs CPU %d (%.4f%%)\n", file, w, h, r.worst, r.off * 100);
        ok = ok && r.ok && r.worst <= 2;
        if (r.ok && h == 1440)
            write(out + "/gpuconv_hdr_1440.png", r.gpu, w, h);
    }

    // 4. Sharpness: a detailed 4K SDR frame on a 2560x1440 screen.
    std::printf("sharpness, 3840x2160 to 2560x1440\n");
    {
        const int sw = 3840, sh = 2160, dw = 2560, dh = 1440;
        Planes f(sw, sh, true, false);
        if (!read_frame(frames + "/detail4k.yuv", f))
        {
            std::printf("  detail4k.yuv: not found\n");
            ok = false;
        }
        else
        {
            // before: the CPU at half size (2x2 average), drawn bilinearly into the 2560x1440 rectangle
            std::vector<std::uint8_t> half(size_t(sw / 2) * (sh / 2) * 4), full(size_t(sw) * sh * 4);
            yuv_to_rgba(f.picture(), YuvColors::Bt709, 2, half.data(), sw / 2, 0, sh / 2);
            const std::vector<std::uint8_t> before = bilinear(half, sw / 2, sh / 2, dw, dh);
            // the reference: the full picture (the CPU at full size) through Lanczos-3 in doubles
            yuv_to_rgba(f.picture(), YuvColors::Bt709, 1, full.data(), sw, 0, sh);
            const std::vector<std::uint8_t> ideal = lanczos(full, sw, sh, dw, dh);
            // plain bilinear from 4K (what drawing the 4K texture smaller would do), for the record
            const std::vector<std::uint8_t> plain = bilinear(full, sw, sh, dw, dh);
            // now: the GPU, colour at 4K, then the Catmull-Rom reduction
            hdr::VideoPlanes planes;
            hdr::planes_upload(&planes, sw, sh, f.y8.data(), f.uv8.data(), true);
            video::Input in;
            in.planes = planes;
            const char *why = "";
            const std::uint32_t tex = video::render(&s, in, dw, dh, &why);
            if (tex == 0)
            {
                std::printf("  the GPU refused: %s\n", why);
                ok = false;
            }
            else
            {
                const std::vector<std::uint8_t> now = read_target(target_of(s, tex));
                std::printf("  detail (mean squared neighbour difference): before %.1f, now %.1f, 4K bilinear %.1f, Lanczos-3 %.1f\n",
                            detail(before, dw, dh), detail(now, dw, dh), detail(plain, dw, dh), detail(ideal, dw, dh));
                std::printf("  PSNR against the Lanczos-3 reference: before %.2f dB, now %.2f dB, 4K bilinear %.2f dB\n",
                            psnr(before, ideal.data(), size_t(dw) * dh), psnr(now, ideal.data(), size_t(dw) * dh),
                            psnr(plain, ideal.data(), size_t(dw) * dh));
                ok = ok && psnr(now, ideal.data(), size_t(dw) * dh) > psnr(before, ideal.data(), size_t(dw) * dh);
                write(out + "/sharpness_before.png", before, dw, dh);
                write(out + "/sharpness_now.png", now, dw, dh);
                // side by side, 2x enlarged (nearest), two crops: the fractal's detail and the zone plate's edge
                const int cw = 400, ch = 300, z = 2;
                std::vector<std::uint8_t> side(size_t(cw * z * 2 + 8) * (ch * z * 2 + 8) * 4, 255);
                const int SW = cw * z * 2 + 8;
                const int crops[2][2] = {{420, 560}, {2100, 1100}};
                for (int row = 0; row < 2; ++row)
                    for (int col = 0; col < 2; ++col)
                    {
                        const std::vector<std::uint8_t> &src = col == 0 ? before : now;
                        for (int y = 0; y < ch * z; ++y)
                            for (int x = 0; x < cw * z; ++x)
                            {
                                const std::uint8_t *p = &src[(size_t(crops[row][1] + y / z) * dw + crops[row][0] + x / z) * 4];
                                std::uint8_t *o = &side[(size_t(row * (ch * z + 8) + y) * SW + col * (cw * z + 8) + x) * 4];
                                o[0] = p[0];
                                o[1] = p[1];
                                o[2] = p[2];
                                o[3] = 255;
                            }
                    }
                write(out + "/sharpness_side.png", side, SW, ch * z * 2 + 8);
            }
            const GLuint old[2] = {planes.y, planes.uv};
            glDeleteTextures(2, old);
        }
    }

    // 5. A refusal is reported, not drawn: no planes -> 0 and the reason.
    {
        video::Input in;
        const char *why = "";
        const bool refused = video::render(&s, in, 100, 100, &why) == 0 && why[0] != '\0';
        std::printf("a picture the GPU cannot make is refused with a reason: %s (%s)\n", refused ? "yes" : "no", why);
        ok = ok && refused;
    }

    video::release(&s);
    stbi_flip_vertically_on_write(1);
    std::printf(ok ? "gpuconv OK\n" : "gpuconv FAILED\n");
    return ok ? 0 : 1;
}

} // namespace sx::preview
