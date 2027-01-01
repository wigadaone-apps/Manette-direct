// SPDX-License-Identifier: GPL-3.0-only
// Manette Directe, 2027-01-01.
#pragma once

#import <GameController/GameController.h>

#include <cstdint>
#include <memory>

namespace lunaone::apple
{
// The vibrations a game asks for, played by the controller's two motors: the
// heavy one in the left handle, the light one in the right. On a queue of its
// own, so that the motors never hold the buttons up; nothing when the
// controller cannot vibrate.
class ControllerRumble
{
  public:
    ControllerRumble();
    ~ControllerRumble();
    ControllerRumble(const ControllerRumble&) = delete;
    ControllerRumble& operator=(const ControllerRumble&) = delete;

    // The controller in the first player's hands, nil for none.
    void Follow(GCController* controller);
    // From 0 to 255 each; 0 and 0 stop. Any thread.
    void Set(std::uint8_t heavy, std::uint8_t light);

  private:
    struct State;
    std::shared_ptr<State> state_;
    dispatch_queue_t queue_;
};
} // namespace lunaone::apple
