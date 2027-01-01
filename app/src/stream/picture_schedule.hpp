// SPDX-License-Identifier: GPL-3.0-only
// Manette Directe, 2027-01-01.
#pragma once

#include "stream/screen_clock.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

namespace lunanx
{
// Puts each picture on a refresh of the screen without the system's help.
//
// With display sync on, macOS shows a picture one whole refresh after the one
// it was ready for. With it off, a picture shows at once, wherever the screen is
// in drawing the previous one, and the image is cut in two at that height. Here
// display sync is off and each picture is handed over so that it lands between
// two refreshes: nothing is cut, nothing waits.
//
// Every picture gets a refresh of its own, in order. When each one has had to
// wait behind another for a tenth of a second, with time to spare, the newest
// takes the place of the one still waiting, and the game is on time again.
//
// The time from the hand-over to the screen is measured on each picture. The
// system may also keep putting the pictures on refreshes itself (the game in a
// window, something drawn over it): no cut is possible then, and what it needs is
// the time to take them. To tell the two apart, one picture in two is handed over
// a quarter of a millisecond later: either the screen follows, or it does not.
//
// Some systems no longer say when a picture shows once display sync is off. The
// refreshes are known all the same, and so is the time a picture usually takes:
// the pictures go on with that.
//
// Plain logic: the caller draws, hands over at the time given, then tells when
// each picture showed.
class PictureSchedule
{
  public:
    using Clock = std::chrono::steady_clock;
    using Duration = Clock::duration;

    struct Plan
    {
        // For Showed().
        std::uint64_t number = 0;
        // When to hand it over to the screen. Two pictures for the same moment:
        // the newest one goes.
        Clock::time_point at {};
    };

    void Reset()
    {
        last_ = last_at_ = {};
        behind_.reset();
        sent_.clear();
        flight_ = kFirstFlight;
        stray_ = scattered_ = 0;
        showed_ = 0;
        silent_ = 0;
        raised_.reset();
        rest_ = 0;
        Become(Way::Direct);
    }

    // A picture was decoded; `clock` is ready.
    Plan Add(const ScreenClock& clock, Clock::time_point now)
    {
        const auto period = clock.Period();
        // The first refresh it can make, and the one the pictures before it leave.
        const auto own = clock.Next(now + drawing_ + flight_ + kDither);
        const bool first = last_ == Clock::time_point {} || own - last_ > period * 8;
        auto refresh = own;
        if (!first && own < last_ + period / 2)
        {
            // Only just in time for an earlier refresh: the next one may miss it,
            // and the movement would jolt each time.
            const bool spare = clock.Next(now + drawing_ + flight_ + kDither + kSpare) < last_ + period / 2;
            if (!spare) behind_.reset();
            else if (!behind_) behind_ = now;
            const bool lasting = behind_ && now - *behind_ >= kPatience, far = last_ > own + period / 2;
            // The one before still waits, and there is time to draw another in its place.
            if ((lasting || far) && last_at_ - now > drawing_)
            {
                refresh = last_;
                behind_.reset();
            }
            else
                refresh = clock.Nearest(last_ + period);
        }
        else
            behind_.reset();
        last_ = refresh;
        last_at_ = refresh - flight_;
        ++number_;
        const auto at = last_at_ + (way_ != Way::Direct ? Duration::zero() : number_ % 2 ? kDither : -kDither);
        sent_.push_back({number_, refresh, at});
        if (sent_.size() > 12) sent_.pop_front();
        return {number_, at};
    }

    // How long the last picture took from its arrival to being ready to hand over.
    void Drew(Duration time)
    {
        using namespace std::chrono_literals;
        draws_.push_back(std::clamp<Duration>(time, 300us, 14ms));
        if (draws_.size() > 90) draws_.pop_front();
        // Enough for nine in ten: holding every picture longer for the sake of the
        // slowest few would cost more than they do.
        std::vector<Duration> sorted(draws_.begin(), draws_.end());
        const auto most = sorted.begin() + static_cast<std::ptrdiff_t>(sorted.size() * 9 / 10);
        std::ranges::nth_element(sorted, most);
        drawing_ = *most + 200us;
    }

