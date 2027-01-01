// SPDX-License-Identifier: GPL-3.0-only
// Manette Directe, 2027-01-01.
#pragma once

#include "metal_video_renderer.hpp"
#include "video_decoder.hpp"
#include "core/playback_preferences.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace lunaone::apple
{
// Puts the decoded pictures on the screen, from threads of its own that nothing
// else holds up: neither the interface, nor the network, nor the controller.
//
// At its own time by default (stream/picture_schedule.hpp): each picture is drawn
// as it comes, then handed over so that it lands between two refreshes of the
// screen, without the refresh macOS keeps it otherwise. The first two seconds go
// with macOS's own timing, while the screen's is learned; the rest too, on a
// screen that does not suit.
class PicturePresenter
{
  public:
    using Clock = std::chrono::steady_clock;
    struct Stats
    {
        // Pictures decoded, and handed to the screen.
        std::uint64_t decoded = 0, shown = 0;
        // The size of the last one, as Luna sent it.
        int width = 0, height = 0;
        // From a picture's last packet to the screen, on average over the last
        // ones, and the parts of it that decoding and drawing take, in
        // microseconds; -1 before the first.
        int delay_us = -1, decode_us = -1, draw_us = -1;
        // Drawing in turn: to prepare it, to wait for the GPU, and the GPU's work.
        int prepare_us = -1, wait_us = -1, gpu_us = -1;
        // The longest time between two pictures.
        std::chrono::milliseconds longest_gap {};
        // The pictures go at their own time.
        bool timed = false;
        // Then: the system still puts them on refreshes itself, or says nothing of
        // them, and their time on the screen is worked out; the time from the
        // hand-over to the screen; the share that landed where a cut can show.
        bool composed = false, blind = false;
        int flight_us = -1;
        double stray = 0;
        // Over the whole game: that time for one picture in ten, in two, and nine in
        // ten; how many landed far before a refresh, a little before, on it, a little
        // after, far after (stream/picture_schedule.hpp).
        std::array<int, 3> flights_us {};
        std::array<std::uint32_t, 5> lands {};
        // How long after its moment a picture was handed over, on average and at
        // the most, in microseconds; and those not drawn in time, kept for the
        // next refresh.
        int late_us = -1, latest_us = -1;
        std::uint64_t kept = 0;
        // Why they do not go at their own time, when they should.
        enum class Hindrance { None, Learning, NoBeat, NotReady, Scattered } hindrance = Hindrance::None;
    };

    // `first` is called once, on the presenter's thread, with the first picture.
    PicturePresenter(std::unique_ptr<MetalVideoRenderer> renderer, lunanx::PictureDisplay display, std::function<void()> first);
    // Returns once nothing of it runs any more.
    ~PicturePresenter();
    PicturePresenter(const PicturePresenter&) = delete;
    PicturePresenter& operator=(const PicturePresenter&) = delete;

    CALayer* Layer() const;
    // Main thread: 0 when the pictures go straight to the screen.
    std::optional<int> Composition() const;
    // Where the pictures come from: given before the first one, and until Stop().
    void Follow(VideoDecoder& decoder);
    void Stop();
    // A picture was decoded: any thread.
    void PictureReady();
    // The view changed size, in pixels, or screen.
    void SetSize(CGSize pixels);
    // `steady`: the screen always keeps to that rate.
    void SetRefreshRate(double hertz, bool steady);
    // The screen's own beat, from a display link (CACurrentMediaTime's clock).
    void Refreshed(CFTimeInterval at);
    void SetNotes(std::vector<MetalVideoRenderer::Note> notes);
    Stats GetStats() const;

  private:
    struct State;
    std::shared_ptr<State> state_;
};
} // namespace lunaone::apple
