// SPDX-License-Identifier: GPL-3.0-only
// Manette Directe, 2027-01-01.

#include "controller_rumble.hpp"
#include "core/runtime_journal.hpp"

#import <CoreHaptics/CoreHaptics.h>

#include <algorithm>
#include <string>

// One motor: a vibration without end whose strength follows the game.
@interface MotorVibration : NSObject
- (instancetype)initWithController:(GCController*)controller locality:(GCHapticsLocality)locality;
- (void)play:(float)strength;
@end

@implementation MotorVibration
{
    CHHapticEngine* _engine;
    id<CHHapticPatternPlayer> _player;
    BOOL _running, _vibrating;
}

- (instancetype)initWithController:(GCController*)controller locality:(GCHapticsLocality)locality
{
    if (!(self = [super init])) return nil;
    _engine = [controller.haptics createEngineWithLocality:locality];
    if (!_engine) return nil;
    _engine.playsHapticsOnly = YES;
    __weak MotorVibration* weakSelf = self;
    // The system stops the engine when it likes (the app hidden, the controller
    // asleep): the next vibration starts it again.
    _engine.stoppedHandler = ^(CHHapticEngineStoppedReason) { [weakSelf forget]; };
    _engine.resetHandler = ^{ [weakSelf forget]; };
    return self;
}

- (void)dealloc
{
    [_engine stopWithCompletionHandler:nil];
}

- (void)forget
{
    @synchronized(self)
    {
        _player = nil;
        _running = _vibrating = NO;
    }
}

- (void)play:(float)strength
{
    @synchronized(self)
    {
        NSError* error = nil;
        if (strength <= 0)
        {
            if (_vibrating) [_player stopAtTime:0 error:&error];
            _vibrating = NO;
            return;
        }
        if (!_running && !(_running = [_engine startAndReturnError:&error])) return;
        if (!_player)
        {
            auto full = [[CHHapticEventParameter alloc] initWithParameterID:CHHapticEventParameterIDHapticIntensity value:1];
            auto event = [[CHHapticEvent alloc] initWithEventType:CHHapticEventTypeHapticContinuous parameters:@[full]
                                                     relativeTime:0 duration:GCHapticDurationInfinite];
            auto pattern = [[CHHapticPattern alloc] initWithEvents:@[event] parameters:@[] error:&error];
            _player = pattern ? [_engine createPlayerWithPattern:pattern error:&error] : nil;
            if (!_player) return;
        }
        auto level = [[CHHapticDynamicParameter alloc]
            initWithParameterID:CHHapticDynamicParameterIDHapticIntensityControl value:strength relativeTime:0];
        [_player sendParameters:@[level] atTime:0 error:&error];
        if (!_vibrating) _vibrating = [_player startAtTime:0 error:&error];
    }
}
@end

namespace lunaone::apple
{
struct ControllerRumble::State
{
    // All on the queue.
    bool followed = false;
    __weak GCController* controller = nil;
    MotorVibration* heavy = nil;
    MotorVibration* light = nil;
    // Each command gets a number: a stop that got lost on the way is made up
    // for two seconds after the last one.
    std::uint64_t command = 0;

    void Play(std::uint8_t heavy_level, std::uint8_t light_level)
    {
        if (!light)
        {
            // A single motor, or a controller that only takes a whole: the stronger.
            [heavy play:std::max(heavy_level, light_level) / 255.0f];
            return;
        }
        [heavy play:heavy_level / 255.0f];
        [light play:light_level / 255.0f];
    }
};

ControllerRumble::ControllerRumble() : state_(std::make_shared<State>())
{
    queue_ = dispatch_queue_create("app.manettedirecte.vibrations",
                                   dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0));
}

ControllerRumble::~ControllerRumble()
{
    const auto state = state_;
    dispatch_sync(queue_, ^{
        ++state->command;
        state->Play(0, 0);
        state->heavy = state->light = nil;
    });
}

void ControllerRumble::Follow(GCController* controller)
{
    const auto state = state_;
    dispatch_async(queue_, ^{
        if (state->followed && controller == state->controller) return;
        state->followed = true;
        state->Play(0, 0);
        state->controller = controller;
        state->heavy = state->light = nil;
        GCDeviceHaptics* haptics = controller.haptics;
        if (!haptics) return;
        NSSet<GCHapticsLocality>* places = haptics.supportedLocalities;
        if ([places containsObject:GCHapticsLocalityLeftHandle] && [places containsObject:GCHapticsLocalityRightHandle])
        {
            state->heavy = [[MotorVibration alloc] initWithController:controller locality:GCHapticsLocalityLeftHandle];
            state->light = [[MotorVibration alloc] initWithController:controller locality:GCHapticsLocalityRightHandle];
        }
        if (!state->heavy || !state->light)
        {
            state->light = nil;
            state->heavy = [[MotorVibration alloc] initWithController:controller locality:GCHapticsLocalityDefault];
        }
        lunanx::LogRuntimeEvent("apple", "controller_haptics",
            std::string("motors=") + (state->light ? "2" : state->heavy ? "1" : "0"));
    });
}

void ControllerRumble::Set(std::uint8_t heavy, std::uint8_t light)
{
    const auto state = state_;
    const auto queue = queue_;
    dispatch_async(queue, ^{
        const auto command = ++state->command;
        state->Play(heavy, light);
        if (!heavy && !light) return;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC), queue, ^{
            if (state->command == command) state->Play(0, 0);
        });
    });
}
} // namespace lunaone::apple
