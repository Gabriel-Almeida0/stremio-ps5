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
    assert(s.focus == kButtonPicture);
    focus_move(s, 1);
    assert(s.focus == kButtonAudio);
    focus_move(s, -1);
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
    // Sound: the volume beside the tracks, Louder first; up and down go round its three rows, left back to the track.
    menu_to_side(s, true);
    assert(s.menu_side && s.menu_side_row == kVolumeLouder && menu_side_rows(s) == kVolumeRows);
    menu_move(s, -1);
    assert(s.menu_side_row == kVolumeReset && s.menu_row == 1);
    menu_move(s, 1);
    menu_move(s, 1);
    assert(s.menu_side_row == kVolumeQuieter);
    menu_to_side(s, false);
    assert(!s.menu_side && s.menu_row == 1);
    assert(s.volume == 100 && volume_press(s, kVolumeLouder) && volume_press(s, kVolumeLouder) && s.volume == 120);
    for (int i = 0; i < 20; ++i)
        volume_press(s, kVolumeLouder);
    assert(s.volume == 200 && !volume_press(s, kVolumeLouder));
    for (int i = 0; i < 30; ++i)
        volume_press(s, kVolumeQuieter);
    assert(s.volume == 0 && !volume_press(s, kVolumeQuieter));
    assert(volume_press(s, kVolumeReset) && s.volume == 100 && !volume_press(s, kVolumeReset));
    // The picture controls: open on Brightness over their button; up and down go round the rows, left and right
    // move a bar by 5 within -50..50 (brightness to 100); Reset puts them all back.
    menu_open(s, kTabPicture);
    assert(s.menu && s.focus == kButtonPicture && s.menu_row == kPictureBrightness && menu_tracks(s) == kPictureRows);
    menu_to_side(s, true); // nothing beside it
    assert(!s.menu_side);
    assert(picture_step(s, 1) && picture_step(s, 1) && s.picture.v[kPictureBrightness] == 10);
    for (int i = 0; i < 30; ++i)
        picture_step(s, 1);
    assert(s.picture.v[kPictureBrightness] == kPictureBrightnessMax && !picture_step(s, 1));
    menu_move(s, 1);
    assert(s.menu_row == kPictureContrast && picture_step(s, -1) && s.picture.v[kPictureContrast] == -5);
    for (int i = 0; i < 20; ++i)
        picture_step(s, -1);
    assert(s.picture.v[kPictureContrast] == kPictureMin && !picture_step(s, -1));
    for (int i = 0; i < 30; ++i)
        picture_step(s, 1);
    assert(s.picture.v[kPictureContrast] == kPictureMax); // the others stop at 50
    for (int i = 0; i < 30; ++i)
        picture_step(s, -1);
    menu_move(s, -1);
    menu_move(s, -1); // wraps to Reset
    assert(s.menu_row == kPictureReset && !picture_step(s, 1)); // left and right do nothing there
    menu_move(s, 1);
    assert(s.menu_row == kPictureBrightness);
    menu_move(s, 7);
    assert(s.menu_row == kPictureReset);
    s.picture_off = true; // the screen is in HDR: nothing changes
    assert(!picture_reset(s));
    s.menu_row = kPictureGamma;
    assert(!picture_step(s, 1) && s.picture.v[kPictureGamma] == 0);
    s.picture_off = false;
    assert(picture_reset(s) && s.picture.identity() && !picture_reset(s));
    menu_toggle(s, kTabPicture); // Options again closes it, and the cursor goes back to where it was
    assert(!s.menu && s.focus == kButtonRestart);
    menu_toggle(s, kTabPicture);
    menu_toggle(s, kTabAudio); // Triangle switches to the sound
    assert(s.menu && s.menu_column == kTabAudio && s.focus == kButtonAudio && s.menu_row == 1);
    assert(!picture_step(s, 1)); // only for the picture's menu
    menu_toggle(s, kTabSubtitles); // the other button switches
    assert(s.menu && s.menu_column == kTabSubtitles && s.menu_row == 2);
    menu_toggle(s, kTabSubtitles); // its own closes
    assert(!s.menu && s.focus == kButtonRestart);
    menu_toggle(s, kTabSubtitles);

    // Closing a menu puts the cursor back where it was before the first one opened, so Cross does what it did then:
    // on Play it pauses, it does not open the menu again (Options, adjust, Circle, Cross opened the panel again).
    {
        PlayerState p;
        p.audio_tracks = {"English"};
        for (int tab : {kTabPicture, kTabAudio, kTabSubtitles})
        {
            menu_toggle(p, tab); // Options, Triangle or Square
            menu_close(p);       // Circle
            assert(!p.menu && p.focus == kButtonPlay);
            menu_toggle(p, tab);
            menu_toggle(p, tab); // the same key again
            assert(!p.menu && p.focus == kButtonPlay);
        }
        menu_toggle(p, kTabAudio); // one menu to another keeps the first place
        menu_toggle(p, kTabSubtitles);
        menu_toggle(p, kTabPicture);
        assert(p.focus == kButtonPicture);
        menu_close(p);
        assert(p.focus == kButtonPlay);
        p.focus = kButtonAudio; // opened from its button: back on it
        menu_open(p, kTabAudio);
        menu_close(p);
        assert(p.focus == kButtonAudio);
        p.focus = kButtonPlay; // the buttons were hidden: the session puts the cursor on Play before the key
        p.controls = false;
        menu_toggle(p, kTabPicture);
        p.controls = true;
        menu_close(p);
        assert(p.focus == kButtonPlay);
    }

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
