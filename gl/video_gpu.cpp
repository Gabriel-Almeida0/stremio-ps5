#include "video_gpu.hpp"

#include "gfx/gl_program.hpp"
#include "platform/ps5/system.hpp"

namespace sx::video
{

namespace
{

constexpr int kCurveSize = 4096; // as src/yuv_convert.cpp

constexpr const char *kVertex = R"(
void main()
{
    vec2 p = vec2[3](vec2(0.0, 0.0), vec2(2.0, 0.0), vec2(0.0, 2.0))[gl_VertexID];
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

// yuv_to_rgba (src/yuv_convert.cpp) on the GPU, one output pixel per source pixel; row 0 of the target is the top row
// of the picture. Every step and every rounding of the CPU is repeated, so that the bytes match it (1 of 255 at most
// for SDR, 2 for HDR, where pow on the GPU and in C++ can round apart): the samples are read back exactly
// (texelFetch, no filtering) and the chroma is the sample the CPU takes (x/2, y/2), not an interpolation. SDR is the
// CPU's integer arithmetic (x256, then >> 8), done in floating point with floor: every value is below 2^24 and the
// divisions are by powers of two, so it is exact. Only floating point is used, as in gl/hdr_out.cpp.
constexpr const char *kConvertFragment = R"(
layout(location = 0) uniform sampler2DRect u_y;
layout(location = 1) uniform sampler2DRect u_uv;
layout(location = 2) uniform sampler2DRect u_curve;  // 4096 x 1, one float each: SDR light / light
// the largest texel (65535 for 16-bit words, 255 for bytes), the divisor down to 10 bits (64 when the 10 bits sit in the
// high end of the word, else 1), the factor up to 10 bits (4 for 8-bit samples, else 1), the colours (0 BT.709,
// 1 BT.601, 2 HDR10, 3 HLG)
layout(location = 3) uniform vec4 u_fmt;
layout(location = 4) uniform vec2 u_tone;  // the curve's 1 / peak and SDR white, units of 100 nits
out vec4 frag_color;

// A 10-bit sample, as the CPU's sample(): (word >> shift) & 1023, or byte << 2
float sample10(float t)
{
    float word = floor(t * u_fmt.x + 0.5);
    return mod(floor(word / u_fmt.y), 1024.0) * u_fmt.z;
}

float code10(float e)
{
    return clamp(floor(e * 1023.0 + 0.5), 0.0, 1023.0);
}

float pq_eotf(float e)  // PQ signal to light, units of 100 nits
{
    const float m1 = 0.1593017578125, m2 = 78.84375, c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
    float p = pow(max(e, 0.0), 1.0 / m2);
    return pow(max(p - c1, 0.0) / (c2 - c3 * p), 1.0 / m1) * 100.0;
}

float hlg_inverse_oetf(float e)
{
    const float a = 0.17883277, b = 0.28466892, c = 0.55991073;
    e = clamp(e, 0.0, 1.0);
    return e <= 0.5 ? e * e / 3.0 : (exp((e - c) / a) + b) / 12.0;
}

float sdr_out(float l)  // SDR light 0..1 to a byte, through the CPU's table: indexed by sqrt(light), 2.4 gamma
{
    if (l <= 0.0)
        return 0.0;
    float i = min(floor(sqrt(l) * 4095.0 + 0.5), 4095.0);
    float s = i / 4095.0;
    return floor(pow(s * s, 1.0 / 2.4) * 255.0 + 0.5);
}

// tonemap_out: r, g, b are BT.2020 light in units of 100 nits
vec3 tonemap(vec3 c)
{
    const float desat = 2.0;
    float white = u_tone.y;
    vec3 l = vec3(1.6605 * c.r - 0.5876 * c.g - 0.0728 * c.b, -0.1246 * c.r + 1.1329 * c.g - 0.0083 * c.b,
                  -0.0182 * c.r - 0.1006 * c.g + 1.1187 * c.b);
    float y = 0.2126 * l.r + 0.7152 * l.g + 0.0722 * l.b;
    if (y > desat * white)
        l += (y - l) * (1.0 - desat * white / y);
    float lo = min(min(l.r, l.g), l.b);
    if (lo < 0.0 && y > 0.0)
        l = y + (l - y) * (y / (y - lo));
    float sig = max(max(l.r, l.g), max(l.b, 1e-6));
    float i = min(floor(sqrt(sig * u_tone.x) * 4095.0 + 0.5), 4095.0);
    l *= texelFetch(u_curve, ivec2(int(i), 0)).r;
    return vec3(sdr_out(l.r), sdr_out(l.g), sdr_out(l.b));
}

void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy);
    float y10 = sample10(texelFetch(u_y, p).r);
    vec2 c = texelFetch(u_uv, p / 2).rg;
    float u10 = sample10(c.x), v10 = sample10(c.y);
    vec3 rgb;
    if (u_fmt.w < 1.5)
    {
        // put_sdr: studio range, x256 integer matrices on 8-bit values
        vec4 m = u_fmt.w < 0.5 ? vec4(459.0, 55.0, 136.0, 541.0) : vec4(409.0, 100.0, 208.0, 516.0);
        float cy = 298.0 * (floor(y10 / 4.0) - 16.0) + 128.0;
        float u = floor(u10 / 4.0) - 128.0, v = floor(v10 / 4.0) - 128.0;
        rgb = clamp(floor(vec3(cy + m.x * v, cy - m.y * u - m.z * v, cy + m.w * u) / 256.0), 0.0, 255.0);
    }
    else
    {
        // bt2020_rgb, then the curve's code values
        float yn = (y10 - 64.0) * (1.0 / 876.0);
        float cb = (u10 - 512.0) * (1.0 / 896.0), cr = (v10 - 512.0) * (1.0 / 896.0);
        vec3 e = vec3(code10(yn + 1.4746 * cr), code10(yn - 0.16455 * cb - 0.57135 * cr), code10(yn + 1.8814 * cb)) / 1023.0;
        vec3 light;
        if (u_fmt.w < 2.5)
            light = vec3(pq_eotf(e.r), pq_eotf(e.g), pq_eotf(e.b));
        else
        {
            vec3 s = vec3(hlg_inverse_oetf(e.r), hlg_inverse_oetf(e.g), hlg_inverse_oetf(e.b));
            float ys = 0.2627 * s.r + 0.6780 * s.g + 0.0593 * s.b;  // the system gamma, on the scene luminance
            light = s * (pow(code10(ys) / 1023.0, 0.2) * 10.0);
        }
        rgb = tonemap(light);
    }
    // a quarter of a step in: lands on the computed byte whether the hardware rounds or cuts (as gl/hdr_out.cpp)
    frag_color = vec4((rgb + 0.25) / 255.0, 1.0);
}
)";

