// SPDX-License-Identifier: GPL-3.0-only
// The pacer's rules, then minutes of game on simulated screens: how old the
// pictures are when they show and how many are missing, compared with drawing
// them as they come.

#include "stream/presentation_pacer.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <queue>
#include <random>
#include <vector>

namespace
{
using namespace std::chrono_literals;
using lunanx::PresentationPacer;
using Clock = PresentationPacer::Clock;
using Ms = std::chrono::duration<double, std::milli>;

constexpr double kNever = 1e18;

Clock::time_point At(double ms) { return Clock::time_point {} + std::chrono::duration_cast<Clock::duration>(Ms(ms + 5000)); }
double Of(Clock::time_point time) { return Ms(time.time_since_epoch()).count() - 5000; }

// A screen: the time between two refreshes, how long before one the system
// must have a picture, and how long after it says so.
struct Screen
{
    double period, phase, lead, notice;
    double Refresh(double ms) const { return phase + std::ceil((ms - phase) / period - 1e-9) * period; }
};

struct Result
{
    // From received to shown, in ms; refreshes that had nothing new, in %.
    double delay = 0, repeats = 0;
};

Result Measure(const std::vector<std::pair<double, double>>& shown, const Screen& screen)
{
    Result result;
    for (std::size_t i = 0; i < shown.size(); ++i)
    {
        result.delay += (shown[i].second - shown[i].first) / shown.size();
        if (i) result.repeats += (std::round((shown[i].second - shown[i - 1].second) / screen.period) - 1) * 100 / shown.size();
    }
    return result;
}

// The usual way: two surfaces, each picture drawn as it comes, the thread
// blocked while both are taken. Three where the system keeps each picture for
// more than a refresh: with two, half of them would be missing.
Result AsTheyCome(const std::vector<double>& arrivals, const Screen& screen)
{
    std::vector<std::pair<double, double>> shown;
    const std::size_t others = screen.lead > screen.period ? 2 : 1;
    double free = 0;
    for (std::size_t next = 0; next < arrivals.size(); ++next)
    {
        double start = std::max(arrivals[next], free);
        if (shown.size() > others) start = std::max(start, shown[shown.size() - others].second);
        while (next + 1 < arrivals.size() && arrivals[next + 1] <= start) ++next;
        free = start + 1;
        double at = screen.Refresh(free + screen.lead);
        if (!shown.empty()) at = std::max(at, shown.back().second + screen.period);
        shown.emplace_back(arrivals[next], at);
    }
    return Measure(shown, screen);
}

Result Paced(const std::vector<double>& arrivals, const Screen& screen, double assumed, unsigned seed)
{
    PresentationPacer pacer(std::chrono::duration_cast<Clock::duration>(Ms(assumed)));
    std::mt19937 random(seed);
    std::uniform_real_distribution<double> cost(.4, 1.3);
    struct Notice { double when; std::uint64_t number; double at; };
    std::queue<Notice> notices;
    std::vector<std::pair<double, double>> shown;
    double wake = kNever, newest = 0, busy = 0;
    std::size_t next = 0;
    const auto apply = [&](const PresentationPacer::Step& step, double now) {
        wake = step.wake ? Of(*step.wake) : kNever;
        if (!step.draw) return;
        busy = now + cost(random);
        double at = screen.Refresh(busy + screen.lead);
        if (!shown.empty()) at = std::max(at, shown.back().second + screen.period);
        shown.emplace_back(newest, at);
        notices.push({at + screen.notice, pacer.Drawn(At(busy)), at});
    };
    while (next < arrivals.size() || !notices.empty() || wake < kNever)
    {
        const double arrival = next < arrivals.size() ? arrivals[next] : kNever;
        const double told = notices.empty() ? kNever : notices.front().when;
        const double due = std::min({arrival, told, wake}), now = std::max(due, busy);
        if (due == told)
        {
            const auto notice = notices.front();
            notices.pop();
            apply(pacer.Shown(notice.number, At(notice.at), At(now)), now);
        }
        else if (due == arrival)
        {
            newest = arrivals[next++];
            apply(pacer.PictureReady(At(now)), now);
        }
        else
        {
            wake = kNever;
            apply(pacer.Timer(At(now)), now);
        }
    }
    return Measure(shown, screen);
}

// A minute at 60 pictures a second: a couple of milliseconds of jitter, and
// some pictures 8 to 25 ms late.
std::vector<double> Network(unsigned seed, double late_share)
{
    std::mt19937 random(seed);
    std::normal_distribution<double> jitter(0, 1.5);
    std::uniform_real_distribution<double> chance(0, 1), late(8, 25);
    std::vector<double> arrivals;
    for (int i = 0; i < 3600; ++i)
    {
        double at = 50 + i * 1000.0 / 60 + std::abs(jitter(random)) + (chance(random) < late_share ? late(random) : 0);
        if (!arrivals.empty()) at = std::max(at, arrivals.back() + .2);
        arrivals.push_back(at);
    }
    return arrivals;
}
} // namespace

