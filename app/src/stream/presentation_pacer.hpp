// SPDX-License-Identifier: GPL-3.0-only
// Manette Directe, 2027-01-01.
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <deque>
#include <optional>

namespace lunanx
{
// With display sync on: keeps the pictures from queuing up before the screen.
//
// A screen takes one picture per refresh. Drawn as they come, two pictures that
// the network delivers close together queue up: the second shows one refresh
// late, the next one finds it still waiting, and the whole game stays one
// refresh behind the controller until the network happens to skip a beat. Here
// every picture is still drawn as it comes, which keeps the movement smooth;
// but when each one has had to wait behind another for a tenth of a second,
// one gives its place to the next and the game is on time again.
//
// How long the system itself keeps a picture is not known: on a Mac, more than
// a whole refresh. It is learned from the time each one takes: never more than
// the shortest, and more than what a picture with nothing before it missed.
// Between the two, one picture gives its place now and then to find out.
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

    // The time between two refreshes of the screen; another screen is learned anew.
    void SetRefresh(Duration refresh)
    {
        using namespace std::chrono_literals;
        if (refresh < 2ms || refresh > 100ms || refresh == refresh_) return;
        refresh_ = refresh;
        Reset();
    }

    void Reset()
    {
        least_ = Duration::zero();
        most_ = refresh_ + refresh_ / 2;
        known_.reset();
        behind_.reset();
        ask_.reset();
        give_up_.reset();
        pause_ = kFirstPause;
        held_ = false;
        drawn_.clear();
        lands_ = {};
    }

    // A newer picture was decoded.
    Step PictureReady(Clock::time_point now)
    {
        if (!Known(now)) return Draw();
        const auto left = lands_ + refresh_;
        // The refresh it could make with nothing before it: surely, and perhaps.
        const auto surely = Refresh(now + most_), perhaps = Refresh(now + least_);
        if (left <= perhaps + refresh_ / 2)
        {
            behind_.reset();
            return Draw();
        }
        if (!behind_) behind_ = now;
        // Already one held: the newest takes its turn, whatever happens.
        if (held_) return Draw();
        const bool lasting = now - *behind_ >= kPatience;
        if (left > surely + refresh_ / 2)
        {
            if (!lasting && left <= surely + refresh_ * 3 / 2) return Draw();
        }
        else
        {
            // Not sure: asked less and less often when nothing comes of it.
            if (!ask_) ask_ = now + pause_;
            if (!lasting || now < *ask_) return Draw();
            pause_ = std::min<Duration>(pause_ * 2, kLongestPause);
            ask_ = now + pause_;
        }
        // This one gives its place to the next, unless none comes.
        behind_.reset();
        held_ = true;
        give_up_ = now + refresh_ * 3 / 2;
        return {false, give_up_};
    }

    // The picture asked for went to the screen. Its number, for Shown().
    std::uint64_t Drawn(Clock::time_point now)
    {
        ++number_;
        if (Known(now)) lands_ = std::max(Refresh(now + most_), lands_ + refresh_);
        drawn_.push_back({number_, now});
        if (drawn_.size() > 12) drawn_.pop_front();
        return number_;
    }

    // The screen shows that one since `at`.
    Step Shown(std::uint64_t number, Clock::time_point at, Clock::time_point now)
    {
        if (number > number_ || at > now + refresh_ || now - at > kSilence) return {};
        const auto picture = std::find_if(drawn_.begin(), drawn_.end(), [&](const auto& one) { return one.number == number; });
        if (picture != drawn_.end())
        {
            const Duration took = at - picture->drawn;
            // The refresh before its own showed nothing new: it missed it.
            const bool missed = known_ && at - *known_ > refresh_ * 3 / 2;
            if (took > Duration::zero() && took < refresh_ * 6) Learn(took, missed);
            drawn_.erase(drawn_.begin(), picture + 1);
        }
        if (!known_ || at > *known_) known_ = at;
        // Where the last one drawn lands, now that this one is known: each one
        // after it takes a refresh of its own.
        const auto after = refresh_ * static_cast<int>(std::min<std::uint64_t>(number_ - number, 8));
        lands_ = at + after;
        return Timer(now);
    }

    Step Timer(Clock::time_point now)
    {
        if (!held_) return {};
        // A timer may come a hair early: that is its time all the same.
        if (give_up_ && now + std::chrono::microseconds(100) < *give_up_) return {false, give_up_};
        return Draw();
    }

    // Whether the screen says when it shows the pictures.
    bool Known(Clock::time_point now) const { return known_ && now - *known_ < kSilence; }
    // How long the system keeps a picture before it shows: between these two.
    Duration Least() const { return least_; }
    Duration Most() const { return most_; }

  private:
    static constexpr Duration kPatience = std::chrono::milliseconds(100), kSilence = std::chrono::seconds(1);
    static constexpr Duration kFirstPause = std::chrono::milliseconds(500), kLongestPause = std::chrono::seconds(30);

    struct Picture
    {
        std::uint64_t number;
        Clock::time_point drawn;
    };

    // The first refresh from `time` on.
    Clock::time_point Refresh(Clock::time_point time) const
    {
        const auto since = (time - *known_).count(), period = refresh_.count();
        const auto count = since <= 0 ? 0 : (since + period - 1) / period;
        return *known_ + refresh_ * count;
    }

    void Learn(Duration took, bool missed)
    {
        // Gone sooner than any other: worth asking again.
        if (took < most_ - std::chrono::microseconds(500)) pause_ = kFirstPause;
        most_ = std::min(most_, took);
        if (missed) least_ = std::max(least_, took - refresh_);
        // What was learned no longer holds (the game now in a window, a slow moment).
        if (least_ > most_)
        {
            if (missed) most_ = std::max(took, least_);
            else least_ = Duration::zero();
        }
    }

    Step Draw()
    {
        held_ = false;
        give_up_.reset();
        return {true, {}};
    }

    Duration refresh_ {}, least_ {}, most_ {};
    // A picture gave its place and waits for the next one, until then.
    bool held_ = false;
    std::optional<Clock::time_point> give_up_;
    std::uint64_t number_ = 0;
    // A refresh of the screen, the last one it told about; since when every
    // picture waits behind another.
    std::optional<Clock::time_point> known_, behind_;
    // When to find out again, and the time until the time after.
    std::optional<Clock::time_point> ask_;
    Duration pause_ = kFirstPause;
    // Where the last picture drawn lands, and those the screen said nothing about yet.
    Clock::time_point lands_ {};
    std::deque<Picture> drawn_;
};
} // namespace lunanx
