#include "library_item.hpp"

#include <utility>

namespace sx::library_item
{

json make(const std::string &id, const std::string &name, const std::string &type, const std::string &poster,
          const std::string &now)
{
    json item{{"_id", id},
              {"name", name},
              {"type", type},
              {"poster", poster},
              {"posterShape", "poster"},
              {"removed", true},
              {"temp", true},
              {"_ctime", now},
              {"state", json::object()},
              {"behaviorHints", {{"defaultVideoId", nullptr}, {"featuredVideoId", nullptr}, {"hasScheduledVideos", false}}}};
    fill_state(item);
    return item;
}

void fill_state(json &item)
{
    json &state = item["state"];
    if (!state.is_object())
        state = json::object();
    // Core writes the empty options as null: lastWatched and video_id until something is played, watched until an
    // episode is marked.
    for (const auto &kv : {std::pair<const char *, json>{"lastWatched", nullptr},
                           {"timeWatched", 0},
                           {"timeOffset", 0},
                           {"overallTimeWatched", 0},
                           {"timesWatched", 0},
                           {"flaggedWatched", 0},
                           {"duration", 0},
                           {"video_id", nullptr},
                           {"watched", nullptr},
                           {"noNotif", false}})
        if (!state.contains(kv.first))
            state[kv.first] = kv.second;
}

bool in_library(const json &item)
{
    return !jbool(item, "removed") && !jbool(item, "temp");
}

void add(json &item, const Preview &preview, const std::string &now)
{
    item["_id"] = preview.id;
    if (!preview.name.empty())
        item["name"] = preview.name;
    if (!preview.type.empty())
        item["type"] = preview.type;
    if (!preview.poster.empty())
        item["poster"] = preview.poster;
    if (!preview.poster_shape.empty())
        item["posterShape"] = preview.poster_shape;
    else if (jstr(item, "posterShape").empty())
        item["posterShape"] = "poster";
    item["removed"] = false;
    item["temp"] = false;
    if (jstr(item, "_ctime").empty())
        item["_ctime"] = now;
    item["_mtime"] = now;
    if (!item.contains("behaviorHints") || !item["behaviorHints"].is_object())
        item["behaviorHints"] = {{"defaultVideoId", nullptr}, {"featuredVideoId", nullptr}, {"hasScheduledVideos", false}};
    fill_state(item);
}

void remove(json &item, const std::string &now)
{
    item["removed"] = true;
    item["temp"] = false;
    item["_mtime"] = now;
}

Change toggle(std::map<std::string, json> &library, const Preview &preview, const std::string &now)
{
    Change c;
    c.id = preview.id;
    c.mtime = now;
    auto it = library.find(preview.id);
    c.existed = it != library.end();
    if (c.existed)
        c.before = it->second;
    else
        it = library.emplace(preview.id, make(preview.id, preview.name, preview.type, preview.poster, now)).first;
    c.added = !in_library(it->second);
    if (c.added)
        add(it->second, preview, now);
    else
        remove(it->second, now);
    return c;
}

bool revert(std::map<std::string, json> &library, const Change &change)
{
    const auto it = library.find(change.id);
    if (it == library.end() || jstr(it->second, "_mtime") != change.mtime)
        return false;
    if (change.existed)
        it->second = change.before;
    else
        library.erase(it);
    return true;
}

} // namespace sx::library_item