int main()
{
    // The rules, on a screen of 16 ms that shows a picture 5 ms after it was drawn.
    {
        PresentationPacer pacer(16ms);
        const auto start = At(0);
        // Nothing known of the screen: everything goes through.
        for (int i = 0; i < 20; ++i)
        {
            assert(!pacer.Known(start + i * 2ms) && pacer.PictureReady(start + i * 2ms).draw);
            pacer.Drawn(start + i * 2ms);
        }
        // One picture a refresh, each in time: what the screen needs is learned.
        const auto zero = start + 160ms;
        for (int i = 0; i < 10; ++i)
        {
            const auto refresh = zero + i * 16ms;
            assert(pacer.PictureReady(refresh - 5ms).draw);
            assert(!pacer.Shown(pacer.Drawn(refresh - 5ms), refresh, refresh + 1ms).draw && pacer.Known(refresh + 1ms));
        }
        assert(pacer.Most() == 5ms && pacer.Least() == 0ms);
        // Two close together: both are drawn, the second waits for its refresh,
        // and each of the next ones behind another. For a tenth of a second…
        auto refresh = zero + 160ms;
        assert(pacer.PictureReady(refresh - 8ms).draw);
        auto before = pacer.Drawn(refresh - 8ms);
        int i = 0;
        for (; pacer.PictureReady(refresh - 6ms).draw; ++i, refresh += 16ms)
        {
            assert(i < 12);
            const auto number = pacer.Drawn(refresh - 6ms);
            assert(!pacer.Shown(before, refresh, refresh + 1ms).draw);
            before = number;
        }
        assert(i >= 6);
        // … then one is held, and the next takes its place: on time again.
        assert(!pacer.Timer(refresh - 1ms).draw);
        assert(!pacer.Shown(before, refresh, refresh + 1ms).draw);
        for (refresh += 16ms; i < 60; ++i, refresh += 16ms)
        {
            assert(pacer.PictureReady(refresh - 6ms).draw);
            assert(!pacer.Shown(pacer.Drawn(refresh - 6ms), refresh, refresh + 1ms).draw);
        }
        // None comes to take its place: the held one is drawn all the same.
        assert(pacer.PictureReady(refresh - 7ms).draw);
        pacer.Drawn(refresh - 7ms);
        assert(pacer.PictureReady(refresh - 7ms).draw);
        pacer.Drawn(refresh - 7ms);
        const auto step = pacer.PictureReady(refresh - 7ms);
        assert(!step.draw && step.wake && *step.wake == refresh + 17ms);
        assert(!pacer.Timer(*step.wake - 1ms).draw && pacer.Timer(*step.wake).draw);
    }

    // The screens: quick or slow to take a picture and to say so, and one whose
    // clock is not quite the game's.
    for (const double late : {0.0, .01, .03})
    {
        Result before, after;
        int runs = 0;
        for (const double period : {1000.0 / 60, 16.69})
            for (const double lead : {2.0, 6.0, 9.0, 20.7})
                for (const double notice : {1.0, 9.0, 20.0})
                {
                    Result usual, paced;
                    int phases = 0;
                    for (const double phase : {1.0, 5.0, 9.0, 13.0, 16.0})
                        for (unsigned seed = 1; seed <= 2; ++seed, ++phases)
                        {
                            const Screen screen {period, phase, lead, notice};
                            const auto arrivals = Network(seed, late);
                            const auto one = AsTheyCome(arrivals, screen), two = Paced(arrivals, screen, 1000.0 / 60, seed);
                            usual.delay += one.delay, usual.repeats += one.repeats;
                            paced.delay += two.delay, paced.repeats += two.repeats;
                        }
                    // On every screen: sooner, and as good as smooth.
                    if (paced.delay >= usual.delay || paced.repeats / phases >= 4)
                        std::printf("écran %.2f ms, avance %.1f, avis %.1f : %.1f ms au lieu de %.1f, répétées %.1f %%\n", period, lead,
                                    notice, paced.delay / phases, usual.delay / phases, paced.repeats / phases);
                    assert(paced.delay < usual.delay);
                    assert(paced.repeats / phases < 4);
                    before.delay += usual.delay / phases, before.repeats += usual.repeats / phases;
                    after.delay += paced.delay / phases, after.repeats += paced.repeats / phases;
                    ++runs;
                }
        std::printf("Réseau simulé, %.0f %% d'images en retard : de l'image reçue à l'écran %.1f ms d'habitude, %.1f ms ici ; "
                    "images répétées %.1f %% et %.1f %%\n", late * 100, before.delay / runs, after.delay / runs,
                    before.repeats / runs, after.repeats / runs);
    }
    // A faster screen: nothing ever waits.
    {
        const Screen screen {1000.0 / 120, 2, 3, 5};
        const auto arrivals = Network(1, 0);
        const auto usual = AsTheyCome(arrivals, screen), paced = Paced(arrivals, screen, 1000.0 / 120, 1);
        assert(paced.delay < usual.delay + .5);
    }
}
