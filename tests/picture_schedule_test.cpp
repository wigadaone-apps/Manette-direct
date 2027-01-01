// SPDX-License-Identifier: GPL-3.0-only
// The screen clock and the picture timetable on simulated screens: minutes of
// game, with what a real Mac does not do perfectly (times that waver, a beat
// apart from the real refreshes, a picture that takes longer now and then).

#include "stream/hand_over_queue.hpp"
#include "stream/picture_schedule.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <queue>
#include <random>
#include <string>
#include <vector>

namespace
{
using namespace std::chrono_literals;
using lunanx::PictureSchedule;
using lunanx::ScreenClock;
using Clock = ScreenClock::Clock;
using Ms = std::chrono::duration<double, std::milli>;

Clock::time_point At(double ms) { return Clock::time_point {} + std::chrono::duration_cast<Clock::duration>(Ms(ms + 5000)); }
double Of(Clock::time_point time) { return Ms(time.time_since_epoch()).count() - 5000; }

// Times when a picture found two others waiting already.
int g_crowded = 0;

struct Screen
{
    double period = 1000.0 / 60, phase = 5;
    // The display link: how far from the refresh, how much it wavers.
    double beat = -3.1, waver = .03;
    // From the hand-over to the screen, and how much it wavers.
    double flight = 1.5, flight_waver = .15;
    // Seldom early and often late: by that much on average.
    double tail = 0;
    // Where the system puts pictures on refreshes itself (a window), and wants
    // them that long before; and when it does, in a game of two minutes.
    double lead = 0, from = 0, to = 1e9;
    // A system that says the refresh, whenever the picture really showed.
    bool blind = false;
    // One that says nothing any more, and one that forgets to say, that often.
    bool mute = false;
    double forgets = 0;
    // To draw a picture, how much it wavers, and how often it takes much longer.
    double draw = 1.1, draw_waver = .3, draw_slow = .01;
    double Refresh(double ms) const { return phase + std::ceil((ms - phase) / period - 1e-9) * period; }
    double Nearest(double ms) const { return phase + std::round((ms - phase) / period) * period; }
};

struct Result
{
    // From decoded to shown, in ms; pictures whose cut would show, refreshes
    // with nothing new, pictures never shown, in %.
    double delay = 0, high = 0, cut = 0, repeats = 0, skipped = 0;
    bool fit = true, composed = false, mute = false;
};

std::vector<double> Network(unsigned seed, double late_share, double jitter_ms)
{
    std::mt19937 random(seed);
    std::normal_distribution<double> jitter(0, jitter_ms);
    std::uniform_real_distribution<double> chance(0, 1), late(8, 25);
    std::vector<double> arrivals;
    for (int i = 0; i < 7200; ++i)
    {
        double at = 2000 + i * 1000.0 / 60 + std::abs(jitter(random)) + (chance(random) < late_share ? late(random) : 0);
        if (!arrivals.empty()) at = std::max(at, arrivals.back() + .2);
        arrivals.push_back(at);
    }
    return arrivals;
}

Result Play(const Screen& screen, const std::vector<double>& arrivals, unsigned seed)
{
    std::mt19937 random(seed);
    std::normal_distribution<double> unit(0, 1);
    std::uniform_real_distribution<double> chance(0, 1);
    ScreenClock clock(std::chrono::duration_cast<Clock::duration>(Ms(1000.0 / 60)));
    PictureSchedule schedule;
    struct Drawn { double decoded, ready; };
    lunanx::HandOverQueue<Drawn> waiting;
    // What happens, in order: ticks, arrivals, looks at the pictures that wait, notices.
    enum Kind { Tick, Arrival, Look, Notice };
    struct Event
    {
        double when;
        Kind kind;
        std::uint64_t number = 0;
        double value = 0, handed = 0;
        bool operator<(const Event& other) const { return when > other.when; }
    };
    std::priority_queue<Event> events;
    const double end = arrivals.back() + 200;
    for (double refresh = screen.phase; refresh < end; refresh += screen.period)
    {
        // The link calls a little after its tick.
        events.push({refresh + screen.beat + 4 + std::abs(unit(random)) * .2, Tick, 0, refresh + screen.beat + unit(random) * screen.waver});
        // The first second: pictures the system puts on refreshes itself.
        if (refresh > 300 && refresh < 1500) events.push({refresh + 2, Notice, 0, refresh + unit(random) * .02});
    }
    for (const double arrival : arrivals) events.push({arrival, Arrival, 0, arrival});
    struct Shown { std::uint64_t number; double decoded, at; };
    std::vector<Shown> shown;
    double busy = 0;
    int cuts = 0;
    const auto look = [&](double now) {
        // A thread of its own: a few hundredths of a millisecond late, seldom more.
        if (const auto next = waiting.Next())
            events.push({std::max(now, Of(*next)) + std::abs(unit(random)) * .03 + (chance(random) < .005 ? chance(random) : 0), Look});
    };
    while (!events.empty())
    {
        const auto event = events.top();
        events.pop();
        const double now = event.when;
        const auto ready = [&](const Drawn& drawn) { return drawn.ready <= now; };
        switch (event.kind)
        {
        case Tick: clock.Tick(At(event.value)); break;
        case Arrival:
        {
            assert(clock.Ready(At(now)));
            waiting.Prune(ready);
            // Hardly ever more than what three surfaces allow: one on the screen, two here.
            g_crowded += waiting.Size() > 2;
            const auto plan = schedule.Add(clock, At(now));
            // The processor then the GPU.
            busy = std::max(now, busy) + screen.draw + std::abs(unit(random)) * screen.draw_waver +
                   (chance(random) < screen.draw_slow ? 3 + chance(random) * 6 : 0);
            schedule.Drew(std::chrono::duration_cast<Clock::duration>(Ms(busy - now)));
            waiting.Add(plan.number, plan.at, clock.Period(), {event.value, busy});
            look(now);
            break;
        }
        case Look:
        {
            if (const auto next = waiting.Next(); !next || Of(*next) > now + .05) break;
            if (const auto chosen = waiting.Take(At(now), ready))
            {
                const bool composed = screen.lead > 0 && now >= screen.from && now < screen.to;
                double at = now + std::max(.1, screen.flight + unit(random) * screen.flight_waver) + (chance(random) < .01 ? 1.5 : 0) -
                            (screen.tail > 0 ? std::log(1 - chance(random) * .999) * screen.tail : 0);
                if (composed)
                {
                    at = screen.Refresh(now + screen.lead);
                    // Two for the same refresh: the system shows the last one only.
                    if (!shown.empty() && std::abs(shown.back().at - at) < .1) shown.pop_back();
                }
                // The black bars above and below a 16:9 picture on a 16:10 screen,
                // and the time between two refreshes, on either side of it.
                const double apart = at - screen.Nearest(at);
                if (apart < -.85 || apart > .85) ++cuts;
                shown.push_back({chosen->number, chosen->picture.decoded, at});
                events.push({at + 3, Notice, chosen->number, screen.blind ? screen.Nearest(at) : at, now});
            }
            look(now);
            break;
        }
        case Notice:
            if (event.number == 0) clock.Confirm(At(event.value));
            else if (screen.mute || chance(random) < screen.forgets) schedule.Lost(clock, event.number);
            else if (std::ranges::any_of(shown.rbegin(), shown.rbegin() + std::min<std::ptrdiff_t>(shown.size(), 8),
                                         [&](const Shown& one) { return one.number == event.number; }))
                schedule.Showed(clock, event.number, At(event.handed), At(event.value));
            else
                schedule.Lost(clock, event.number);
            break;
        }
    }
    Result result;
    std::vector<double> delays;
    for (std::size_t i = 0; i < shown.size(); ++i)
    {
        delays.push_back(shown[i].at - shown[i].decoded);
        result.delay += delays.back() / shown.size();
        if (i) result.repeats += std::max(0., std::round((shown[i].at - shown[i - 1].at) / screen.period) - 1);
    }
    std::ranges::sort(delays);
    result.high = delays[delays.size() * 95 / 100];
    result.cut = 100. * cuts / shown.size();
    result.repeats *= 100. / arrivals.size();
    result.skipped = 100. - 100. * shown.size() / arrivals.size();
    result.fit = !schedule.Unfit();
    result.composed = schedule.Composed();
    result.mute = schedule.Blind();
    return result;
}

Result Mean(const Screen& model, double late_share, double jitter)
{
    Result mean;
    int runs = 0;
    for (const double phase : {1.0, 4.5, 8.0, 11.5, 15.0})
        for (unsigned seed = 1; seed <= 2; ++seed, ++runs)
        {
            auto screen = model;
            screen.phase = phase;
            const auto one = Play(screen, Network(seed, late_share, jitter), seed + 10);
            mean.delay += one.delay, mean.high += one.high, mean.cut += one.cut;
            mean.repeats += one.repeats, mean.skipped += one.skipped;
            mean.fit = mean.fit && one.fit;
            mean.composed = mean.composed || one.composed;
            mean.mute = mean.mute || one.mute;
        }
    mean.delay /= runs, mean.high /= runs, mean.cut /= runs, mean.repeats /= runs, mean.skipped /= runs;
    return mean;
}

void Print(const char* name, const Result& result)
{
    std::printf("%-36s %5.1f ms en moyenne, %5.1f au pire de 95 %% ; coupées %4.1f %% ; répétées %4.1f %% ; sautées %4.1f %%%s%s\n",
                name, result.delay, result.high, result.cut, result.repeats, result.skipped,
                result.composed ? " ; composé" : result.mute ? " ; muet" : "", result.fit ? "" : " ; ne convient pas");
    std::fflush(stdout);
}
} // namespace

