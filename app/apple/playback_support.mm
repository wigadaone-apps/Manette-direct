// SPDX-License-Identifier: GPL-3.0-only

#include "playback_support.hpp"
#include "hid_gamepads.hpp"
#include "core/i18n.hpp"
#include "ui/image_url_policy.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>

#if TARGET_OS_IOS
#import <CoreTelephony/CTTelephonyNetworkInfo.h>
#import <UIKit/UIKit.h>
#else
#import <CoreWLAN/CoreWLAN.h>
#import <IOKit/ps/IOPowerSources.h>
#import <IOKit/ps/IOPSKeys.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <net/if_dl.h>
#endif

namespace lunaone::apple
{
using namespace lunanx::input;

void FetchLaunchCover(const std::string& address, void (^completion)(NSData*))
{
    const auto resized = lunanx::ResizeAmazonImageUrl(address, 480);
    auto url = [NSURL URLWithString:[NSString stringWithUTF8String:resized.c_str()]];
    if (![url.scheme isEqualToString:@"https"] ||
        !([url.host hasSuffix:@".media-amazon.com"] || [url.host hasSuffix:@".images-amazon.com"]))
        return;
    static NSURLSession* assets = [] {
        auto settings = NSURLSessionConfiguration.ephemeralSessionConfiguration;
        settings.HTTPShouldSetCookies = NO;
        settings.timeoutIntervalForRequest = 6;
        return [NSURLSession sessionWithConfiguration:settings];
    }();
    [[assets dataTaskWithURL:url completionHandler:^(NSData* data, NSURLResponse* response, NSError* error) {
        if (error || data.length == 0 || data.length > 6 * 1024 * 1024 ||
            [(NSHTTPURLResponse*)response statusCode] != 200) return;
        dispatch_async(dispatch_get_main_queue(), ^{ completion(data); });
    }] resume];
}

struct NetworkStatus::Wifi
{
    std::mutex mutex;
    std::string detail;
    std::chrono::steady_clock::time_point asked {};
    // What the Apple devices around said to each other through this Mac's radio.
    std::uint64_t whispers = 0;
};

#if !TARGET_OS_IOS
namespace
{
// The packets AirDrop's own network interface has seen since the Mac started.
std::uint64_t AirDropPackets()
{
    ifaddrs* all = nullptr;
    if (getifaddrs(&all) != 0) return 0;
    std::uint64_t packets = 0;
    for (const auto* one = all; one; one = one->ifa_next)
        if (one->ifa_addr && one->ifa_addr->sa_family == AF_LINK && one->ifa_data && std::strcmp(one->ifa_name, "awdl0") == 0)
        {
            const auto* const data = static_cast<const if_data*>(one->ifa_data);
            packets = static_cast<std::uint64_t>(data->ifi_ipackets) + data->ifi_opackets;
        }
    freeifaddrs(all);
    return packets;
}
} // namespace
#endif

NetworkStatus::NetworkStatus()
    : monitor_(nw_path_monitor_create()), transport_(std::make_shared<std::atomic_int>(0)), wifi_(std::make_shared<Wifi>())
{
    const auto transport = transport_;
    nw_path_monitor_set_update_handler(monitor_, ^(nw_path_t path) {
        transport->store(nw_path_get_status(path) != nw_path_status_satisfied ? 0 :
            nw_path_uses_interface_type(path, nw_interface_type_wired) ? 1 :
            nw_path_uses_interface_type(path, nw_interface_type_wifi) ? 2 :
            nw_path_uses_interface_type(path, nw_interface_type_cellular) ? 3 : 0);
    });
    nw_path_monitor_set_queue(monitor_, dispatch_get_global_queue(QOS_CLASS_UTILITY, 0));
    nw_path_monitor_start(monitor_);
}

NetworkStatus::~NetworkStatus() { nw_path_monitor_cancel(monitor_); }

std::string NetworkStatus::Label() const
{
    switch (transport_->load())
    {
    case 1: return "LAN";
    case 2: return "Wi-Fi";
    case 3:
#if TARGET_OS_IOS
        {
            static CTTelephonyNetworkInfo* const phone = [CTTelephonyNetworkInfo new];
            NSString* service = phone.dataServiceIdentifier;
            NSString* technology = service ? phone.serviceCurrentRadioAccessTechnology[service] : nil;
            if ([technology isEqualToString:CTRadioAccessTechnologyNR] ||
                [technology isEqualToString:CTRadioAccessTechnologyNRNSA])
                return "5G";
        }
#endif
        return "Mobile";
    default: return {};
    }
}

std::string NetworkStatus::Detail()
{
#if !TARGET_OS_IOS
    if (transport_->load() == 2)
    {
        const auto wifi = wifi_;
        std::lock_guard lock(wifi->mutex);
        if (const auto now = std::chrono::steady_clock::now(); now - wifi->asked > std::chrono::seconds(5))
        {
            wifi->asked = now;
            dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
                CWInterface* const card = CWWiFiClient.sharedWiFiClient.interface;
                const auto band = card.wlanChannel ? card.wlanChannel.channelBand : kCWChannelBandUnknown;
                const long strength = card.rssiValue, channel = card.wlanChannel.channelNumber;
                const auto whispers = AirDropPackets();
                std::string detail;
                if (band == kCWChannelBand2GHz) detail = " 2.4 GHz";
                else if (band == kCWChannelBand5GHz) detail = " 5 GHz";
                else if (band == kCWChannelBand6GHz) detail = " 6 GHz";
                if (channel > 0) detail += " " + lunanx::TrFormat("canal {}", {std::to_string(channel)});
                if (strength < 0) detail += (detail.empty() ? " −" : ", −") + std::to_string(-strength) + " dBm";
                std::lock_guard answer(wifi->mutex);
                if (wifi->whispers && whispers > wifi->whispers + 2) detail += ", " + lunanx::Tr("AirDrop actif");
                wifi->whispers = whispers;
                wifi->detail = detail;
            });
        }
        return Label() + wifi->detail;
    }