    // Picture `number` was handed over at `handed`; the screen shows it since `at`.
    void Showed(const ScreenClock& clock, std::uint64_t number, Clock::time_point handed, Clock::time_point at)
    {
        using namespace std::chrono_literals;
        const auto sent = std::find_if(sent_.begin(), sent_.end(), [&](const auto& one) { return one.number == number; });
        if (sent == sent_.end()) return;
        const auto planned = *sent;
        sent_.erase(sent_.begin(), sent + 1);
        silent_ = 0;
        // Drawn too late for its moment: it says nothing of the screen.
        if (handed - planned.at > 1ms || at < handed) return;
        ++showed_;
        // It speaks again.
        if (way_ == Way::Blind) Become(Way::Direct);
        const auto period = clock.Period();
        const Duration took = at - handed, apart = at - clock.Nearest(at);
        const bool late = at - planned.refresh > period / 2, out = apart > kHidden || apart < -kHidden;
        stray_ += ((out ? 1. : 0.) - stray_) / 60;
        scattered_ += ((apart > period / 5 || apart < -period / 5 ? 1. : 0.) - scattered_) / 60;
        samples_.push_back({took, apart});
        if (samples_.size() > kSamples) samples_.pop_front();
        lates_ = late ? lates_ + 1 : 0;
        outs_ = out ? outs_ + 1 : 0;
        if (way_ == Way::Direct)
        {
            // Several in a row a whole refresh late: the system decides when.
            if (lates_ >= 3)
            {
                Become(Way::Composed);
                flight_ = kFirstFlight + kStep;
            }
            else if (samples_.size() >= kEnough && !Follows())
            {
                Become(Way::Composed);
                flight_ = kFirstFlight;
            }
            else if (outs_ >= 3) flight_ = Median(3);
            else if (samples_.size() >= 9) flight_ = Median(std::min<std::size_t>(samples_.size(), 21));
            flight_ = std::clamp<Duration>(flight_, 100us, period);
            return;
        }
        // Several in a row away from the refreshes: they show at once again.
        if (outs_ >= 3 || (samples_.size() >= kEnough && Follows()))
        {
            const auto measured = Median(outs_ >= 3 ? 3 : 21);
            Become(Way::Direct);
            flight_ = std::clamp<Duration>(measured, 100us, period);
        }
        else Judge(late, period);
    }

    // That one was handed over, and the screen said nothing of it: the next one
    // came before the system took it, or the system says nothing at all.
    void Lost(const ScreenClock& clock, std::uint64_t number)
    {
        const auto sent = std::find_if(sent_.begin(), sent_.end(), [&](const auto& one) { return one.number == number; });
        if (sent == sent_.end()) return;
        sent_.erase(sent_.begin(), sent + 1);
        if (way_ == Way::Blind) return;
        if (++silent_ >= kSilence)
        {
            Become(Way::Blind);
            flight_ = kUsualFlight;
            stray_ = scattered_ = 0;
        }
        else if (way_ == Way::Composed) Judge(true, clock.Period());
    }

    // The system puts the pictures on refreshes itself.
    bool Composed() const { return way_ == Way::Composed; }
    // The system says nothing of the pictures.
    bool Blind() const { return way_ == Way::Blind; }
    // The pictures land anywhere in a refresh: this screen does not suit.
    bool Unfit() const { return showed_ > 180 && scattered_ > .4; }
    double Stray() const { return stray_; }
    Duration Flight() const { return flight_; }
    Duration Drawing() const { return drawing_; }

  private:
    enum class Way { Direct, Composed, Blind };
    static constexpr Duration kPatience = std::chrono::milliseconds(100), kSpare = std::chrono::milliseconds(1);
    static constexpr Duration kFirstFlight = std::chrono::microseconds(1500), kStep = std::chrono::microseconds(500);
    // What a picture usually takes on a Mac that sends it straight to the screen.
    static constexpr Duration kUsualFlight = std::chrono::microseconds(1800);
    // Pictures in a row without a word.
    static constexpr int kSilence = 30;
    static constexpr Duration kDither = std::chrono::microseconds(120);
    // How far from the start of a refresh a picture can land without a cut to
    // see: the screen is then between two refreshes, or in the black bars a 16:9
    // picture leaves on a Mac's own screen.
    static constexpr Duration kHidden = std::chrono::microseconds(800);
    static constexpr std::size_t kSamples = 32, kEnough = 24;

