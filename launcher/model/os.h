// What the launcher calls things on each OS, in one place: the binaries, the file manager, folder separators in text.
#pragma once

namespace launcher::os
{
#if defined(__ANDROID__)
    constexpr bool kAndroid = true;
#else
    constexpr bool kAndroid = false;
#endif
#if defined(__APPLE__)
    constexpr bool kMac = true;
#else
    constexpr bool kMac = false;
#endif
#ifdef _WIN32
    constexpr bool kWindows = true;
    constexpr const char *kGameExe = "sa.exe";
    constexpr const char *kLauncherExe = "GTASALauncher.exe";
    constexpr const char *kFileManager = "Explorer";
    constexpr const char *kShortcutName = "GTA San Andreas Recompiled.lnk";
    constexpr const char *kBuildGame = "build\\sa.exe"; // as the player sees it in messages
    constexpr const char *kBuildIni = "build\\sa.ini";
    constexpr const char *kTools = "tools\\";
#elif defined(__APPLE__)
    constexpr bool kWindows = false;
    constexpr const char *kGameExe = "sa";
    constexpr const char *kLauncherExe = "GTASALauncher.app";
    constexpr const char *kFileManager = "Finder";
    constexpr const char *kShortcutName = "GTA San Andreas Recompiled";
    constexpr const char *kBuildGame = "build/sa";
    constexpr const char *kBuildIni = "build/sa.ini";
    constexpr const char *kTools = "tools/";
#else
    constexpr bool kWindows = false;
    constexpr const char *kGameExe = "sa";
    constexpr const char *kLauncherExe = "GTASALauncher";
    constexpr const char *kFileManager = "Files";
    constexpr const char *kShortcutName = "gta-sa-launcher.desktop";
    constexpr const char *kBuildGame = "build/sa";
    constexpr const char *kBuildIni = "build/sa.ini";
    constexpr const char *kTools = "tools/";
#endif
}
