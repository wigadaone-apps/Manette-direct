// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <string>
#include <string_view>

namespace lunanx
{
// The author of LunaONE, which this app is made from (NOTICE).
inline constexpr char ProjectCredit[] = "KazaR-RooT (LunaONE, GPL-3.0)";
inline constexpr char ReleasesUrl[] = "https://github.com/wigadaone-apps/Manette-direct/releases";

std::string_view InstalledVersion();
// The version as shown to people: « V0.1 », the patch number only when it is not 0.
std::string VersionLabel();
// About: Manette Directe is not affiliated with Amazon or Amazon Luna.
inline constexpr char Disclaimer[] = "Projet non affilié à Amazon ni à Amazon Luna.";
std::string CheckForUpdates(std::string_view installed = InstalledVersion());

// The newest release on GitHub and, when the app can install it itself, this
// device's file in it.
struct UpdateInfo
{
    // What CheckForUpdates shows.
    std::string message;
    // GitHub has a newer version.
    bool available = false;
    // "0.4", or "0.4.1".
    std::string version;
    // "Manette-Directe-2.0.1-macOS.zip", its address and size, its SHA-256
    // as GitHub computed it, and the release's SHA256SUMS.txt.
    std::string asset_name, asset_url, sha256, sums_url;
    long long asset_size = 0;

    bool Downloadable() const { return available && !asset_url.empty() && (!sha256.empty() || !sums_url.empty()); }
};
UpdateInfo FindUpdate(std::string_view installed = InstalledVersion());
// The release's file ending with `suffix` in the text of its SHA256SUMS.txt:
// its version, its name, its address and its SHA-256. False when it has none.
bool ReadReleaseSums(const std::string& sums, std::string_view suffix, UpdateInfo& release);
// The end of this build's file name in a release ("-macOS.zip"), or empty
// where the app cannot install a release itself.
std::string_view UpdateAssetSuffix();
// Downloads the update's file and checks its size and its SHA-256, the one
// GitHub gives or else the release's SHA256SUMS.txt. Throws with a translated
// message.
std::string DownloadUpdate(const UpdateInfo& update);
}