    struct Sent
    {
        std::uint64_t number;
        Clock::time_point refresh, at;
    };
    struct Sample
    {
        Duration took, apart;
    };

    void Become(Way way)
    {
        way_ = way;
        samples_.clear();
        lates_ = outs_ = 0;
        judged_ = missed_ = 0;
        raised_.reset();
    }

    // Composed: a picture that missed its refresh was handed over too late,
    // perhaps. A little earlier then, for as long as it helps: a system that loses
    // pictures for its own reasons would otherwise get them earlier and earlier.
    void Judge(bool missed, Duration period)
    {
        ++judged_;
        missed_ += missed;
        if (judged_ < 12 && missed_ < 3) return;
        const double share = static_cast<double>(missed_) / judged_;
        judged_ = missed_ = 0;
        if (raised_ && share > *raised_ / 2 && raises_ >= 8)
        {
            flight_ = before_;
            raised_.reset();
            rest_ = 60;
            return;
        }
        if (share < .2)
        {
            raised_.reset();
            // In time: perhaps a little less will do.
            flight_ = std::max<Duration>(flight_ - std::chrono::microseconds(12), kFirstFlight);
            if (rest_ > 0) --rest_;
        }
        else if (rest_ == 0)
        {
            if (!raised_)
            {
                before_ = flight_;
                raised_ = share;
                raises_ = 0;
            }
            ++raises_;
            flight_ = std::min<Duration>(flight_ + kStep * (raises_ > 3 ? 4 : 1), period * 3 / 2);
        }
        else --rest_;
    }

    static Duration Middle(std::vector<Duration> values)
    {
        if (values.empty()) return {};
        const auto middle = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2);
        std::ranges::nth_element(values, middle);
        return *middle;
    }

    // From the hand-over to the screen, over the last `count`.
    Duration Median(std::size_t count) const
    {
        std::vector<Duration> values;
        for (auto one = samples_.rbegin(); one != samples_.rend() && values.size() < count; ++one) values.push_back(one->took);
        return Middle(std::move(values));
    }

    // One picture in two is handed over later than the other: on a screen that
    // shows them at once, they land apart. On refreshes, all at the same place.
    bool Follows() const
    {
        std::vector<Duration> apart;
        for (const auto& one : samples_) apart.push_back(one.apart);
        if (apart.empty()) return true;
        std::ranges::sort(apart);
        return apart[apart.size() * 17 / 20] - apart[apart.size() * 3 / 20] > kDither * 5 / 6;
    }

    std::uint64_t number_ = 0;
    // The refresh of the last picture, and when it is handed over.
    Clock::time_point last_ {}, last_at_ {};
    // Since when every picture waits behind another.
    std::optional<Clock::time_point> behind_;
    std::deque<Sent> sent_;
    // What the screen did with the last ones, and how many in a row were a whole
    // refresh late, or out of the hidden zone.
    std::deque<Sample> samples_;
    int lates_ = 0, outs_ = 0;
    Way way_ = Way::Direct;
    // From the hand-over to the screen; from the arrival to the hand-over at the
    // soonest, and how long the last ones took to draw.
    Duration flight_ = kFirstFlight, drawing_ = std::chrono::milliseconds(3);
    std::deque<Duration> draws_;
    // The share of pictures that landed out of the hidden zone, and of those that
    // landed anywhere, lately.
    double stray_ = 0, scattered_ = 0;
    std::uint64_t showed_ = 0;
    int silent_ = 0;
    // Composed: pictures looked at since the last change, those that missed; the
    // share of misses that started the rise of the flight, from where, and how many
    // steps ago; how long to leave it alone.
    int judged_ = 0, missed_ = 0, raises_ = 0, rest_ = 0;
    std::optional<double> raised_;
    Duration before_ = kFirstFlight;
};
} // namespace lunanx
