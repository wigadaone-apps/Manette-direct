// SPDX-License-Identifier: GPL-3.0-only
// A whole game on a real Mac, without Amazon: the app's own player in its own
// window, the stand-in for Luna (fausse_luna.hpp) sending a real H.264 video 60
// times a second. Twice, in full screen then in the window, to see that
// everything comes back in place.
//
//   partie <folder for the pictures>
//
// With « manette », a virtual controller that macOS takes for a real one plays
// too, and the way from it to the server is measured. macOS only allows that to
// a program signed with a paid developer account and the right in
// manette_virtuelle.plist.

#include "../fausse_luna.hpp"
#include "manette_virtuelle.hpp"

#include "core/i18n.hpp"
#include "core/playback_preferences.hpp"
#include "core/runtime_journal.hpp"
#include "macos_player.hpp"
#include "macos_window.hpp"
#include "playback_support.hpp"
#include "router_timer.hpp"

#import <AppKit/AppKit.h>
#import <GameController/GameController.h>
#import <VideoToolbox/VideoToolbox.h>

#include <sys/resource.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace
{
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

// Colour bars, a white square that goes round once a second and, below, noise
// that no coder can shrink: as heavy as a busy game. Limited range, BT.709.
CVPixelBufferRef Picture(int width, int height, double turn)
{
    NSDictionary* attributes = @{(__bridge id)kCVPixelBufferIOSurfacePropertiesKey : @{}};
    CVPixelBufferRef picture = nullptr;
    CVPixelBufferCreate(nullptr, width, height, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
                        (__bridge CFDictionaryRef)attributes, &picture);
    CVBufferSetAttachment(picture, kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
    CVBufferSetAttachment(picture, kCVImageBufferColorPrimariesKey, kCVImageBufferColorPrimaries_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
    CVBufferSetAttachment(picture, kCVImageBufferTransferFunctionKey, kCVImageBufferTransferFunction_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
    // White, yellow, cyan, green, magenta, red, blue, black at 75 %.
    static const std::uint8_t bars[8][3] = {{180, 128, 128}, {168, 44, 136}, {145, 147, 44}, {133, 63, 52},
                                            {63, 193, 204}, {51, 109, 212}, {28, 212, 120}, {16, 128, 128}};
    CVPixelBufferLockBaseAddress(picture, 0);
    auto* luma = static_cast<std::uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(picture, 0));
    auto* chroma = static_cast<std::uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(picture, 1));
    const auto luma_row = CVPixelBufferGetBytesPerRowOfPlane(picture, 0), chroma_row = CVPixelBufferGetBytesPerRowOfPlane(picture, 1);
    const int side = height / 6;
    const int left = static_cast<int>((width - side) * (.5 + .5 * std::sin(turn * 2 * M_PI)));
    const int top = static_cast<int>((height - side) * (.5 + .5 * std::cos(turn * 2 * M_PI)));
    std::uint32_t noise = static_cast<std::uint32_t>(turn * 1000) * 2654435761u + 1;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
        {
            const bool square = x >= left && x < left + side && y >= top && y < top + side;
            const auto* bar = bars[x * 8 / width];
            luma[y * luma_row + x] = square ? 235 : bar[0];
            if (!square && y > height * 3 / 4)
            {
                noise ^= noise << 13, noise ^= noise >> 17, noise ^= noise << 5;
                luma[y * luma_row + x] = static_cast<std::uint8_t>(40 + (noise >> 24) * 3 / 5);
            }
            if (!(x & 1) && !(y & 1))
            {
                chroma[y / 2 * chroma_row + x] = square ? 128 : bar[1];
                chroma[y / 2 * chroma_row + x + 1] = square ? 128 : bar[2];
            }
        }
    CVPixelBufferUnlockBaseAddress(picture, 0);
    return picture;
}

std::vector<std::uint8_t> AnnexB(CMSampleBufferRef sample, bool key)
{
    constexpr std::uint8_t start[] = {0, 0, 0, 1};
    std::vector<std::uint8_t> coded;
    if (key)
        for (std::size_t i = 0; i < 2; ++i)
        {
            const std::uint8_t* set = nullptr;
            std::size_t size = 0;
            if (CMVideoFormatDescriptionGetH264ParameterSetAtIndex(CMSampleBufferGetFormatDescription(sample), i, &set, &size,
                                                                   nullptr, nullptr) != noErr)
                continue;
            coded.insert(coded.end(), start, start + 4);
            coded.insert(coded.end(), set, set + size);
        }
    CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sample);
    std::vector<std::uint8_t> bytes(CMBlockBufferGetDataLength(block));
    CMBlockBufferCopyDataBytes(block, 0, bytes.size(), bytes.data());
    for (std::size_t at = 0; at + 4 <= bytes.size();)
    {
        const std::size_t size = bytes[at] << 24 | bytes[at + 1] << 16 | bytes[at + 2] << 8 | bytes[at + 3];
        coded.insert(coded.end(), start, start + 4);
        coded.insert(coded.end(), bytes.begin() + at + 4, bytes.begin() + std::min(bytes.size(), at + 4 + size));
        at += 4 + size;
    }
    return coded;
}

// Two seconds of video, coded ahead: only the app's own work counts afterwards.
std::vector<std::vector<std::uint8_t>> Film(int width, int height)
{
    constexpr int kPictures = 120;
    std::vector<std::vector<std::uint8_t>> film(kPictures);
    VTCompressionSessionRef session = nullptr;
    if (VTCompressionSessionCreate(nullptr, width, height, kCMVideoCodecType_H264, nullptr, nullptr, nullptr, nullptr, nullptr,
                                   &session) != noErr)
        throw std::runtime_error("encodeur H.264 indisponible");
    const auto set = [&](CFStringRef key, id value) { VTSessionSetProperty(session, key, (__bridge CFTypeRef)value); };
    set(kVTCompressionPropertyKey_AllowFrameReordering, @NO);
    set(kVTCompressionPropertyKey_ProfileLevel, (__bridge id)kVTProfileLevel_H264_High_AutoLevel);
    set(kVTCompressionPropertyKey_AverageBitRate, @(20'000'000));
    set(kVTCompressionPropertyKey_ExpectedFrameRate, @60);
    set(kVTCompressionPropertyKey_MaxKeyFrameInterval, @(kPictures));
    set(kVTCompressionPropertyKey_ColorPrimaries, (__bridge id)kCVImageBufferColorPrimaries_ITU_R_709_2);
    set(kVTCompressionPropertyKey_TransferFunction, (__bridge id)kCVImageBufferTransferFunction_ITU_R_709_2);
    set(kVTCompressionPropertyKey_YCbCrMatrix, (__bridge id)kCVImageBufferYCbCrMatrix_ITU_R_709_2);
    auto* const pictures = film.data();
    for (int i = 0; i < kPictures; ++i)
    {
        CVPixelBufferRef picture = Picture(width, height, static_cast<double>(i) / 60);
        NSDictionary* first = i ? nil : @{(__bridge id)kVTEncodeFrameOptionKey_ForceKeyFrame : @YES};
        VTCompressionSessionEncodeFrameWithOutputHandler(session, picture, CMTimeMake(i, 60), kCMTimeInvalid,
            (__bridge CFDictionaryRef)first, nullptr, ^(OSStatus status, VTEncodeInfoFlags, CMSampleBufferRef sample) {
                if (status != noErr || !sample) return;
                NSArray* marks = (__bridge NSArray*)CMSampleBufferGetSampleAttachmentsArray(sample, false);
                const bool key = ![marks.firstObject[(__bridge id)kCMSampleAttachmentKey_NotSync] boolValue];
                pictures[i] = AnnexB(sample, key);
            });
        CVPixelBufferRelease(picture);
    }
    VTCompressionSessionCompleteFrames(session, kCMTimeInvalid);
    VTCompressionSessionInvalidate(session);
    CFRelease(session);
    std::size_t bytes = 0;
    for (const auto& picture : film) bytes += picture.size();
    std::printf("Film : %dx%d, %zu images, %zu Ko chacune en moyenne\n", width, height, film.size(), bytes / film.size() / 1024);
    return film;
}

// The queue first, as Amazon makes players wait, so that the launch screen shows.
class SlowLuna final : public lunanx::luna::LunaClient
{
  public:
    SlowLuna(fausse_luna::Server& server, std::chrono::milliseconds wait)
        : LunaClient(lunanx::luna::CookieJar {}), luna_(server), ready_(Clock::now() + wait) {}
    lunanx::luna::Game FetchGameDetail(const lunanx::luna::Game& game) const override { return game; }
    std::vector<lunanx::luna::Region> MeasureRegions() const override { return {}; }
    bool IsPinChallengeRequired() const override { return false; }
    std::string CreateGameSessionJob(const lunanx::luna::Game& game, const std::string& offer, const std::vector<std::string>& a,
                                     const std::vector<lunanx::luna::Region>& b, const std::string& c,
                                     const std::string& d) const override
    {
        return luna_.CreateGameSessionJob(game, offer, a, b, c, d);
    }
    lunanx::luna::SessionJob GetGameSessionJob(const std::string& job) const override
    {
        if (Clock::now() >= ready_) return luna_.GetGameSessionJob(job);
        lunanx::luna::SessionJob waiting;
        waiting.job_id = job;
        waiting.retry_after_ms = 500;
        return waiting;
    }
    void CancelGameSessionJob(const std::string&) const override {}
    void TerminateGameSession(const std::string&) const override { ended_ = true; }
    bool Ended() const { return ended_; }

  private:
    fausse_luna::Luna luna_;
    const Clock::time_point ready_;
    mutable std::atomic<bool> ended_ {false};
};

void OnMain(void (^work)(void)) { dispatch_sync(dispatch_get_main_queue(), work); }

struct Delays
{
    int count = 0, lost = 0;
    double mean = 0, high = 0, worst = 0;
};

Delays Measure(essai::VirtualPad& pad, fausse_luna::Server& server, int presses)
{
    std::mt19937 random(3);
    std::uniform_int_distribution<int> pause(6000, 30000);
    std::vector<double> delays;
    Delays result;
    for (int i = 0; i < presses; ++i)
    {
        std::this_thread::sleep_for(std::chrono::microseconds(pause(random)));
        const auto pressed = Clock::now();
        pad.Press(i % 2 ? 0 : essai::kA);
        Clock::time_point arrived;
        if (server.WaitFor(i % 2 ? 0 : lunanx::input::kA, arrived))
            delays.push_back(std::chrono::duration<double, std::milli>(arrived - pressed).count());
        else
            ++result.lost;
    }
    if (delays.empty()) return result;
    std::ranges::sort(delays);
    result.count = static_cast<int>(delays.size());
    for (const double delay : delays) result.mean += delay / result.count;
    result.high = delays[delays.size() * 95 / 100];
    result.worst = delays.back();
    return result;
}

double ProcessorSeconds()
{
    rusage used {};
    getrusage(RUSAGE_SELF, &used);
    return used.ru_utime.tv_sec + used.ru_stime.tv_sec + (used.ru_utime.tv_usec + used.ru_stime.tv_usec) / 1e6;
}

int failures = 0;
void Check(bool right, const char* what)
{
    std::printf("%s %s\n", right ? "  oui :" : "  NON :", what);
    if (!right) ++failures;
}
} // namespace

