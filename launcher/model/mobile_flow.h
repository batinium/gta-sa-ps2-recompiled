// The Mobile page's guided flow (Android): what has to be true before the game runs on a phone, as a checklist, and
// the one thing to do next. Pure logic over the tools' real answers (tools/phone.py status --json, tools/android.py
// doctor --json and key-status --json; fixtures of them are in tests/mobile_flow/), so the page, the tests and the
// screenshots read the same rules. The parser is tolerant: a missing doctor answer (an older tools/ folder) falls back
// on the status alone, and unknown fields are ignored.
#pragma once

#include "json.h"

#include <string>
#include <vector>

namespace launcher::mobile
{
    enum class Step
    {
        Tools,     // Java, the Android SDK and NDK, CMake on this computer
        Disc,      // the player's own disc: the pack is made from it
        App,       // the Android app (APK)
        Pack,      // the game pack made from the disc
        Phone,     // a phone connected and allowed
        Installed, // the app and the pack are on the phone
    };

    enum class Mark
    {
        Ok,   // green
        Todo, // amber
    };

    // what the primary button does
    enum class Do
    {
        SetupTools,
        ChooseDisc,
        BuildApp,
        PreparePack,
        FindPhone,
        Install,
        OpenApp,
    };

    struct Item
    {
        Step step;
        Mark mark;
        std::string title;  // "Computer ready"
        std::string detail; // what is the case, in words
    };

    struct PhoneRow
    {
        std::string serial, name, state, problem, kind, android, note;
        bool ready = false;
        bool unsupported = false; // adb sees it, but the app can't run on it (the tool's verdict says why in `problem`)
    };

    struct Inputs
    {
        Json status;                // tools/phone.py status --json (null: not asked yet)
        Json doctor;                // tools/android.py doctor --json (null: not available)
        bool discOk = false;        // the disc was chosen and checked
        bool installedThisRun = false; // the install ran from this page since the pack / app last changed
        std::string chosenSerial;   // the phone picked on this page (several connected)
    };

    struct Flow
    {
        std::vector<Item> items;
        std::vector<PhoneRow> phones;
        Do next = Do::SetupTools;
        std::string label;    // the primary button
        std::string why;      // one or two sentences under it: why this step, what happens
        std::string hint;     // a longer help for the phone steps (USB debugging, the RSA prompt), may be empty
        int ready = 0;        // phones that can be used
        std::string phoneName, phoneSerial; // the one that will be used
        bool toolsOk = false, appOk = false, packOk = false, phoneOk = false, installed = false, mismatch = false;
        int downloadMb = 0;
        int licencesPending = 0;      // Google's SDK licences still to accept (the doctor's licences.pending)
        std::vector<std::string> missingTools; // names, for the licence panel and the detail
        // the plain-words reason the "Install app + pack" button can't act, or "" when it can
        std::string installBlocked;
        Do installFix = Do::SetupTools; // the step that clears it
        bool toolsNeeded = false;       // the Android tools are asked for now (something still has to be built, or adb is missing)
    };

    Flow evaluate(const Inputs &in);

    // ---- the wizard: the same facts as pages, one step each, for each platform ---------------------------------------
    // The Mobile page walks a person through the steps (screens/mobile.cpp); this is what it needs to know about each:
    // its name, whether it is done and in a line where it stands. The first step that is not done is where the page opens.
    struct WStep
    {
        std::string id;     // "computer", "disc", "app", "pack", "phone", "install", "ready"; iOS: "mac", "signing", "device",
                            // "build", "install", "disc", "ready"; without Xcode: "disc", "shell", "file", "sideload"
        std::string title;  // the rail's name for it
        std::string detail; // where it stands, in words
        bool done = false;
    };
    struct Wizard
    {
        std::vector<WStep> steps;
        int first = 0; // the first step not done (the last one when all are)
    };
    Wizard androidWizard(const Flow &flow, bool discOk);

    // iPhone / iPad (tools/ios.py setup, devices; docs/IOS.md): what the setup found, sorted into the steps it belongs to
    struct IosInputs
    {
        Json setup;                     // ios.py setup's last event: {result: ok|problems|error, team, problems: [...]}; null: not asked
        Json devices;                   // ios.py devices --json (simulators are never offered)
        std::vector<std::string> lines; // what setup printed (Xcode, signing identity, profile, the 7-day note)
        std::string chosen;             // the device picked when several are connected
        bool discOk = false;            // the disc was chosen and checked (the build needs the code made from it)
        bool built = false;             // the app is built
        bool installed = false;         // the app was installed (and started) from the page
        bool discDone = false;          // the disc is dealt with: copied over the cable, or the person knows it is chosen in the app
    };
    struct IosDevice
    {
        std::string id, name, model, os, state, problem;
        bool usable = false;
    };
    struct IosFlow
    {
        bool checked = false;       // setup answered
        bool xcodeOk = false;       // Xcode, its iOS platform and the build tools
        std::string xcode;          // "Xcode 27.0"
        bool signingOk = false;
        bool needProfile = false;   // no app-specific provisioning profile yet: Xcode can make one (asked first)
        bool freeAccount = false;   // a Personal Team profile: the app stops opening after 7 days
        bool codeMissing = false;   // the game's code is not made from the disc yet (the build needs it)
        std::vector<std::string> macProblems, signingProblems, deviceProblems;
        std::vector<IosDevice> devices;
        int usable = 0;
        bool deviceOk = false;      // exactly one device is in use (the only one, or the chosen one)
        std::string deviceId, deviceName;
        bool built = false, installed = false, discDone = false, discOk = false;
        std::string team;
    };
    IosFlow iosEvaluate(const IosInputs &in);
    Wizard iosWizard(const IosFlow &flow);
    // The way without Xcode: a disc or code packs, the shell, the player's app, and the device.
    Wizard iosFileWizard(bool sourceOk, const std::string &shell, const std::string &made);

    // the signing key (the maintainer section): present, fingerprint
    struct Key
    {
        bool known = false, present = false, keystoreExists = false; // present: the key and its password are both usable
        std::string fingerprint;
    };
    Key keyOf(const Json &keyStatus, const Json &doctor);
}
