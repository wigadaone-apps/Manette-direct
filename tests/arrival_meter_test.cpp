// SPDX-License-Identifier: GPL-3.0-only
// How the pictures arrive, on a steady network and on a Wi-Fi that leaves for
// another channel once a second; and how often a controller speaks.

#include "input/report_rhythm.hpp"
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

    // Twelve thousand bytes over 6 ms: 16 megabits a second. The smallest pictures
    // do not count.
    ArrivalMeter meter;
    assert(meter.Spread() == -1 && meter.Pace() == -1);
    for (int i = 0; i < 600; ++i)
    {
        meter.Came(i % 3 ? 12'000 : 11'000, std::chrono::microseconds(i % 3 ? 6200 : 5600));
        meter.Came(300, std::chrono::microseconds(0));
    }
    std::printf("Une image arrive en %.2f ms, à %.1f Mb/s\n", meter.Spread(), meter.Pace());
    assert(std::abs(meter.Spread() - 6) < .1 && std::abs(meter.Pace() - 15.55) < .2);

    // A stick that moves, one report every 15 ms, every 7.5 or every millisecond,
    // several controls at a time, some reports with nothing new; then at rest.
    for (const double every : {15., 7.5, 1.})
    {
        lunanx::input::ReportRhythm rhythm;
        std::mt19937 random(2);
        std::uniform_real_distribution<double> chance(0, 1), waver(-.05, .05);
        assert(rhythm.Usual() == -1);
        double now = 1000;
        for (int i = 0; i < 400; ++i)
        {
            now += every;
            if (i % 100 == 99) now += 700;
            if (chance(random) < .15) continue;
            const double heard = now + waver(random) * every;
            rhythm.Add(at(heard));
            if (chance(random) < .5) rhythm.Add(at(heard + .02));
        }
        std::printf("La manette parle toutes les %.2f ms, lu : %.2f\n", every, rhythm.Usual());
        assert(std::abs(rhythm.Usual() - every) < every * .06);
    }
}
