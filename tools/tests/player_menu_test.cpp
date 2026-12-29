// The player's buttons: where the cursor lands, and how the stick moves through the film.
#undef NDEBUG
#include "player_menu.hpp"

#include <cassert>
#include <cstdio>

using namespace sx;

int main()
{
    PlayerState s;
    s.audio_tracks = {"English", "Greek"};
    s.subtitle_tracks = {"Off", "Greek", "English"};
    s.audio_active = 1;
    s.subtitle_active = 2;

    // The row of buttons skips "next episode" when there is none, both ways, and stops at its ends.
    assert(s.focus == kButtonPlay);
    {
        // "Skip intro" above the buttons
        PlayerState o;
        o.offer = PlayerState::Offer::skip_intro;
        focus_offer(o, true);
        assert(o.focus == kFocusOffer && offer_has_cross(o));
        focus_move(o, 1);
        assert(o.focus == kButtonPlay && !offer_has_cross(o)); // Cross pauses again
        focus_offer(o, false);
        assert(o.focus == kButtonPlay); // it does not take the cursor back
        o.controls = false;
        assert(offer_has_cross(o));
        o.focus = kFocusOffer;
        o.offer = PlayerState::Offer::none;
        focus_offer(o, false);
        assert(o.focus == kButtonPlay && !offer_has_cross(o));
        o.offer = PlayerState::Offer::next_episode;
        o.paused = true;
        focus_offer(o, true);
        assert(o.focus == kButtonPlay); // Cross goes on playing
        o.paused = false;
        o.focus = kButtonForward; // it was used to get to the credits
        focus_offer(o, true);
        assert(o.focus == kFocusOffer);
    }
    focus_move(s, 1);
    focus_move(s, 1);
    assert(s.focus == kButtonAudio);
    focus_move(s, -1);
    assert(s.focus == kButtonForward);
    s.has_next = true;
    focus_move(s, 1);
    assert(s.focus == kButtonNext);
    for (int i = 0; i < 20; ++i)
        focus_move(s, 1);
    assert(s.focus == kButtonSubtitles);
    for (int i = 0; i < 20; ++i)
        focus_move(s, -1);
    assert(s.focus == kButtonRestart);

    // Subtitles: opens on the one in use; size and timing are one press to the right of any of them.
    menu_open(s, kTabSubtitles);
    assert(s.menu && s.focus == kButtonSubtitles && s.menu_row == 2 && !s.menu_side);
    menu_move(s, 1); // wraps
    assert(s.menu_row == 0);
    menu_move(s, -1);
    assert(s.menu_row == 2);
    menu_move(s, -7);
    assert(s.menu_row == 0);
    menu_move(s, 7);
    assert(s.menu_row == 2);
    menu_to_side(s, true);
    assert(s.menu_side && s.menu_side_row == kSideMedium);
    menu_move(s, 1);
    menu_move(s, 1);
    menu_to_side(s, true); // already there: stays put
    assert(s.menu_side_row == kSideEarlier && s.menu_row == 2);
    menu_move(s, 7);
    assert(s.menu_side_row == kSideReset);
    menu_to_side(s, false);
    assert(!s.menu_side && s.menu_row == 2);
    menu_to_side(s, true);
    menu_open(s, kTabSubtitles); // opens on the list again
    assert(!s.menu_side);

    menu_open(s, kTabAudio);
    assert(s.focus == kButtonAudio && s.menu_row == 1);
    menu_to_side(s, true); // sound has nothing beside it
    assert(!s.menu_side);
    // An HDR video made SDR: its brightness is beside the sound, opening on the level in use.
    s.hdr_tone = true;
    s.hdr_brightness = 1;
    menu_to_side(s, true);
    assert(s.menu_side && s.menu_side_row == brightness_row(1) && s.menu_side_row == 1);
    menu_move(s, -1);
    menu_move(s, -1); // wraps
    assert(s.menu_side_row == kBrightnessRows - 1 && brightness_row(-2) == s.menu_side_row);
    menu_move(s, 7);
    assert(s.menu_side_row == kBrightnessRows - 1);
    menu_to_side(s, false);
    assert(!s.menu_side && s.menu_row == 1);
    menu_to_side(s, true);
    s.hdr_tone = false; // the screen went to HDR: the column goes, the cursor back to the tracks
    menu_move(s, 0);
    assert(!s.menu_side && s.menu_row == 1);
    menu_open(s, kTabSubtitles);
    menu_to_side(s, true); // the subtitles keep size and timing
    assert(s.menu_side && s.menu_side_row == kSideMedium);
    menu_open(s, kTabAudio);
    menu_toggle(s, kTabSubtitles); // the other button switches
    assert(s.menu && s.menu_column == kTabSubtitles && s.menu_row == 2);
    menu_toggle(s, kTabSubtitles); // its own closes
    assert(!s.menu && s.focus == kButtonSubtitles);
    menu_toggle(s, kTabSubtitles);

    // The list got shorter, or is empty.
    s.menu_row = 9;
    menu_move(s, 0);
    assert(s.menu_row == 2);
    s.audio_tracks.clear();
    menu_open(s, kTabAudio);
    menu_move(s, 1);
    menu_move(s, -1);
    assert(s.menu_row == 0);

    // Moving through the film: presses add up, and stay inside it.
    s.position = 100;
    s.duration = 3600;
    scrub_by(s, 10);
    scrub_by(s, 10);
    assert(s.scrub == 120);
    s.position = 105; // it plays on meanwhile
    scrub_by(s, -200);
    assert(s.scrub == 0);
    scrub_by(s, 99999);
    assert(s.scrub == 3598);
    assert(scrub_speed(0, 7200) == 20 && scrub_speed(3, 7200) == 600 && scrub_speed(9, 7200) == 600);
    assert(scrub_speed(9, 60) == 60);
    std::puts("player buttons: all checks passed");
}
