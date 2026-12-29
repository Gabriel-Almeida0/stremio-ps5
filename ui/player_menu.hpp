// The player's row of buttons, the small menu above it, and how fast the stick moves through the film.
// Plain logic on PlayerState, tested by tools/tests/run_player_menu_test.sh.

#pragma once

#include "content.hpp"

#include <algorithm>

namespace sx
{

// The buttons, left to right (PlayerState::focus).
enum PlayerButton
{
    kButtonRestart,
    kButtonBack,
    kButtonPlay,
    kButtonForward,
    kButtonNext, // only for a series with an episode left
    kButtonPicture,
    kButtonAudio,
    kButtonSubtitles,
    kButtonCount
};
constexpr int kFocusOffer = kButtonCount; // the cursor is on "Skip intro" or the next episode's card, above the buttons

// The menu over each of the last three buttons (PlayerState::menu_column).
enum PlayerTab
{
    kTabAudio,
    kTabSubtitles,
    kTabPicture
};

// The column beside the subtitles; the first three are PlayerState::sub_size.
enum MenuSide
{
    kSideSmall,
    kSideMedium,
    kSideLarge,
    kSideEarlier,
    kSideLater,
    kSideReset,
    kSideCount
};

// The column beside the sound's tracks: the volume (PlayerState::volume), 0..200% in steps of 10.
enum VolumeRow
{
    kVolumeLouder,
    kVolumeQuieter,
    kVolumeReset,
    kVolumeRows
};

// The picture controls' rows: one per control (ui/picture.hpp), then Reset.
constexpr int kPictureRows = kPictureCount + 1;
constexpr int kPictureReset = kPictureCount;

inline void focus_move(PlayerState &s, int step)
{
    if (s.focus == kFocusOffer)
    {
        s.focus = kButtonPlay;
        return;
    }
    int next = s.focus + step;
    if (next == kButtonNext && !s.has_next)
        next += step;
    s.focus = std::clamp(next, 0, kButtonCount - 1);
}

// Keeps the cursor and the offer together. A new offer gets it, unless the film is paused: Cross goes on playing then.
inline void focus_offer(PlayerState &s, bool is_new)
{
    const bool there = s.offer != PlayerState::Offer::none;
    if (there && is_new && !s.paused)
        s.focus = kFocusOffer;
    else if (!there && s.focus == kFocusOffer)
        s.focus = kButtonPlay;
}

// Whether Cross is for the offer.
inline bool offer_has_cross(const PlayerState &s)
{
    return s.offer != PlayerState::Offer::none && (!s.controls || s.focus == kFocusOffer);
}

inline int menu_tracks(const PlayerState &s)
{
    if (s.menu_column == kTabPicture)
        return kPictureRows;
    return static_cast<int>(s.menu_column == kTabAudio ? s.audio_tracks.size() : s.subtitle_tracks.size());
}

inline int menu_side_rows(const PlayerState &s)
{
    return s.menu_column == kTabSubtitles ? kSideCount : s.menu_column == kTabAudio ? kVolumeRows : 0;
}

// One step wraps around, a page stops at the ends.
inline void menu_move(PlayerState &s, int step)
{
    int &row = s.menu_side ? s.menu_side_row : s.menu_row;
    const int last = std::max(0, (s.menu_side ? menu_side_rows(s) : menu_tracks(s)) - 1);
    if (step == -1 && row == 0)
        row = last;
    else if (step == 1 && row >= last)
        row = 0;
    else
        row = std::clamp(row + step, 0, last);
}

// Right goes from any subtitle to size and timing, or from any sound track to the volume; left back to the same one.
inline void menu_to_side(PlayerState &s, bool side)
{
    if (side == s.menu_side || menu_side_rows(s) == 0)
        return;
    s.menu_side = side;
    if (side)
        s.menu_side_row = s.menu_column == kTabSubtitles ? s.sub_size : kVolumeLouder;
}

// Cross on a row of the volume: 10% louder or quieter within 0..200%, or back to 100%. Whether it changed.
inline bool volume_press(PlayerState &s, int row)
{
    const int next = row == kVolumeReset ? 100 : std::clamp(s.volume + (row == kVolumeLouder ? 10 : -10), 0, 200);
    if (next == s.volume)
        return false;
    s.volume = next;
    return true;
}

// Opens on the track in use, so its neighbour is one press away.
inline void menu_open(PlayerState &s, int tab)
{
    if (!s.menu)
        s.menu_from = s.focus;
    s.menu = true;
    s.menu_column = tab;
    s.menu_side = false;
    s.focus = tab == kTabPicture ? kButtonPicture : kButtonAudio + tab;
    s.menu_row = tab == kTabAudio ? s.audio_active : tab == kTabSubtitles ? s.subtitle_active : 0;
    menu_move(s, 0);
}

// The cursor goes back to where it was before the first menu opened: opened with Options on Play, Cross pauses
// again afterwards instead of pressing the menu's button and opening it once more.
inline void menu_close(PlayerState &s)
{
    s.menu = false;
    s.focus = s.menu_from;
}

// Its own button opens a menu and closes it again; the other one's switches.
inline void menu_toggle(PlayerState &s, int tab)
{
    if (s.menu && s.menu_column == tab)
        menu_close(s);
    else
        menu_open(s, tab);
}

// Left and right on a picture control: one step down or up, within -50..50 (brightness 100). Nothing on Reset, or while the screen
// is in HDR (the controls are not applied then). Whether it changed.
inline bool picture_step(PlayerState &s, int step)
{
    if (s.menu_column != kTabPicture || s.picture_off || s.menu_row < 0 || s.menu_row >= kPictureCount)
        return false;
    int &value = s.picture.v[s.menu_row];
    const int next = std::clamp(value + step * kPictureStep, kPictureMin, picture_max(s.menu_row));
    if (next == value)
        return false;
    value = next;
    return true;
}

// Cross on Reset: every control back to 0. Whether anything changed.
inline bool picture_reset(PlayerState &s)
{
    if (s.picture_off || s.picture.identity())
        return false;
    s.picture = PictureAdjust();
    return true;
}

// Moves the point to jump to; it starts from what is playing.
inline void scrub_by(PlayerState &s, double seconds)
{
    const double to = std::max(0.0, (s.scrub >= 0.0 ? s.scrub : s.position) + seconds);
    s.scrub = s.duration > 0.0 ? std::min(to, std::max(0.0, s.duration - 2.0)) : to;
}

// Seconds of film per second with the stick all the way over: gentle at first, then the whole film in about 12 s.
inline double scrub_speed(double held_s, double duration)
{
    const double top = std::max(60.0, duration / 12.0);
    return 20.0 + (top - 20.0) * std::clamp(held_s / 3.0, 0.0, 1.0);
}

} // namespace sx
