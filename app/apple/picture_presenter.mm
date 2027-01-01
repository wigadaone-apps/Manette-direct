// SPDX-License-Identifier: GPL-3.0-only
// Manette Directe, 2027-01-01.

#include "picture_presenter.hpp"
#include "timed_hand_over.hpp"
#include "core/runtime_journal.hpp"
#include "stream/picture_schedule.hpp"
#include "stream/presentation_pacer.hpp"
#include "stream/screen_clock.hpp"

#import <Foundation/Foundation.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

namespace lunaone::apple
{
namespace
{
using namespace std::chrono_literals;
using lunanx::PictureDisplay;
using lunanx::PresentationPacer;
using Clock = PicturePresenter::Clock;

// The screen's clock stops when the Mac sleeps, this one does not: only the
// distance between now and then counts.
Clock::time_point SteadyTime(CFTimeInterval at)
{
    const auto now = Clock::now();
    return now - std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(CACurrentMediaTime() - at));
}

double Milliseconds(Clock::duration time) { return std::chrono::duration<double, std::milli>(time).count(); }

// How long macOS keeps its own timing at the start: it takes a picture straight
// to the screen about a second after the game fills it. And how long the screen
// has to agree with its own beat.
constexpr auto kLearning = 2s, kSettling = 4s;

// For the tests, on a Mac without a real screen, where macOS never says when a
// picture showed: what a screen would have answered. « muet »: one that says
// nothing any more of the pictures handed over at their own time.
struct StandInScreen
{
    const char* const kind = std::getenv("MANETTE_ESSAI_ECRAN");
    const bool used = kind != nullptr, mute = used && std::string_view(kind) == "muet";
    Clock::time_point tick {};

    std::optional<Clock::time_point> Answer(const PictureJourney& journey, bool presented, Clock::duration period) const
    {
        if (!used || tick == Clock::time_point {}) return {};
        if (!presented) return mute ? std::nullopt : std::optional(journey.handed + 1500us);
        // A refresh 3 ms after the beat, and one more to wait, as on a real one.
        const auto first = tick + 3ms;
        const auto since = Clock::now() - first;
        return first + period * (since / period + 2);
    }
};
} // namespace

// Everything but the figures belongs to the queue.
struct PicturePresenter::State : std::enable_shared_from_this<PicturePresenter::State>
{
    dispatch_queue_t queue;
    dispatch_source_t timer;
    std::unique_ptr<MetalVideoRenderer> renderer;
    VideoDecoder* decoder = nullptr;
    PictureDisplay display = PictureDisplay::Timed;
    std::function<void()> first;

    // macOS's own timing.
    PresentationPacer pacer;
    // The screen said when it showed a picture.
    bool told = false;

    // Ours.
    lunanx::ScreenClock clock;
    lunanx::PictureSchedule schedule;
    std::unique_ptr<TimedHandOver> hand;
    bool timed = false, unfit = false;
    Stats::Hindrance hindrance = Stats::Hindrance::None;
    // Since when the screen, and the picture's size on it, are the same.
    Clock::time_point same_since {};
    CGSize size {};
    bool steady = true;
    StandInScreen stand_in;

    mutable std::mutex mutex;
    Stats stats;
    Clock::time_point last_shown {};
    double delay_ms = -1, decode_ms = -1, draw_ms = -1, late_ms = -1;
    double prepare_ms = -1, wait_ms = -1, gpu_ms = -1;

    void Obey(PresentationPacer::Step step)
    {
        if (step.draw) Draw(true);
        else if (step.wake)
        {
            const auto wait = std::max(*step.wake - Clock::now(), Clock::duration::zero());
            dispatch_source_set_timer(timer,
                dispatch_time(DISPATCH_TIME_NOW, std::chrono::duration_cast<std::chrono::nanoseconds>(wait).count()),
                DISPATCH_TIME_FOREVER, 0);
        }
    }

