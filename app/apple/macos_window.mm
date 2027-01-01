// SPDX-License-Identifier: GPL-3.0-only

#include "macos_window.hpp"
#include "core/playback_preferences.hpp"

#include <cmath>

@implementation LunaWindow
{
    BOOL _wanted, _moving;
}

- (instancetype)initWithContentRect:(NSRect)rect styleMask:(NSWindowStyleMask)style backing:(NSBackingStoreType)backing
                              defer:(BOOL)defer
{
    if (!(self = [super initWithContentRect:rect styleMask:style backing:backing defer:defer])) return nil;
    self.collectionBehavior = NSWindowCollectionBehaviorFullScreenPrimary;
    NSNotificationCenter* center = NSNotificationCenter.defaultCenter;
    [center addObserver:self selector:@selector(fullscreenMoves:) name:NSWindowWillEnterFullScreenNotification object:self];
    [center addObserver:self selector:@selector(fullscreenMoves:) name:NSWindowWillExitFullScreenNotification object:self];
    [center addObserver:self selector:@selector(fullscreenSettled) name:NSWindowDidEnterFullScreenNotification object:self];
    [center addObserver:self selector:@selector(fullscreenSettled) name:NSWindowDidExitFullScreenNotification object:self];
    return self;
}

- (void)dealloc
{
    [NSNotificationCenter.defaultCenter removeObserver:self];
}

- (BOOL)canBecomeKeyWindow { return YES; }
- (BOOL)canBecomeMainWindow { return YES; }

- (BOOL)fullscreen { return _wanted; }

- (void)setFullscreen:(BOOL)fullscreen
{
    _wanted = fullscreen;
    [self settle];
}

- (void)toggleFullScreen:(id)sender { self.fullscreen = !_wanted; }

- (void)makeKeyAndOrderFront:(id)sender
{
    [super makeKeyAndOrderFront:sender];
    // Full screen asked for before the window showed.
    [self settle];
}

- (void)settle
{
    const BOOL now = (self.styleMask & NSWindowStyleMaskFullScreen) != 0;
    if (_moving || now == _wanted || !self.visible) return;
    [super toggleFullScreen:nil];
}

- (void)fullscreenMoves:(NSNotification*)notification
{
    _moving = YES;
    _wanted = [notification.name isEqualToString:NSWindowWillEnterFullScreenNotification];
    // macOS says nothing here when it gives a move up: the window is free again
    // after a moment all the same.
    [NSObject cancelPreviousPerformRequestsWithTarget:self selector:@selector(fullscreenSettled) object:nil];
    [self performSelector:@selector(fullscreenSettled) withObject:nil afterDelay:4];
}

- (void)fullscreenSettled
{
    [NSObject cancelPreviousPerformRequestsWithTarget:self selector:@selector(fullscreenSettled) object:nil];
    if (!_moving) return;
    _moving = NO;
    const BOOL now = (self.styleMask & NSWindowStyleMaskFullScreen) != 0;
    if (now != _wanted)
    {
        [self settle];
        return;
    }
    if (self.fullscreenChanged) self.fullscreenChanged(now);
}
@end

namespace lunaone::apple
{
bool IsFullscreenShortcut(NSEvent* event)
{
    constexpr NSEventModifierFlags chord = NSEventModifierFlagControl | NSEventModifierFlagCommand;
    const auto modifiers = event.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask &
                           ~(NSEventModifierFlagFunction | NSEventModifierFlagNumericPad | NSEventModifierFlagCapsLock);
    return (event.keyCode == 3 && modifiers == chord) || (event.keyCode == 103 && !(modifiers & ~NSEventModifierFlagFunction));
}

ScreenRate RefreshRate(NSScreen* screen)
{
    screen = screen ?: NSScreen.mainScreen;
    const NSInteger refresh = screen ? screen.maximumFramesPerSecond : 0;
    if (refresh <= 0) return {};
    return {static_cast<double>(refresh),
            refresh <= 60 || screen.maximumRefreshInterval - screen.minimumRefreshInterval < .0005};
}

void ReportDeviceDisplay(NSScreen* screen)
{
    screen = screen ?: NSScreen.mainScreen;
    if (!screen)
        return;
    lunanx::SetDeviceDisplay({static_cast<int>(std::lround(screen.frame.size.height * screen.backingScaleFactor)),
                              static_cast<int>(screen.maximumFramesPerSecond)});
}
} // namespace lunaone::apple