// One direction of the reduction: each target pixel is a Catmull-Rom (cubic, B = 0, C = 0.5) weighted sum of the
// source pixels along one axis, with the filter widened by the ratio r (source pixels per target pixel), so that it
// covers 2r pixels on each side: 6 taps at r = 1.5 (3840 -> 2560), 8 at r = 2 (3840 -> 1920). That is the "correct
// downscaling" of mpv's and libplacebo's bicubic: plain bilinear sampling (what drawing the big texture smaller does)
// reads 2 of every 3 pixels at r = 1.5 and aliases fine detail into moire; an area (box) average is blurrier and still
// aliases a little. Weights are normalised; the slight ringing is clamped by the RGBA8 target.
constexpr const char *kScaleFragment = R"(
layout(location = 0) uniform sampler2D u_src;
layout(location = 1) uniform vec4 u_p;  // r, the axis (0 across, 1 down), the source's size along it
out vec4 frag_color;

float catmull_rom(float x)
{
    x = abs(x);
    return x < 1.0 ? (1.5 * x - 2.5) * x * x + 1.0 : x < 2.0 ? ((-0.5 * x + 2.5) * x - 4.0) * x + 2.0 : 0.0;
}

void main()
{
    ivec2 o = ivec2(gl_FragCoord.xy);
    bool down = u_p.y > 0.5;
    float r = u_p.x;
    // the target pixel's centre in source pixels (pixel i covers [i, i + 1), its centre is i + 0.5)
    float centre = (down ? gl_FragCoord.y : gl_FragCoord.x) * r - 0.5;
    int first = int(floor(centre - 2.0 * r)) + 1, last = int(floor(centre + 2.0 * r));
    int n = int(u_p.z);
    vec3 sum = vec3(0.0);
    float weights = 0.0;
    for (int i = first; i <= last; ++i)
    {
        float w = catmull_rom((float(i) - centre) / r);
        int k = clamp(i, 0, n - 1);
        sum += w * texelFetch(u_src, down ? ivec2(o.x, k) : ivec2(k, o.y), 0).rgb;
        weights += w;
    }
    frag_color = vec4(clamp(sum / weights, 0.0, 1.0), 1.0);
}
)";

struct Programs
{
    GLuint convert = 0, scale = 0, vao = 0;
    bool failed = false;
} g;

bool ensure_programs()
{
    if (g.failed)
        return false;
    if (g.convert != 0)
        return true;
    g.convert = hui::gfx::build_program("video-convert", kVertex, kConvertFragment);
    g.scale = hui::gfx::build_program("video-scale", kVertex, kScaleFragment);
    if (g.convert == 0 || g.scale == 0)
    {
        g.failed = true;
        return false;
    }
    glGenVertexArrays(1, &g.vao);
    return true;
}

void begin_pass(const hdr::SdrTarget &t, GLuint program)
{
    glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    glViewport(0, 0, t.w, t.h);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glUseProgram(program);
}

