// SPDX-License-Identifier: GPL-3.0-only
// Manette Directe, 2027-01-01.
#pragma once

#include <algorithm>
#include <chrono>
#include <optional>

namespace lunanx
{
// When the newest decoded picture is drawn, so that none waits behind another.
//
// A screen takes one picture per refresh. Drawn as they come, two pictures that
// arrive close together queue up: the second shows one refresh late, the next
// one finds it still waiting, and the whole game stays one refresh behind the
// controller until the network happens to skip a beat. Here a picture is drawn
// at once when the previous one is on the screen. Otherwise it is held, any
// newer one takes its place, and the newest is drawn at the last moment for the
// next refresh: one picture is skipped at most, and the delay is back to normal
// right away.
//
// Plain logic, without a screen: the caller draws, then tells what happened.
class PresentationPacer
{
  public:
    using Clock = std::chrono::steady_clock;
    using Duration = Clock::duration;

    // What to do now: draw the newest picture, or call Timer() at `wake`.
    struct Step
    {
        bool draw = false;
        std::optional<Clock::time_point> wake = {};
    };

    explicit PresentationPacer(Duration refresh = std::chrono::nanoseconds(16'666'667)) { SetRefresh(refresh); }

    // The time between two refreshes of the screen.
    void SetRefresh(Duration refresh)
    {
        using namespace std::chrono_literals;
        if (refresh >= 2ms && refresh <= 100ms) refresh_ = refresh;
    }

    // Immediate display: nothing waits for the screen, every picture is drawn.
    void SetImmediate(bool immediate) { immediate_ = immediate; }

    // A newer picture was decoded.
    Step PictureReady(Clock::time_point now)
    {
        if (immediate_ || !Waiting(now)) return Draw();
        held_ = true;
        // Should the screen never say that it showed the last one.
        return {false, drawn_at_ + Lost()};
    }

    // The picture asked for went to the screen.
    void Drawn(Clock::time_point now)
    {
        in_flight_ = true;
        drawn_at_ = now;
    }

    // The screen shows it since `at`.
    Step Shown(Clock::time_point at, Clock::time_point now)
    {
        in_flight_ = false;
        if (!held_) return {};
        deadline_ = at + refresh_ - Margin();
        return Timer(now);
    }

    Step Timer(Clock::time_point now)
    {
        if (!held_) return {};
        // A timer may come a hair early: that is its time all the same.
        now += std::chrono::microseconds(100);
        if (Waiting(now)) return {false, drawn_at_ + Lost()};
        if (now < deadline_) return {false, deadline_};
        return Draw();
    }

    // How long before a refresh the last moment is: time to draw on the GPU and
    // for the system to take the picture.
    Duration Margin() const
    {
        using namespace std::chrono_literals;
        return std::clamp<Duration>(refresh_ * 3 / 10, 3ms, 5ms);
    }

  private:
    Duration Lost() const { return refresh_ * 3; }
    bool Waiting(Clock::time_point now) const { return in_flight_ && now - drawn_at_ < Lost(); }
    Step Draw()
    {
        in_flight_ = held_ = false;
        deadline_ = {};
        return {true, {}};
    }

    Duration refresh_ {};
    bool immediate_ = false;
    // Drawn, and not on the screen yet.
    bool in_flight_ = false;
    // A picture came meanwhile and waits for its moment.
    bool held_ = false;
    Clock::time_point drawn_at_ {}, deadline_ {};
};
} // namespace lunanx