int main()
{
    // The clock: a beat that wavers, at a rate that is not quite the nominal one,
    // gives the real refreshes to a tenth of a millisecond; to less than half of one
    // when the beat itself is half a millisecond wrong either way.
    for (const auto& [period, wrong] : {std::pair {1000.0 / 60, .05}, {16.69, .05}, {16.64, .05}, {16.69, .5}, {16.6, .3}})
    {
        ScreenClock clock(16'666'667ns);
        std::mt19937 random(5);
        std::normal_distribution<double> waver(0, wrong);
        double worst = 0;
        for (int i = 0; i < 3600; ++i)
        {
            const double refresh = 7 + i * period;
            // One tick in fifty goes missing.
            if (i % 50) clock.Tick(At(refresh + 6.3 + waver(random)));
            if (i > 30 && i < 150) clock.Confirm(At(refresh + std::clamp(waver(random), -.05, .05) / 3));
            if (i < 40) assert(!clock.Ready(At(refresh)));
            if (i > 300)
            {
                assert(clock.Ready(At(refresh + 7)));
                // Two refreshes ahead.
                worst = std::max(worst, std::abs(Of(clock.Next(At(refresh + period * 1.5))) - (refresh + 2 * period)));
                worst = std::max(worst, std::abs(Of(clock.Nearest(At(refresh + period * .6))) - (refresh + period)));
            }
        }
        std::printf("Horloge de l'écran, %.2f ms, battement à %.2f ms près : à %.3f ms près\n", period, wrong, worst);
        assert(worst < (wrong > .1 ? .5 : .1));
    }
    // Times that tell different stories: never ready. A long silence: to be learned again.
    {
        ScreenClock clock(16'666'667ns);
        std::mt19937 random(6);
        std::uniform_real_distribution<double> anywhere(0, 16);
        for (int i = 0; i < 600; ++i)
        {
            clock.Tick(At(i * 1000.0 / 60));
            clock.Confirm(At(i * 1000.0 / 60 + anywhere(random)));
            assert(!clock.Ready(At(i * 1000.0 / 60)));
        }
        clock.Reset(16'666'667ns);
        for (int i = 0; i < 100; ++i) { clock.Tick(At(i * 1000.0 / 60)); clock.Confirm(At(i * 1000.0 / 60 + 1)); }
        assert(clock.Ready(At(1660)));
        assert(!clock.Ready(At(2500)));
        clock.Tick(At(4000));
        assert(!clock.Ready(At(4001)));
    }

    // Full screen, an ordinary network.
    const Screen whole;
    const auto calm = Mean(whole, 0, 1.5);
    Print("Plein écran, réseau calme :", calm);
    assert(calm.delay < 15 && calm.cut < 2.5 && calm.repeats < 2 && calm.fit && !calm.composed);
    const auto usual = Mean(whole, .02, 2);
    Print("Plein écran, Wi-Fi ordinaire :", usual);
    assert(usual.delay < 17 && usual.cut < 2.5 && usual.repeats < 4 && usual.fit && !usual.composed);
    const auto rough = Mean(whole, .06, 3);
    Print("Plein écran, Wi-Fi agité :", rough);
    assert(rough.delay < 22 && rough.cut < 2.5 && rough.fit && !rough.composed);
    // A screen whose rate is not quite the game's, slower to show, less regular.
    auto other = whole;
    other.period = 16.69, other.flight = 4, other.flight_waver = .3;
    const auto slower = Mean(other, .02, 2);
    Print("Un écran plus lent à montrer :", slower);
    assert(slower.delay < 20 && slower.cut < 4 && slower.fit && !slower.composed);
    auto quick = whole;
    quick.flight = .2, quick.flight_waver = .05;
    const auto quicker = Mean(quick, .02, 2);
    Print("Un écran plus rapide :", quicker);
    assert(quicker.delay < 16 && quicker.cut < 2.5 && quicker.fit && !quicker.composed);
    // A Mac busy with something else.
    auto laden = whole;
    laden.draw = 5, laden.draw_waver = 1.5, laden.draw_slow = .05;
    const auto busy = Mean(laden, .02, 2);
    Print("Un Mac très occupé :", busy);
    assert(busy.delay < 23 && busy.cut < 4 && busy.repeats < 6 && busy.fit && !busy.composed);
    // In a window, where the system keeps its hand, for less or more than a refresh.
    for (const double lead : {4.0, 7.0, 12.0, 18.0})
    {
        auto window = whole;
        window.lead = lead;
        const auto composed = Mean(window, .02, 2);
        Print(("En fenêtre, " + std::to_string(static_cast<int>(lead)) + " ms avant :").c_str(), composed);
        assert(composed.delay < usual.delay + lead + 1 && composed.cut < .1 && composed.repeats < 6 && composed.composed && composed.fit);
    }
    // The keyboard shown over the game for twenty seconds: one way, then the other.
    auto both = whole;
    both.lead = 7, both.from = 40'000, both.to = 60'000;
    const auto changed = Mean(both, .02, 2);
    Print("Clavier affiché un moment :", changed);
    assert(changed.delay < usual.delay + 2 && changed.cut < 3 && changed.repeats < 5 && !changed.composed && changed.fit);
    // A system that only says refreshes, though pictures show at once.
    auto blind = whole;
    blind.blind = true;
    const auto guessed = Mean(blind, .02, 2);
    Print("Un système qui arrondit :", guessed);
    assert(guessed.delay < 18 && guessed.cut < 3 && guessed.fit);
    // One that says nothing any more: the pictures go on all the same.
    for (const double flight : {1.2, 1.8, 2.4})
    {
        auto mute = whole;
        mute.mute = true, mute.flight = flight;
        const auto silent = Mean(mute, .02, 2);
        Print(("Un système muet, " + std::to_string(flight).substr(0, 3) + " ms :").c_str(), silent);
        assert(silent.delay < 18 && silent.cut < 12 && silent.fit && silent.mute);
    }
    // One that forgets to say one time in ten, straight to the screen and in a window.
    auto forgetful = whole;
    forgetful.forgets = .1;
    const auto half = Mean(forgetful, .02, 2);
    Print("Un système distrait :", half);
    assert(half.delay < 17 && half.cut < 2.5 && half.fit && !half.composed && !half.mute);
    forgetful.lead = 7;
    const auto windowed = Mean(forgetful, .02, 2);
    Print("Le même, en fenêtre :", windowed);
    assert(windowed.delay < 26 && windowed.repeats < 8 && windowed.fit && windowed.composed);
    // A screen that takes more or less time: a few pictures are cut near an edge,
    // and the game stays as quick.
    auto loose = whole;
    loose.flight = 2, loose.flight_waver = 1;
    const auto wavering = Mean(loose, .02, 2);
    Print("Un écran peu régulier :", wavering);
    assert(wavering.delay < 18 && wavering.cut > 10 && wavering.fit && !wavering.composed);
    // A MacBook Neo's own, as its journal tells: 2.3 ms for half of the pictures, and
    // one in four away from the refresh. The game goes on, the cuts close to an edge.
    auto neo = whole;
    neo.period = 16.6712, neo.flight = 1.75, neo.tail = .9, neo.draw = 3.8, neo.draw_waver = .5;
    const auto real = Mean(neo, .04, 3);
    Print("L'écran d'un MacBook Neo :", real);
    assert(real.delay < 23 && real.cut > 15 && real.cut < 30 && real.fit && !real.composed && !real.mute);
    // One that shows pictures at any moment: it is given up.
    auto wild = whole;
    wild.flight = 8, wild.flight_waver = 8;
    const auto lost = Mean(wild, 0, 1.5);
    Print("Un écran sans règle :", lost);
    assert(!lost.fit);
    std::printf("Trois images en attente : %d fois\n", g_crowded);
    assert(g_crowded < 20);

    // The waiting pictures: the newest one ready goes, one that is late waits.
    {
        struct Drawn { int ready; };
        lunanx::HandOverQueue<Drawn> waiting;
        const auto ready = [](const Drawn& drawn) { return drawn.ready != 0; };
        assert(!waiting.Next() && !waiting.Take(At(0), ready));
        waiting.Add(1, At(10), 16ms, {1});
        waiting.Add(2, At(10), 16ms, {0});
        assert(waiting.Size() == 2 && *waiting.Next() == At(10));
        // The second replaces the first once it is ready only.
        waiting.Prune(ready);
        assert(waiting.Size() == 2);
        auto chosen = waiting.Take(At(10), ready);
        assert(chosen && chosen->number == 1 && waiting.Size() == 1 && *waiting.Next() == At(26));
        // The third, for the same refresh as the second one is now.
        waiting.Add(3, At(26), 16ms, {1});
        waiting.Prune(ready);
        assert(waiting.Size() == 1);
        chosen = waiting.Take(At(26), ready);
        assert(chosen && chosen->number == 3 && waiting.Size() == 0);
        // Not ready at its moment: a little more time, then the next refresh.
        waiting.Add(4, At(42), 16ms, {0});
        assert(!waiting.Take(At(42), ready) && *waiting.Next() == At(42.1));
        assert(!waiting.Take(At(42.5), ready) && *waiting.Next() == At(42.6));
        assert(!waiting.Take(At(42.7), ready) && *waiting.Next() == At(58));
        waiting.Clear();
        assert(!waiting.Next());
    }
}
