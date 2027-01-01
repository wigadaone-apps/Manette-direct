// SPDX-License-Identifier: GPL-3.0-only
// Manette Directe, 2027-01-01.
#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>

namespace lunanx::input
{
// How often the controller says what changed: about every millisecond on a cable,
// every 8 to 15 over Bluetooth. A press waits for half of it on average, before
// this computer knows anything of it.
//
// Measured while a stick moves, when each report brings a change.
class ReportRhythm
{
  public:
    using Clock = std::chrono::steady_clock;

    // Something changed.
    void Add(Clock::time_point now)
    {
        using namespace std::chrono_literals;
        const auto since = now - last_;
        // The rest of the same report: one control after the other.
        if (since < 400us) return;
        last_ = now;
        // The controller was at rest.
        if (since > 40ms) return;
        gaps_[count_++ % gaps_.size()] = since;
    }

    // In milliseconds: the median of the last ones; -1 until there are enough.
    double Usual() const
    {
        const auto known = std::min(count_, gaps_.size());
        if (known < 30) return -1;
        auto sorted = gaps_;
        const auto middle = sorted.begin() + static_cast<std::ptrdiff_t>(known / 2);
        std::nth_element(sorted.begin(), middle, sorted.begin() + static_cast<std::ptrdiff_t>(known));
        return std::chrono::duration<double, std::milli>(*middle).count();
    }

  private:
    Clock::time_point last_ {};
    std::array<Clock::duration, 120> gaps_ {};
    std::size_t count_ = 0;
};
} // namespace lunanx::input
