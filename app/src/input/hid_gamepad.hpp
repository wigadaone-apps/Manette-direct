// SPDX-License-Identifier: GPL-3.0-only
// Manette Directe, 2027-01-01.
#pragma once

#include "input/luna_input_encoder.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <utility>

namespace lunanx::input
{
// A controller read from its own HID reports, for those macOS does not know.
//
// Controllers over Bluetooth almost all follow the same order, the one Android
// asks for: buttons 1 to 15 are A, B, C, X, Y, Z, LB, RB, LT, RT, View, Menu,
// Guide, L3 and R3; the sticks are X / Y and Z / Rz; the triggers are the
// pedals of the Simulation page; the D-pad is a hat switch. Those that put the
// right stick on Rx / Ry have their triggers on Z / Rz.
//
// Plain logic: the caller lists the elements the device declares, then gives
// their values as they change.
class HidGamepad
{
  public:
    static constexpr std::uint16_t kDesktop = 0x01, kSimulation = 0x02, kButtons = 0x09, kConsumer = 0x0c;
    static constexpr std::uint16_t kX = 0x30, kY = 0x31, kZ = 0x32, kRx = 0x33, kRy = 0x34, kRz = 0x35, kHat = 0x39,
                                   kMainMenu = 0x85, kAccelerator = 0xc4, kBrake = 0xc5, kHome = 0x223, kBack = 0x224;

    // An input element of the device, with the range it declares and its size
    // in a report, in bits.
    void Add(std::uint16_t page, std::uint16_t usage, long minimum, long maximum, unsigned bits = 0)
    {
        Range range {minimum, maximum, 0};
        // 0 to 65535 written on 16 bits reads as 0 to -1: no sign here.
        if ((minimum > maximum || (minimum == -1 && maximum == 0)) && bits >= 2 && bits <= 32)
            range = {0, (1L << bits) - 1, (1L << bits) - 1};
        if (range.minimum < range.maximum) elements_.emplace(Key(page, usage), range);
    }

    // Enough to play: two axes and a few buttons.
    bool Playable() const
    {
        return Has(kDesktop, kX) && Has(kDesktop, kY) &&
               std::ranges::count_if(elements_, [](const auto& element) { return element.first >> 16 == kButtons; }) >= 4;
    }

    // A new value of an element. True when the controller's state changed.
    bool Apply(std::uint16_t page, std::uint16_t usage, long value)
    {
        const auto element = elements_.find(Key(page, usage));
        if (element == elements_.end()) return false;
        const auto before = state_;
        const auto& range = element->second;
        if (range.mask) value &= range.mask;
        if (page == kButtons) Button(usage, value != 0);
        else if (page == kSimulation)
        {
            if (usage == kAccelerator) right_trigger_ = Trigger(range, value);
            else if (usage == kBrake) left_trigger_ = Trigger(range, value);
        }
        else if (page == kConsumer || usage == kMainMenu)
            Press(usage == kBack ? input::kBack : kGuide, value != 0);
        else if (page == kDesktop)
            Axis(usage, range, value);
        // A trigger that is also a button: whichever says more.
        state_.left_trigger = std::max<std::uint8_t>(left_trigger_, left_pressed_ && !analog_left_ ? 255 : 0);
        state_.right_trigger = std::max<std::uint8_t>(right_trigger_, right_pressed_ && !analog_right_ ? 255 : 0);
        return state_ != before;
    }

    // Every element was added: which axes are the right stick and the triggers.
    void Ready()
    {
        pedals_ = Has(kSimulation, kAccelerator) || Has(kSimulation, kBrake);
        right_on_rx_ = !pedals_ && Has(kDesktop, kRx) && Has(kDesktop, kRy) && Has(kDesktop, kZ) && Has(kDesktop, kRz);
        analog_left_ = Has(kSimulation, kBrake) || right_on_rx_;
        analog_right_ = Has(kSimulation, kAccelerator) || right_on_rx_;
    }

    const GamepadState& State() const { return state_; }

  private:
    struct Range
    {
        long minimum, maximum;
        // The bits of a value without a sign, 0 for those that are fine as they come.
        long mask;
    };

