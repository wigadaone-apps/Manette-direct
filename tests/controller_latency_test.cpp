// SPDX-License-Identifier: GPL-3.0-only
// From a button to the network, for real: a game session of the app on one
// side, a stand-in for the game's server on the other, connected over WebRTC
// (ICE, DTLS, SCTP) on this computer. The server streams a 1080p60-like video
// while the controller moves, and notes when each press reaches it.

#include "fausse_luna.hpp"
#include "webrtc/luna_stream_session.hpp"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace
{
using namespace lunanx;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

using fausse_luna::Luna;
using fausse_luna::Server;

double Milliseconds(Clock::duration time) { return std::chrono::duration<double, std::milli>(time).count(); }

struct Measure
{
    double mean = 0, high = 0, worst = 0;
};

// Presses at random moments, and the time each one takes to reach the server.
Measure Press(LunaStreamSession& session, Server& server, int presses)
{
    std::mt19937 random(11);
    std::uniform_int_distribution<int> pause(4000, 21000);
    std::vector<double> delays;
    for (int i = 0; i < presses; ++i)
    {
        std::this_thread::sleep_for(std::chrono::microseconds(pause(random)));
        input::GamepadState state;
        state.buttons = i % 2 ? 0 : input::kA;
        const auto pressed = Clock::now();
        session.SetGamepad(state);
        Clock::time_point arrived;
        if (!server.WaitFor(state.buttons, arrived))
        {
            std::fprintf(stderr, "appui %d jamais reçu\n", i);
            std::abort();
        }
        delays.push_back(Milliseconds(arrived - pressed));
    }
    std::ranges::sort(delays);
    Measure measure;
    for (const double delay : delays) measure.mean += delay / delays.size();
    measure.high = delays[delays.size() * 95 / 100];
    measure.worst = delays.back();
    return measure;
}
} // namespace

int main()
{
    const auto folder = std::filesystem::temp_directory_path() /
                        ("manette-latence-" + std::to_string(Clock::now().time_since_epoch().count()));
    setenv("MANETTE_DATA_DIR", folder.c_str(), 1);
    Server server;
    Luna client(server);
    std::atomic<int> pictures {0}, rumble {-1};
    luna::Game game;
    game.title = game.game_id = "Essai";
    game.play_token = "jeton";
    LunaStreamSession session(client, game, {
        [&](auto, auto) { ++pictures; return true; },
        [](auto, auto) {},
        [](const std::string& status) { std::fprintf(stderr, "%s\n", status.c_str()); },
        [&](std::uint8_t heavy, std::uint8_t light) { rumble = heavy << 8 | light; }});
    session.Start();
    session.SetGamepad({});
    for (const auto until = Clock::now() + 30s; !server.Connected();)
    {
        if (Clock::now() > until || session.Finished())
        {
            std::fprintf(stderr, "connexion impossible : %s\n", session.Error().c_str());
            std::_Exit(1);
        }
        std::this_thread::sleep_for(10ms);
    }
    std::this_thread::sleep_for(200ms);

    const auto quiet = Press(session, server, 300);
    server.video = true;
    std::this_thread::sleep_for(500ms);
    assert(pictures > 10);
    const auto playing = Press(session, server, 300);
    const auto stats = session.Stats();
    std::printf("Du bouton au serveur, sur cet ordinateur (ms) : au repos %.3f en moyenne, %.3f au pire de 95 %% ; "
                "avec l'image du jeu %.3f en moyenne, %.3f au pire de 95 %%, %.3f au pire. "
                "Temps passé dans l'appli : %d µs en moyenne.\n",
                quiet.mean, quiet.high, playing.mean, playing.high, playing.worst, stats.input_delay_us);

    // The game's rumble reaches the controller's side.
    server.SendRumble(200, 90);
    for (const auto until = Clock::now() + 2s; rumble == -1 && Clock::now() < until;) std::this_thread::sleep_for(5ms);
    std::printf("Vibration reçue : %d\n", rumble.load());
    assert(rumble == (200 << 8 | 90));

    // The session started the shared WebRTC library: the server leaves first.
    server.Stop();
    session.Stop();
    std::filesystem::remove_all(folder);
    // Well under the millisecond the loop used to wait; loose, for shared computers.
    if (std::getenv("MANETTE_LATENCE_LIBRE") == nullptr) assert(quiet.mean < 0.5 && playing.mean < 1.0);
    return 0;
}