#endif
    return Label();
}

int SystemBatteryPercent()
{
#if TARGET_OS_IOS
    auto device = UIDevice.currentDevice;
    device.batteryMonitoringEnabled = YES;
    return device.batteryLevel < 0 ? -1 : static_cast<int>(std::lround(device.batteryLevel * 100));
#else
    auto information = IOPSCopyPowerSourcesInfo();
    if (!information) return -1;
    auto list = IOPSCopyPowerSourcesList(information);
    int battery = -1;
    for (CFIndex index = 0; list && index < CFArrayGetCount(list); ++index)
    {
        NSDictionary* source = (__bridge NSDictionary*)IOPSGetPowerSourceDescription(information, CFArrayGetValueAtIndex(list, index));
        if (![source[@kIOPSTypeKey] isEqual:@kIOPSInternalBatteryType]) continue;
        const int maximum = [source[@kIOPSMaxCapacityKey] intValue];
        if (maximum > 0)
            battery = [source[@kIOPSCurrentCapacityKey] intValue] * 100 / maximum;
        break;
    }
    if (list) CFRelease(list);
    CFRelease(information);
    return battery;
#endif
}

GamepadState ReadGamepad(GCExtendedGamepad* pad)
{
    GamepadState out;
    const struct {
        GCControllerButtonInput* button;
        XInputButton mask;
    } buttons[] = {
        {pad.buttonA, kA}, {pad.buttonB, kB}, {pad.buttonX, kX}, {pad.buttonY, kY},
        {pad.dpad.up, kDpadUp}, {pad.dpad.down, kDpadDown},
        {pad.dpad.left, kDpadLeft}, {pad.dpad.right, kDpadRight},
        {pad.leftShoulder, kLeftShoulder}, {pad.rightShoulder, kRightShoulder},
        {pad.leftThumbstickButton, kLeftThumb}, {pad.rightThumbstickButton, kRightThumb},
        {pad.buttonMenu, kStart}, {pad.buttonOptions, kBack}, {pad.buttonHome, kGuide},
    };
    for (const auto& item : buttons)
        if (item.button.isPressed)
            out.buttons |= item.mask;
    out.left_x = AxisToXInput(pad.leftThumbstick.xAxis.value);
    out.left_y = AxisToXInput(pad.leftThumbstick.yAxis.value);
    out.right_x = AxisToXInput(pad.rightThumbstick.xAxis.value);
    out.right_y = AxisToXInput(pad.rightThumbstick.yAxis.value);
    out.left_trigger = static_cast<std::uint8_t>(std::lround(pad.leftTrigger.value * 255.0f));
    out.right_trigger = static_cast<std::uint8_t>(std::lround(pad.rightTrigger.value * 255.0f));
    return out;
}

struct GamepadFeed::Delivery
{
    GamepadFeed::Sink sink;
    std::atomic<bool> open {true};
    std::array<std::atomic<unsigned>, kMaxGamepads> generations {};
    // The slot of each controller read from its own reports, 0 for none.
    std::array<std::atomic<int>, kMaxGamepads> hid {};
};

