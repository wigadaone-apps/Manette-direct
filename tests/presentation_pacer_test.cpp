// SPDX-License-Identifier: GPL-3.0-only
// The pacer's rules, then a minute of game on a simulated 60 Hz screen: how old
// the pictures are when they show, compared with drawing them as they come.

#include "stream/presentation_pacer.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <optional>
#include <random>
#include <vector>

namespace
{
using namespace std::chrono_literals;
using lunanx::PresentationPacer;
using Clock = PresentationPacer::Clock;
using Ms = std::chrono::duration<double, std::milli>;

constexpr double kRefresh = 1000.0 / 60, kDraw = 2, kNotice = 1;

Clock::time_point At(double ms) { return Clock::time_point {} + std::chrono::duration_cast<Clock::duration>(Ms(ms + 1000)); }
double Of(Clock::time_point time) { return Ms(time.time_since_epoch()).count() - 1000; }
// The first refresh at or after `ms`, `phase` being the first one.
double NextRefresh(double ms, double phase) { return phase + std::ceil((ms - phase) / kRefresh - 1e-9) * kRefresh; }

struct Result
{
    double mean = 0, worst = 0;
    int shown = 0;
};

Result Measure(const std::vector<std::pair<double, double>>& shown)
{
    Result result;
    for (const auto& [arrival, at] : shown)
    {
        result.mean += at - arrival;
        result.worst = std::max(result.worst, at - arrival);
    }
    result.shown = static_cast<int>(shown.size());
    result.mean /= result.shown;
    return result;
}

// As before: two drawables, each picture drawn as it comes, the thread blocked
// while both are taken, and the screen showing them one after the other.
Result AsTheyCome(const std::vector<double>& arrivals, double phase)
{
    std::vector<std::pair<double, double>> shown;
    double free = 0, last = -1e9, before_last = -1e9;
    std::size_t next = 0;
    while (next < arrivals.size())
    {
        const double start = std::max(arrivals[next], free);
        // The newest one decoded by then.
        while (next + 1 < arrivals.size() && arrivals[next + 1] <= start) ++next;
        // `last` is on the screen from that refresh on; the one before it is
        // given back then.
        const double drawable = std::max(start, last > start ? last : start);
        const double at = std::max(NextRefresh(drawable + kDraw, phase), last + kRefresh);
        shown.emplace_back(arrivals[next], at);
        before_last = last;
        last = at;
        free = drawable;
        ++next;
    }
    (void)before_last;
    return Measure(shown);
}

Result Paced(const std::vector<double>& arrivals, double phase)
{
    PresentationPacer pacer(std::chrono::duration_cast<Clock::duration>(Ms(kRefresh)));
    std::vector<std::pair<double, double>> shown;
    std::optional<double> wake, notice;
    double newest = 0, on_screen = 0;
    std::size_t next = 0;
    const auto apply = [&](const PresentationPacer::Step& step, double now) {
        wake.reset();
        if (step.wake) wake = Of(*step.wake);
        if (!step.draw) return;
        on_screen = NextRefresh(now + kDraw, phase);
        // One picture at most on its way to the screen.
        assert(!notice);
        notice = on_screen + kNotice;
        shown.emplace_back(newest, on_screen);
        pacer.Drawn(At(now));
    };
    while (next < arrivals.size() || notice || wake)
    {
        const double arrival = next < arrivals.size() ? arrivals[next] : 1e18;
        const double shown_at = notice.value_or(1e18), timer = wake.value_or(1e18);
        const double now = std::min({arrival, shown_at, timer});
        if (now == shown_at)
        {
            notice.reset();
            apply(pacer.Shown(At(on_screen), At(now)), now);
        }
        else if (now == arrival)
        {
            newest = arrivals[next++];
            apply(pacer.PictureReady(At(now)), now);
        }
        else
            apply(pacer.Timer(At(now)), now);
    }
    return Measure(shown);
}
} // namespace

int main()
{
    // The rules.
    {
        PresentationPacer pacer(16ms);
        const auto start = At(0);
        assert(pacer.PictureReady(start).draw);
        pacer.Drawn(start);
        // One is on its way to the screen: the next is held.
        auto step = pacer.PictureReady(start + 3ms);
        assert(!step.draw && step.wake && *step.wake == start + 48ms);
        // On the screen at 10 ms: the held one is drawn for the refresh after,
        // at the last moment (4.8 ms before it)…
        step = pacer.Shown(start + 10ms, start + 11ms);
        assert(!step.draw && step.wake && *step.wake == start + 26ms - pacer.Margin());
        // … unless a newer one comes first: drawn at once, the held one gone.
        assert(pacer.PictureReady(start + 15ms).draw);
        pacer.Drawn(start + 15ms);
        assert(!pacer.Timer(start + 22ms).draw);
        assert(!pacer.Shown(start + 26ms, start + 27ms).draw);
        // Nothing newer: the held one is drawn at its time.
        assert(pacer.PictureReady(start + 30ms).draw);
        pacer.Drawn(start + 30ms);
        assert(!pacer.PictureReady(start + 32ms).draw);
        step = pacer.Shown(start + 42ms, start + 43ms);
        assert(!step.draw && step.wake && !pacer.Timer(*step.wake - 1ms).draw);
        assert(pacer.Timer(*step.wake).draw);
        pacer.Drawn(start + 54ms);
        // A screen that no longer answers (the window hidden) stops nothing.
        assert(!pacer.PictureReady(start + 60ms).draw);
        assert(pacer.Timer(start + 54ms + 48ms).draw);
        pacer.Drawn(start + 102ms);
        assert(pacer.PictureReady(start + 200ms).draw);
        pacer.Drawn(start + 200ms);
        // Immediate display: every picture, whatever the screen does.
        pacer.SetImmediate(true);
        assert(pacer.PictureReady(start + 201ms).draw);
    }
    // A minute of game at 60 pictures a second over an ordinary Wi-Fi: a couple
    // of milliseconds of jitter, and one picture in twenty 8 to 25 ms late.
    double came = 0, paced = 0;
    int runs = 0, lost = 0, total = 0;
    for (const double phase : {1.0, 5.0, 9.0, 13.0, 16.0})
        for (unsigned seed = 1; seed <= 4; ++seed)
        {
            std::mt19937 random(seed);
            std::normal_distribution<double> jitter(0, 1.5);
            std::uniform_real_distribution<double> chance(0, 1), late(8, 25);
            std::vector<double> arrivals;
            for (int i = 0; i < 3600; ++i)
            {
                double at = 50 + i * kRefresh + std::abs(jitter(random)) + (chance(random) < .05 ? late(random) : 0);
                if (!arrivals.empty()) at = std::max(at, arrivals.back() + .2);
                arrivals.push_back(at);
            }
            const auto before = AsTheyCome(arrivals, phase), after = Paced(arrivals, phase);
            assert(after.mean < before.mean);
            came += before.mean;
            paced += after.mean;
            total += static_cast<int>(arrivals.size());
            lost += static_cast<int>(arrivals.size()) - after.shown;
            ++runs;
        }
    came /= runs;
    paced /= runs;
    std::printf("De l'image reçue à l'écran (60 Hz, réseau simulé) : %.1f ms au fil de l'eau, %.1f ms avec le rythme ; "
                "images sautées : %.1f %%\n", came, paced, 100.0 * lost / total);
    assert(paced < came - 3);
    assert(100.0 * lost / total < 8);
}
