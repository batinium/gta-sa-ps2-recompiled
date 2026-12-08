// The Android app's half of the launcher: what only the Java side can do, as the hooks the shared launcher already has
// (docs/ANDROID.md "The launcher", docs/LAUNCHER.md "Android"). Built into libsa_launcher.so only; LauncherBridge.java is
// the other end of every call here.
//
//   documents::Hooks      a picked document (content://) opened as a file descriptor, and its name
//   sdl3::DialogHook      the file / folder pickers: Java's ACTION_OPEN_DOCUMENT / _TREE, which keep the grant
//   pack::PackImporter    the game pack read from the picked document's descriptor, streamed
//   HandoverHooks         Play: the device check, then SAActivity (its own process) with the launch as the Intent's extras
//   phone::DeviceHooks    the device check, the GPU driver and the last problem, for Settings
#pragma once

namespace launcher::android
{
    // Sets the hooks above and the app's folders (SA_HOME, SA_DATA_DIR, SA_PACK_DIR: the game reads the same ones). Once, at
    // the start of launcherMain, before the App reads anything.
    void install();

    // A pack copied with adb into Android/data/<app>/files/ (development, or a phone without a file manager) is imported when
    // the launcher starts, again when the file changed. True when one was imported (or refused: the log says which).
    bool importPushedPack();
}
