// SPDX-License-Identifier: GPL-3.0-only
// Made from LunaONE's Mac player; reworked for Manette Directe on 2027-01-01: one
// window for the library and the game, macOS's own full screen, the pictures on
// threads of their own, the vibrations and the measures.

#include "macos_player.hpp"
#include "macos_window.hpp"
#include "macos_keyboard_mouse.hpp"
#include "night_image.hpp"
#include "playback_support.hpp"
#include "audio_output.hpp"
#include "controller_rumble.hpp"
#include "video_decoder.hpp"
#include "metal_video_renderer.hpp"
#include "picture_presenter.hpp"
#include "measures_note.hpp"
#include "router_timer.hpp"
#include "game_keyboard_view.hpp"
#include "core/i18n.hpp"
#include "core/playback_preferences.hpp"
#include "core/runtime_journal.hpp"
#include "webrtc/luna_stream_session.hpp"
#include "stream/performance_overlay.hpp"
#include "stream/launch_status.hpp"

#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>
#import <QuartzCore/CADisplayLink.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// Runs a block when a button is clicked.
@interface LunaButtonAction : NSObject
@property(nonatomic, copy) void (^block)(void);
- (void)fire:(id)sender;
@end

@implementation LunaButtonAction
- (void)fire:(id)sender
{
    if (self.block) self.block();
}
@end

// The window's red button leaves the game instead of closing the app.
@interface GameWindowDelegate : NSObject <NSWindowDelegate>
@property(nonatomic, copy) void (^leave)(void);
@property(nonatomic, copy) void (^screenChanged)(void);
@end

@implementation GameWindowDelegate
- (BOOL)windowShouldClose:(NSWindow*)window
{
    if (self.leave) self.leave();
    return NO;
}
- (void)windowDidChangeScreen:(NSNotification*)notification
{
    if (self.screenChanged) self.screenChanged();
}
@end

// Tells each refresh of the screen.
@interface GameScreenBeat : NSObject
@property(nonatomic, copy) void (^refreshed)(CFTimeInterval at);
- (void)beat:(CADisplayLink*)link;
@end

@implementation GameScreenBeat
- (void)beat:(CADisplayLink*)link
{
    if (self.refreshed) self.refreshed(link.timestamp);
}
@end

// The window's content while a game plays: the Metal layer itself, nothing
// behind, and its size in pixels. It keeps the keyboard: a plain view would let
// the window beep at each key.
@interface GamePictureView : NSView
- (instancetype)initWithFrame:(NSRect)frame picture:(CALayer*)picture;
@property(nonatomic, copy) void (^sizeChanged)(CGSize pixels);
@end

@implementation GamePictureView
{
    CALayer* _picture;
}
- (instancetype)initWithFrame:(NSRect)frame picture:(CALayer*)picture
{
    if (!(self = [super initWithFrame:frame])) return nil;
    _picture = picture;
    self.wantsLayer = YES;
    self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawNever;
    return self;
}
- (CALayer*)makeBackingLayer { return _picture; }
- (BOOL)isOpaque { return YES; }
- (BOOL)wantsUpdateLayer { return YES; }
- (void)updateLayer {}
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent*)event { return YES; }
- (void)keyDown:(NSEvent*)event {}
- (void)setFrameSize:(NSSize)size
{
    [super setFrameSize:size];
    [self measure];
}
- (void)viewDidMoveToWindow
{
    [super viewDidMoveToWindow];
    [self measure];
}
- (void)viewDidChangeBackingProperties
{
    [super viewDidChangeBackingProperties];
    [self measure];
}
- (void)measure
{
    if (!self.window) return;
    _picture.contentsScale = self.window.backingScaleFactor;
    if (self.sizeChanged) self.sizeChanged([self convertSizeToBacking:self.bounds.size]);
}
@end

namespace lunaone::apple
{
namespace
{
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

// The way out of the game being played, for the app's menu. Main thread.
std::shared_ptr<std::atomic<bool>> current_game;

// A and B as the app's own screens read them: by the letters on the pad.
lunanx::input::ControllerOptions MenuButtonsOf(lunanx::input::ControllerFamily family)
{
    const auto preferences = lunanx::LoadPlaybackPreferences();
    return lunanx::input::MenuButtons(family == lunanx::input::ControllerFamily::Nintendo, preferences.swap_ab,
                                      preferences.swap_xy);
}

NSString* Text(const std::string& text) { return [NSString stringWithUTF8String:text.c_str()] ?: @""; }
NSString* Label(const char* french) { return Text(lunanx::Tr(french)); }

NSColor* Shade(int red, int green, int blue, double alpha = 1)
{
    return [NSColor colorWithSRGBRed:red / 255.0 green:green / 255.0 blue:blue / 255.0 alpha:alpha];
}

// Runs at the end of its scope, whatever the way out.
template<class Action>
class Finally
{
  public:
    explicit Finally(Action action) : action_(std::move(action)) {}
    ~Finally() { action_(); }
    Finally(const Finally&) = delete;
    Finally& operator=(const Finally&) = delete;

  private:
    Action action_;
};

// The mouse while a game plays. A captured mouse is hidden and detached from
// the cursor, and only reports movements, as first-person games ask.
struct PointerState
{
    bool captured = false;
    // ⌃⌥⇧Z freed the mouse; a click in the picture captures it again.
    bool freed = false;
    bool focused = true;
    // The left button went down on the on-screen keyboard: it keeps the
    // click until the button lifts.
    bool keyboard_click = false;
    double rest_x = 0, rest_y = 0;
    double wheel_x = 0, wheel_y = 0;

    void Capture(bool capture)
    {
        if (captured == capture) return;
        captured = capture;
        CGAssociateMouseAndMouseCursorPosition(capture ? false : true);
        if (capture) [NSCursor hide];
        else [NSCursor unhide];
    }

