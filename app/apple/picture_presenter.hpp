// SPDX-License-Identifier: GPL-3.0-only
// Manette Directe, 2027-01-01.
#pragma once

#include "metal_video_renderer.hpp"
#include "video_decoder.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>

namespace lunaone::apple
{
// Puts the decoded pictures on the screen, from a thread of its own that
// nothing else holds up: neither the interface, nor the network, nor the
// controller. stream/presentation_pacer.hpp decides when each one is drawn.
class PicturePresenter
{
  public:
    using Clock = std::chrono::steady_clock;
    struct Stats
    {
        // Pictures handed to the screen.
        std::uint64_t shown = 0;
        // The size of the last one, as Luna sent it.
        int width = 0, height = 0;
        // From a picture's last packet to the screen, on average over the last
        // ones, in microseconds; -1 before the first.
        int delay_us = -1;
        // The longest time between two pictures.
        std::chrono::milliseconds longest_gap {};
        // Pictures decoded and never shown: a newer one came first.
        std::uint64_t skipped = 0;
    };

    // `first` is called once, on the presenter's thread, with the first picture.
    PicturePresenter(std::unique_ptr<MetalVideoRenderer> renderer, bool immediate, std::function<void()> first);
    // Returns once nothing of it runs any more.
    ~PicturePresenter();
    PicturePresenter(const PicturePresenter&) = delete;
    PicturePresenter& operator=(const PicturePresenter&) = delete;

    CALayer* Layer() const;
    // Where the pictures come from: given before the first one, and until Stop().
    void Follow(VideoDecoder& decoder);
    void Stop();
    // A picture was decoded: any thread.
    void PictureReady();
    // The view changed size, in pixels, or screen.
    void SetSize(CGSize pixels);
    void SetRefreshRate(double hertz);
    Stats GetStats() const;

  private:
    struct State;
    std::shared_ptr<State> state_;
};
} // namespace lunaone::apple
