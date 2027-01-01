// SPDX-License-Identifier: GPL-3.0-only
// Manette Directe, 2027-01-01.
#pragma once

#include "input/hid_gamepad.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace lunaone::apple
{
// Controllers read from their own HID reports, straight from the kernel: those
// macOS's Game Controller library does not know — the game would otherwise not
// see them at all — or every one of them when the setting asks for it. Each
// report is handled as it arrives, on a thread of its own.
class HidGamepads
{
  public:
    struct Pad
    {
        int id = 0;
        std::string name;
    };
    using Listener = std::function<void(int id, const lunanx::input::GamepadState&)>;

    // Started at the first use, for as long as the app runs: a controller is
    // known before a game starts.
    static HidGamepads& Shared();

    // « Lecture de la manette : Directe »: every controller, not only the unknown ones.
    void ReadEvery(bool every);
    std::vector<Pad> Connected() const;
    std::optional<lunanx::input::GamepadState> State(int id) const;
    // Called on the reading thread at each change; it must return at once.
    // When Listen returns, the previous listener is no longer called.
    void Listen(Listener listener);

    HidGamepads(const HidGamepads&) = delete;
    HidGamepads& operator=(const HidGamepads&) = delete;

  private:
    struct Reader;
    HidGamepads();
    ~HidGamepads() = delete;
    std::shared_ptr<Reader> reader_;
};
} // namespace lunaone::apple
