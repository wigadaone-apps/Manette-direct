// SPDX-License-Identifier: GPL-3.0-only
// Manette Directe, 2027-01-01.

#include "applications_folder.hpp"
#include "core/i18n.hpp"
#include "core/update_check.hpp"

#import <AppKit/AppKit.h>

#include <fts.h>
#include <spawn.h>
#include <sys/xattr.h>
#include <unistd.h>

#include <cstdlib>
#include <string>

extern char** environ;

namespace lunaone::apple
{
namespace
{
NSString* Label(const char* french) { return [NSString stringWithUTF8String:lunanx::Tr(french).c_str()] ?: @""; }

// The copy keeps the mark of a downloaded file, which would bring macOS's
// question back for an app the person has just allowed.
void ForgetDownload(NSString* path)
{
    char* const roots[] = {const_cast<char*>(path.fileSystemRepresentation), nullptr};
    FTS* tree = fts_open(roots, FTS_PHYSICAL | FTS_NOCHDIR, nullptr);
    if (!tree) return;
    while (const FTSENT* entry = fts_read(tree))
        removexattr(entry->fts_path, "com.apple.quarantine", XATTR_NOFOLLOW);
    fts_close(tree);
}

bool OpenOnceEnded(NSString* path)
{
    const std::string script = "while kill -0 \"$1\" 2>/dev/null; do sleep 0.1; done; exec /usr/bin/open \"$2\"";
    const std::string self = std::to_string(getpid()), target = path.fileSystemRepresentation;
    char* const arguments[] = {const_cast<char*>("/bin/sh"), const_cast<char*>("-c"), const_cast<char*>(script.c_str()),
                               const_cast<char*>("manette-installation"), const_cast<char*>(self.c_str()),
                               const_cast<char*>(target.c_str()), nullptr};
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSID);
    pid_t child = 0;
    const int result = posix_spawn(&child, "/bin/sh", nullptr, &attributes, arguments, environ);
    posix_spawnattr_destroy(&attributes);
    return result == 0;
}
} // namespace

bool MovedToApplications()
{
    @autoreleasepool
    {
        NSBundle* bundle = NSBundle.mainBundle;
        NSString* const here = bundle.bundlePath;
        NSString* const own = [NSHomeDirectory() stringByAppendingPathComponent:@"Applications"];
        if (![here.pathExtension isEqualToString:@"app"] || [here hasPrefix:@"/Applications/"] ||
            [here hasPrefix:[own stringByAppendingString:@"/"]] || std::getenv("MANETTE_APERCU") ||
            std::getenv("MANETTE_SANS_INSTALLATION"))
            return false;
        // The language of the system: the account's is not read yet.
        lunanx::SetUiLanguage([NSLocale.preferredLanguages.firstObject substringToIndex:2].UTF8String ?: "fr");
        NSUserDefaults* memory = NSUserDefaults.standardUserDefaults;
        NSString* const version = [NSString stringWithUTF8String:std::string(lunanx::InstalledVersion()).c_str()];
        if ([[memory stringForKey:@"installationRefusee"] isEqualToString:version]) return false;

        [NSApp activateIgnoringOtherApps:YES];
        NSAlert* question = [NSAlert new];
        question.messageText = Label("Installer Manette Directe dans Applications ?");
        question.informativeText = Label("C’est là que l’appli peut se mettre à jour toute seule. Elle se relance juste après.");
        [question addButtonWithTitle:Label("Installer et relancer")];
        [question addButtonWithTitle:Label("Plus tard")].keyEquivalent = @"\033";
        if ([question runModal] != NSAlertFirstButtonReturn)
        {
            [memory setObject:version forKey:@"installationRefusee"];
            return false;
        }
        NSFileManager* files = NSFileManager.defaultManager;
        NSString* folder = [files isWritableFileAtPath:@"/Applications"] ? @"/Applications" : own;
        [files createDirectoryAtPath:folder withIntermediateDirectories:YES attributes:nil error:nil];
        NSString* const target = [folder stringByAppendingPathComponent:@"Manette Directe.app"];
        NSError* error = nil;
        // An older copy goes to the Trash, where it can be found again.
        if ([files fileExistsAtPath:target])
            [files trashItemAtURL:[NSURL fileURLWithPath:target] resultingItemURL:nil error:nil];
        if ([files copyItemAtPath:here toPath:target error:&error])
        {
            ForgetDownload(target);
            if (OpenOnceEnded(target)) return true;
        }
        NSAlert* failure = [NSAlert new];
        failure.messageText = Label("L’installation n’a pas abouti.");
        failure.informativeText = error.localizedDescription ?:
            Label("Glisse l’appli dans Applications à la main, puis ouvre-la depuis ce dossier.");
        [failure runModal];
        return false;
    }
}
} // namespace lunaone::apple