void end_pass()
{
    glBindVertexArray(g.vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glActiveTexture(GL_TEXTURE0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

bool ensure_target(hdr::SdrTarget *t, int w, int h, const char *what)
{
    return (t->fbo != 0 && t->w == w && t->h == h) || hdr::rgba_target(t, w, h, what);
}

// The tone curve into its texture, when it is another one than last time (a new peak step or brightness).
bool send_curve(State *s, const float *curve)
{
    if (curve == s->curve_sent && s->curve != 0)
        return true;
    while (glGetError() != GL_NO_ERROR)
    {
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    if (s->curve == 0)
    {
        glGenTextures(1, &s->curve);
        glBindTexture(GL_TEXTURE_RECTANGLE, s->curve);
        glTexImage2D(GL_TEXTURE_RECTANGLE, 0, GL_R32F, kCurveSize, 1, 0, GL_RED, GL_FLOAT, curve);
        glTexParameteri(GL_TEXTURE_RECTANGLE, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_RECTANGLE, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_RECTANGLE, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_RECTANGLE, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    else
    {
        glBindTexture(GL_TEXTURE_RECTANGLE, s->curve);
        glTexSubImage2D(GL_TEXTURE_RECTANGLE, 0, 0, 0, kCurveSize, 1, GL_RED, GL_FLOAT, curve);
    }
    if (glGetError() != GL_NO_ERROR)
    {
        glDeleteTextures(1, &s->curve);
        s->curve = 0;
        s->curve_sent = nullptr;
        return false;
    }
    s->curve_sent = curve;
    return true;
}

// One reduction pass from `src` (sw x sh) into `dst` along one axis.
void scale_pass(const hdr::SdrTarget &src, const hdr::SdrTarget &dst, bool down)
{
    begin_pass(dst, g.scale);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, src.texture);
    glUniform1i(0, 0);
    const float r = down ? static_cast<float>(src.h) / static_cast<float>(dst.h) : static_cast<float>(src.w) / static_cast<float>(dst.w);
    glUniform4f(1, r, down ? 1.0f : 0.0f, static_cast<float>(down ? src.h : src.w), 0.0f);
    end_pass();
}

} // namespace

std::uint32_t convert(State *s, const Input &in, const char **why)
{
    const hdr::VideoPlanes &p = in.planes;
    const bool tone = in.colors == kHdr10 || in.colors == kHlg;
    if (p.y == 0 || p.w <= 0 || p.h <= 0 || (tone && in.curve == nullptr))
    {
        *why = "no picture";
        return 0;
    }
    if (!ensure_programs())
    {
        *why = "the shaders did not build";
        return 0;
    }
    if (tone && !send_curve(s, in.curve))
    {
        *why = "the tone curve's texture was refused";
        return 0;
    }
    if (!ensure_target(&s->full, p.w, p.h, "[VIDEO] the full-size picture target"))
    {
        *why = "the full-size picture target was refused";
        return 0;
    }
    begin_pass(s->full, g.convert);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_RECTANGLE, p.y);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_RECTANGLE, p.uv);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_RECTANGLE, s->curve); // 0 for SDR: not read
    glUniform1i(0, 0);
    glUniform1i(1, 1);
    glUniform1i(2, 2);
    glUniform4f(3, p.eight_bit ? 255.0f : 65535.0f, !p.eight_bit && p.high_aligned ? 64.0f : 1.0f, p.eight_bit ? 4.0f : 1.0f,
                static_cast<float>(in.colors));
    glUniform2f(4, in.inv_peak, in.white);
    end_pass();
    return s->full.texture;
}

std::uint32_t render(State *s, const Input &in, int out_w, int out_h, const char **why)
{
    const std::uint32_t full = convert(s, in, why);
    if (full == 0)
        return 0;
    const int w = in.planes.w, h = in.planes.h;
    out_w = out_w <= 0 || out_w > w ? w : out_w;
    out_h = out_h <= 0 || out_h > h ? h : out_h;
    if (out_w == w && out_h == h)
        return full; // shown at its own size: nothing to filter
    const hdr::SdrTarget *src = &s->full;
    if (out_w != w)
    {
        if (!ensure_target(&s->across, out_w, h, "[VIDEO] the reduction's target"))
        {
            *why = "the reduction's target was refused";
            return 0;
        }
        scale_pass(*src, s->across, false);
        src = &s->across;
    }
    if (out_h != h)
    {
        if (!ensure_target(&s->out, out_w, out_h, "[VIDEO] the picture's target"))
        {
            *why = "the picture's target was refused";
            return 0;
        }
        scale_pass(*src, s->out, true);
        src = &s->out;
    }
    return src->texture;
}

void release(State *s)
{
    hdr::sdr_release(&s->full);
    hdr::sdr_release(&s->across);
    hdr::sdr_release(&s->out);
    if (s->curve != 0)
        glDeleteTextures(1, &s->curve);
    s->curve = 0;
    s->curve_sent = nullptr;
}

} // namespace sx::video
