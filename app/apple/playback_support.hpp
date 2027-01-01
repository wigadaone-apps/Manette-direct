// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "input/controller_labels.hpp"
#include "input/luna_input_encoder.hpp"

#import <Foundation/Foundation.h>
#import <GameController/GameController.h>
#import <Network/Network.h>

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace lunaone::apple
{

lunanx::input::GamepadState ReadGamepad(GCExtendedGamepad* pad);
GCController* ActiveGamepad();
// The controller in hand as the library reads it, whichever way it is read:
// by Game Controller, or from its own reports (hid_gamepads.hpp).
struct PadInHand
{
    lunanx::input::GamepadState state;
    lunanx::input::ControllerFamily family = lunanx::input::ControllerFamily::Xbox;
};
std::optional<PadInHand> ReadPadInHand();
// The « Lecture de la manette » setting, applied.
void ApplyControllerAccess(bool direct);
// Xbox, PlayStation or Nintendo, for the button names shown on screen.
lunanx::input::ControllerFamily ControllerFamilyOf(GCController* controller);
// The label printed on a button of this controller ("A", "✕", "B"…), as
// GameController reports it, or the family's name for that position.
std::string ButtonLabel(GCController* controller, lunanx::input::PadButton button);

// Delivers each controller change as it happens, from Game Controller's handler
// queue or from the controller's own reports, instead of waiting for a timer.
// All states, including the released state when the controller goes away, reach
// the sink in order on one serial high-priority queue.
//
// While it lives, the buttons macOS keeps for itself (Home, View, Menu: the game
// overlay, screenshots) go to the game alone, and without the delay macOS
// otherwise adds to tell its gestures apart.
class GamepadFeed
{
  public:
    using Sink = std::function<void(std::size_t, std::optional<lunanx::input::GamepadState>)>;
    explicit GamepadFeed(Sink sink);
    ~GamepadFeed();
    GamepadFeed(const GamepadFeed&) = delete;
    GamepadFeed& operator=(const GamepadFeed&) = delete;

    // Main thread, now and then: notices the controllers that come and go. Each
    // connected one keeps its player's slot.
    void Follow();
    bool Connected() const;
    // The first player's: nil for none, or one read from its own reports.
    GCController* First() const { return slots_[0].controller; }
    lunanx::input::ControllerFamily Family() const;

  private:
    struct Slot
    {
        GCController* controller = nil;
        dispatch_queue_t previous_queue = nil;
        int hid = 0;
        std::string hid_name;
        bool Free() const { return !controller && !hid; }
    };
    void Attach(std::size_t slot, GCController* controller);
    void Detach(std::size_t slot);

    struct Delivery;
    std::shared_ptr<Delivery> delivery_;
    dispatch_queue_t queue_;
    std::array<Slot, lunanx::input::kMaxGamepads> slots_ {};
};
void FetchLaunchCover(const std::string& address, void (^completion)(NSData*));

class NetworkStatus
{
  public:
    NetworkStatus();
    ~NetworkStatus();
    std::string Label() const;
    // The same, with what is known of the Wi-Fi ("Wi-Fi 5 GHz canal 44, −52 dBm"),
    // asked in the background, every few seconds at most; and AirDrop when it
    // uses the same radio, which then leaves the game's channel again and again.
    std::string Detail();
    bool OnWifi() const { return transport_->load() == 2; }

  private:
    nw_path_monitor_t monitor_;
    std::shared_ptr<std::atomic_int> transport_;
    struct Wifi;
    std::shared_ptr<Wifi> wifi_;
};

int SystemBatteryPercent();

} // namespace lunaone::apple
