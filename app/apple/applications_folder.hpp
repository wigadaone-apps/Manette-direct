// SPDX-License-Identifier: GPL-3.0-only
// Manette Directe, 2027-01-01.
#pragma once

namespace lunaone::apple
{
// Started from Downloads, macOS runs an app from a read-only copy, where it
// cannot replace itself: updates need it in the Applications folder. Offers
// once per version to put it there. True when it was done and the installed
// copy is about to start: this one must end.
bool MovedToApplications();
} // namespace lunaone::apple
