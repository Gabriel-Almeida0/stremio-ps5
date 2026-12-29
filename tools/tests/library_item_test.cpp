// Adding a title to the library and taking it out again (core's AddToLibrary / RemoveFromLibrary), and undoing it when
// the account refuses. Run with run_library_item_test.sh.
#include "library_item.hpp"

#include <cstdio>
#include <set>

namespace li = sx::library_item;

namespace
{

std::set<std::string> keys(const json &j)
{
    std::set<std::string> k;
    for (auto it = j.begin(); it != j.end(); ++it)
        k.insert(it.key());
    return k;
}

} // namespace

int main()
{
    int failed = 0;
    const auto check = [&](bool ok, const char *what) {
        std::printf("%s %s\n", ok ? "ok    " : "FAILED", what);
        failed += !ok;
    };
    const char *t0 = "2026-01-02T03:04:05.006Z", *t1 = "2026-12-29T10:00:00.000Z", *t2 = "2026-12-29T10:00:01.000Z";
    const li::Preview film{"tt0111161", "The Shawshank Redemption", "movie", "https://img/p.jpg", ""};

    // What playing makes (library_ensure): the shape every item sent must have.
    const json played = li::make(film.id, film.name, film.type, film.poster, t0);
    check(!li::in_library(played), "an entry made by playing is not in the library");
    const std::set<std::string> top = keys(played), state = keys(played["state"]);
    check(top == std::set<std::string>{"_id", "name", "type", "poster", "posterShape", "removed", "temp", "_ctime", "state",
                                       "behaviorHints"},
          "the entry made by playing has core's fields (and _mtime comes with the first change)");
    check(state == std::set<std::string>{"lastWatched", "timeWatched", "timeOffset", "overallTimeWatched", "timesWatched",
                                         "flaggedWatched", "duration", "video_id", "watched", "noNotif"},
          "and core's state fields");
    check(played["state"]["lastWatched"].is_null() && played["state"]["video_id"].is_null() && played["state"]["watched"].is_null(),
          "empty options are null, as core writes them");

    // 1. A title the account has never seen.
    {
        std::map<std::string, json> lib;
        const li::Change c = li::toggle(lib, film, t1);
        const json &it = lib.at(film.id);
        check(c.added && !c.existed, "a new title is added");
        check(li::in_library(it) && it["removed"] == false && it["temp"] == false, "and is visible");
        check(it["_id"] == film.id && it["name"] == film.name && it["type"] == "movie" && it["poster"] == film.poster,
              "with the title's id, name, type and poster");
        check(it["posterShape"] == "poster", "a poster shape the details did not give is \"poster\"");
        check(it["_ctime"] == t1 && it["_mtime"] == t1, "created and modified now");
        json expected_keys = played;
        expected_keys["_mtime"] = t1;
        check(keys(it) == keys(expected_keys) && keys(it["state"]) == state, "the same fields as what playing sends");
        check(it["state"]["timeOffset"] == 0 && it["state"]["timesWatched"] == 0, "with the empty state");
        check(it.dump().find("\"_mtime\":\"2026-12-29T10:00:00.000Z\"") != std::string::npos, "_mtime is an ISO 8601 text");
    }

    // 2. A title only played (temp, removed), and one removed before: progress and creation are kept.
    for (const bool temp : {true, false})
    {
        std::map<std::string, json> lib;
        json e = played;
        e["temp"] = temp;
        e["_mtime"] = t0;
        e["state"]["timeOffset"] = 1234000;
        e["state"]["timesWatched"] = 2;
        e["state"]["video_id"] = "tt0111161";
        e["state"]["lastWatched"] = t0;
        e["state"]["watched"] = "tt1:1:1:1:eJwDAAAAAAE=";
        e["behaviorHints"]["defaultVideoId"] = "tt0111161";
        lib[film.id] = e;
        li::Preview p = film;
        p.poster_shape = "landscape";
        p.name = "Shawshank";
        const li::Change c = li::toggle(lib, p, t1);
        const json &it = lib.at(film.id);
        check(c.added && c.existed, temp ? "a played (temp) entry is added" : "a removed entry is added again");
        check(li::in_library(it), "and becomes visible");
        check(it["state"] == e["state"], "its progress and watched episodes are kept");
        check(it["_ctime"] == t0 && it["_mtime"] == t1, "it keeps when it was created; modified now");
        check(it["name"] == "Shawshank" && it["posterShape"] == "landscape", "the details' name and poster shape are used");
        check(it["behaviorHints"] == e["behaviorHints"], "and its behaviour hints are kept");
    }

    // 3. Taking it out, and adding again.
    {
        std::map<std::string, json> lib;
        li::toggle(lib, film, t1);
        lib[film.id]["state"]["timeOffset"] = 5000;
        const json in = lib[film.id];
        const li::Change c = li::toggle(lib, film, t2);
        const json &it = lib.at(film.id);
        check(!c.added && c.existed, "a title in the library is taken out");
        check(it["removed"] == true && it["temp"] == false && !li::in_library(it), "removed, not temp");
        check(it["state"] == in["state"] && it["_ctime"] == in["_ctime"] && it["name"] == in["name"], "its state and the rest are kept");
        check(it["_mtime"] == t2, "modified now");
        li::toggle(lib, film, t2);
        check(li::in_library(lib[film.id]) && lib[film.id]["state"] == in["state"], "add, remove, add: nothing of the state is lost");
    }

    // 4. Idempotence: adding what is in, removing what is out.
    {
        json it = played;
        li::add(it, film, t1);
        const json once = it;
        li::add(it, film, t2);
        json again = once;
        again["_mtime"] = t2;
        check(it == again, "adding twice only moves _mtime");
        li::remove(it, t1);
        const json gone = it;
        li::remove(it, t2);
        json gone_again = gone;
        gone_again["_mtime"] = t2;
        check(it == gone_again, "removing twice only moves _mtime");
        li::add(it, li::Preview{film.id, "", "", "", ""}, t2);
        check(it["name"] == film.name && it["poster"] == film.poster && it["type"] == "movie",
              "an empty name, type or poster from the page does not wipe the saved ones");
    }

    // 5. The account refuses: the change is undone, unless something newer happened.
    {
        std::map<std::string, json> lib;
        const li::Change c = li::toggle(lib, film, t1);
        check(li::revert(lib, c) && lib.count(film.id) == 0, "a new title that failed is gone again");

        json e = played;
        e["_mtime"] = t0;
        lib[film.id] = e;
        const li::Change c2 = li::toggle(lib, film, t1);
        check(li::revert(lib, c2) && lib[film.id] == e && !li::in_library(lib[film.id]), "a played entry goes back to temp");

        json shown = e;
        li::add(shown, film, t0);
        lib[film.id] = shown;
        const li::Change c3 = li::toggle(lib, film, t1);
        check(!li::in_library(lib[film.id]) && li::revert(lib, c3) && lib[film.id] == shown, "a removal that failed puts it back");

        const li::Change c4 = li::toggle(lib, film, t1);
        li::toggle(lib, film, t2); // pressed again before the answer came
        check(!li::revert(lib, c4) && li::in_library(lib[film.id]) && lib[film.id]["_mtime"] == t2,
              "a newer change is not undone by an older failure");
        lib[film.id]["_mtime"] = "2026-12-29T10:05:00.000Z"; // playing wrote progress after the press
        const li::Change c5{film.id, true, shown, t2, false};
        check(!li::revert(lib, c5), "nor is progress written after it");
    }

    std::puts(failed ? "library_item: FAILED" : "library_item: all checks passed");
    return failed ? 1 : 0;
}