    void Arrive()
    {
        if (!decoder) return;
        {
            std::lock_guard lock(mutex);
            ++stats.decoded;
        }
        if (display == PictureDisplay::Immediate)
        {
            Draw(true);
            return;
        }
        const auto now = Clock::now();
        if (display == PictureDisplay::Timed) ChooseTiming(now);
        if (timed) Draw(false);
        else Obey(pacer.PictureReady(now));
    }

    void ChooseTiming(Clock::time_point now)
    {
        if (same_since == Clock::time_point {}) same_since = now;
        if (now - same_since > kSettling) clock.Settle();
        const bool wanted = !unfit && clock.Ready(now) && now - same_since > kLearning;
        using enum Stats::Hindrance;
        if (const auto why = wanted ? None : unfit ? Scattered : now - same_since <= kLearning ? Learning :
                             clock.Beating(now) ? NotReady : NoBeat; why != hindrance)
        {
            hindrance = why;
            std::lock_guard lock(mutex);
            stats.hindrance = why;
            if (!wanted) stats.timed = stats.composed = stats.blind = false;
        }
        if (wanted == timed) return;
        timed = wanted;
        if (timed)
        {
            schedule.Reset();
            if (!hand)
            {
                const std::weak_ptr<State> weak = weak_from_this();
                hand = std::make_unique<TimedHandOver>([weak](const PictureJourney& journey) {
                    const auto state = weak.lock();
                    if (!state) return;
                    state->Count(journey, journey.handed);
                    state->CountLate(journey.handed - journey.planned);
                });
            }
            renderer->SetSurfaces(3);
        }
        else
        {
            hand->Clear();
            pacer.Reset();
        }
        renderer->SetDisplaySync(!timed);
        char text[200];
        std::snprintf(text, sizeof text,
                      "timed=%d why=%d refresh_ms=%.4f spread_ms=%.3f flight_ms=%.2f stray=%.2f composed=%d blind=%d", timed,
                      static_cast<int>(hindrance), Milliseconds(clock.Period()), clock.Spread(),
                      Milliseconds(schedule.Flight()), schedule.Stray(), schedule.Composed(), schedule.Blind());
        lunanx::LogRuntimeEvent("apple", "picture_timing", text);
    }

    // The screen or the picture's place on it changed: macOS's own timing for a
    // while, and another chance.
    void StartOver()
    {
        same_since = Clock::now();
        unfit = !steady;
        if (timed) ChooseTiming(same_since);
    }

    // `present`: to the screen as soon as it is drawn; otherwise at its own time.
    void Draw(bool present)
    {
        if (!decoder) return;
        if (!present) hand->Prune();
        const std::weak_ptr<State> weak = weak_from_this();
        // Its dates, set here before the picture leaves; the handlers run later,
        // and wait for their turn on the queue.
        const auto journey = std::make_shared<PictureJourney>();
        const auto take = [&] {
            const auto picture = decoder->TakeFrame();
            journey->received = picture.received;
            journey->decoded = picture.decoded;
            journey->began = Clock::now();
            if (picture.image)
            {
                journey->width = static_cast<int>(CVPixelBufferGetWidth(picture.image));
                journey->height = static_cast<int>(CVPixelBufferGetHeight(picture.image));
            }
            return picture.image;
        };
        MetalVideoRenderer::Told told;
        told.drawn = [weak, journey](const MetalVideoRenderer::Work& work) {
            const auto state = weak.lock();
            if (!state || work.ended <= 0) return;
            const auto time = SteadyTime(work.ended) - journey->began;
            const double wait = (work.began - work.given) * 1000, gpu = (work.ended - work.began) * 1000;
            dispatch_async(state->queue, ^{ state->Drew(time, wait, gpu); });
        };
        told.shown = [weak, journey, present](CFTimeInterval at) {
            const auto state = weak.lock();
            if (!state) return;
            const auto shown = at > 0 ? std::optional(SteadyTime(at)) : std::nullopt;
            dispatch_async(state->queue, ^{
                state->Shown(*journey, present, shown ? shown : state->stand_in.Answer(*journey, present, state->clock.Period()));
            });
        };
        const auto drawn = renderer->Render(take, present, std::move(told));
        if (!drawn) return;
        if (present)
        {
            const auto now = Clock::now();
            journey->number = pacer.Drawn(now);
            Count(*journey, now);
        }
        else
        {
            const auto plan = schedule.Add(clock, journey->began);
            journey->number = plan.number;
            journey->planned = plan.at;
            hand->Add({*drawn, journey}, plan.at, clock.Period());
        }
        if (first) std::exchange(first, {})();
    }