namespace
{
std::atomic<bool> direct_reading {false};

// The controllers read from their own reports, unless there is none: a setting
// that finds nothing must not leave the player without a controller.
bool DirectOnly() { return direct_reading.load() && !HidGamepads::Shared().Connected().empty(); }

// The buttons of a controller that macOS uses too go to the game alone.
void SetSystemGestures(GCController* controller, bool enabled)
{
    for (GCControllerButtonInput* button in controller.physicalInputProfile.allButtons)
        if (button.boundToSystemGesture)
            button.preferredSystemGestureState = enabled ? GCSystemGestureStateEnabled : GCSystemGestureStateDisabled;
}
} // namespace

void ApplyControllerAccess(bool direct)
{
    direct_reading.store(direct);
    HidGamepads::Shared().ReadEvery(direct);
}

std::optional<PadInHand> ReadPadInHand()
{
    if (!DirectOnly())
        if (GCController* controller = ActiveGamepad())
            return PadInHand {ReadGamepad(controller.extendedGamepad), ControllerFamilyOf(controller)};
    auto& reader = HidGamepads::Shared();
    for (const auto& pad : reader.Connected())
        if (const auto state = reader.State(pad.id)) return PadInHand {*state, ControllerFamilyFromName(pad.name)};
    return std::nullopt;
}

GamepadFeed::GamepadFeed(Sink sink) : delivery_(std::make_shared<Delivery>())
{
    delivery_->sink = std::move(sink);
    const auto attributes = dispatch_queue_attr_make_with_qos_class(
        DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0);
    queue_ = dispatch_queue_create("app.manettedirecte.manette", attributes);
    const std::weak_ptr<Delivery> weak = delivery_;
    const auto queue = queue_;
    HidGamepads::Shared().Listen([weak, queue](int id, const GamepadState& state) {
        const auto delivery = weak.lock();
        if (!delivery) return;
        for (std::size_t slot = 0; slot < delivery->hid.size(); ++slot)
        {
            if (delivery->hid[slot].load() != id) continue;
            // A copy of its own for the block, which runs later.
            const GamepadState sent = state;
            const std::size_t player = slot;
            dispatch_async(queue, ^{
                if (delivery->open.load() && delivery->hid[player].load() == id) delivery->sink(player, sent);
            });
        }
    });
}

GamepadFeed::~GamepadFeed()
{
    HidGamepads::Shared().Listen({});
    delivery_->open.store(false);
    for (std::size_t slot = 0; slot < slots_.size(); ++slot) Detach(slot);
    // Let a handler already running finish before the sink's owner goes away.
    dispatch_sync(queue_, ^{});
}

void GamepadFeed::Detach(std::size_t slot)
{
    auto& entry = slots_[slot];
    if (entry.Free()) return;
    ++delivery_->generations[slot];
    delivery_->hid[slot].store(0);
    if (GCController* controller = entry.controller)
    {
        controller.extendedGamepad.valueChangedHandler = nil;
        controller.handlerQueue = entry.previous_queue ?: dispatch_get_main_queue();
        SetSystemGestures(controller, true);
    }
    entry = {};
    const std::weak_ptr<Delivery> weak = delivery_;
    dispatch_async(queue_, ^{
        if (const auto delivery = weak.lock(); delivery && delivery->open.load())
            delivery->sink(slot, std::nullopt);
    });
}

void GamepadFeed::Attach(std::size_t slot, GCController* controller)
{
    auto& entry = slots_[slot];
    entry.controller = controller;
    entry.previous_queue = controller.handlerQueue;
    controller.handlerQueue = queue_;
    SetSystemGestures(controller, false);
    const unsigned generation = ++delivery_->generations[slot];
    const std::weak_ptr<Delivery> weak = delivery_;
    controller.extendedGamepad.valueChangedHandler = ^(GCExtendedGamepad* gamepad, GCControllerElement*) {
        if (const auto delivery = weak.lock(); delivery && delivery->open.load() &&
            delivery->generations[slot].load() == generation)
            delivery->sink(slot, ReadGamepad(gamepad));
    };
    GCExtendedGamepad* pad = controller.extendedGamepad;
    dispatch_async(queue_, ^{
        if (const auto delivery = weak.lock(); delivery && delivery->open.load() &&
            delivery->generations[slot].load() == generation)
            delivery->sink(slot, ReadGamepad(pad));
    });
}

