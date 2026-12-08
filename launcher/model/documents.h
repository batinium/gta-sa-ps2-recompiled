// Documents a phone's file picker hands over by address (Android: content:// URIs; the provider, not a folder, owns the
// bytes). The launcher's shared code works with paths, so this is the one place that turns such an address into one the
// process can open: the platform's hook opens the document and gives a file descriptor, and /proc/self/fd/N is the path.
// On a desktop no hook is set and every path comes back as it was. Nothing here copies a document.
#pragma once

#include <filesystem>
#include <functional>
#include <string>

namespace launcher::documents
{
    // what the platform supplies (Android: LauncherBridge.openFd / documentName through JNI)
    struct Hooks
    {
        std::function<int(const std::string &uri)> openFd;          // a descriptor for reading, owned by the caller; -1 when it can't
        std::function<std::string(const std::string &uri)> name;    // the file's name as the provider shows it; "" when unknown
    };
    void setHooks(Hooks hooks);

    // "content://..." (any scheme://) rather than a path
    bool isUri(const std::string &text);
    inline bool isUri(const char *text) { return isUri(std::string(text)); }
    inline bool isUri(const std::filesystem::path &p) { return isUri(p.string()); }

    // A path the process can open for `p`: itself for a path, /proc/self/fd/N of the opened document for an address. The
    // descriptor stays open until the address is asked for again, the hooks change or closeAll(), so the path may be
    // handed on (checked, shown, read) for the rest of the run. An address that can't be opened comes back unchanged.
    std::filesystem::path openable(const std::filesystem::path &p);

    // The name to show: a path's file name, a document's name from the provider (the last segment when it has none).
    std::string displayName(const std::filesystem::path &p);

    void closeAll();
}