    // The cursor over the picture while the mouse is free: none while a
    // controller is in hand, else the game's own pointer as Luna sends it
    // (the Mac's arrow until it does, or with the keyboard as a controller).
    NSCursor* shown = nil;
    NSCursor* game = nil;
    std::uint64_t game_revision = 0;

    void Show(NSCursor* cursor, bool inside)
    {
        if (cursor == shown) return;
        shown = cursor;
        if (inside && !captured) [cursor set];
    }
};

NSCursor* InvisibleCursor()
{
    static NSCursor* cursor = [[NSCursor alloc] initWithImage:[[NSImage alloc] initWithSize:NSMakeSize(16, 16)]
                                                      hotSpot:NSZeroPoint];
    return cursor;
}

// Luna's pointer image (R G B A, not premultiplied) as a cursor, one point a pixel.
NSCursor* CursorFromImage(const lunanx::input::CursorImage& image)
{
    NSBitmapImageRep* pixels = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr
        pixelsWide:image.width pixelsHigh:image.height bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO
        colorSpaceName:NSDeviceRGBColorSpace bitmapFormat:NSBitmapFormatAlphaNonpremultiplied
        bytesPerRow:image.width * 4 bitsPerPixel:32];
    if (!pixels || image.rgba.size() < static_cast<std::size_t>(image.width) * image.height * 4) return nil;
    std::memcpy(pixels.bitmapData, image.rgba.data(), static_cast<std::size_t>(image.width) * image.height * 4);
    NSImage* picture = [[NSImage alloc] initWithSize:NSMakeSize(image.width, image.height)];
    [picture addRepresentation:pixels];
    return [[NSCursor alloc] initWithImage:picture hotSpot:NSMakePoint(image.hotspot_x, image.hotspot_y)];
}

// Whole pixels of movement, carrying the fractions of high-resolution mice.
int TakePixels(double& rest, double delta)
{
    rest += delta;
    const double whole = std::trunc(rest);
    rest -= whole;
    return static_cast<int>(whole);
}

// Wakes the loop below, which only looks around after an event.
void NudgeLoop()
{
    [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                       location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:0
                                        context:nil subtype:0 data1:0 data2:0] atStart:NO];
}

// Decimals with the comma or the point of the interface's language.
std::string WithComma(std::string text)
{
    if (lunanx::UiLanguage() != "en" && lunanx::UiLanguage() != "zh") std::ranges::replace(text, '.', ',');
    return text;
}

std::string Decimal(double value)
{
    if (value < 0) return "–";
    char text[32];
    std::snprintf(text, sizeof text, "%.1f", value);
    return WithComma(text);
}

// For whoever tunes the app, below the picture and in the journal: the same words
// in every language, and times in milliseconds.
//
// Drawing: to prepare it, to wait for the GPU, the GPU's work. Then the way from
// the hand-over to the screen for one picture in ten, one in two and nine in ten;
// and how many landed far before a refresh, a little before, where no cut shows, a
// little after, far after.
std::string ScreenDetails(const PicturePresenter::Stats& pictures)
{
    const auto time = [](int microseconds) { return std::max(0, microseconds) / 1000.0; };
    char text[240];
    int size = std::snprintf(text, sizeof text, "draw %.1f + %.1f + %.1f", time(pictures.prepare_us), time(pictures.wait_us),
                             time(pictures.gpu_us));
    if (const double all = std::accumulate(pictures.lands.begin(), pictures.lands.end(), 0.); all > 0)
    {
        const auto& flights = pictures.flights_us;
        const auto share = [&](std::size_t place) { return pictures.lands[place] * 100 / all; };
        std::snprintf(text + size, sizeof text - static_cast<std::size_t>(size),
                      " · present %.1f / %.1f / %.1f · edges %.0f / %.0f / %.0f / %.0f / %.0f %%", time(flights[0]),
                      time(flights[1]), time(flights[2]), share(0), share(1), share(2), share(3), share(4));
    }
    return text;
}

// The round trip to the server at its shortest, as usual, and for the slowest in
// twenty; the same to the router, the longest last. Then from a picture's first
// packet to its last, and their pace; and how often the controller speaks.
std::string NetworkDetails(const lunanx::LunaStreamSession::Counters& stats, const RouterTimer::Trips& router)
{
    std::string details = "rtt " + std::to_string(stats.transport_rtt_min_ms) + " / " +
        std::to_string(stats.transport_rtt_usual_ms) + " / " + std::to_string(stats.transport_rtt_p95_ms);
    char text[80];
    if (router.usual >= 0)
    {
        std::snprintf(text, sizeof text, " · wifi %.1f / %.1f / %.1f", router.least, router.usual, router.most);
        details += text;
    }
    if (stats.arrival_spread_us >= 0)
    {
        std::snprintf(text, sizeof text, " · frame %.1f at %.0f Mb/s", stats.arrival_spread_us / 1000.0,
                      std::max(0, stats.arrival_pace_kbps) / 1000.0);
        details += text;
    }
    if (stats.input_rhythm_us >= 0)
    {
        std::snprintf(text, sizeof text, " · pad %.1f", stats.input_rhythm_us / 1000.0);
        details += text;
    }
    return details;
}

// In full screen, the window's own background lies behind the picture, out of
// sight; on some Macs it is enough for macOS to compose the screen itself
// instead of sending the picture straight to it.
class BareWindow
{
  public:
    explicit BareWindow(NSWindow* window) : window_(window) {}
    ~BareWindow() { Set(false); }
    BareWindow(const BareWindow&) = delete;
    BareWindow& operator=(const BareWindow&) = delete;

