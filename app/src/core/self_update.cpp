// SPDX-License-Identifier: GPL-3.0-only
// Made from LunaONE's updater, kept for the Mac alone and adapted on 2027-01-01.
#include "self_update.hpp"
#include "i18n.hpp"

#include <stdexcept>
#include <string>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#if defined(__APPLE__) && TARGET_OS_OSX

#include <cerrno>
#include <filesystem>
#include <fstream>
#include <mach-o/dyld.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <system_error>
#include <unistd.h>
#include <vector>

extern char** environ;

namespace lunanx
{
namespace
{
namespace fs = std::filesystem;

[[noreturn]] void Fail()
{
    throw std::runtime_error(Tr("Impossible d’installer la mise à jour à cet emplacement."));
}

// …/Manette Directe.app, found from …/Manette Directe.app/Contents/MacOS/Manette Directe.
fs::path InstalledBundle()
{
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string path(size, '\0');
    if (_NSGetExecutablePath(path.data(), &size) != 0) return {};
    std::error_code error;
    const auto program = fs::canonical(path.c_str(), error);
    if (error) return {};
    auto bundle = program.parent_path().parent_path().parent_path();
    return bundle.extension() == ".app" ? bundle : fs::path {};
}

bool Writable(const fs::path& path) { return access(path.c_str(), W_OK) == 0; }

// The app's own bundle: macOS (App Management) answers no to access() for it,
// whoever asks, yet lets an app move its own bundle away. Whose it is says it all.
bool Ours(const fs::path& bundle)
{
    struct stat info {};
    return stat(bundle.c_str(), &info) == 0 && info.st_uid == geteuid() && (info.st_mode & S_IWUSR);
}

constexpr char kWork[] = ".ManetteDirecte-maj-";

std::vector<char*> Pointers(const std::vector<std::string>& arguments)
{
    std::vector<char*> argv;
    for (const auto& argument : arguments) argv.push_back(const_cast<char*>(argument.c_str()));
    argv.push_back(nullptr);
    return argv;
}

void Run(const std::vector<std::string>& arguments)
{
    const auto argv = Pointers(arguments);
    pid_t child = 0;
    if (posix_spawn(&child, argv[0], nullptr, nullptr, argv.data(), environ) != 0) Fail();
    int status = 0;
    pid_t done = 0;
    while ((done = waitpid(child, &status, 0)) < 0 && errno == EINTR) {}
    if (done != child || !WIFEXITED(status) || WEXITSTATUS(status) != 0) Fail();
}

// The app inside the unpacked archive.
fs::path Payload(const fs::path& folder)
{
    for (const auto& entry : fs::directory_iterator(folder))
        if (entry.is_directory() && entry.path().extension() == ".app" &&
            fs::is_regular_file(entry.path() / "Contents" / "Info.plist"))
            return entry.path();
    return {};
}

// The running bundle moves aside and the new one takes its place; any failure
// puts the old one back.
void Replace(const fs::path& payload, const fs::path& bundle, const fs::path& work)
{
    const auto previous = work / "previous.app";
    std::error_code error;
    fs::rename(bundle, previous, error);
    if (error == std::errc::operation_not_permitted)
        throw std::runtime_error(Tr("macOS bloque la mise à jour. Autorise Manette Directe dans Réglages Système › "
                                    "Confidentialité et sécurité › Gestion des apps, puis réessaie."));
    if (error) Fail();
    fs::rename(payload, bundle, error);
    if (error)
    {
        fs::rename(previous, bundle, error);
        Fail();
    }
}

// A small helper outlives this process: it waits for it to end, removes what
// would be left of the old version and opens the new one.
void Restart(const fs::path& bundle, const fs::path& work)
{
    const std::string script =
        "while kill -0 \"$1\" 2>/dev/null; do sleep 0.1; done; rm -rf \"$3\"; exec /usr/bin/open \"$2\"";
    const std::vector<std::string> arguments {"/bin/sh", "-c", script, "manette-mise-a-jour", std::to_string(getpid()),
                                              bundle.string(), work.string()};
    const auto argv = Pointers(arguments);
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSID);
    pid_t child = 0;
    const int result = posix_spawn(&child, "/bin/sh", nullptr, &attributes, argv.data(), environ);
    posix_spawnattr_destroy(&attributes);
    if (result != 0) Fail();
}
} // namespace

bool CanInstallUpdate(const UpdateInfo& update)
{
    if (!update.Downloadable()) return false;
    // Moving the bundle needs write access to it and to its folder; a copy
    // macOS runs from a read-only place has neither.
    const auto bundle = InstalledBundle();
    return !bundle.empty() && Writable(bundle.parent_path()) && (Ours(bundle) || Writable(bundle));
}

void ForgetPastUpdates()
{
    const auto bundle = InstalledBundle();
    if (bundle.empty()) return;
    std::error_code ignored;
    std::vector<fs::path> leftovers;
    for (const auto& entry : fs::directory_iterator(bundle.parent_path(), ignored))
        if (entry.path().filename().string().starts_with(kWork)) leftovers.push_back(entry.path());
    for (const auto& leftover : leftovers) fs::remove_all(leftover, ignored);
}

void InstallUpdate(const UpdateInfo& update)
{
    if (!CanInstallUpdate(update)) Fail();
    const auto data = DownloadUpdate(update);
    const auto bundle = InstalledBundle();
    // Beside the app, so that moving it never crosses from one disk to another.
    const auto work = bundle.parent_path() / (kWork + std::to_string(getpid()));
    std::error_code ignored;
    fs::remove_all(work, ignored);
    try
    {
        fs::create_directories(work / "files");
        const auto archive = work / fs::path(update.asset_name).filename();
        {
            std::ofstream file(archive, std::ios::binary);
            file.write(data.data(), static_cast<std::streamsize>(data.size()));
            if (!file) Fail();
        }
        {
            // The app's own files are private; the app itself is for everyone on this Mac.
            const auto before = umask(0022);
            try { Run({"/usr/bin/ditto", "-x", "-k", archive.string(), (work / "files").string()}); }
            catch (...) { umask(before); throw; }
            umask(before);
        }
        const auto payload = Payload(work / "files");
        if (payload.empty()) Fail();
        // Its signature must match what was unpacked, or macOS would refuse to
        // open it once in place.
        Run({"/usr/bin/codesign", "--verify", "--deep", "--strict", payload.string()});
        Replace(payload, bundle, work);
        // The old version goes now, by the app it was: macOS lets no one else
        // touch it as freely. What this process still uses of it stays readable.
        fs::remove_all(work, ignored);
        Restart(bundle, work);
    }
    catch (const fs::filesystem_error&)
    {
        fs::remove_all(work, ignored);
        Fail();
    }
    catch (...)
    {
        fs::remove_all(work, ignored);
        throw;
    }
}
} // namespace lunanx

#else

namespace lunanx
{
bool CanInstallUpdate(const UpdateInfo&) { return false; }
void ForgetPastUpdates() {}
void InstallUpdate(const UpdateInfo&)
{
    throw std::runtime_error(Tr("Télécharge la nouvelle version sur GitHub."));
}
} // namespace lunanx

#endif
