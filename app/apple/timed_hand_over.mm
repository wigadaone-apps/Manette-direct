// SPDX-License-Identifier: GPL-3.0-only
// Manette Directe, 2027-01-01.

#include "timed_hand_over.hpp"

#import <Foundation/Foundation.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <pthread.h>

#include <utility>

namespace lunaone::apple
{
namespace
{
using namespace std::chrono_literals;

const mach_timebase_info_data_t& Timebase()
{
    static const mach_timebase_info_data_t base = [] {
        mach_timebase_info_data_t value {};
        mach_timebase_info(&value);
        return value;
    }();
    return base;
}

std::uint64_t Ticks(std::chrono::nanoseconds time)
{
    return static_cast<std::uint64_t>(time.count()) * Timebase().denom / Timebase().numer;
}

// A little work, due at once: what macOS asks of audio threads.
void WorkInRealTime()
{
    thread_time_constraint_policy_data_t policy {};
    policy.period = static_cast<std::uint32_t>(Ticks(16'666'667ns));
    policy.computation = static_cast<std::uint32_t>(Ticks(500us));
    policy.constraint = static_cast<std::uint32_t>(Ticks(1ms));
    policy.preemptible = true;
    thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
                      reinterpret_cast<thread_policy_t>(&policy), THREAD_TIME_CONSTRAINT_POLICY_COUNT);
}

bool Ready(const TimedHandOver::Picture& picture) { return picture.drawn.Ready(); }
} // namespace

TimedHandOver::TimedHandOver(std::function<void(const PictureJourney&)> handed)
    : handed_(std::move(handed)), thread_([this] { Run(); })
{
}

TimedHandOver::~TimedHandOver()
{
    {
        std::lock_guard lock(mutex_);
        over_ = true;
    }
    changed_.notify_all();
    thread_.join();
}

void TimedHandOver::Add(Picture picture, Clock::time_point at, Clock::duration period)
{
    {
        std::lock_guard lock(mutex_);
        const auto number = picture.journey->number;
        waiting_.Add(number, at, period, std::move(picture));
    }
    changed_.notify_all();
}

void TimedHandOver::Prune()
{
    std::lock_guard lock(mutex_);
    waiting_.Prune(Ready);
}

void TimedHandOver::Clear()
{
    std::lock_guard lock(mutex_);
    waiting_.Clear();
}

void TimedHandOver::Run()
{
    pthread_setname_np("app.manettedirecte.remise");
    WorkInRealTime();
    std::unique_lock lock(mutex_);
    while (!over_)
        @autoreleasepool
        {
            const auto next = waiting_.Next();
            if (!next)
            {
                changed_.wait(lock);
                continue;
            }
            const auto now = Clock::now();
            const std::chrono::nanoseconds left = *next - now;
            // An ordinary wait, which a newer picture can change, then the exact one.
            if (left > 800us)
            {
                changed_.wait_for(lock, left - 500us);
                continue;
            }
            if (left > 0ns)
            {
                lock.unlock();
                mach_wait_until(mach_absolute_time() + Ticks(left));
                lock.lock();
                continue;
            }
            auto chosen = waiting_.Take(now, Ready);
            if (!chosen) continue;
            lock.unlock();
            auto& journey = *chosen->picture.journey;
            journey.handed = Clock::now();
            [chosen->picture.drawn.drawable present];
            handed_(journey);
            chosen.reset();
            lock.lock();
        }
}
} // namespace lunaone::apple