    static void Follow(double& mean, double value) { mean = mean < 0 ? value : mean + (value - mean) / 30; }

    void Drew(Clock::duration time, double wait, double gpu)
    {
        schedule.Drew(time);
        std::lock_guard lock(mutex);
        Follow(draw_ms, Milliseconds(time));
        Follow(wait_ms, std::max(0., wait));
        Follow(gpu_ms, std::max(0., gpu));
        Follow(prepare_ms, std::max(0., Milliseconds(time) - wait - gpu));
        stats.draw_us = static_cast<int>(draw_ms * 1000);
        stats.prepare_us = static_cast<int>(prepare_ms * 1000);
        stats.wait_us = static_cast<int>(wait_ms * 1000);
        stats.gpu_us = static_cast<int>(gpu_ms * 1000);
    }

    // One more on its way to the screen. Any thread.
    void Count(const PictureJourney& journey, Clock::time_point now)
    {
        std::lock_guard lock(mutex);
        ++stats.shown;
        stats.width = journey.width;
        stats.height = journey.height;
        if (last_shown != Clock::time_point {})
            stats.longest_gap = std::max(stats.longest_gap, std::chrono::duration_cast<std::chrono::milliseconds>(now - last_shown));
        last_shown = now;
    }

    void CountLate(Clock::duration late)
    {
        std::lock_guard lock(mutex);
        if (late > 5ms)
        {
            ++stats.kept;
            return;
        }
        late_ms = late_ms < 0 ? Milliseconds(late) : late_ms + (Milliseconds(late) - late_ms) / 100;
        stats.late_us = static_cast<int>(late_ms * 1000);
        stats.latest_us = std::max(stats.latest_us, static_cast<int>(Milliseconds(late) * 1000));
    }

    void Shown(const PictureJourney& journey, bool presented, std::optional<Clock::time_point> at)
    {
        if (!decoder) return;
        if (at) Measure(journey, *at);
        if (!presented)
        {
            // Another one went in its place: it never left.
            if (!timed || journey.handed == Clock::time_point {}) return;
            if (at) schedule.Showed(clock, journey.number, journey.handed, *at);
            else
            {
                schedule.Lost(clock, journey.number);
                if (schedule.Blind()) Measure(journey, journey.handed + schedule.Flight());
            }
            if (schedule.Unfit())
            {
                unfit = true;
                ChooseTiming(Clock::now());
            }
            return;
        }
        // A picture that never showed, or a screen that does not say.
        if (!at || display == PictureDisplay::Immediate) return;
        // The pacer keeps the pictures from queuing from now on: a third surface
        // spares the wait for a free one.
        if (!told) renderer->SetSurfaces(3);
        told = true;
        if (timed) return;
        clock.Confirm(*at);
        Obey(pacer.Shown(journey.number, *at, Clock::now()));
    }

    void Measure(const PictureJourney& journey, Clock::time_point at)
    {
        // Now and then only: the whole game is counted.
        if (timed && journey.number % 30 == 0)
        {
            std::array<int, 3> flights {};
            for (std::size_t i = 0; i < flights.size(); ++i)
                flights[i] = static_cast<int>(Milliseconds(schedule.Took(std::array {.1, .5, .9}[i])) * 1000);
            std::lock_guard lock(mutex);
            stats.flights_us = flights;
            stats.lands = schedule.Lands();
        }
        std::lock_guard lock(mutex);
        Follow(delay_ms, Milliseconds(at - journey.received));
        Follow(decode_ms, Milliseconds(journey.decoded - journey.received));
        stats.delay_us = static_cast<int>(delay_ms * 1000);
        stats.decode_us = static_cast<int>(decode_ms * 1000);
        stats.timed = timed;
        stats.composed = timed && schedule.Composed();
        stats.blind = timed && schedule.Blind();
        stats.flight_us = timed ? static_cast<int>(Milliseconds(schedule.Flight()) * 1000) : -1;
        stats.stray = timed ? schedule.Stray() : 0;
    }
};

