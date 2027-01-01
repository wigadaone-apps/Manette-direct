// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "luna/luna_client.hpp"

@class LunaWindow;

namespace lunaone::apple
{
// Plays the game in `window`, in place of what it shows, and returns once it
// has ended, everything put back. Throws, with a message to show, when it could
// not start or was cut off. Main thread; the interface keeps working meanwhile.
void Play(const lunanx::luna::LunaClient& client, lunanx::luna::Game game, LunaWindow* window);

// Whether a game is on, and the way out of it: as the player would leave it,
// its session closed on Luna's side, after which Play() returns.
bool Playing();
void LeaveGame();
} // namespace lunaone::apple