    static constexpr std::uint32_t Key(std::uint16_t page, std::uint16_t usage)
    {
        return static_cast<std::uint32_t>(page) << 16 | usage;
    }
    bool Has(std::uint16_t page, std::uint16_t usage) const { return elements_.contains(Key(page, usage)); }

    static double Part(const Range& range, long value)
    {
        if (range.maximum <= range.minimum) return 0;
        return std::clamp(static_cast<double>(value - range.minimum) / static_cast<double>(range.maximum - range.minimum),
                          0.0, 1.0);
    }
    static std::uint8_t Trigger(const Range& range, long value)
    {
        return static_cast<std::uint8_t>(std::lround(Part(range, value) * 255));
    }
    // -32768 to 32767, the exact middle of the range at rest.
    static std::int16_t Stick(const Range& range, long value, bool inverted)
    {
        // An even number of steps (0 to 255) has two middles: both are rest.
        const double middle = (static_cast<double>(range.minimum) + static_cast<double>(range.maximum)) / 2;
        const double distance = static_cast<double>(value) - middle;
        if (std::abs(distance) <= 0.5) return 0;
        const double half = (static_cast<double>(range.maximum) - static_cast<double>(range.minimum)) / 2;
        const double part = std::clamp(distance / half, -1.0, 1.0) * (inverted ? -1 : 1);
        return static_cast<std::int16_t>(std::lround(part < 0 ? part * 32768 : part * 32767));
    }

    void Press(std::uint16_t button, bool down)
    {
        state_.buttons = static_cast<std::uint16_t>(down ? state_.buttons | button : state_.buttons & ~button);
    }

    void Button(std::uint16_t usage, bool down)
    {
        switch (usage)
        {
        case 1: Press(kA, down); break;
        case 2: Press(kB, down); break;
        case 4: Press(input::kX, down); break;
        case 5: Press(input::kY, down); break;
        case 7: Press(kLeftShoulder, down); break;
        case 8: Press(kRightShoulder, down); break;
        case 9: left_pressed_ = down; break;
        case 10: right_pressed_ = down; break;
        case 11: Press(input::kBack, down); break;
        case 12: Press(kStart, down); break;
        case 13: Press(kGuide, down); break;
        case 14: Press(kLeftThumb, down); break;
        case 15: Press(kRightThumb, down); break;
        default: break;
        }
    }

    void Axis(std::uint16_t usage, const Range& range, long value)
    {
        switch (usage)
        {
        case kX: state_.left_x = Stick(range, value, false); break;
        // Down is positive on a controller, up in a game.
        case kY: state_.left_y = Stick(range, value, true); break;
        case kZ:
            if (right_on_rx_) left_trigger_ = Trigger(range, value);
            else state_.right_x = Stick(range, value, false);
            break;
        case kRz:
            if (right_on_rx_) right_trigger_ = Trigger(range, value);
            else state_.right_y = Stick(range, value, true);
            break;
        case kRx: if (right_on_rx_) state_.right_x = Stick(range, value, false); break;
        case kRy: if (right_on_rx_) state_.right_y = Stick(range, value, true); break;
        case kHat: Hat(range, value); break;
        default: break;
        }
    }

    // Eight directions, clockwise from up; anything else is the D-pad at rest.
    void Hat(const Range& range, long value)
    {
        constexpr std::uint16_t directions[] = {
            kDpadUp, kDpadUp | kDpadRight, kDpadRight, kDpadRight | kDpadDown,
            kDpadDown, kDpadDown | kDpadLeft, kDpadLeft, kDpadLeft | kDpadUp};
        constexpr std::uint16_t every = kDpadUp | kDpadDown | kDpadLeft | kDpadRight;
        const long steps = range.maximum - range.minimum + 1, place = value - range.minimum;
        // Four directions only on the simplest ones.
        const long index = steps == 4 ? place * 2 : place;
        const bool held = value >= range.minimum && value <= range.maximum && index < 8;
        state_.buttons = static_cast<std::uint16_t>((state_.buttons & ~every) | (held ? directions[index] : 0));
    }

    std::map<std::uint32_t, Range> elements_;
    GamepadState state_;
    std::uint8_t left_trigger_ = 0, right_trigger_ = 0;
    bool left_pressed_ = false, right_pressed_ = false;
    bool pedals_ = false, right_on_rx_ = false, analog_left_ = false, analog_right_ = false;
};
} // namespace lunanx::input
