// SPDX-License-Identifier: GPL-3.0-only
// Manette Directe, 2027-01-01.
#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <deque>
#include <optional>
#include <vector>

namespace lunanx
{
// When the screen starts each of its refreshes, to a fraction of a millisecond.
//
// Two sources. The system's display link ticks at each refresh: a steady beat,
// but not exactly the moment the screen starts over. A picture the system put on
// a refresh itself tells that moment, for a while only. Put together, they give
// every refresh to come.
//
// Plain logic: the caller gives the times as they come.
class ScreenClock
{
  public:
    using Clock = std::chrono::steady_clock;
    using Duration = Clock::duration;

    explicit ScreenClock(Duration refresh = std::chrono::nanoseconds(16'666'667)) { Reset(refresh); }

    // Another screen, or the same one after a sleep: everything is learned anew.
    void Reset(Duration refresh)
    {
        nominal_ = period_ = Of(refresh);
        beat_.reset();
        last_ = {};
        ticks_ = strays_ = 0;
        offsets_.clear();
        offset_.reset();
    }

    // A tick of the display link.
    void Tick(Clock::time_point at)
    {
        if (!beat_)
        {
            beat_ = at;
            last_ = at;
            ticks_ = 1;
            return;
        }
        // The screen slept, or the link stopped: what was learned may be wrong.
        if (at - last_ > std::chrono::seconds(1))
        {
            Reset(Back(nominal_));
            Tick(at);
            return;
        }
        last_ = at;
        const double since = Of(at - *beat_), count = std::round(since / period_);
        const double error = since - count * period_;
        if (std::abs(error) > period_ / 5)
        {
            // Once is an accident. Several in a row: the beat is another one.
            if (++strays_ >= 6) { Reset(Back(nominal_)); Tick(at); }
            return;
        }
        strays_ = 0;
        ++ticks_;
        // The straight line that fits all the ticks so far, then the last few
        // seconds of them: what wavers in a single tick is smoothed out.
        const double n = ticks_;
        const double follow = std::max(.03, 2 * (2 * n - 1) / (n * (n + 1))), adjust = std::max(.0003, 6 / (n * (n + 1)));
        beat_ = *beat_ + Back(count * period_ + error * follow);
        if (count >= 1) period_ = std::clamp(period_ + error * adjust / count, nominal_ * .98, nominal_ * 1.02);
    }

    // A picture put on a refresh by the system itself: the real moment.
    void Confirm(Clock::time_point at)
    {
        if (!Beating(at)) return;
        double offset = Of(at - *beat_);
        offset -= std::round(offset / period_) * period_;
        // Always the same turn, when the two moments are half a refresh apart.
        if (!offsets_.empty())
        {
            if (offset - offsets_.back() > period_ / 2) offset -= period_;
            if (offsets_.back() - offset > period_ / 2) offset += period_;
        }
        offsets_.push_back(offset);
        if (offsets_.size() > kSamples) offsets_.pop_front();
        std::vector<double> sorted(offsets_.begin(), offsets_.end());
        std::ranges::sort(sorted);
        spread_ = sorted[sorted.size() * 9 / 10] - sorted[sorted.size() / 10];
        if (sorted.size() >= kSamples * 3 / 4 && spread_ < kSteady) offset_ = sorted[sorted.size() / 2];
    }

    // Both sources agree, and the beat is fresh.
    bool Ready(Clock::time_point now) const { return offset_ && Beating(now) && ticks_ >= 30; }
    // The display link ticks.
    bool Beating(Clock::time_point now) const { return beat_ && now - last_ < std::chrono::milliseconds(500); }

    // The pictures have had their chance, and they say nothing, or not quite the
    // same thing each time: what they say on the whole, or the beat alone, which
    // is meant to be the refresh itself.
    void Settle()
    {
        if (offset_ || ticks_ < 60) return;
        std::vector<double> sorted(offsets_.begin(), offsets_.end());
        std::ranges::sort(sorted);
        offset_ = sorted.size() < 8 ? 0 : sorted[sorted.size() / 2];
    }

    // The first refresh from `time` on, and the nearest one. Once ready.
    Clock::time_point Next(Clock::time_point time) const { return At(std::ceil(Count(time) - 1e-6)); }
    Clock::time_point Nearest(Clock::time_point time) const { return At(std::round(Count(time))); }
    Duration Period() const { return Back(period_); }
    // How much the confirmations waver, in milliseconds: for the journal.
    double Spread() const { return spread_ / 1e6; }

  private:
    static constexpr std::size_t kSamples = 32;
    // In nanoseconds: beyond, the two sources do not tell the same story.
    static constexpr double kSteady = 700'000;

    static double Of(Duration time) { return std::chrono::duration<double, std::nano>(time).count(); }
    static Duration Back(double nanoseconds)
    {
        return std::chrono::duration_cast<Duration>(std::chrono::nanoseconds(std::llround(nanoseconds)));
    }
    double Count(Clock::time_point time) const { return (Of(time - *beat_) - *offset_) / period_; }
    Clock::time_point At(double count) const { return *beat_ + Back(count * period_ + *offset_); }

    double nominal_ = 0, period_ = 0;
    // The last tick, smoothed.
    std::optional<Clock::time_point> beat_;
    Clock::time_point last_ {};
    int ticks_ = 0, strays_ = 0;
    // From the beat to the real refresh.
    std::deque<double> offsets_;
    std::optional<double> offset_;
    double spread_ = 0;
};
} // namespace lunanx