    // Again and again: macOS may put its background back.
    void Set(bool bare)
    {
        CALayer* const layer = window_.contentView.superview.layer;
        if (bare && layer.backgroundColor)
        {
            background_ = (__bridge id)layer.backgroundColor;
            layer_ = layer;
            layer.backgroundColor = nil;
        }
        else if (!bare && layer_)
        {
            if (!layer_.backgroundColor) layer_.backgroundColor = (__bridge CGColorRef)background_;
            layer_ = nil;
            background_ = nil;
        }
    }

  private:
    NSWindow* const window_;
    CALayer* layer_ = nil;
    id background_ = nil;
};
} // namespace

bool Playing() { return current_game != nullptr; }
void LeaveGame()
{
    if (!current_game) return;
    current_game->store(true);
    NudgeLoop();
}

void Play(const lunanx::luna::LunaClient& client, lunanx::luna::Game game, LunaWindow* window)
{
    @autoreleasepool
    {
        const auto preferences = lunanx::LoadPlaybackPreferences();
        ApplyControllerAccess(preferences.direct_controller);
        // The automatic video mode reads the screen before the session asks Luna for a stream.
        ReportDeviceDisplay(window.screen);

        // While the game plays: the Mac stays awake, its timers on time.
        id<NSObject> activity = [NSProcessInfo.processInfo
            beginActivityWithOptions:NSActivityUserInitiated | NSActivityLatencyCritical | NSActivityIdleDisplaySleepDisabled
                              reason:@"Partie en cours"];
        const Finally rest([activity] { [NSProcessInfo.processInfo endActivity:activity]; });

        // Each one raised from any thread: the game to be left, the first picture shown.
        const auto leave = std::make_shared<std::atomic<bool>>(false);
        const auto launching = std::make_shared<std::atomic<bool>>(true);
        current_game = leave;
        const Finally over([] { current_game.reset(); });

        const auto filter = lunanx::PictureFilter(preferences.filter);
        auto renderer = MetalVideoRenderer::Create({filter.denoise, filter.sharpen, preferences.deblocking});
        if (!renderer) throw std::runtime_error(lunanx::Tr("Impossible de préparer l’affichage du jeu."));

        NSString* title = Text(game.title).length ? Text(game.title) : @"Jeu";
        const NSRect frame = window.contentView.bounds;
        // The on-screen keyboard over the game (View + Menu).
        auto keyboardView = [[LunaGameKeyboardView alloc] initWithFrame:frame];
        keyboardView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        keyboardView.hidden = YES;

        // The launch screen, until the first picture.
        auto launch = [NSView new];
        launch.wantsLayer = YES;
        // The library's backdrop, grown with the window on its way to full screen.
        launch.layer.contents = CFBridgingRelease(CreateNightImage(frame.size, 1));
        launch.layer.contentsGravity = kCAGravityResize;
        launch.translatesAutoresizingMaskIntoConstraints = NO;
        auto cover = [NSImageView new];
        cover.imageScaling = NSImageScaleProportionallyUpOrDown;
        cover.wantsLayer = YES;
        cover.layer.backgroundColor = Shade(23, 34, 61).CGColor;
        cover.layer.cornerRadius = 14;
        cover.layer.masksToBounds = YES;
        __weak NSImageView* weakCover = cover;
        FetchLaunchCover(game.image_portrait.empty() ? game.image_landscape : game.image_portrait, ^(NSData* bytes) {
            weakCover.image = [[NSImage alloc] initWithData:bytes];
        });
        auto gameName = [NSTextField wrappingLabelWithString:title];
        gameName.alignment = NSTextAlignmentCenter;
        gameName.font = [NSFont systemFontOfSize:24 weight:NSFontWeightBold];
        gameName.textColor = NSColor.whiteColor;
        auto launchText = [NSTextField labelWithString:Text(lunanx::LaunchStatusText({}, 1))];
        launchText.font = [NSFont systemFontOfSize:15];
        launchText.textColor = Shade(189, 199, 220);
        auto progress = [NSStackView new];
        progress.orientation = NSUserInterfaceLayoutOrientationHorizontal;
        progress.spacing = 8;
        for (int i = 0; i < 3; ++i)
        {
            auto dot = [NSView new];
            dot.wantsLayer = YES;
            dot.layer.cornerRadius = 4.5;
            dot.layer.backgroundColor = (i == 0 ? NSColor.whiteColor : [NSColor colorWithWhite:1 alpha:.25]).CGColor;
            [dot.widthAnchor constraintEqualToConstant:9].active = YES;
            [dot.heightAnchor constraintEqualToConstant:9].active = YES;
            [progress addArrangedSubview:dot];
        }
        const auto inHand = ReadPadInHand();
        const auto hint = [](const std::string& text) {
            auto label = [NSTextField labelWithString:Text(text)];
            label.font = [NSFont systemFontOfSize:13];
            label.textColor = Shade(137, 149, 176);
            return label;
        };
        const auto family = inHand ? inHand->family : lunanx::input::ControllerFamily::Xbox;
        auto padHint = hint(inHand ? lunanx::TrFormat("Quitter une partie : {}", {lunanx::input::ExitChordName(family)})
                                   : lunanx::Tr("Aucune manette détectée : allume-la ou connecte-la en Bluetooth."));
        if (!inHand) padHint.textColor = Shade(255, 190, 92);
        auto keyboardHint = hint(lunanx::TrFormat("Clavier en jeu : {} quitte la partie, {} libère la souris",
            {"⌃⌥⇧Q / " + lunanx::Tr("Espace + Échap"), "⌃⌥⇧Z"}));
        auto column = [NSStackView stackViewWithViews:@[cover, gameName, launchText, progress, padHint, keyboardHint]];
        column.orientation = NSUserInterfaceLayoutOrientationVertical;
        column.alignment = NSLayoutAttributeCenterX;
        column.spacing = 12;
        [column setCustomSpacing:22 afterView:cover];
        [column setCustomSpacing:30 afterView:progress];
        [column setCustomSpacing:6 afterView:padHint];
        column.translatesAutoresizingMaskIntoConstraints = NO;
        // Back to the library before the game starts, once « Oui » confirms it.
        // B and Esc open the same question; there A answers Oui and B Non.
        auto cancelAction = [LunaButtonAction new];
        cancelAction.block = ^{
            if (window.attachedSheet) return;
            NSAlert* confirm = [NSAlert new];
            confirm.messageText = Label("Annuler le lancement du jeu");
            auto question = lunanx::Tr("Êtes-vous sûr ?");
            if (const auto pad = ReadPadInHand())
            {
                using lunanx::input::PadButton;
                const bool swapped = MenuButtonsOf(pad->family).swap_ab;
                question += "\n\n" + lunanx::TrFormat("{} : Oui    {} : Non",
                    {lunanx::input::PadButtonName(pad->family, swapped ? PadButton::B : PadButton::A),
                     lunanx::input::PadButtonName(pad->family, swapped ? PadButton::A : PadButton::B)});
            }
            confirm.informativeText = Text(question);
            [confirm addButtonWithTitle:Label("Non")].keyEquivalent = @"\033";
            [confirm addButtonWithTitle:Label("Oui")].keyEquivalent = @"\r";
            [confirm beginSheetModalForWindow:window completionHandler:^(NSModalResponse response) {
                if (response == NSAlertSecondButtonReturn) leave->store(true);
            }];
        };
        auto cancelLaunch = [NSButton buttonWithTitle:@"" target:cancelAction action:@selector(fire:)];
        cancelLaunch.bordered = NO;
        cancelLaunch.wantsLayer = YES;
        cancelLaunch.layer.backgroundColor = Shade(38, 53, 90).CGColor;
        cancelLaunch.layer.cornerRadius = 22;
        cancelLaunch.attributedTitle = [[NSAttributedString alloc] initWithString:Label("Annuler le lancement du jeu")
            attributes:@{NSForegroundColorAttributeName : NSColor.whiteColor,
                         NSFontAttributeName : [NSFont systemFontOfSize:15 weight:NSFontWeightSemibold]}];
        cancelLaunch.translatesAutoresizingMaskIntoConstraints = NO;
        [launch addSubview:column];
        [launch addSubview:cancelLaunch];

        // Pictures, sound, vibrations, then the session that feeds them: each one
        // ends after those it serves.
        PicturePresenter presenter(std::move(renderer), preferences.picture_display, [launching] {
            launching->store(false);
            NudgeLoop();
        });
        auto* const screen = &presenter;
        const auto rate = RefreshRate(window.screen);
        presenter.SetRefreshRate(rate.hertz, rate.steady);
        auto pictureView = [[GamePictureView alloc] initWithFrame:frame picture:presenter.Layer()];
        for (NSView* view in @[keyboardView, launch]) [pictureView addSubview:view];
        [NSLayoutConstraint activateConstraints:@[
            [launch.leadingAnchor constraintEqualToAnchor:pictureView.leadingAnchor],
            [launch.trailingAnchor constraintEqualToAnchor:pictureView.trailingAnchor],
            [launch.topAnchor constraintEqualToAnchor:pictureView.topAnchor],
            [launch.bottomAnchor constraintEqualToAnchor:pictureView.bottomAnchor],
            [cover.widthAnchor constraintEqualToConstant:190],
            [cover.heightAnchor constraintEqualToConstant:250],
            [column.centerXAnchor constraintEqualToAnchor:launch.centerXAnchor],
            [column.centerYAnchor constraintEqualToAnchor:launch.centerYAnchor constant:-16],
            [gameName.widthAnchor constraintLessThanOrEqualToConstant:620],
            [cancelLaunch.centerXAnchor constraintEqualToAnchor:launch.centerXAnchor],
            [cancelLaunch.bottomAnchor constraintEqualToAnchor:launch.bottomAnchor constant:-28],
            [cancelLaunch.heightAnchor constraintEqualToConstant:44],
            [cancelLaunch.widthAnchor constraintGreaterThanOrEqualToConstant:280]
        ]];

        const auto acceleration = preferences.decoder == lunanx::PlaybackDecoder::Hardware ? VideoDecoder::Acceleration::Hardware :
                                  preferences.decoder == lunanx::PlaybackDecoder::Software ? VideoDecoder::Acceleration::Software :
                                  VideoDecoder::Acceleration::Automatic;
        VideoDecoder video([screen] { screen->PictureReady(); }, VideoDecoder::Mode::Asynchronous, acceleration);
        presenter.Follow(video);
        // Before the decoder goes, whatever the way out.
        const Finally still([screen] { screen->Stop(); });
        // A Mac without any sound output still plays.
        std::unique_ptr<AudioOutput> audio;
        try { audio = std::make_unique<AudioOutput>(); }
        catch (const std::exception& error) { lunanx::LogRuntimeEvent("apple", "audio_unavailable", error.what()); }
        ControllerRumble rumble;
        const auto began = Clock::now();
        const auto launchStage = std::make_shared<int>(1);
        __weak NSTextField* weakText = launchText;
        lunanx::LunaStreamSession session(client, std::move(game), {
            [&](auto bytes, auto timestamp) { return video.Submit(bytes, timestamp); },
            [&](auto bytes, auto sequence) { if (audio) audio->Submit(bytes, sequence); },
            [weakText, launchStage](const std::string& status) {
                @autoreleasepool
                {
                    lunanx::LogRuntimeEvent("apple", "launch", status);
                    const int stage = lunanx::LaunchStage(status);
                    NSString* text = Text(lunanx::LaunchStatusText(status, stage));
                    dispatch_async(dispatch_get_main_queue(), ^{
                        if (stage < *launchStage) return;
                        *launchStage = stage;
                        weakText.stringValue = text;
                    });
                }
            },
            [&rumble, wanted = preferences.rumble](std::uint8_t heavy, std::uint8_t light) {
                if (wanted) rumble.Set(heavy, light);
            }});
        auto* const active_session = &session;
        const auto overlay = std::make_shared<lunanx::PerformanceOverlay>(preferences.diagnostics);
        NetworkStatus network;
        auto* const current_network = &network;
        RouterTimer router;
        auto* const box = &router;
        // Declared after the session: it stops delivering before the session goes.
        GamepadFeed gamepads([active_session, overlay, leave, launching, window, cancelAction,
                              previous = std::uint32_t {0}](std::size_t slot, std::optional<lunanx::input::GamepadState> state) mutable {
            if (slot != 0) { active_session->SetExtraGamepad(slot, state); return; }
            const auto pad = state.value_or(lunanx::input::GamepadState {});
            const std::uint32_t pressed = pad.buttons & ~previous;
            previous = pad.buttons;
            // Launch screen: B asks « Êtes-vous sûr ? », where A answers Oui and B Non.
            if (launching->load() && (pressed & (lunanx::input::kA | lunanx::input::kB)))
                dispatch_async(dispatch_get_main_queue(), ^{
                    const auto hand = ReadPadInHand();
                    const bool yes = lunanx::input::MenuPressed(static_cast<std::uint16_t>(pressed),
                        MenuButtonsOf(hand ? hand->family : lunanx::input::ControllerFamily::Xbox)) & lunanx::input::kA;
                    if (NSWindow* sheet = window.attachedSheet)
                        [window endSheet:sheet returnCode:yes ? NSAlertSecondButtonReturn : NSAlertFirstButtonReturn];
                    else if (!yes && launching->load())
                        cancelAction.block();
                });
            // LB + RB + View: the measures; View + Menu held 5 seconds: the game is left.
            const auto sent = overlay->Update(pad);
            if (overlay->TakeLeave())
            {
                leave->store(true);
                return;
            }
            active_session->SetGamepad(sent);
        });
        auto* const feed = &gamepads;
        auto* const motors = &rumble;

        // The window changes hands, and comes back as it was.
        NSView* const libraryView = window.contentView;
        NSString* const libraryTitle = window.title;
        const id<NSWindowDelegate> libraryDelegate = window.delegate;
        void (^const libraryFullscreen)(BOOL) = window.fullscreenChanged;
        NSResponder* const libraryFocus = window.firstResponder;
        const BOOL wasFullscreen = window.fullscreen;
        auto delegate = [GameWindowDelegate new];
        delegate.leave = ^{ leave->store(true); };
        __weak LunaWindow* weakWindow = window;
        delegate.screenChanged = ^{
            ReportDeviceDisplay(weakWindow.screen);
            const auto now = RefreshRate(weakWindow.screen);
            screen->SetRefreshRate(now.hertz, now.steady);
        };
        pictureView.sizeChanged = ^(CGSize pixels) { screen->SetSize(pixels); };
        window.delegate = delegate;
        window.title = title;
        window.contentView = pictureView;
        window.acceptsMouseMovedEvents = YES;
        [window makeFirstResponder:pictureView];
        [pictureView measure];
        // The screen's own beat, for the pictures to go at their own time.
        auto beat = [GameScreenBeat new];
        beat.refreshed = ^(CFTimeInterval at) { screen->Refreshed(at); };
        CADisplayLink* link = nil;
        if (preferences.picture_display == lunanx::PictureDisplay::Timed)
        {
            link = [pictureView displayLinkWithTarget:beat selector:@selector(beat:)];
            [link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
        }
        // Left by hand during a game, full screen stays off for the next ones.
        window.fullscreenChanged = ^(BOOL fullscreen) {
            auto saved = lunanx::LoadPlaybackPreferences();
            if (saved.fullscreen == fullscreen) return;
            saved.fullscreen = fullscreen;
            lunanx::SavePlaybackPreferences(saved);
        };
        if (preferences.fullscreen) window.fullscreen = YES;

        const auto pointer = std::make_shared<PointerState>();
        const auto bare = std::make_shared<BareWindow>(window);
        __block std::uint64_t keyboardRevision = 0;
        __block Clock::time_point nextMeasure {}, nextLook {};
        // The measures as last shown, and what was counted a second before.
        __block BOOL measuring = NO;
        __block std::uint64_t receivedBefore = 0;
        __block double received = -1;
        // Seconds of game, and those when the pictures went straight to the screen.
        __block int seconds = 0, direct = 0, composition = -1;
        __block int pulse = 0;
        __block BOOL running = YES, started = NO;
        __block GCController* vibrating = nil;
        // Housekeeping only: the controller, the pictures and the sound have
        // their own threads and never wait for it.
        auto timer = [NSTimer timerWithTimeInterval:1.0 / 30 repeats:YES block:^(NSTimer*) {
            @autoreleasepool
            {
                const auto now = Clock::now();
                // The controller reports changes only: View + Menu held still is checked here.
                if (overlay->TakeLeave()) leave->store(true);
                if (leave->load() || active_session->Finished())
                {
                    running = NO;
                    NudgeLoop();
                    return;
                }
                if (!launching->load() && !started)
                {
                    started = YES;
                    // The game started: a pending question means « Non ».
                    if (window.attachedSheet)
                        [window endSheet:window.attachedSheet returnCode:NSAlertFirstButtonReturn];
                    [launch removeFromSuperview];
                    [NSCursor setHiddenUntilMouseMoves:YES];
                }
                if (!started && !NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion)
                {
                    const auto next = lunanx::LaunchPulseIndex(now - began);
                    if (next != pulse)
                    {
                        pulse = next;
                        for (NSInteger i = 0; i < 3; ++i)
                            progress.arrangedSubviews[i].layer.backgroundColor =
                                (i == pulse ? NSColor.whiteColor : [NSColor colorWithWhite:1 alpha:.25]).CGColor;
                    }
                }
                if (now >= nextLook)
                {
                    nextLook = now + 250ms;
                    bare->Set(started && (window.styleMask & NSWindowStyleMaskFullScreen));
                    feed->Follow();
                    if (GCController* first = feed->First(); first != vibrating)
                    {
                        vibrating = first;
                        motors->Follow(first);
                    }
                    active_session->SetControllerFamily(feed->Family());
                    // A controller takes priority over the keyboard and the mouse.
                    active_session->SetControllerConnected(feed->Connected());
                    if (!started && feed->Connected() && padHint.textColor != keyboardHint.textColor)
                    {
                        padHint.textColor = keyboardHint.textColor;
                        padHint.stringValue = Text(lunanx::TrFormat("Quitter une partie : {}",
                                                                   {lunanx::input::ExitChordName(feed->Family())}));
                    }
                }
                if (const auto revision = active_session->KeyboardRevision(); revision != keyboardRevision)
                {
                    keyboardRevision = revision;
                    [keyboardView showKeyboard:active_session->Keyboard()];
                }
                // Keys still held when the window loses focus would stay held in the game.
                const bool focused = window.isKeyWindow && NSApp.isActive;
                if (!focused && pointer->focused)
                    active_session->ReleaseKeyboardMouse();
                pointer->focused = focused;
                const bool relative = active_session->PointerRelative();
                if (!relative) pointer->freed = false;
                // The on-screen keyboard frees the mouse, to click its keys.
                pointer->Capture(focused && relative && !pointer->freed && keyboardView.hidden && started);
                if (const auto revision = active_session->CursorRevision(); revision != pointer->game_revision)
                {
                    pointer->game_revision = revision;
                    const auto image = active_session->GameCursor();
                    pointer->game = image ? CursorFromImage(*image) : nil;
                }
                if (started)
                {
                    const NSPoint mouse = [pictureView convertPoint:window.mouseLocationOutsideOfEventStream fromView:nil];
                    pointer->Show(feed->Connected() ? InvisibleCursor() : pointer->game ?: NSCursor.arrowCursor,
                                  focused && NSPointInRect(mouse, pictureView.bounds));
                }
                const auto pictures = screen->GetStats();
                const auto stats = active_session->Stats();
                overlay->Sample({stats.received_bytes, pictures.shown});
                const bool each_second = now >= nextMeasure;
                if (each_second && started)
                {
                    const double since = nextMeasure == Clock::time_point {} ? 0 :
                        std::chrono::duration<double>(now - nextMeasure + 1s).count();
                    nextMeasure = now + 1s;
                    received = since > 0 ? static_cast<double>(stats.video_units - receivedBefore) / since : -1;
                    receivedBefore = stats.video_units;
                    composition = screen->Composition().value_or(-1);
                    ++seconds;
                    if (composition == 0) ++direct;
                }
                const bool visible = overlay->Visible() && started;
                if (each_second) box->Measure(visible && current_network->OnWifi(), active_session->ServerAddress());
                if (visible && (!measuring || each_second))
                {
                    const auto milliseconds = [](int microseconds) { return Decimal(microseconds < 0 ? -1 : microseconds / 1000.0); };
                    const auto whole = [](int value) { return value < 0 ? std::string("–") : std::to_string(value); };
                    std::vector<std::string> lines;
                    lines.push_back(WithComma(overlay->Format(current_network->Detail(), SystemBatteryPercent(), pictures.height)));
                    if (NSProcessInfo.processInfo.lowPowerModeEnabled) lines.back() += ", " + lunanx::Tr("économie d’énergie");
                    // The way from the hand to the eye; the rest of it is the server's.
                    auto way = lunanx::TrFormat("Manette {} ms", {milliseconds(stats.input_delay_us)});
                    if (stats.input_rhythm_us >= 0)
                        way += " " + lunanx::TrFormat("toutes les {} ms", {stats.input_rhythm_us < 3000 ?
                            milliseconds(stats.input_rhythm_us) : std::to_string(std::lround(stats.input_rhythm_us / 1000.0))});
                    way += " · " + lunanx::TrFormat("Réseau {} ms", {whole(stats.transport_rtt_usual_ms)});
                    if (const auto region = active_session->Region(); !region.empty()) way += " (" + lunanx::RegionPlace(region) + ")";
                    const auto trips = current_network->OnWifi() ? box->Last() : RouterTimer::Trips {};
                    if (trips.usual >= 0)
                        way += ", " + lunanx::TrFormat("dont Wi-Fi {} ms", {std::to_string(std::lround(trips.usual))});
                    way += " · " + lunanx::TrFormat("À-coups {} ms", {whole(stats.arrival_jolts_ms)}) + " · " +
                           lunanx::TrFormat("Image {} ms", {milliseconds(pictures.delay_us)});
                    lines.push_back(std::move(way));
                    // What the picture's time is made of, and its way to the screen.
                    auto detail = lunanx::TrFormat("Décodage {} ms · Dessin {} ms · Écran {} ms",
                        {milliseconds(pictures.decode_us), milliseconds(pictures.draw_us),
                         milliseconds(pictures.delay_us < 0 ? -1 :
                                      std::max(0, pictures.delay_us - pictures.decode_us - std::max(0, pictures.draw_us)))});
                    using Hindrance = PicturePresenter::Stats::Hindrance;
                    detail += " · " + lunanx::Tr(pictures.timed ? "Rapide" :
                        preferences.picture_display == lunanx::PictureDisplay::Immediate ? "Immédiat" :
                        pictures.hindrance == Hindrance::Learning ? "Rapide dans un instant" : "Synchronisé");
                    if (!pictures.timed && pictures.hindrance > Hindrance::Learning)
                        detail += ", " + lunanx::Tr(pictures.hindrance == Hindrance::Scattered ? "écran irrégulier" : "écran en attente");
                    if (composition >= 0) detail += ", " + lunanx::Tr(composition == 0 ? "direct" : "composé");
                    if (pictures.timed && pictures.blind) detail += ", " + lunanx::Tr("estimé");
                    if (pictures.timed && pictures.stray >= .05)
                        detail += ", " + lunanx::TrFormat("coupe {} %", {std::to_string(std::lround(pictures.stray * 100))});
                    if (received >= 0 && std::abs(received - overlay->Fps()) >= 2)
                        detail += " · " + lunanx::TrFormat("{} images reçues", {std::to_string(std::lround(received))});
                    lines.push_back(std::move(detail));
                    screen->SetNotes(MeasuresNotes(lines, {ScreenDetails(pictures), NetworkDetails(stats, trips)},
                                                   [pictureView convertSizeToBacking:pictureView.bounds.size],
                                                   window.backingScaleFactor, pictures.width, pictures.height));
                }
                else if (!visible && measuring) screen->SetNotes({});
                measuring = visible;
            }
        }];
        [NSRunLoop.mainRunLoop addTimer:timer forMode:NSRunLoopCommonModes];
        // Keyboard and mouse go to the game once it shows, as on Luna's web
        // client. The app keeps ⌃⌘F or F11 (full screen), ⌘W (leave), the other ⌘
        // shortcuts, ⌃⌥⇧Q or Space + Esc (leave the game) and ⌃⌥⇧Z (free the
        // mouse). Arrows also hold the W, A, S or D key of their place.
        const NSEventMask inputs = NSEventMaskKeyDown | NSEventMaskKeyUp | NSEventMaskFlagsChanged |
            NSEventMaskMouseMoved | NSEventMaskLeftMouseDown | NSEventMaskLeftMouseUp | NSEventMaskRightMouseDown |
            NSEventMaskRightMouseUp | NSEventMaskOtherMouseDown | NSEventMaskOtherMouseUp |
            NSEventMaskLeftMouseDragged | NSEventMaskRightMouseDragged | NSEventMaskOtherMouseDragged |
            NSEventMaskScrollWheel;
        id keys = [NSEvent addLocalMonitorForEventsMatchingMask:inputs handler:^NSEvent*(NSEvent* event) {
            if (event.window != window)
                return event;
            const auto type = event.type;
            const bool playing = !launching->load();
            const auto modifiers = event.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
            const bool command = modifiers & NSEventModifierFlagCommand;
            if (type == NSEventTypeKeyDown)
            {
                if (IsFullscreenShortcut(event))
                {
                    [window toggleFullScreen:nil];
                    return nil;
                }
                if (event.keyCode == kVK_ANSI_W && command)
                {
                    leave->store(true);
                    return nil;
                }
                // Esc on the launch screen: the same question as B.
                if (!playing && event.keyCode == kVK_Escape && !window.attachedSheet)
                {
                    cancelAction.block();
                    return nil;
                }
                if (!playing || command)
                    return event;
                if (IsLunaShortcut(event, 'q'))
                {
                    leave->store(true);
                    return nil;
                }
                if (IsLunaShortcut(event, 'z'))
                {
                    pointer->freed = pointer->captured;
                    if (pointer->freed) pointer->Capture(false);
                    return nil;
                }
            }
            if (type == NSEventTypeKeyDown || type == NSEventTypeKeyUp)
            {
                std::string key;
                lunanx::input::KeyLocation location;
                if (!playing || command || !LunaKey(event, key, location))
                    return event;
                // Space + Escape leaves the game, as ⌃⌥⇧Q does.
                if (active_session->SendKey(key, location, type == NSEventTypeKeyDown))
                    leave->store(true);
                return nil;
            }
            if (type == NSEventTypeFlagsChanged)
            {
                std::string key;
                lunanx::input::KeyLocation location;
                bool down = false;
                if (playing && LunaModifier(event, key, location, down))
                {
                    // Caps Lock reports its state, not the key: press and release it.
                    if (key == "CapsLock") active_session->SendKey(key, location, true);
                    active_session->SendKey(key, location, key == "CapsLock" ? false : down);
                }
                return event;
            }
            if (!playing)
                return event;
            // The mouse: position in percent of the picture, which keeps its
            // shape inside the window, and movement in points.
            const NSPoint point = [pictureView convertPoint:event.locationInWindow fromView:nil];
            const NSRect bounds = pictureView.bounds;
            if (!pointer->captured && !NSPointInRect(point, bounds))
                return event;
            const auto shown = screen->GetStats();
            const double width = shown.width > 0 ? shown.width : 16;
            const double height = shown.height > 0 ? shown.height : 9;
            const double scale = std::min(bounds.size.width / width, bounds.size.height / height);
            const double shown_width = width * scale, shown_height = height * scale;
            const double left = (bounds.size.width - shown_width) / 2, bottom = (bounds.size.height - shown_height) / 2;
            const double x_percent = shown_width > 0 ? (point.x - left) / shown_width * 100 : 50;
            const double y_percent = shown_height > 0 ? (bottom + shown_height - point.y) / shown_height * 100 : 50;
            // Clicks on the on-screen keyboard are its own (keys, − and +, held
            // 3 s to move it): the game gets none of them.
            const bool left_down = type == NSEventTypeLeftMouseDown;
            if ((left_down && !pointer->captured && !keyboardView.hidden) ||
                (pointer->keyboard_click && (type == NSEventTypeLeftMouseDragged || type == NSEventTypeLeftMouseUp)))
            {
                using Touch = lunanx::LunaStreamSession::KeyboardTouch;
                const NSPoint at = [keyboardView convertPoint:event.locationInWindow fromView:nil];
                const NSSize size = keyboardView.bounds.size;
                const Touch phase = left_down ? Touch::Down : type == NSEventTypeLeftMouseUp ? Touch::Up : Touch::Move;
                const bool hit = active_session->TouchKeyboard(phase, 0, at.x, at.y, size.width, size.height);
                if (!left_down || hit)
                {
                    pointer->keyboard_click = phase != Touch::Up;
                    return nil;
                }
            }
            switch (type)
            {
            case NSEventTypeScrollWheel:
            {
                // Luna counts 120 per notch, positive down or right. Trackpads
                // send small precise steps: about 24 points make a notch.
                const bool precise = event.hasPreciseScrollingDeltas;
                const double step = precise ? 24 : 1;
                pointer->wheel_x -= precise ? event.scrollingDeltaX : event.deltaX;
                pointer->wheel_y -= precise ? event.scrollingDeltaY : event.deltaY;
                const int notches_x = static_cast<int>(std::trunc(pointer->wheel_x / step));
                const int notches_y = static_cast<int>(std::trunc(pointer->wheel_y / step));
                pointer->wheel_x -= notches_x * step;
                pointer->wheel_y -= notches_y * step;
                active_session->SendMouseWheel(notches_x * lunanx::input::kWheelNotch,
                                               notches_y * lunanx::input::kWheelNotch);
                return nil;
            }
            case NSEventTypeLeftMouseDown: case NSEventTypeRightMouseDown: case NSEventTypeOtherMouseDown:
                // A game with a captured mouse takes it back with the click.
                if (active_session->PointerRelative() && !pointer->captured)
                {
                    pointer->freed = false;
                    pointer->Capture(true);
                    return nil;
                }
                [[fallthrough]];
            case NSEventTypeLeftMouseUp: case NSEventTypeRightMouseUp: case NSEventTypeOtherMouseUp:
                if (const int button = LunaMouseButton(event))
                    active_session->SendMouseButton(button, type == NSEventTypeLeftMouseDown ||
                        type == NSEventTypeRightMouseDown || type == NSEventTypeOtherMouseDown);
                return nil;
            default:
                active_session->SendMouseMotion(TakePixels(pointer->rest_x, event.deltaX),
                                                TakePixels(pointer->rest_y, event.deltaY), x_percent, y_percent);
                // AppKit may put its arrow back: the chosen cursor again.
                if (!pointer->captured && pointer->shown) [pointer->shown set];
                return event;
            }
        }];
        const auto restore = [&] {
            [NSEvent removeMonitor:keys];
            pointer->Capture(false);
            [NSCursor.arrowCursor set];
            [timer invalidate];
            [link invalidate];
            pictureView.sizeChanged = nil;
            bare->Set(false);
            if (window.attachedSheet) [window endSheet:window.attachedSheet returnCode:NSAlertFirstButtonReturn];
            window.fullscreenChanged = libraryFullscreen;
            window.delegate = libraryDelegate;
            window.title = libraryTitle;
            window.contentView = libraryView;
            [window makeFirstResponder:libraryFocus ?: libraryView];
            if (!wasFullscreen) window.fullscreen = NO;
        };
        {
            const Finally back(restore);
            gamepads.Follow();
            session.SetArrowMovementKeys(ArrowMovementKeys());
            session.Start();
            [NSApp activateIgnoringOtherApps:YES];
            [window makeKeyAndOrderFront:nil];
            while (running)
                @autoreleasepool
                {
                    NSEvent* event = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:NSDate.distantFuture
                                                           inMode:NSDefaultRunLoopMode dequeue:YES];
                    if (event) [NSApp sendEvent:event];
                    [NSApp updateWindows];
                }
        }
        session.Stop(!session.Finished());

        const auto pictures = presenter.GetStats();
        const auto stats = session.Stats();
        char display[400];
        std::snprintf(display, sizeof display,
            " decode_us=%d draw_us=%d timed=%d why=%d composed=%d blind=%d flight_us=%d stray=%.3f late_us=%d latest_us=%d kept=%llu"
            " seconds=%d direct=%d composition=%d usual_rtt_ms=%d jolts_ms=%d",
            pictures.decode_us, pictures.draw_us, pictures.timed, static_cast<int>(pictures.hindrance), pictures.composed,
            pictures.blind, pictures.flight_us, pictures.stray, pictures.late_us, pictures.latest_us,
            static_cast<unsigned long long>(pictures.kept), seconds, direct, composition, stats.transport_rtt_usual_ms,
            stats.arrival_jolts_ms);
        lunanx::LogRuntimeEvent("apple", "details", ScreenDetails(pictures) + " · " + NetworkDetails(stats, router.Last()));
        lunanx::LogRuntimeEvent("apple", "playback",
            "pictures=" + std::to_string(pictures.shown) +
            " skipped=" + std::to_string(pictures.decoded - std::min(pictures.decoded, pictures.shown)) +
            " longest_gap_ms=" + std::to_string(pictures.longest_gap.count()) +
            " picture_delay_us=" + std::to_string(pictures.delay_us) + display +
            " hardware=" + (video.HardwareActive() ? "yes" : "no") +
            " rtt_ms=" + std::to_string(stats.transport_rtt_ms) + " rtt_p95_ms=" + std::to_string(stats.transport_rtt_p95_ms) +
            " controller_changes=" + std::to_string(stats.gamepad_changes) +
            " controller_delay_us=" + std::to_string(stats.input_delay_us) +
            " controller_delay_max_us=" + std::to_string(stats.input_delay_max_us));
        if (const auto error = session.Error(); !error.empty())
            throw std::runtime_error(error);
    }
}

} // namespace lunaone::apple
