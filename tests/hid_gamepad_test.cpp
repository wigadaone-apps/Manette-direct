// SPDX-License-Identifier: GPL-3.0-only
// Controllers read from their own reports: the order most of them follow over
// Bluetooth, and the other arrangement of the right stick and the triggers.

#include "input/hid_gamepad.hpp"

#include <cassert>

namespace
{
using namespace lunanx::input;
using Pad = HidGamepad;

Pad Bluetooth()
{
    Pad pad;
    for (std::uint16_t button = 1; button <= 15; ++button) pad.Add(Pad::kButtons, button, 0, 1);
    for (const auto axis : {Pad::kX, Pad::kY, Pad::kZ, Pad::kRz}) pad.Add(Pad::kDesktop, axis, 0, 65535);
    pad.Add(Pad::kSimulation, Pad::kAccelerator, 0, 255);
    pad.Add(Pad::kSimulation, Pad::kBrake, 0, 255);
    pad.Add(Pad::kDesktop, Pad::kHat, 0, 7);
    pad.Ready();
    return pad;
}
} // namespace

int main()
{
    {
        auto pad = Bluetooth();
        assert(pad.Playable() && pad.State() == GamepadState {});
        const std::pair<std::uint16_t, std::uint16_t> buttons[] = {
            {1, kA}, {2, kB}, {4, kX}, {5, kY}, {7, kLeftShoulder}, {8, kRightShoulder}, {11, kBack}, {12, kStart},
            {13, kGuide}, {14, kLeftThumb}, {15, kRightThumb}};
        for (const auto& [usage, button] : buttons)
        {
            assert(pad.Apply(Pad::kButtons, usage, 1) && pad.State().buttons == button);
            // The same value again changes nothing: nothing to send.
            assert(!pad.Apply(Pad::kButtons, usage, 1));
            assert(pad.Apply(Pad::kButtons, usage, 0) && pad.State().buttons == 0);
        }
        // Two at once.
        pad.Apply(Pad::kButtons, 1, 1);
        pad.Apply(Pad::kButtons, 8, 1);
        assert(pad.State().buttons == (kA | kRightShoulder));
        pad.Apply(Pad::kButtons, 1, 0);
        pad.Apply(Pad::kButtons, 8, 0);

        // The sticks: at rest in the middle, up is positive in the game.
        assert(!pad.Apply(Pad::kDesktop, Pad::kX, 32767) && !pad.Apply(Pad::kDesktop, Pad::kY, 32768));
        assert(pad.Apply(Pad::kDesktop, Pad::kX, 65535) && pad.State().left_x == 32767);
        assert(pad.Apply(Pad::kDesktop, Pad::kX, 0) && pad.State().left_x == -32768);
        assert(pad.Apply(Pad::kDesktop, Pad::kY, 0) && pad.State().left_y == 32767);
        assert(pad.Apply(Pad::kDesktop, Pad::kY, 65535) && pad.State().left_y == -32768);
        pad.Apply(Pad::kDesktop, Pad::kZ, 65535);
        pad.Apply(Pad::kDesktop, Pad::kRz, 0);
        assert(pad.State().right_x == 32767 && pad.State().right_y == 32767);

        // The triggers, analogue: their buttons (9 and 10), which close at the
        // start of the pull, do not push them all the way.
        assert(pad.Apply(Pad::kSimulation, Pad::kAccelerator, 128) && pad.State().right_trigger == 128);
        assert(!pad.Apply(Pad::kButtons, 10, 1) && pad.State().right_trigger == 128 && pad.State().left_trigger == 0);
        assert(pad.Apply(Pad::kSimulation, Pad::kBrake, 255) && pad.State().left_trigger == 255);
        assert(pad.Apply(Pad::kSimulation, Pad::kAccelerator, 0) && pad.State().right_trigger == 0);

        // The D-pad, clockwise from up, then let go (a value outside its range).
        const std::uint16_t directions[] = {kDpadUp, kDpadUp | kDpadRight, kDpadRight, kDpadRight | kDpadDown, kDpadDown,
                                            kDpadDown | kDpadLeft, kDpadLeft, kDpadLeft | kDpadUp};
        for (long i = 0; i < 8; ++i)
        {
            pad.Apply(Pad::kDesktop, Pad::kHat, i);
            assert(pad.State().buttons == directions[i]);
        }
        for (const long rest : {8L, 15L, -1L})
        {
            pad.Apply(Pad::kDesktop, Pad::kHat, 2);
            assert(pad.Apply(Pad::kDesktop, Pad::kHat, rest) && pad.State().buttons == 0);
        }
        // What the device did not declare is ignored.
        assert(!pad.Apply(Pad::kDesktop, Pad::kRx, 5) && !pad.Apply(Pad::kButtons, 20, 1));
    }
    // Sticks from 0 to 255, a D-pad from 1 to 8, triggers that are only buttons,
    // the Guide button among the media keys.
    {
        Pad pad;
        for (std::uint16_t button = 1; button <= 12; ++button) pad.Add(Pad::kButtons, button, 0, 1);
        for (const auto axis : {Pad::kX, Pad::kY, Pad::kZ, Pad::kRz}) pad.Add(Pad::kDesktop, axis, 0, 255);
        pad.Add(Pad::kDesktop, Pad::kHat, 1, 8);
        pad.Add(Pad::kConsumer, Pad::kHome, 0, 1);
        pad.Ready();
        assert(!pad.Apply(Pad::kDesktop, Pad::kX, 127) && !pad.Apply(Pad::kDesktop, Pad::kX, 128));
        pad.Apply(Pad::kDesktop, Pad::kHat, 1);
        assert(pad.State().buttons == kDpadUp);
        pad.Apply(Pad::kDesktop, Pad::kHat, 0);
        assert(pad.State().buttons == 0);
        assert(pad.Apply(Pad::kButtons, 9, 1) && pad.State().left_trigger == 255 && pad.State().right_trigger == 0);
        assert(pad.Apply(Pad::kButtons, 9, 0) && pad.State().left_trigger == 0);
        assert(pad.Apply(Pad::kConsumer, Pad::kHome, 1) && pad.State().buttons == kGuide);
    }
    // The right stick on Rx / Ry: the triggers are Z and Rz.
    {
        Pad pad;
        for (std::uint16_t button = 1; button <= 10; ++button) pad.Add(Pad::kButtons, button, 0, 1);
        for (const auto axis : {Pad::kX, Pad::kY, Pad::kRx, Pad::kRy}) pad.Add(Pad::kDesktop, axis, -32768, 32767);
        for (const auto axis : {Pad::kZ, Pad::kRz}) pad.Add(Pad::kDesktop, axis, 0, 1023);
        pad.Ready();
        pad.Apply(Pad::kDesktop, Pad::kRx, 32767);
        pad.Apply(Pad::kDesktop, Pad::kRy, -32768);
        pad.Apply(Pad::kDesktop, Pad::kZ, 1023);
        pad.Apply(Pad::kDesktop, Pad::kRz, 0);
        assert(pad.State().right_x == 32767 && pad.State().right_y == 32767 && pad.State().left_trigger == 255 &&
               pad.State().right_trigger == 0);
    }
    // 16 bits without a sign that the system reads with one.
    {
        Pad pad;
        for (std::uint16_t button = 1; button <= 15; ++button) pad.Add(Pad::kButtons, button, 0, 1, 1);
        for (const auto axis : {Pad::kX, Pad::kY, Pad::kZ, Pad::kRz}) pad.Add(Pad::kDesktop, axis, 0, -1, 16);
        pad.Ready();
        assert(pad.Playable() && !pad.Apply(Pad::kDesktop, Pad::kX, 32767) && !pad.Apply(Pad::kDesktop, Pad::kX, -32768));
        assert(pad.Apply(Pad::kDesktop, Pad::kX, -1) && pad.State().left_x == 32767);
        assert(pad.Apply(Pad::kDesktop, Pad::kX, 0) && pad.State().left_x == -32768);
    }
    // A keyboard or a mouse is no controller.
    {
        Pad pad;
        pad.Add(Pad::kDesktop, Pad::kX, -127, 127);
        pad.Add(Pad::kDesktop, Pad::kY, -127, 127);
        pad.Add(Pad::kButtons, 1, 0, 1);
        assert(!pad.Playable());
    }
}