int main(int count, char** arguments)
{
    @autoreleasepool
    {
        setvbuf(stdout, nullptr, _IOLBF, 0);
        const std::string folder = count > 1 ? arguments[1] : ".";
        const bool with_pad = count > 2 && std::string(arguments[2]) == "manette";
        std::filesystem::create_directories(folder);
        const auto data = std::filesystem::absolute(folder) / "donnees";
        setenv("MANETTE_DATA_DIR", data.c_str(), 1);
        const auto picture = [&](const std::string& name) {
            const auto path = folder + "/" + name + ".png";
            std::system(("/usr/sbin/screencapture -x '" + path + "'").c_str());
        };

        lunanx::SetUiLanguage("fr");
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        [NSApp finishLaunching];
        GCController.shouldMonitorBackgroundEvents = YES;
        auto window = [[LunaWindow alloc] initWithContentRect:NSMakeRect(0, 0, 1280, 720)
            styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable
              backing:NSBackingStoreBuffered defer:NO];
        window.title = @"Bibliothèque";
        window.releasedWhenClosed = NO;
        auto library = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 1280, 720)];
        window.contentView = library;
        [window center];
        [window makeKeyAndOrderFront:nil];
        [NSApp activateIgnoringOtherApps:YES];
        std::printf("Écran : %.0f x %.0f, %ld images par seconde\n", window.screen.frame.size.width, window.screen.frame.size.height,
                    (long)window.screen.maximumFramesPerSecond);

        std::unique_ptr<essai::VirtualPad> pad;
        if (with_pad)
        {
            pad = std::make_unique<essai::VirtualPad>(@"8BitDo Ultimate 3 Controller", 0x2dc8, 0x202f);
            if (!*pad) pad.reset();
            std::printf("Manette virtuelle : %s\n", pad ? "branchée" : "refusée par macOS");
            [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:2]];
            for (GCController* controller in GCController.controllers)
                std::printf("  vue par macOS : %s, catégorie %s, %s\n", controller.vendorName.UTF8String,
                            controller.productCategory.UTF8String, controller.extendedGamepad ? "complète" : "incomplète");
        }

        {
            // The first router answers a ping that may go no further.
            lunaone::apple::RouterTimer router;
            router.Measure(true, "1.1.1.1");
            std::this_thread::sleep_for(3200ms);
            std::printf("Aller-retour jusqu'à la box : %.2f ms\n", router.Last().usual);
        }
        const auto film = Film(1920, 1080);
        // Twice: as the app reads controllers by itself, then from their reports.
        for (const bool direct : {false, true})
        {
            std::printf("\n== Partie %s\n", direct ? "2, lecture directe de la manette" : "1, lecture automatique");
            // This Mac has no real screen: macOS never says when a picture showed.
            // The answers of a screen are made up, the rest is real. The second one
            // says nothing once the pictures go at their own time.
            setenv("MANETTE_ESSAI_ECRAN", direct ? "muet" : "1", 1);
            auto preferences = lunanx::LoadPlaybackPreferences();
            preferences.direct_controller = direct;
            // The second one in the window.
            preferences.fullscreen = !direct;
            // The measures, without a controller to ask for them: on three lines on
            // this Mac's high screen, on one in the black bar of a 16:10 window.
            preferences.diagnostics = true;
            if (direct)
            {
                [window setContentSize:NSMakeSize(1000, 640)];
                [window center];
            }
            lunanx::SavePlaybackPreferences(preferences);
            fausse_luna::Server server;
            SlowLuna client(server, direct ? 0ms : 4000ms);
            std::atomic<bool> filming {false};
            server.pictures = [&, next = Clock::time_point {}, index = std::size_t {0}]() mutable -> std::vector<std::uint8_t> {
                const auto now = Clock::now();
                if (next == Clock::time_point {}) next = now;
                if (now < next) return {};
                // A network that is never quite regular.
                next = std::max(next + 16'667us, now - 16ms);
                filming = true;
                return film[index++ % film.size()];
            };
            lunanx::luna::Game game;
            game.title = game.game_id = "Partie d’essai";
            game.play_token = "jeton";

            Delays delays;
            double used = 0;
            std::thread player([&] {
                if (!direct)
                {
                    std::this_thread::sleep_for(3s);
                    picture("1-lancement");
                }
                for (const auto until = Clock::now() + 30s; !filming && Clock::now() < until;) std::this_thread::sleep_for(20ms);
                std::this_thread::sleep_for(3s);
                const auto from = Clock::now();
                const double before = ProcessorSeconds();
                if (pad && server.Connected()) delays = Measure(*pad, server, 300);
                else std::this_thread::sleep_for(5s);
                used = (ProcessorSeconds() - before) / std::chrono::duration<double>(Clock::now() - from).count();
                if (pad)
                {
                    // The measures on the screen.
                    pad->Press(essai::kLB | essai::kRB | essai::kView);
                    std::this_thread::sleep_for(300ms);
                    pad->Press(0);
                    std::this_thread::sleep_for(1500ms);
                }
                picture(direct ? "3-jeu-fenetre" : "2-jeu-plein-ecran");
                server.SendRumble(200, 90);
                std::this_thread::sleep_for(300ms);
                server.SendRumble(0, 0);
                if (pad)
                {
                    pad->Press(essai::kView | essai::kMenu);
                    const auto held = Clock::now();
                    while (lunaone::apple::Playing() && Clock::now() - held < 8s) std::this_thread::sleep_for(20ms);
                    Check(!lunaone::apple::Playing(), "View + Menu tenus quittent la partie");
                    pad->Press(0);
                }
                // ⌘Q, sinon.
                if (lunaone::apple::Playing()) OnMain(^{ lunaone::apple::LeaveGame(); });
            });
            std::string error;
            try { lunaone::apple::Play(client, game, window); }
            catch (const std::exception& problem) { error = problem.what(); }
            player.join();
            server.Stop();
            if (!error.empty()) std::printf("Erreur : %s\n", error.c_str());
            if (delays.count)
                std::printf("De la manette au serveur : %.2f ms en moyenne, %.2f au pire de 95 %%, %.2f au pire (%d appuis, %d perdus)\n",
                            delays.mean, delays.high, delays.worst, delays.count, delays.lost);
            std::printf("Processeur pendant la partie : %.0f %% d'un cœur\n", used * 100);
            Check(error.empty(), "la partie se termine sans erreur");
            Check(filming, "la vidéo est arrivée");
            Check(!pad || (delays.count > 290 && delays.lost == 0), "chaque appui est arrivé");
            Check(client.Ended(), "la session est fermée chez Luna");
            Check(window.contentView == library && [window.title isEqualToString:@"Bibliothèque"], "la bibliothèque est revenue");
            [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:3]];
            Check(!window.fullscreen && !(window.styleMask & NSWindowStyleMaskFullScreen), "la fenêtre est revenue");
        }
        pad.reset();

        std::printf("\n== Journal\n");
        std::string line;
        int games = 0, details = 0;
        for (std::ifstream journal(lunanx::RuntimeJournalPath()); std::getline(journal, line);)
        {
            std::printf("%s\n", line.c_str());
            details += line.find("event=details detail=draw ") != line.npos;
            if (line.find("playback") == line.npos || line.find("pictures=") == line.npos) continue;
            ++games;
            line.replace(line.find("detail="), 7, " ");
            const auto figure = [&](const std::string& name) {
                const auto at = line.find(" " + name + "=");
                return at == line.npos ? -1 : std::atoi(line.c_str() + at + name.size() + 2);
            };
            std::printf("Partie %d : %d images, %d sautées, de l'image reçue à l'écran %.1f ms dont décodage %.1f, remises à l'écran "
                        "%.3f ms après l'heure en moyenne, %.3f au pire\n", games, figure("pictures"), figure("skipped"),
                        figure("picture_delay_us") / 1000., figure("decode_us") / 1000., figure("late_us") / 1000.,
                        figure("latest_us") / 1000.);
            Check(figure("pictures") > 200, "les images s'affichent");
            Check(figure("timed") == 1, "elles vont à l'écran à leur heure");
            Check(figure("blind") == games - 1, games == 1 ? "l'écran dit quand il les montre" : "l'écran ne dit rien, et elles continuent");
            Check(figure("late_us") >= 0 && figure("late_us") < 500, "et l'heure est tenue");
        }
        Check(games == 2 && details == 2, "les deux parties sont au journal, avec leur détail");
        std::printf("%s\n", failures ? "ÉCHEC" : "TOUT EST BON");
        return failures ? 1 : 0;
    }
}
