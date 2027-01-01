// SPDX-License-Identifier: GPL-3.0-only
// Manette Directe, 2027-01-01.

#include "picture_presenter.hpp"
#include "stream/presentation_pacer.hpp"

#import <Foundation/Foundation.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <utility>

namespace lunaone::apple
{
using lunanx::PresentationPacer;

// Everything but the figures belongs to the queue.
struct PicturePresenter::State : std::enable_shared_from_this<PicturePresenter::State>
{
    dispatch_queue_t queue;
    dispatch_source_t timer;
    std::unique_ptr<MetalVideoRenderer> renderer;
    VideoDecoder* decoder = nullptr;
    PresentationPacer pacer;
    std::function<void()> first;
    std::uint64_t taken = 0;
    Clock::time_point last_drawn {};

    mutable std::mutex mutex;
    Stats stats;
    double delay_ms = -1;

    void Obey(PresentationPacer::Step step)
    {
        if (step.draw) Draw();
        else if (step.wake)
        {
            const auto wait = std::max(*step.wake - Clock::now(), Clock::duration::zero());
            dispatch_source_set_timer(timer,
                dispatch_time(DISPATCH_TIME_NOW, std::chrono::duration_cast<std::chrono::nanoseconds>(wait).count()),
                DISPATCH_TIME_FOREVER, 0);
        }
    }

    void Draw()
    {
        if (!decoder) return;
        const std::weak_ptr<State> weak = weak_from_this();
        // The picture's own date: the handler runs once it is on the screen.
        const auto received = std::make_shared<Clock::time_point>();
        const auto shown = [weak, received](CFTimeInterval at) {
            const auto now = Clock::now();
            // The screen's clock stops when the Mac sleeps: only the distance counts.
            const auto ago = std::chrono::duration_cast<Clock::duration>(
                std::chrono::duration<double>(std::max(0.0, CACurrentMediaTime() - at)));
            const auto state = weak.lock();
            if (!state) return;
            const auto date = *received;
            dispatch_async(state->queue, ^{ state->Shown(at > 0 ? now - ago : now, at > 0, date); });
        };
        // Read while the picture is surely still there.
        int width = 0, height = 0;
        const auto take = [&] {
            const auto picture = decoder->TakeFrame();
            *received = picture.received;
            if (picture.image)
            {
                width = static_cast<int>(CVPixelBufferGetWidth(picture.image));
                height = static_cast<int>(CVPixelBufferGetHeight(picture.image));
            }
            return picture.image;
        };
        if (!renderer->Render(take, shown)) return;
        const auto now = Clock::now();
        pacer.Drawn(now);
        ++taken;
        {
            std::lock_guard lock(mutex);
            ++stats.shown;
            stats.width = width;
            stats.height = height;
            stats.skipped = decoder->DecodedFrames() - taken;
            if (last_drawn != Clock::time_point {})
                stats.longest_gap = std::max(stats.longest_gap,
                                             std::chrono::duration_cast<std::chrono::milliseconds>(now - last_drawn));
        }
        last_drawn = now;
        if (first) std::exchange(first, {})();
    }

    void Shown(Clock::time_point at, bool seen, Clock::time_point received)
    {
        if (seen)
        {
            const double delay = std::chrono::duration<double, std::milli>(at - received).count();
            std::lock_guard lock(mutex);
            delay_ms = delay_ms < 0 ? delay : delay_ms + (delay - delay_ms) / 30;
            stats.delay_us = static_cast<int>(delay_ms * 1000);
        }
        Obey(pacer.Shown(at, Clock::now()));
    }
};

PicturePresenter::PicturePresenter(std::unique_ptr<MetalVideoRenderer> renderer, bool immediate, std::function<void()> first)
    : state_(std::make_shared<State>())
{
    auto& state = *state_;
    state.queue = dispatch_queue_create("app.manettedirecte.image",
        dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0));
    state.renderer = std::move(renderer);
    state.pacer.SetImmediate(immediate);
    state.first = std::move(first);
    // Strict: the system must not group its wake-ups with others.
    state.timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, DISPATCH_TIMER_STRICT, state.queue);
    const std::weak_ptr<State> weak = state_;
    dispatch_source_set_event_handler(state.timer, ^{
        if (const auto living = weak.lock()) living->Obey(living->pacer.Timer(Clock::now()));
    });
    dispatch_source_set_timer(state.timer, DISPATCH_TIME_FOREVER, DISPATCH_TIME_FOREVER, 0);
    dispatch_activate(state.timer);
}

PicturePresenter::~PicturePresenter()
{
    Stop();
    dispatch_source_cancel(state_->timer);
    const auto state = state_;
    dispatch_sync(state->queue, ^{ state->renderer.reset(); });
}

CALayer* PicturePresenter::Layer() const { return state_->renderer->Layer(); }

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
    });
}

void PicturePresenter::PictureReady()
{
    const auto state = state_;
    dispatch_async(state->queue, ^{
        if (state->decoder) state->Obey(state->pacer.PictureReady(Clock::now()));
    });
}

void PicturePresenter::SetSize(CGSize pixels)
{
    const auto state = state_;
    dispatch_async(state->queue, ^{
        if (state->renderer) state->renderer->SetSize(pixels);
    });
}

void PicturePresenter::SetRefreshRate(double hertz)
{
    if (hertz <= 0) return;
    const auto period = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / hertz));
    const auto state = state_;
    dispatch_async(state->queue, ^{ state->pacer.SetRefresh(period); });
}

PicturePresenter::Stats PicturePresenter::GetStats() const
{
    std::lock_guard lock(state_->mutex);
    return state_->stats;
}
} // namespace lunaone::apple
