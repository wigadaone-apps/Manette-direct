// SPDX-License-Identifier: GPL-3.0-only
// From a button to the network, for real: a game session of the app on one
// side, a stand-in for the game's server on the other, connected over WebRTC
// (ICE, DTLS, SCTP) on this computer. The server streams a 1080p60-like video
// while the controller moves, and notes when each press reaches it.

#include "core/playback_preferences.hpp"
#include "luna/luna_client.hpp"
#include "webrtc/luna_stream_session.hpp"

#include "peer_connection.h"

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

std::uint64_t Varint(const std::uint8_t* data, std::size_t size, std::size_t& at)
{
    std::uint64_t value = 0;
    for (int shift = 0; at < size && shift < 64; shift += 7)
    {
        const auto byte = data[at++];
        value |= static_cast<std::uint64_t>(byte & 0x7f) << shift;
        if (!(byte & 0x80)) break;
    }
    return value;
}

// The buttons of a controller report (field 104, then 3), or -1.
int Buttons(const std::uint8_t* data, std::size_t size)
{
    std::size_t at = 0;
    if (Varint(data, size, at) != (104 << 3 | 2)) return -1;
    const auto end = std::min<std::size_t>(size, at + Varint(data, size, at));
    int buttons = 0;
    while (at < end)
    {
        const auto key = Varint(data, end, at);
        if ((key & 7) == 2) at += Varint(data, end, at);
        else if (const auto value = Varint(data, end, at); key >> 3 == 3) buttons = static_cast<int>(value);
    }
    return buttons;
}

// Both ends are this computer: every candidate becomes 127.0.0.1, whatever
// network it has, or none.
std::string OnThisComputer(const std::string& description)
{
    std::istringstream lines(description);
    std::string result;
    for (std::string line; std::getline(lines, line);)
    {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.starts_with("a=candidate:"))
        {
            // foundation, component, transport, priority, address, port…
            std::size_t from = 0;
            for (int i = 0; i < 4 && from != std::string::npos; ++i) from = line.find(' ', from + 1);
            const auto to = from == std::string::npos ? from : line.find(' ', from + 1);
            if (to != std::string::npos) line.replace(from + 1, to - from - 1, "127.0.0.1");
        }
        result += line + "\r\n";
    }
    return result;
}

class Server
{
  public:
    std::string Answer(const std::string& offer)
    {
        PeerConfiguration config {};
        config.video_codec = CODEC_H264;
        config.audio_codec = CODEC_OPUS;
        config.datachannel = DATA_CHANNEL_BINARY;
        config.user_data = this;
        peer_ = peer_connection_create(&config);
        assert(peer_);
        peer_connection_ondatachannel(peer_, Message, nullptr, nullptr);
        peer_connection_set_remote_description(peer_, offer.c_str(), SDP_TYPE_OFFER);
        const char* answer = peer_connection_create_answer(peer_);
        assert(answer);
        return answer;
    }

    // Once the session has the answer: the library looks for the other end for
    // a second at most.
    void Start()
    {
        if (!thread_.joinable()) thread_ = std::thread([this] { Loop(); });
    }

    void Stop()
    {
        stop_ = true;
        if (thread_.joinable()) thread_.join();
        if (!peer_) return;
        peer_connection_close(peer_);
        peer_connection_destroy(peer_);
        peer_ = nullptr;
    }

    // When a report with these buttons first came, after `since`.
    bool WaitFor(int buttons, Clock::time_point& at)
    {
        std::unique_lock lock(mutex_);
        if (!arrived_.wait_for(lock, 2s, [&] { return buttons_ == buttons; })) return false;
        at = at_;
        return true;
    }

    bool Connected() const { return peer_ && ready_.load(); }
    void SendRumble(std::uint8_t heavy, std::uint8_t light) { rumble_.store(heavy << 8 | light | 0x10000); }
    std::atomic<bool> video {false};

