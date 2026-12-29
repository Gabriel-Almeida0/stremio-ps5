// The player's picture controls (ui/picture.hpp) and how they are kept per title (ui/picture_prefs.hpp).
#undef NDEBUG
#include "picture_prefs.hpp"

#include <cassert>
#include <cstdio>

using namespace sx;

namespace
{

PictureAdjust one(int control, int value)
{
    PictureAdjust a;
    a.v[control] = value;
    return a;
}

// A grey of signal g through the controls.
float grey(const PictureAdjust &a, float g, int done = 0)
{
    float c[3] = {g, g, g};
    picture_apply(picture_matrix(a, done), c);
    return c[1];
}

} // namespace

int main()
{
    // All at 0: nothing to do, the picture exactly as it was.
    {
        const PictureMatrix p = picture_matrix(PictureAdjust());
        assert(p.identity);
        float c[3] = {0.1f, 0.5f, 0.93f};
        picture_apply(p, c);
        assert(c[0] == 0.1f && c[1] == 0.5f && c[2] == 0.93f);
        // the HDR brightness already in the tone curve is not applied twice
        assert(picture_matrix(one(kPictureBrightness, 25), 25).identity);
        assert(!picture_matrix(one(kPictureBrightness, 25), 0).identity);
    }

    // Brightness: lighter at every step, everywhere on the grey ramp; the light x1.25 per 25.
    for (int v = kPictureMin; v < kPictureBrightnessMax; v += kPictureStep)
        for (int i = 1; i < 64; ++i)
        {
            const float g = i / 64.0f;
            assert(grey(one(kPictureBrightness, v + kPictureStep), g) >= grey(one(kPictureBrightness, v), g));
        }
    {
        const float lit = std::pow(grey(one(kPictureBrightness, 25), 0.4f), 2.4f) / std::pow(0.4f, 2.4f);
        std::printf("brightness +25: light x%.4f (1.25)\n", lit);
        assert(std::fabs(lit - 1.25f) < 0.001f);
        const float top = std::pow(grey(one(kPictureBrightness, 100), 0.2f), 2.4f) / std::pow(0.2f, 2.4f);
        std::printf("brightness +100: light x%.4f (2.4414)\n", top);
        assert(std::fabs(top - 2.4414f) < 0.005f * 2.4414f);
        assert(grey(one(kPictureBrightness, 100), 0.4f) > grey(one(kPictureBrightness, 50), 0.4f));
        assert(grey(one(kPictureBrightness, 50), 0.0f) == 0.0f); // black stays black
        // a picture made with +25 and the slider moved to +50: the light x1.25 more, until the next picture
        assert(std::fabs(grey(one(kPictureBrightness, 50), 0.4f, 25) - grey(one(kPictureBrightness, 25), 0.4f)) < 1e-5f);
    }

    // Contrast: further from mid grey at every step, mid grey stays.
    for (int v = kPictureMin; v < kPictureMax; v += kPictureStep)
        for (int i = 0; i <= 64; ++i)
        {
            const float g = i / 64.0f, lo = grey(one(kPictureContrast, v), g), hi = grey(one(kPictureContrast, v + kPictureStep), g);
            assert(std::fabs(hi - 0.5f) >= std::fabs(lo - 0.5f) - 1e-6f);
            assert((hi - 0.5f) * (g - 0.5f) >= 0.0f); // never past it
        }
    assert(std::fabs(grey(one(kPictureContrast, 50), 0.5f) - 0.5f) < 1e-6f);

    // Saturation: -50 is grey (R = G = B), +50 further from grey; grey stays grey.
    {
        float c[3] = {0.8f, 0.3f, 0.1f};
        picture_apply(picture_matrix(one(kPictureSaturation, -50)), c);
        std::printf("saturation -50: %.4f %.4f %.4f\n", c[0], c[1], c[2]);
        assert(std::fabs(c[0] - c[1]) < 1e-6f && std::fabs(c[1] - c[2]) < 1e-6f);
        assert(std::fabs(c[0] - (0.2126f * 0.8f + 0.7152f * 0.3f + 0.0722f * 0.1f)) < 1e-5f); // the same luma
        float d[3] = {0.6f, 0.4f, 0.3f};
        picture_apply(picture_matrix(one(kPictureSaturation, 50)), d);
        assert(d[0] - d[2] > 0.3f - 1e-6f);
        assert(std::fabs(grey(one(kPictureSaturation, 50), 0.37f) - 0.37f) < 1e-5f);
    }

    // Gamma: above 0 the mid-tones lighten, below they darken; black and white stay.
    assert(grey(one(kPictureGamma, 25), 0.4f) > 0.4f && grey(one(kPictureGamma, -25), 0.4f) < 0.4f);
    for (int v = kPictureMin; v <= kPictureMax; v += kPictureStep)
        assert(grey(one(kPictureGamma, v), 0.0f) == 0.0f && std::fabs(grey(one(kPictureGamma, v), 1.0f) - 1.0f) < 1e-6f);

    // Colour temperature: warmer raises red and lowers blue, cooler the other way; green stays.
    {
        float w[3] = {0.5f, 0.5f, 0.5f}, k[3] = {0.5f, 0.5f, 0.5f};
        picture_apply(picture_matrix(one(kPictureTemperature, 50)), w);
        picture_apply(picture_matrix(one(kPictureTemperature, -50)), k);
        std::printf("temperature +50: %.3f %.3f %.3f, -50: %.3f %.3f %.3f\n", w[0], w[1], w[2], k[0], k[1], k[2]);
        assert(w[0] > 0.5f && w[2] < 0.5f && k[0] < 0.5f && k[2] > 0.5f);
        assert(std::fabs(w[1] - 0.5f) < 1e-6f && std::fabs(w[0] - 0.55f) < 1e-5f);
    }

    // All at the ends, on every colour of a cube: never outside 0..1.
    for (int combo = 0; combo < 243; ++combo)
    {
        PictureAdjust a;
        for (int i = 0, c = combo; i < kPictureCount; ++i, c /= 3)
            a.v[i] = c % 3 == 0 ? kPictureMin : c % 3 == 1 ? 0 : picture_max(i);
        const PictureMatrix p = picture_matrix(a);
        for (int r = 0; r <= 4; ++r)
            for (int g = 0; g <= 4; ++g)
                for (int b = 0; b <= 4; ++b)
                {
                    float c[3] = {r / 4.0f, g / 4.0f, b / 4.0f};
                    picture_apply(p, c);
                    for (float x : c)
                        assert(x >= 0.0f && x <= 1.0f && x == x);
                }
    }

    // Range and steps.
    assert(picture_clamp(7, kPictureGamma) == 5 && picture_clamp(8, kPictureGamma) == 10 && picture_clamp(-7, kPictureGamma) == -5 &&
           picture_clamp(-8, kPictureGamma) == -10);
    assert(picture_clamp(90, kPictureContrast) == 50 && picture_clamp(-1000, kPictureContrast) == -50 && picture_clamp(0, kPictureGamma) == 0);
    assert(picture_clamp(90, kPictureBrightness) == 90 && picture_clamp(130, kPictureBrightness) == 100 &&
           picture_clamp(-1000, kPictureBrightness) == -50 && picture_clamp(98, kPictureBrightness) == 100);

    // Kept per title: only what is not 0; a title at 0 not at all; back the same.
    {
        std::map<std::string, PictureAdjust> m;
        m["tt1"].v[kPictureContrast] = 10;
        m["tt1"].v[kPictureGamma] = -25;
        m["tt3"].v[kPictureBrightness] = 100;
        m["tt2"] = PictureAdjust();
        const nlohmann::json j = picture_to_json(m);
        std::printf("kept: %s\n", j.dump().c_str());
        assert(j.size() == 2 && j["tt1"].size() == 2 && j["tt1"]["contrast"] == 10 && j["tt1"]["gamma"] == -25);
        assert(j["tt3"]["brightness"] == 100);
        std::map<std::string, PictureAdjust> back;
        picture_from_json(nlohmann::json{{"picture", j}}, back);
        assert(back.size() == 2 && back["tt1"] == m["tt1"] && back["tt3"] == m["tt3"]);
    }
    // Settings from feature 002: the HDR brightness level is the brightness it was (25 per level); the new key wins.
    {
        const nlohmann::json old = nlohmann::json::parse(R"({"hdr_brightness": {"tt1": 1, "tt2": -2, "tt3": 9, "tt4": 0, "tt5": "x", "tt6": 2},
                                                            "picture": {"tt6": {"saturation": 15}, "tt7": {"contrast": 0},
                                                                        "tt8": {"gamma": 12, "contrast": 400, "saturation": "a"}, "tt9": 3,
                                                                        "tt10": {"brightness": 400}}})");
        std::map<std::string, PictureAdjust> m;
        picture_from_json(old, m);
        assert(m["tt1"].v[kPictureBrightness] == 25 && m["tt2"].v[kPictureBrightness] == -50 && m["tt3"].v[kPictureBrightness] == 50);
        assert(m.find("tt4") == m.end() && m.find("tt5") == m.end() && m.find("tt7") == m.end() && m.find("tt9") == m.end());
        assert(m["tt6"].v[kPictureBrightness] == 0 && m["tt6"].v[kPictureSaturation] == 15);
        assert(m["tt8"].v[kPictureGamma] == 10 && m["tt8"].v[kPictureContrast] == 50 && m["tt8"].v[kPictureSaturation] == 0);
        assert(m["tt10"].v[kPictureBrightness] == 100);
        assert(!picture_to_json(m).contains("hdr_brightness"));
        std::map<std::string, PictureAdjust> none;
        picture_from_json(nlohmann::json::object(), none); // an old file without either key
        assert(none.empty());
    }
    std::printf("picture OK\n");
    return 0;
}
