// The picture controls kept per title in the profile's settings.json:
//
//   "picture": { "tt0111161": { "brightness": 25, "gamma": -10 } }
//
// Only what is not 0 is written, and a title left at 0 everywhere is not written at all. The HDR brightness that
// came before (-2..2 per title, "hdr_brightness") is read as the brightness it was: 25 per level, the same tone curve.

#pragma once

#include "picture.hpp"

#include "json.hpp"

#include <map>
#include <string>

namespace sx
{

constexpr const char *kPictureNames[kPictureCount] = {"brightness", "contrast", "saturation", "gamma", "temperature"};

inline void picture_from_json(const nlohmann::json &prefs, std::map<std::string, PictureAdjust> &out)
{
    out.clear();
    const auto it = prefs.find("picture");
    if (it != prefs.end() && it->is_object())
        for (auto title = it->begin(); title != it->end(); ++title)
        {
            if (!title.value().is_object())
                continue;
            PictureAdjust a;
            for (int i = 0; i < kPictureCount; ++i)
            {
                const auto v = title.value().find(kPictureNames[i]);
                if (v != title.value().end() && v->is_number())
                    a.v[i] = picture_clamp(std::lround(std::clamp(v->get<double>(), -1000.0, 1000.0)), i);
            }
            if (!a.identity())
                out[title.key()] = a;
        }
    const auto old = prefs.find("hdr_brightness");
    if (old != prefs.end() && old->is_object())
        for (auto title = old->begin(); title != old->end(); ++title)
            if (title.value().is_number_integer() && title.value().get<int>() != 0 && out.find(title.key()) == out.end())
                out[title.key()].v[kPictureBrightness] = 25 * std::clamp(title.value().get<int>(), -2, 2);
}

inline nlohmann::json picture_to_json(const std::map<std::string, PictureAdjust> &titles)
{
    nlohmann::json j = nlohmann::json::object();
    for (const auto &[id, a] : titles)
    {
        if (a.identity())
            continue;
        nlohmann::json o = nlohmann::json::object();
        for (int i = 0; i < kPictureCount; ++i)
            if (a.v[i] != 0)
                o[kPictureNames[i]] = a.v[i];
        j[id] = o;
    }
    return j;
}

} // namespace sx
