// The launcher's OS pieces on macOS (docs/LAUNCHER.md "macOS"): Finder through NSWorkspace, the user's folders, an
// IOKit power assertion while a build runs, Terminal through AppleScript. Objective-C++ with ARC.
#include "system.h"
#include "process.h"
#include "core/i18n.h"
#include "core/game.h"
#include "system_posix.h" // attachParentConsole / lastErrorText / redirectOutput / freeBytes / processCpuSeconds / processId /
                           // closeInheritedFdsOnExec

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>
#import <IOKit/pwr_mgt/IOPMLib.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <signal.h>
#include <sys/event.h>
#include <sys/resource.h>
#include <sys/statvfs.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace launcher
{
    namespace
    {
        IOPMAssertionID g_awake = kIOPMNullAssertionID;

        fs::path home()
        {
            const char *h = std::getenv("HOME");
            return fs::path(h && *h ? h : "/tmp");
        }

        NSURL *fileUrl(const fs::path &p) { return [NSURL fileURLWithPath:[NSString stringWithUTF8String:pathText(p).c_str()]]; }
    }

    bool macCommandLineTools()
    {
        Process p;
        Process::Options options;
        std::string ignored;
        return p.start({"/usr/bin/xcode-select", "-p"}, options, ignored) && p.wait() == 0;
    }

    bool recoverMacCommandLineTools()
    {
        @autoreleasepool
        {
            [NSApplication sharedApplication];
            const char *status = "";
            while (!macCommandLineTools())
            {
                NSAlert *alert = [NSAlert new];
                [alert setMessageText:[NSString stringWithUTF8String:tr("Apple's Command Line Tools are needed").c_str()]];
                const std::string body = *status ? tr(status) : tr("Install Apple's tools to build the game, then check again.");
                [alert setInformativeText:[NSString stringWithUTF8String:body.c_str()]];
                [alert addButtonWithTitle:[NSString stringWithUTF8String:tr("Install the Command Line Tools").c_str()]];
                [alert addButtonWithTitle:[NSString stringWithUTF8String:tr("Check again").c_str()]];
                [alert addButtonWithTitle:[NSString stringWithUTF8String:tr("Cancel").c_str()]];
                const NSModalResponse choice = [alert runModal];
                if (choice != NSAlertFirstButtonReturn && choice != NSAlertSecondButtonReturn)
                    return false;
                if (choice == NSAlertFirstButtonReturn)
                {
                    Process installer;
                    Process::Options options;
                    std::string error;
                    const bool opened = installer.start({"/usr/bin/xcode-select", "--install"}, options, error) && installer.wait() == 0;
                    status = opened ? TR_NOOP("Finish Apple's installation, then check again.")
                                    : TR_NOOP("Apple's installer did not open. If it is already running, finish it and check again.");
                }
            }
            return true;
        }
    }

    fs::path exePath()
    {
        uint32_t size = 0;
        _NSGetExecutablePath(nullptr, &size);
        std::string buffer(size, '\0');
        if (_NSGetExecutablePath(buffer.data(), &size) != 0)
            return {};
        std::error_code ec;
        fs::path p = fs::canonical(fs::path(buffer.c_str()), ec);
        return ec ? fs::path(buffer.c_str()) : p;
    }

    fs::path knownFolder(Folder which)
    {
        switch (which)
        {
        case Folder::Desktop: return home() / "Desktop";
        case Folder::Downloads: return home() / "Downloads";
        case Folder::Documents: return home() / "Documents";
        case Folder::LocalAppData: return home() / "Library" / "Application Support"; // where the game keeps its saves
        }
        return home();
    }

    void openFolder(const fs::path &dir)
    {
        std::error_code ec;
        fs::create_directories(dir, ec);
        @autoreleasepool
        {
            [[NSWorkspace sharedWorkspace] openURL:fileUrl(dir)];
        }
    }

    void revealFile(const fs::path &file)
    {
        @autoreleasepool
        {
            [[NSWorkspace sharedWorkspace] activateFileViewerSelectingURLs:@[ fileUrl(file) ]];
        }
    }

    std::string systemLanguage()
    {
        @autoreleasepool
        {
            NSString *first = [[NSLocale preferredLanguages] firstObject];
            return first ? std::string([first UTF8String]) : std::string("en");
        }
    }

    bool copyText(const std::string &utf8)
    {
        @autoreleasepool
        {
            NSPasteboard *pb = [NSPasteboard generalPasteboard];
            [pb clearContents];
            return [pb setString:[NSString stringWithUTF8String:utf8.c_str()] forType:NSPasteboardTypeString];
        }
    }

    // dup-ok: one definition per platform of the declaration in model/system.h
    std::string pasteText()
    {
        @autoreleasepool
        {
            NSString *s = [[NSPasteboard generalPasteboard] stringForType:NSPasteboardTypeString];
            return s ? std::string([s UTF8String]) : std::string();
        }
    }

    void openUrl(const std::string &url)
    {
        @autoreleasepool
        {
            if (NSURL *u = [NSURL URLWithString:[NSString stringWithUTF8String:url.c_str()]])
                [[NSWorkspace sharedWorkspace] openURL:u];
        }
    }

    void openFile(const fs::path &file)
    {
        @autoreleasepool
        {
            [[NSWorkspace sharedWorkspace] openURL:fileUrl(file)];
        }
    }

    // A Finder alias would need the bookmark APIs; a symbolic link on the Desktop opens the launcher the same way
    // (Finder shows it with the app's icon).
    bool createShortcut(const fs::path &link, const fs::path &target, const fs::path &, const std::string &, std::string &error)
    {
        std::error_code ec;
        fs::create_symlink(target, link, ec);
        if (ec)
        {
            error = "cannot make " + pathText(link) + " (" + ec.message() + ")";
            return false;
        }
        return true;
    }

    void keepAwake(bool on)
    {
        if (on && g_awake == kIOPMNullAssertionID)
            IOPMAssertionCreateWithName(kIOPMAssertionTypePreventUserIdleSystemSleep, kIOPMAssertionLevelOn,
                                        (__bridge CFStringRef)[NSString stringWithFormat:@"%s: building the game", core::kGame.name], &g_awake);
        else if (!on && g_awake != kIOPMNullAssertionID)
        {
            IOPMAssertionRelease(g_awake);
            g_awake = kIOPMNullAssertionID;
        }
    }

    void openTerminal(const std::string &command)
    {
        // Terminal.app running the command, kept open at the end
        std::string script = command + "; echo; echo 'Done. Close this window, then Check again in the launcher.'";
        std::string escaped;
        for (char c : script)
        {
            if (c == '\\' || c == '"')
                escaped += '\\';
            escaped += c;
        }
        @autoreleasepool
        {
            NSString *source = [NSString stringWithFormat:@"tell application \"Terminal\"\nactivate\ndo script \"%s\"\nend tell",
                                                          escaped.c_str()];
            NSAppleScript *as = [[NSAppleScript alloc] initWithSource:source];
            [as executeAndReturnError:nil];
        }
    }

    void waitForProcessExit(unsigned long pid, double seconds)
    {
        // not our child: kqueue tells when it ends
        const int kq = ::kqueue();
        if (kq < 0)
            return;
        struct kevent change;
        EV_SET(&change, pid, EVFILT_PROC, EV_ADD | EV_ONESHOT, NOTE_EXIT, 0, nullptr);
        struct kevent event;
        timespec timeout{time_t(seconds), long((seconds - double(time_t(seconds))) * 1e9)};
        if (::kevent(kq, &change, 1, &event, 1, &timeout) < 0 && errno == ESRCH)
        {
            // already gone
        }
        ::close(kq);
    }
}
