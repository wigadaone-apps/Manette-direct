// SPDX-License-Identifier: GPL-3.0-only
// The newest release, read from its SHA256SUMS.txt.
#include "core/update_check.hpp"

#include <cassert>
#include <string>

int main()
{
    using namespace lunanx;
    const std::string hash(64, 'a'), other(64, 'B');
    UpdateInfo release;
    assert(ReadReleaseSums(hash + "  Manette-Directe-2.0.1-macOS.zip\n", "-macOS.zip", release));
    assert(release.version == "2.0.1" && release.asset_name == "Manette-Directe-2.0.1-macOS.zip" && release.sha256 == hash);
    assert(release.asset_url ==
           "https://github.com/wigadaone-apps/Manette-direct/releases/download/v2.0.1/Manette-Directe-2.0.1-macOS.zip");
    // Several files, a version with a zero at the end, another way to write the list.
    assert(ReadReleaseSums(hash + "  Autre.zip\r\n" + other + " *Manette-Directe-2.1.0-macOS.zip\r\n", "-macOS.zip", release));
    assert(release.version == "2.1" && release.sha256 == std::string(64, 'b') && release.asset_url.ends_with("/v2.1.0/Manette-Directe-2.1.0-macOS.zip"));
    // Nothing for this device, or nothing to trust.
    for (const auto* text : {"", "404: Not Found", "  Manette-Directe-2.0.1-macOS.zip", "abc  Manette-Directe-2.0.1-macOS.zip"})
        assert(!ReadReleaseSums(text, "-macOS.zip", release));
    assert(!ReadReleaseSums(hash + "  Manette-Directe-2.0.1-Windows.zip", "-macOS.zip", release));
    assert(!ReadReleaseSums(hash + "  Manette-Directe-../x-macOS.zip", "-macOS.zip", release));
    assert(!ReadReleaseSums(hash + "  Manette-Directe-2.0.1-macOS.zip", "", release));
}
