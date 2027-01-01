// SPDX-License-Identifier: GPL-3.0-only
// How regularly the pictures arrive, on a steady network and on a Wi-Fi that
// leaves for another channel once a second.

#include "stream/arrival_meter.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <random>

int main()
{
    using lunanx::ArrivalMeter;
    using Clock = ArrivalMeter::Clock;
    const auto at = [](double ms) {
        return Clock::time_point {} + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double, std::milli>(ms));
    };
    const auto play = [&](double stall, double jitter, std::uint32_t first) {
        ArrivalMeter meter;
        std::mt19937 random(4);
        std::normal_distribution<double> noise(0, jitter);
        assert(meter.Jolts() == -1);
        double before = 0;
        for (int i = 0; i < 1200; ++i)
        {
            // The two clocks are a little apart; the dates go round once.
            const double made = i * 1000. / 60, second = std::fmod(made, 1000);
            double arrival = 5000 + made * 1.00002 + 20 + std::abs(noise(random));
            if (second < stall) arrival += stall - second;
            arrival = std::max(arrival, before + .1);
            before = arrival;
            meter.Add(at(arrival), first + static_cast<std::uint32_t>(std::llround(made * 90)));
        }
        return meter.Jolts();
    };
    const double steady = play(0, 1.5, 7), stalled = play(80, 1.5, 0xffff0000u), little = play(40, 1, 12);
    std::printf("Réseau régulier : %.1f ms ; 80 ms d'arrêt par seconde : %.1f ms ; 40 ms : %.1f ms\n", steady, stalled, little);
    assert(steady > 0 && steady < 4);
    assert(stalled > 25 && stalled < 80);
    assert(little > 4 && little < 40);
}