  private:
    static void Message(char* data, std::size_t size, void* context, std::uint16_t channel)
    {
        auto& self = *static_cast<Server*>(context);
        if (channel != 1 || !data) return;
        const int buttons = Buttons(reinterpret_cast<const std::uint8_t*>(data), size);
        if (buttons < 0) return;
        const auto now = Clock::now();
        self.ready_ = true;
        std::lock_guard lock(self.mutex_);
        // Each state is sent three times: the first one counts.
        if (self.buttons_ == buttons) return;
        self.buttons_ = buttons;
        self.at_ = now;
        self.arrived_.notify_all();
    }

    void Loop()
    {
        // 45 KB a picture, 60 times a second: about 22 Mbit/s.
        std::mt19937 random(7);
        std::vector<std::uint8_t> picture(45'000);
        for (auto& byte : picture) byte = static_cast<std::uint8_t>(1 + random() % 255);
        picture[0] = picture[1] = picture[2] = 0;
        picture[3] = 1;
        picture[4] = 0x65;
        auto next = Clock::now();
        while (!stop_)
        {
            peer_connection_loop(peer_);
            while (peer_connection_loop_nonblocking(peer_) > 0) {}
            if (const int rumble = rumble_.exchange(0))
            {
                // 16 bytes of header, then field 60 { 2: sequence, 3: heavy, 4: light }.
                std::uint8_t message[32] {};
                std::size_t size = 16;
                const int heavy = rumble >> 8 & 255, light = rumble & 255;
                const auto put = [&](int value) {
                    if (value >= 128) message[size++] = static_cast<std::uint8_t>(value | 128);
                    message[size++] = static_cast<std::uint8_t>(value >= 128 ? value >> 7 : value);
                };
                put(60 << 3 | 2);
                const auto length = size++;
                put(2 << 3); put(1);
                put(3 << 3); put(heavy);
                put(4 << 3); put(light);
                message[length] = static_cast<std::uint8_t>(size - length - 1);
                peer_connection_datachannel_send_binary_sid(peer_, reinterpret_cast<char*>(message), size, 1);
            }
            if (video && Clock::now() >= next && peer_connection_get_state(peer_) == PEER_CONNECTION_COMPLETED)
            {
                next = std::max(next + 16'667us, Clock::now() - 16ms);
                peer_connection_send_video(peer_, picture.data(), picture.size());
            }
        }
    }

    PeerConnection* peer_ = nullptr;
    std::thread thread_;
    std::atomic<bool> stop_ {false}, ready_ {false};
    std::atomic<int> rumble_ {0};
    std::mutex mutex_;
    std::condition_variable arrived_;
    int buttons_ = -1;
    Clock::time_point at_ {};
};

class Luna final : public luna::LunaClient
{
  public:
    explicit Luna(Server& server) : LunaClient(luna::CookieJar {}), server_(server) {}
    luna::Game FetchGameDetail(const luna::Game& game) const override { return game; }
    std::vector<luna::Region> MeasureRegions() const override { return {}; }
    bool IsPinChallengeRequired() const override { return false; }
    std::string CreateGameSessionJob(const luna::Game&, const std::string& offer, const std::vector<std::string>&,
                                     const std::vector<luna::Region>&, const std::string&,
                                     const std::string&) const override
    {
        answer_ = OnThisComputer(server_.Answer(OnThisComputer(offer)));
        return "job";
    }
    luna::SessionJob GetGameSessionJob(const std::string& job) const override
    {
        server_.Start();
        luna::SessionJob result;
        result.job_id = job;
        result.status = luna::SessionJobStatus::Ready;
        result.session_id = "session";
        result.region = "ici";
        result.answer_sdp = answer_;
        return result;
    }
    void CancelGameSessionJob(const std::string&) const override {}
    void TerminateGameSession(const std::string&) const override {}

  private:
    Server& server_;
    mutable std::string answer_;
};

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
