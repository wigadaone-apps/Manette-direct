// SPDX-License-Identifier: GPL-3.0-only
// Manette Directe, 2027-01-01.
#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace lunanx
{
// The pictures drawn ahead, each waiting for its own moment to go to the screen.
//
// At that moment the newest one that is ready goes, and those before it are let
// go. One the GPU has not finished gets a little more time, as long as it still
// lands where no cut shows, then waits for the next refresh.
//
// Plain logic: `ready` tells whether the GPU is done with a picture.
template<class Picture>
class HandOverQueue
{
  public:
    using Clock = std::chrono::steady_clock;
    using Duration = Clock::duration;

    struct Chosen
    {
        std::uint64_t number;
        Picture picture;
    };

    void Add(std::uint64_t number, Clock::time_point at, Duration period, Picture picture)
    {
        waiting_.push_back({number, at, at, period, std::move(picture)});
    }

    void Clear() { waiting_.clear(); }
    std::size_t Size() const { return waiting_.size(); }

    // When to look next; nothing when none waits.
    std::optional<Clock::time_point> Next() const
    {
        std::optional<Clock::time_point> next;
        for (const auto& one : waiting_)
            if (!next || one.look < *next) next = one.look;
        return next;
    }

    // Lets go of those a newer one, ready, replaces: each holds a surface.
    template<class Ready>
    void Prune(const Ready& ready)
    {
        std::erase_if(waiting_, [&](const Entry& one) {
            return std::ranges::any_of(waiting_, [&](const Entry& other) {
                return other.number > one.number && other.at < one.at + one.period / 2 && ready(other.picture);
            });
        });
    }

    // What to hand over now, if anything.
    template<class Ready>
    std::optional<Chosen> Take(Clock::time_point now, const Ready& ready)
    {
        const auto due = now + kEarly;
        auto best = waiting_.end();
        for (auto one = waiting_.begin(); one != waiting_.end(); ++one)
            if (one->at <= due && (best == waiting_.end() || one->number > best->number) && ready(one->picture)) best = one;
        if (best != waiting_.end())
        {
            Chosen chosen {best->number, std::move(best->picture)};
            std::erase_if(waiting_, [&](const Entry& one) { return one.number <= chosen.number; });
            // Newer, and not ready in time: for the next refresh.
            for (auto& one : waiting_)
                if (one.at <= due) one.at = one.look = one.at + one.period;
            return chosen;
        }
        for (auto& one : waiting_)
        {
            if (one.look > due) continue;
            if (now - one.at < kGrace) one.look = now + kLook;
            else
                while (one.at <= due) one.at = one.look = one.at + one.period;
        }
        return {};
    }

  private:
    // A wake-up a hair early is that time all the same.
    static constexpr Duration kEarly = std::chrono::microseconds(50);
    static constexpr Duration kGrace = std::chrono::microseconds(600), kLook = std::chrono::microseconds(100);

    struct Entry
    {
        std::uint64_t number;
        // Its moment, and when to look at it again.
        Clock::time_point at, look;
        Duration period;
        Picture picture;
    };
    std::vector<Entry> waiting_;
};
} // namespace lunanx
