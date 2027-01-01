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
// Keeps the pictures from queuing up before the screen.
//
// A screen takes one picture per refresh. Drawn as they come, two pictures that
// the network delivers close together queue up: the second shows one refresh
// late, the next one finds it still waiting, and the whole game stays one
// refresh behind the controller until the network happens to skip a beat. Here
// every picture is still drawn as it comes, which keeps the movement smooth;
// but when each one has had to wait behind another for a tenth of a second,
// one gives its place to the next and the game is on time again.
//
// The screen says when it showed a picture, sometimes well after: the pacer
// works out by itself where each one lands, and corrects itself with what the
// screen says. Without any word from the screen, it lets everything through.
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
        lead_ = Shortest();
        known_.reset();
        behind_.reset();
        drawn_.clear();
        lands_ = {};
    }

    // Immediate display: nothing waits for the screen, every picture is drawn.
    void SetImmediate(bool immediate) { immediate_ = immediate; }

    // A newer picture was decoded.
    Step PictureReady(Clock::time_point now)
    {
        if (immediate_ || !Known(now)) return Draw();
        // The refresh it could make alone, and the one the pictures before it leave.
        const auto own = Refresh(now + lead_), left = lands_ + refresh_;
        if (left <= own + refresh_ / 2)
        {
            behind_.reset();
            return Draw();
        }
        if (!behind_) behind_ = now;
        const bool lasting = now - *behind_ >= kPatience, far = left > own + refresh_ * 3 / 2;
        // Already one held: the newest takes its turn, whatever happens.
        if (held_ || (!lasting && !far)) return Draw();
        // This one gives way to the next, unless none comes before its time.
        behind_.reset();
        held_ = true;
        return {false, Deadline()};
    }

    // The picture asked for went to the screen. Its number, for Shown().
    std::uint64_t Drawn(Clock::time_point now)
    {
        ++number_;
        if (!Known(now)) return number_;
        auto lands = Refresh(now + lead_);
        const bool alone = lands > lands_ + refresh_ / 2;
        if (!alone) lands = lands_ + refresh_;
        lands_ = lands;
        drawn_.push_back({number_, now, lands, alone});
        if (drawn_.size() > 8) drawn_.pop_front();
        return number_;
    }

    // The screen shows that one since `at`.
    Step Shown(std::uint64_t number, Clock::time_point at, Clock::time_point now)
    {
        if (number > number_ || at > now + refresh_ || now - at > kSilence) return {};
        if (!known_ || at > *known_) known_ = at;
        const auto picture = std::find_if(drawn_.begin(), drawn_.end(), [&](const auto& one) { return one.number == number; });
        if (picture != drawn_.end())
        {
            Learn(*picture, at);
            drawn_.erase(drawn_.begin(), picture + 1);
        }
        // Where the last one drawn lands, now that this one is known: each one
        // after it took a refresh of its own.
        const auto after = refresh_ * static_cast<int>(std::min<std::uint64_t>(number_ - number, 8));
        lands_ = number == number_ ? at : std::max(lands_, at + after);
        return Timer(now);
    }

    Step Timer(Clock::time_point now)
    {
        if (!held_) return {};
        // A timer may come a hair early: that is its time all the same.
        if (now + std::chrono::microseconds(100) < Deadline()) return {false, Deadline()};
        return Draw();
    }

    // Whether the screen says when it shows the pictures.
    bool Known(Clock::time_point now) const { return known_ && now - *known_ < kSilence; }
    // How long before a refresh a picture must be handed over, as learned so far.
    Duration Lead() const { return lead_; }

  private:
    static constexpr Duration kPatience = std::chrono::milliseconds(100), kSilence = std::chrono::seconds(1);

    struct Picture
    {
        std::uint64_t number;
        Clock::time_point drawn, lands;
        // Nothing before it was still on its way: it tells about the lead.
        bool alone;
    };

    Duration Shortest() const
    {
        return std::clamp<Duration>(refresh_ / 4, std::chrono::microseconds(2500), std::chrono::milliseconds(4));
    }
    // The last moment to draw for the refresh after the pictures on their way:
    // the lead, and the time it takes to draw.
    Clock::time_point Deadline() const { return lands_ + refresh_ - lead_ - std::chrono::milliseconds(1); }

    // The first refresh from `time` on.
    Clock::time_point Refresh(Clock::time_point time) const
    {
        const auto since = (time - *known_).count(), period = refresh_.count();
        const auto count = since <= 0 ? 0 : (since + period - 1) / period;
        return *known_ + refresh_ * count;
    }

    // A picture that had just enough time and still missed its refresh: the
    // system asks for a little more. It made it: perhaps a little less.
    void Learn(const Picture& picture, Clock::time_point at)
    {
        using namespace std::chrono_literals;
        if (!picture.alone || picture.lands - picture.drawn > lead_ + 3ms) return;
        if (at > picture.lands + refresh_ / 2) lead_ = std::min<Duration>(lead_ + 500us, refresh_ * 4 / 5);
        else lead_ = std::max<Duration>(lead_ - 20us, Shortest());
    }

    Step Draw()
    {
        held_ = false;
        return {true, {}};
    }

    Duration refresh_ {}, lead_ {};
    bool immediate_ = false;
    // A picture gave its place and waits for the next one.
    bool held_ = false;
    std::uint64_t number_ = 0;
    // A refresh of the screen, the last one it told about; since when every
    // picture waits behind another.
    std::optional<Clock::time_point> known_, behind_;
    // Where the last picture drawn lands, and those the screen said nothing about yet.
    Clock::time_point lands_ {};
    std::deque<Picture> drawn_;
};
} // namespace lunanx
