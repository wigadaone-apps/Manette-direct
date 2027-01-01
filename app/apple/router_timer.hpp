// SPDX-License-Identifier: GPL-3.0-only
// Manette Directe, 2027-01-01.
#pragma once

#include <array>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <string>
#include <thread>

namespace lunaone::apple
{
// How long a round trip to the router takes: the Wi-Fi's own share of the way to
// the server, the rest being the line.
//
// Each probe is a ping to the game's server that may only make one hop: the
// router answers that it went no further. Nothing is asked of the local network
// itself, and macOS needs no permission for it. One a second, as routers answer
// no more often.
class RouterTimer
{
  public:
    RouterTimer();
    ~RouterTimer();
    RouterTimer(const RouterTimer&) = delete;
    RouterTimer& operator=(const RouterTimer&) = delete;

    // `server`: its IPv4 address; anything else is as good, since no probe goes
    // that far. Measures while `on`.
    void Measure(bool on, const std::string& server);
    // The last round trips, in milliseconds: the shortest, the usual one (their
    // median), the longest; -1 until the router has answered.
    struct Trips
    {
        double least = -1, usual = -1, most = -1;
    };
    Trips Last() const;

  private:
    void Run();

    mutable std::mutex mutex_;
    std::condition_variable changed_;
    bool on_ = false, over_ = false;
    std::string server_;
    std::array<double, 15> times_ {};
    std::size_t count_ = 0;
    std::thread thread_;
};
} // namespace lunaone::apple