PicturePresenter::PicturePresenter(std::unique_ptr<MetalVideoRenderer> renderer, PictureDisplay display, std::function<void()> first)
    : state_(std::make_shared<State>())
{
    auto& state = *state_;
    state.queue = dispatch_queue_create("app.manettedirecte.image",
        dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0));
    state.renderer = std::move(renderer);
    state.display = display;
    if (display == PictureDisplay::Immediate)
    {
        state.renderer->SetDisplaySync(false);
        state.renderer->SetSurfaces(3);
    }
    state.first = std::move(first);
    // Strict: the system must not group its wake-ups with others.
    state.timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, DISPATCH_TIMER_STRICT, state.queue);
    const std::weak_ptr<State> weak = state_;
    dispatch_source_set_event_handler(state.timer, ^{
        const auto living = weak.lock();
        if (living && !living->timed) living->Obey(living->pacer.Timer(Clock::now()));
    });
    dispatch_source_set_timer(state.timer, DISPATCH_TIME_FOREVER, DISPATCH_TIME_FOREVER, 0);
    dispatch_activate(state.timer);
}

PicturePresenter::~PicturePresenter()
{
    Stop();
    dispatch_source_cancel(state_->timer);
    const auto state = state_;
    dispatch_sync(state->queue, ^{
        state->hand.reset();
        state->renderer.reset();
    });
}

CALayer* PicturePresenter::Layer() const { return state_->renderer->Layer(); }
std::optional<int> PicturePresenter::Composition() const { return state_->renderer->Composition(); }

void PicturePresenter::Follow(VideoDecoder& decoder)
{
    const auto state = state_;
    auto* const source = &decoder;
    dispatch_sync(state->queue, ^{ state->decoder = source; });
}

void PicturePresenter::Stop()
{
    const auto state = state_;
    dispatch_sync(state->queue, ^{
        state->decoder = nullptr;
        state->first = {};
        if (state->hand) state->hand->Clear();
    });
}

void PicturePresenter::PictureReady()
{
    const auto state = state_;
    dispatch_async(state->queue, ^{ state->Arrive(); });
}

void PicturePresenter::SetSize(CGSize pixels)
{
    const auto state = state_;
    dispatch_async(state->queue, ^{
        if (!state->renderer || CGSizeEqualToSize(state->size, pixels)) return;
        state->size = pixels;
        state->renderer->SetSize(pixels);
        state->StartOver();
    });
}

void PicturePresenter::SetRefreshRate(double hertz, bool steady)
{
    if (hertz <= 0) return;
    const auto period = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / hertz));
    const auto state = state_;
    dispatch_async(state->queue, ^{
        state->pacer.SetRefresh(period);
        state->clock.Reset(period);
        state->steady = steady;
        state->StartOver();
    });
}

void PicturePresenter::Refreshed(CFTimeInterval at)
{
    const auto state = state_;
    const auto time = SteadyTime(at);
    dispatch_async(state->queue, ^{
        state->clock.Tick(time);
        state->stand_in.tick = time;
    });
}

void PicturePresenter::SetNotes(std::vector<MetalVideoRenderer::Note> notes)
{
    const auto state = state_;
    const auto shared = std::make_shared<const std::vector<MetalVideoRenderer::Note>>(std::move(notes));
    dispatch_async(state->queue, ^{
        if (state->renderer) state->renderer->SetNotes(*shared);
    });
}

PicturePresenter::Stats PicturePresenter::GetStats() const
{
    std::lock_guard lock(state_->mutex);
    return state_->stats;
}
} // namespace lunaone::apple
