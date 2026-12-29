// Preview only: lets a test finish the sign-in as if the phone had approved it (the session keeps that private).
#include <algorithm>
#include <any>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#define private public
#include "session.hpp"
#undef private
#include "gfx/gl_program.hpp"

namespace sx::preview
{
void test_login_done(Session &session, const std::string &auth_key)
{
    session.login_done(auth_key);
}

// Plays a local file as the player screen does once a stream is picked.
void test_watch(Session &session, const std::string &path)
{
    session.launch_open = true;
    session.watching = true;
    session.playing = PlayerState();
    session.watch_start(path, {}, 0, "test", "");
}

// The picture the GPU made (video_texture), read back, top row first; empty if it is not the GPU's.
std::vector<unsigned char> test_video_pixels(Session &session, int *w, int *h)
{
    const video::State &g = session.gpu_video_;
    const hdr::SdrTarget &t = session.video_texture == g.out.texture ? g.out : session.video_texture == g.across.texture ? g.across : g.full;
    std::vector<unsigned char> px;
    if (!session.video_sdr_gpu_ || t.texture != session.video_texture)
        return px;
    px.resize(static_cast<std::size_t>(t.w) * t.h * 4);
    glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    glReadPixels(0, 0, t.w, t.h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    *w = t.w;
    *h = t.h;
    return px;
}

// What the video on show is: made by the GPU, at what size, in what rectangle of the layout.
std::string test_video(Session &session)
{
    char text[260];
    std::snprintf(text, sizeof(text), "watching %d, state %d, at %.1f s, gpu %d, texture %ux%u (%dx%d), rectangle %.1f x %.1f, player's GPU %d",
                  session.watching ? 1 : 0, static_cast<int>(session.player_.state()), session.player_.position(),
                  session.video_sdr_gpu_ ? 1 : 0, session.video_texture, session.video_shown, session.video_w, session.video_h,
                  static_cast<double>(session.video_view_w), static_cast<double>(session.video_view_h),
                  session.player_.video_gpu_on() ? 1 : 0);
    return text;
}
} // namespace sx::preview