void GamepadFeed::Follow()
{
    auto& reader = HidGamepads::Shared();
    const auto pads = reader.Connected();
    const bool direct = direct_reading.load() && !pads.empty();
    NSArray<GCController*>* connected = direct ? @[] : GCController.controllers;
    for (std::size_t slot = 0; slot < slots_.size(); ++slot)
    {
        const auto& entry = slots_[slot];
        if (entry.controller && ![connected containsObject:entry.controller]) Detach(slot);
        else if (entry.hid && std::none_of(pads.begin(), pads.end(), [&](const auto& pad) { return pad.id == entry.hid; }))
            Detach(slot);
    }
    const auto free_slot = [&] {
        return static_cast<std::size_t>(
            std::find_if(slots_.begin(), slots_.end(), [](const Slot& slot) { return slot.Free(); }) - slots_.begin());
    };
    // The controller in hand comes first when the first slot is given, then
    // every one keeps its own until it goes.
    GCController* preferred = direct ? nil : ActiveGamepad();
    NSMutableArray<GCController*>* ordered = [NSMutableArray arrayWithArray:connected];
    if (preferred && [ordered containsObject:preferred])
    {
        [ordered removeObject:preferred];
        [ordered insertObject:preferred atIndex:0];
    }
    for (GCController* controller in ordered)
    {
        if (!controller.extendedGamepad ||
            std::any_of(slots_.begin(), slots_.end(), [&](const Slot& slot) { return slot.controller == controller; }))
            continue;
        const auto slot = free_slot();
        if (slot == slots_.size()) break;
        Attach(slot, controller);
    }
    for (const auto& pad : pads)
    {
        if (std::any_of(slots_.begin(), slots_.end(), [&](const Slot& slot) { return slot.hid == pad.id; })) continue;
        const auto slot = free_slot();
        if (slot == slots_.size()) break;
        slots_[slot].hid = pad.id;
        slots_[slot].hid_name = pad.name;
        delivery_->hid[slot].store(pad.id);
        const auto state = reader.State(pad.id).value_or(GamepadState {});
        const std::weak_ptr<Delivery> weak = delivery_;
        dispatch_async(queue_, ^{
            if (const auto delivery = weak.lock(); delivery && delivery->open.load()) delivery->sink(slot, state);
        });
    }
}

bool GamepadFeed::Connected() const
{
    return std::any_of(slots_.begin(), slots_.end(), [](const Slot& slot) { return !slot.Free(); });
}

ControllerFamily GamepadFeed::Family() const
{
    return slots_[0].hid ? ControllerFamilyFromName(slots_[0].hid_name) : ControllerFamilyOf(slots_[0].controller);
}

lunanx::input::ControllerFamily ControllerFamilyOf(GCController* controller)
{
    using lunanx::input::ControllerFamily;
    if (!controller) return ControllerFamily::Xbox;
    GCExtendedGamepad* pad = controller.extendedGamepad;
    if (@available(macOS 11.0, iOS 14.0, *))
    {
        if ([pad isKindOfClass:GCDualShockGamepad.class]) return ControllerFamily::PlayStation;
        if ([pad isKindOfClass:GCXboxGamepad.class]) return ControllerFamily::Xbox;
    }
    if (@available(macOS 11.3, iOS 14.5, *))
        if ([pad isKindOfClass:GCDualSenseGamepad.class]) return ControllerFamily::PlayStation;
    NSString* name = [NSString stringWithFormat:@"%@ %@", controller.vendorName ?: @"", controller.productCategory ?: @""];
    return lunanx::input::ControllerFamilyFromName(name.UTF8String ?: "");
}

std::string ButtonLabel(GCController* controller, lunanx::input::PadButton button)
{
    using lunanx::input::PadButton;
    const auto family = ControllerFamilyOf(controller);
    GCExtendedGamepad* pad = controller.extendedGamepad;
    GCControllerButtonInput* face = nil;
    switch (button)
    {
    case PadButton::A: face = pad.buttonA; break;
    case PadButton::B: face = pad.buttonB; break;
    case PadButton::X: face = pad.buttonX; break;
    case PadButton::Y: face = pad.buttonY; break;
    default: break;
    }
    // Face buttons: the symbol GameController draws for this controller
    // tells which letter or shape is printed on it.
    if (@available(macOS 11.0, iOS 14.0, *))
    {
        NSString* symbol = face.sfSymbolsName;
        if ([symbol hasPrefix:@"xmark"]) return "✕";
        if ([symbol hasPrefix:@"circle"]) return "○";
        if ([symbol hasPrefix:@"square"]) return "□";
        if ([symbol hasPrefix:@"triangle"]) return "△";
        if (symbol.length > 2 && [symbol characterAtIndex:1] == '.')
            return [symbol substringToIndex:1].uppercaseString.UTF8String ?: "";
    }
    return lunanx::input::PadButtonName(family, button);
}

GCController* ActiveGamepad()
{
    GCController* current = GCController.current;
    if (current.extendedGamepad)
        return current;
    for (GCController* controller in GCController.controllers)
        if (controller.extendedGamepad)
            return controller;
    return nil;
}

} // namespace lunaone::apple
