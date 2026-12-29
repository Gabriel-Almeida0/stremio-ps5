// A library item of the account (stremio-core's LibraryItem), as the "libraryItem" collection keeps it:
//
//     {_id, name, type, poster, posterShape, removed, temp, _ctime, _mtime, state, behaviorHints}
//
// One maker for the entries that playing creates (library_ensure) and for the ones added from a title's page, so both
// send the same fields. An item is in the library when it is neither removed nor temp; playing something keeps an
// entry for its progress that is both, and adding it makes that same entry visible.

#pragma once

#include "util.h"

#include <map>
#include <string>

namespace sx::library_item
{

// A new entry, as the first play of a title makes it: removed and temp, with the default state.
json make(const std::string &id, const std::string &name, const std::string &type, const std::string &poster,
          const std::string &now);

// The fields stremio-core's LibraryItemState always has, with its defaults, where they are missing.
void fill_state(json &item);

bool in_library(const json &item);

// What adding takes from the title (core: the meta preview).
struct Preview
{
    std::string id, name, type, poster, poster_shape;
};

// Core's AddToLibrary: visible, the title's name and picture, created when it first was, the progress kept.
void add(json &item, const Preview &preview, const std::string &now);
// Core's RemoveFromLibrary: hidden, the progress kept.
void remove(json &item, const std::string &now);

// What toggle did, to undo it when the account refuses.
struct Change
{
    std::string id;
    bool existed = false; // there was an entry before
    json before;          // and this was it
    std::string mtime;    // the _mtime written
    bool added = false;
};

// Adds the title when it is not in the library, removes it when it is.
Change toggle(std::map<std::string, json> &library, const Preview &preview, const std::string &now);
// Puts back what was there before, unless the entry changed again since (another press, or playing): true when undone.
bool revert(std::map<std::string, json> &library, const Change &change);

} // namespace sx::library_item
