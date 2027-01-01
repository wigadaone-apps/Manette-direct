// SPDX-License-Identifier: GPL-3.0-only
// Manette Directe, 2027-01-01.
#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace lunanx
{
// How the pictures arrive. Each one carries the date it was made; what the way
// adds to its usual time, for one picture in twenty, is what makes the game jolt:
// on Wi-Fi, the radio that leaves for another channel. And each comes in several
// packets, spread over the time the server or the line takes to let them through.
class ArrivalMeter
{
  public:
    using Clock = std::chrono::steady_clock;

    // `made`: the picture's own date, in ninety thousandths of a second.
    void Add(Clock::time_point arrival, std::uint32_t made)
    {
        if (!started_ || arrival - last_ > std::chrono::seconds(1))
        {
            started_ = true;
            origin_ = arrival;
            made_ = 0;
            ways_.clear();
        }
        else
            made_ += static_cast<std::int32_t>(made - previous_);
        previous_ = made;
        last_ = arrival;
        ways_.push_back(std::chrono::duration<double, std::milli>(arrival - origin_).count() - static_cast<double>(made_) / 90);
        // Five seconds: the two clocks do not drift apart that fast.
        if (ways_.size() > 300) ways_.pop_front();
    }

    // A picture of that many bytes, its packets arrived over that time.
    void Came(std::size_t bytes, std::chrono::microseconds spread)
    {
        const auto follow = [](double& mean, double value) { mean = mean < 0 ? value : mean + (value - mean) / 120; };
        // The smallest ones come in a packet or two: they tell nothing of the pace.
        if (bytes < 4000) return;
        follow(spread_, std::chrono::duration<double, std::milli>(spread).count());
        follow(bytes_, static_cast<double>(bytes));
    }

    // From a picture's first packet to its last, on average, in milliseconds; -1
    // before the first. And the pace of the packets meanwhile, in megabits a second.
    double Spread() const { return spread_; }
    double Pace() const { return spread_ > .01 ? bytes_ * 8 / 1000 / spread_ : -1; }

    // In milliseconds; -1 before the first second.
    double Jolts() const
    {
        if (ways_.size() < 60) return -1;
        std::vector<double> sorted(ways_.begin(), ways_.end());
        std::ranges::sort(sorted);
        return sorted[sorted.size() * 19 / 20] - sorted[sorted.size() / 2];
    }

  private:
    bool started_ = false;
    Clock::time_point origin_ {}, last_ {};
    std::uint32_t previous_ = 0;
    std::int64_t made_ = 0;
    // From the picture's date to its arrival, give or take the same constant.
    std::deque<double> ways_;
    double spread_ = -1, bytes_ = -1;
};
} // namespace lunanx
