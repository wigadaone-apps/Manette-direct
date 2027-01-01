// SPDX-License-Identifier: GPL-3.0-only
// Manette Directe, 2027-01-01.

#include "router_timer.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <random>
#include <vector>

namespace lunaone::apple
{
namespace
{
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

// An echo request: type, code, checksum, identifier, sequence.
struct Echo
{
    std::uint8_t type = 8, code = 0;
    std::uint16_t checksum = 0, identifier = 0, sequence = 0;
};
static_assert(sizeof(Echo) == 8);

std::uint16_t Checksum(const Echo& echo)
{
    std::uint16_t words[4];
    std::memcpy(words, &echo, sizeof words);
    std::uint32_t sum = 0;
    for (const auto word : words) sum += word;
    sum = (sum >> 16) + (sum & 0xffff);
    sum += sum >> 16;
    return static_cast<std::uint16_t>(~sum);
}

// Skips an IPv4 header; nothing when there is none whole.
const std::uint8_t* Payload(const std::uint8_t* packet, std::size_t size, std::size_t& left)
{
    if (size < 20 || packet[0] >> 4 != 4) return nullptr;
    const std::size_t header = (packet[0] & 0x0f) * 4u;
    if (header < 20 || size < header + sizeof(Echo)) return nullptr;
    left = size - header;
    return packet + header;
}

// The probe this answers, when it went no further than the first router.
bool Answers(const std::uint8_t* packet, std::size_t size, const Echo& sent)
{
    constexpr std::uint8_t kTimeExceeded = 11, kEchoReply = 0;
    std::size_t left = 0;
    const auto* const icmp = Payload(packet, size, left);
    if (!icmp) return false;
    Echo echo;
    if (icmp[0] == kTimeExceeded)
    {
        std::size_t rest = 0;
        const auto* const quoted = Payload(icmp + sizeof(Echo), left - sizeof(Echo), rest);
        if (!quoted) return false;
        std::memcpy(&echo, quoted, sizeof echo);
    }
    else if (icmp[0] == kEchoReply) std::memcpy(&echo, icmp, sizeof echo);
    else return false;
    return echo.identifier == sent.identifier && echo.sequence == sent.sequence;
}
} // namespace

RouterTimer::RouterTimer() : thread_([this] { Run(); }) {}

RouterTimer::~RouterTimer()
{
    {
        std::lock_guard lock(mutex_);
        over_ = true;
    }
    changed_.notify_all();
    thread_.join();
}

void RouterTimer::Measure(bool on, const std::string& server)
{
    std::lock_guard lock(mutex_);
    if (on == on_ && (!on || server == server_)) return;
    on_ = on;
    server_ = server;
    changed_.notify_all();
}

RouterTimer::Trips RouterTimer::Last() const
{
    std::lock_guard lock(mutex_);
    const auto known = std::min(count_, times_.size());
    if (known == 0) return {};
    std::vector<double> sorted(times_.begin(), times_.begin() + static_cast<std::ptrdiff_t>(known));
    std::ranges::sort(sorted);
    return {sorted.front(), sorted[known / 2], sorted.back()};
}

void RouterTimer::Run()
{
#if defined(__APPLE__)
    pthread_setname_np("app.manettedirecte.box");
#endif
    const int probe = socket(AF_INET, SOCK_DGRAM, IPPROTO_ICMP);
    if (probe < 0) return;
    const int one = 1;
    setsockopt(probe, IPPROTO_IP, IP_TTL, &one, sizeof one);
    const timeval patience {0, 100'000};
    setsockopt(probe, SOL_SOCKET, SO_RCVTIMEO, &patience, sizeof patience);
    Echo echo;
    echo.identifier = static_cast<std::uint16_t>(std::random_device {}());
    std::unique_lock lock(mutex_);
    while (!over_)
    {
        if (!on_)
        {
            changed_.wait(lock);
            continue;
        }
        sockaddr_in to {};
        to.sin_family = AF_INET;
        // An address kept for documentation, which leads nowhere.
        if (inet_pton(AF_INET, server_.c_str(), &to.sin_addr) != 1) inet_pton(AF_INET, "192.0.2.1", &to.sin_addr);
        lock.unlock();
        ++echo.sequence;
        echo.checksum = 0;
        echo.checksum = Checksum(echo);
        const auto sent = Clock::now();
        double took = -1;
        if (sendto(probe, &echo, sizeof echo, 0, reinterpret_cast<const sockaddr*>(&to), sizeof to) == sizeof echo)
            while (took < 0 && Clock::now() - sent < 700ms)
            {
                std::uint8_t packet[256];
                const auto size = recv(probe, packet, sizeof packet, 0);
                if (size > 0 && Answers(packet, static_cast<std::size_t>(size), echo))
                    took = std::chrono::duration<double, std::milli>(Clock::now() - sent).count();
            }
        lock.lock();
        if (took >= 0) times_[count_++ % times_.size()] = took;
        changed_.wait_until(lock, sent + 1s, [&] { return over_; });
    }
    lock.unlock();
    close(probe);
}
} // namespace lunaone::apple
