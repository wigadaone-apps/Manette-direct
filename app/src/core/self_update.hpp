// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "update_check.hpp"

namespace lunanx
{
// Whether this copy of the app can replace itself with `update`: the release
// has the Mac's file, and the app may write where it is installed.
bool CanInstallUpdate(const UpdateInfo& update);

// Downloads and checks the update, then puts the new app in place of the
// running one. The new version starts as soon as this process ends, so the
// caller quits right after. On failure it throws a translated message and
// leaves the installed version as it was.
void InstallUpdate(const UpdateInfo& update);

// Removes what an update cut short left beside the app. At the start, before
// any other: one app runs at a time.
void ForgetPastUpdates();
} // namespace lunanx
