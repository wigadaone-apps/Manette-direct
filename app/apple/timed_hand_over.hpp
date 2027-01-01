// SPDX-License-Identifier: GPL-3.0-only
// Manette Directe, 2027-01-01.
#pragma once

#include "metal_video_renderer.hpp"
#include "stream/hand_over_queue.hpp"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

namespace lunaone::apple
{
// One picture's way from the network to the screen.
struct PictureJourney
{
    using Clock = std::chrono::steady_clock;
    std::uint64_t number = 0;
    int width = 0, height = 0;
    // Its last packet; decoded; a surface was free and its drawing began; its
    // moment; handed over to the screen.
    Clock::time_point received {}, decoded {}, began {}, planned {}, handed {};
};

// Hands each drawn picture over to the screen at its own moment, to a few
// hundredths of a millisecond: a thread of its own, which macOS wakes on time
// whatever else runs.
class TimedHandOver
{
  public:
    using Clock = std::chrono::steady_clock;
    struct Picture
    {
        DrawnPicture drawn;
        std::shared_ptr<PictureJourney> journey;
    };

    // `handed` is called on the thread, right after each one.
    explicit TimedHandOver(std::function<void(const PictureJourney&)> handed);
    ~TimedHandOver();
    TimedHandOver(const TimedHandOver&) = delete;
    TimedHandOver& operator=(const TimedHandOver&) = delete;

    // At `at`, or one `period` later when it is not drawn by then; another one
    // for the same moment replaces it.
    void Add(Picture picture, Clock::time_point at, Clock::duration period);
    // Frees the surfaces of those that were replaced.
    void Prune();
    void Clear();

  private:
    void Run();

    const std::function<void(const PictureJourney&)> handed_;
    std::mutex mutex_;
    std::condition_variable changed_;
    lunanx::HandOverQueue<Picture> waiting_;
    bool over_ = false;
    std::thread thread_;
};
} // namespace lunaone::apple
