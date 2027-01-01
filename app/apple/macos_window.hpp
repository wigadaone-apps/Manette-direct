// SPDX-License-Identifier: GPL-3.0-only
// The app's one window: the library, then the game in its place.
#pragma once

#import <AppKit/AppKit.h>

// Full screen is macOS's own, in a Space of its own, whoever asks for it (the
// green button, the View menu, ⌃⌘F, the start of a game): the one Game Mode
// needs, and the one where a picture can go straight to the display.
@interface LunaWindow : NSWindow
// Where the window is, or where it is going while macOS moves it; setting it
// during a move is done once the move is over.
@property(nonatomic) BOOL fullscreen;
// Called after each move.
@property(nonatomic, copy) void (^fullscreenChanged)(BOOL fullscreen);
@end

namespace lunaone::apple
{
// ⌃⌘F, the macOS shortcut, and F11.
bool IsFullscreenShortcut(NSEvent* event);
// Size in pixels and refresh rate of the screen, for the automatic video mode.
void ReportDeviceDisplay(NSScreen* screen);
// Refreshes a second, 60 when unknown; and whether the screen always keeps to it.
struct ScreenRate
{
    double hertz = 60;
    bool steady = true;
};
ScreenRate RefreshRate(NSScreen* screen);
} // namespace lunaone::apple
