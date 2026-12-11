// Sheets: Saves, Settings, Logs, the game's settings and the build folder slide in from the right over a dimmed
// window, on a spring. Escape, the scrim or the title bar's button close them.
#include "shell.h"

#include "core/i18n.h"
#include "core/text.h"
#include "model/documents.h"
#include "model/mobile_flow.h"
#include "model/os.h"
#include "model/phone_hooks.h"
#include "model/report_plan.h"
#include "model/report_share.h"
#include "model/system.h"
#include "platform/platform.h"
#include "ui/text_field.h"
#include "util/env.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <functional>
#include <map>
#include <vector>

namespace screens
{
    using namespace render;
    using core::alphaOf;
    using core::mix;
    using core::withAlpha;
    using core::rgb;
    using ui::ButtonStyle;

    namespace
    {
        bool action(Rect r, float &y, std::string_view label, ButtonStyle style, char32_t icon = 0, bool enabled = true)
        {
            const bool clicked = ui::button(label, {r.x, y, std::min(ui::buttonWidth(label, icon), r.w), px(theme::tap(38))}, style, icon, enabled);
            y += px(theme::tap(38) + 10);
            return clicked;
        }

        std::string g_confirm; // a button pressed once: the second press does it ("install", "sdk", "disc", "migrate")

        // ---- iPhone / iPad (tools/ios.py; docs/IOS.md): a personal build, made and signed on this Mac --------------
        float iosSection(App &app, Rect r, float y)
        {
            if (!launcher::os::kMac)
            {
                statusRow(r, y, false, "iOS", tr("You need a Mac with Xcode to build for iOS"));
                para(r, y, tr("The app is built from your disc with Xcode, on a Mac. Don't share it."), theme::kFaint);
                return y;
            }
            const bool free = !app.busy();
            if (!app.iosAsked && free)
                app.startIosStatus();
            para(r, y, tr("The app is built from your disc with Xcode, on a Mac. Don't share it."),
                 theme::kDim);
            const launcher::Json &st = app.ios;
            if (!st.isObject())
            {
                para(r, y, app.busy() && app.task->kind.rfind("ios_", 0) == 0 ? tr("Checking Xcode, signing and your device...")
                                                                                : tr("Not checked yet."), theme::kFaint);
                return y;
            }
            // what setup found, in its own words (Xcode, signing identity, profile, the 7-day note)
            for (const std::string &l : app.iosLines)
            {
                const size_t i = l.find_first_not_of(' ');
                if (i == std::string::npos || l.rfind("[ios]", 0) == 0 || l.rfind("+ ", 0) == 0 || l.find("local settings") != std::string::npos ||
                    l.rfind("Ready:", 0) == 0 || l.rfind("To fix", 0) == 0)
                    continue;
                const bool problem = l.compare(i, 2, "- ") == 0;
                para(r, y, l.substr(i + (problem ? 2 : 0)), problem ? theme::kAmber : theme::kFaint);
            }
            const bool ready = st["result"].str() == "ok";
            statusRow(r, y, ready, tr("Ready to build"), ready ? trf("Yes (team {0})", {st["team"].str()}) : tr("Not yet, see above"));
            const launcher::Json &devs = app.iosDevices;
            // tools/ios.py devices --json: {id, name, model, os, kind, state, why, paired}. State: ready / available (paired, the
            // tool finds it when an action runs), offline (Developer Mode off, or not reachable), unpaired (tap Trust on it).
            int paired = 0;
            for (size_t i = 0; i < devs.size(); ++i)
            {
                const launcher::Json &d = devs[i];
                const std::string state = d["state"].str();
                const bool usable = d["paired"].boolean(true) && state != "offline" && state != "unpaired";
                paired += usable ? 1 : 0;
                std::string detail = trf("{0}  \xC2\xB7  iOS {1}", {d["model"].str(), d["os"].str()});
                if (!usable)
                    detail += state == "unpaired" ? tr("  \xC2\xB7  tap Trust on it") : "  \xC2\xB7  " + d["why"].str();
                statusRow(r, y, usable, d["name"].str().empty() ? tr("Device") : d["name"].str(), detail);
            }
            if (paired > 1) // several: the one the actions use (phone.py select, remembered)
            {
                para(r, y, tr("Several devices are connected. Choose one."), theme::kAmber);
                for (size_t i = 0; i < devs.size(); ++i)
                {
                    const launcher::Json &d = devs[i];
                    if (d["state"].str() == "offline" || d["state"].str() == "unpaired")
                        continue;
                    const bool chosen = d["id"].str() == app.iosChosen;
                    const std::string label = chosen ? trf("Using {0}", {d["name"].str()}) : trf("Use {0}", {d["name"].str()});
                    if (action(r, y, label, chosen ? ButtonStyle::Primary : ButtonStyle::Ghost, theme::icon::kCheck, free && !chosen))
                        app.startIosSelect(d["id"].str(), d["name"].str());
                }
                paired = app.iosChosen.empty() ? paired : 1;
            }
            if (!devs.size())
                para(r, y, tr("Connect and unlock your iPhone or iPad, tap Trust and turn on Developer Mode."), theme::kFaint);
            // no profile for this app, or only the wildcard one (no increased memory limit): Xcode can make one, asked
            bool needProfile = false;
            for (size_t i = 0; i < st["problems"].size(); ++i)
                needProfile |= st["problems"][i].str().find("--provision") != std::string::npos;
            for (const std::string &l : app.iosLines)
                needProfile |= l.find("wildcard profile has no increased memory") != std::string::npos;
            if (needProfile)
            {
                if (g_confirm == "provision")
                {
                    para(r, y, tr("Xcode creates the permission to install the app on your device."),
                         theme::kText);
                    if (action(r, y, tr("Yes, create the profile"), ButtonStyle::Primary, theme::icon::kCheck, free))
                    {
                        g_confirm.clear();
                        app.startIosProvision();
                    }
                }
                else if (action(r, y, tr("Create the provisioning profile..."), ButtonStyle::Secondary, theme::icon::kCheck, free))
                    g_confirm = "provision";
            }
            if (action(r, y, app.busy() && app.task->kind == "ios_build" ? tr("Building...") : tr("Build for iPhone / iPad"), ButtonStyle::Primary,
                       theme::icon::kChip, free && ready))
                app.startIosBuild();
            {
                float bx = r.x;
                auto small = [&](const std::string &label, char32_t icon, bool enabled) {
                    const float w = ui::buttonWidth(label, icon);
                    if (bx > r.x && bx + w > r.right())
                    {
                        bx = r.x; // a long language: the next row rather than past the panel's edge
                        y += px(theme::tap(38) + 8);
                    }
                    const bool c = ui::button(label, {bx, y, w, px(theme::tap(38))}, ButtonStyle::Ghost, icon, enabled);
                    bx += w + px(8);
                    return c;
                };
                if (small(tr("Install and open"), theme::icon::kDownload, free && ready && paired == 1))
                    app.startIosInstall();
                if (small(tr("Show log"), theme::icon::kDocument, free && paired == 1))
                    app.startIosLog();
                if (small(tr("Check again"), theme::icon::kRefresh, free))
                    app.startIosStatus();
                y += px(theme::tap(38) + 10);
            }
            // the disc: once, 4.5 GB over the cable (or choose it in the app's Files)
            std::error_code ec;
            const double discSize = app.disc.ok ? double(std::filesystem::file_size(app.iso, ec)) : 0;
            if (g_confirm == "iosdisc")
            {
                para(r, y, trf("Copies your disc ({0}) to the device. It needs that much free space.", {core::sizeText(discSize)}),
                     theme::kText);
                if (action(r, y, tr("Copy the disc now"), ButtonStyle::Primary, theme::icon::kDisc, free && paired == 1))
                {
                    g_confirm.clear();
                    app.startIosPushDisc();
                }
            }
            else if (action(r, y, tr("Copy disc to device"), ButtonStyle::Ghost, theme::icon::kDisc, free && paired == 1 && app.disc.ok))
                g_confirm = "iosdisc";
            return y;
        }

        // ---- Mobile: phones (tools/phone.py, tools/android.py; docs/ANDROID.md, docs/IOS.md) ----------------------------
        // Android is a guided flow (model/mobile_flow.h): a checklist and ONE button that does the next missing step. Every
        // button that can't act says why in words under it and offers the step that clears it; nothing is only grey.
        // a row of buttons (wrapping when the language is long): the index pressed, or -1
        // why a button can't act, in amber, right under it
        void because(Rect r, float &y, const std::string &why) { para(r, y, why, theme::kAmber); }

        // the main button's action: a step that needs a question first only opens it
        void doStep(App &app, launcher::mobile::Do step)
        {
            using launcher::mobile::Do;
            switch (step)
            {
            case Do::SetupTools: g_confirm = "licence"; break;
            case Do::ChooseDisc: chooseIso(); break;
            case Do::BuildApp: app.startAndroidBuild(false); break;
            case Do::PreparePack: app.startAndroidPack(); break;
            case Do::FindPhone:
                app.mobileDoctorAsked = false;
                app.startPhoneStatus();
                break;
            case Do::Install: g_confirm = "install"; break;
            case Do::OpenApp: app.startPhoneOpen(); break;
            }
        }

        std::string stepName(launcher::mobile::Do step)
        {
            using launcher::mobile::Do;
            switch (step)
            {
            case Do::SetupTools: return tr("Set up the Android tools");
            case Do::ChooseDisc: return tr("Choose your disc");
            case Do::BuildApp: return tr("Build the app");
            case Do::PreparePack: return tr("Prepare the game pack");
            case Do::FindPhone: return tr("Look for the phone");
            case Do::Install: return tr("Install on the phone");
            case Do::OpenApp: return tr("Open the app on the phone");
            }
            return {};
        }

        bool g_details = false, g_maintainer = false; // the two folded parts of the page

        // a folded part's heading: a button that opens and closes it
        bool foldHeader(Rect r, float &y, const std::string &closedLabel, const std::string &openLabel, bool open)
        {
            const std::string &label = open ? openLabel : closedLabel;
            const char32_t icon = open ? theme::icon::kChevronDown : theme::icon::kChevronRight;
            const bool clicked = ui::button(label, {r.x, y, ui::buttonWidth(label, icon), px(theme::tap(38))}, ButtonStyle::Ghost, icon);
            y += px(theme::tap(38) + 10);
            return clicked;
        }

        // the steps of turning on USB debugging, for somebody who has never seen Developer options
        void usbGuide(Rect r, float &y)
        {
            eyebrowRow(r, y, tr("CONNECT YOUR PHONE"));
            const std::vector<std::string> steps = usbSteps();
            for (size_t i = 0; i < steps.size(); ++i)
                para(r, y, steps[i], i + 1 == steps.size() ? theme::kFaint : theme::kDim);
        }

        float mobile(App &app, Rect r)
        {
            namespace flow_ns = launcher::mobile;
            float y = r.y;
            if (!app.mobileOpen.empty()) // a fixture asks for a folded part or a question to be open (screenshots, tests)
            {
                const std::string &o = app.mobileOpen;
                g_details = o.find("details") != std::string::npos;
                g_maintainer = o.find("maintainer") != std::string::npos;
                g_confirm = o.find("licence") != std::string::npos ? "licence" : o.find("install") != std::string::npos ? "install"
                          : o.find("key") != std::string::npos ? "key" : "";
                app.mobileOpen.clear();
            }
            if (!app.phoneAsked && !app.busy())
                app.startPhoneStatus();
            const launcher::Json &p = app.phone;
            const bool asking = app.busy() && app.task->kind == "phone_status";
            const bool free = !app.busy();
            eyebrowRow(r, y, tr("ANDROID"));
            para(r, y, tr("Android needs the app and a game pack made from your disc on this computer."));
            y += px(8);
            if (!p.isObject())
            {
                para(r, y, asking ? tr("Checking the Android tools and the phone...") : tr("Not checked yet."), theme::kFaint);
                if (action(r, y, tr("Check"), ButtonStyle::Ghost, theme::icon::kRefresh, free))
                    app.startPhoneStatus();
                return y;
            }
            const flow_ns::Flow flow = flow_ns::evaluate({p, app.mobileDoctor, app.disc.ok, app.phoneInstalledRun, app.phoneChosen});
            const launcher::Json &apk = p["apk"];
            const launcher::Json &pk = p["pack"];

            // ---- the checklist ----
            eyebrowRow(r, y, tr("STEP BY STEP"));
            for (const flow_ns::Item &it : flow.items)
                statusRow(r, y, it.mark == flow_ns::Mark::Ok, it.title, it.detail);
            y += px(8);

            // ---- the one button ----
            if (g_confirm == "licence" && flow.next == flow_ns::Do::SetupTools)
            {
                para(r, y, tr("This installs Google's Android tools into this app's folder. It means accepting Google's licences."), theme::kText);
                if (flow.licencesPending > 0)
                    para(r, y, trf("Google's licences to accept: {0}. They cover the Android SDK and NDK.",
                                   {std::to_string(flow.licencesPending)}), theme::kFaint);
                if (!flow.missingTools.empty())
                {
                    std::string list;
                    for (const std::string &m : flow.missingTools)
                        list += (list.empty() ? "" : ", ") + m;
                    para(r, y, trf("To install: {0}", {list}), theme::kFaint);
                }
                const int pressed = ui::buttonRow(r, y, {{tr("I accept: install"), ButtonStyle::Primary, theme::icon::kDownload, free},
                                                     {tr("Read the licence"), ButtonStyle::Ghost, theme::icon::kOpen, true},
                                                     {tr("Not now"), ButtonStyle::Ghost, 0, true}}, 38);
                if (pressed == 0)
                {
                    g_confirm.clear();
                    app.startAndroidLicences();
                }
                else if (pressed == 1)
                    launcher::openUrl("https://developer.android.com/studio/terms");
                else if (pressed == 2)
                    g_confirm.clear();
            }
            else if (g_confirm == "install" && flow.next == flow_ns::Do::Install)
            {
                para(r, y, trf("Install the app and pack on {0}? Your saves stay.", {flow.phoneName}), theme::kText);
                const int pressed = ui::buttonRow(r, y, {{trf("Yes, install on {0}", {flow.phoneName}), ButtonStyle::Primary, theme::icon::kDownload, free},
                                                     {tr("Not now"), ButtonStyle::Ghost, 0, true}}, 38);
                if (pressed == 0)
                {
                    g_confirm.clear();
                    app.startPhoneInstall();
                }
                else if (pressed == 1)
                    g_confirm.clear();
            }
            else
            {
                std::vector<ui::RowButton> row = {{flow.label, ButtonStyle::Primary, flow.next == flow_ns::Do::OpenApp ? theme::icon::kPlay : theme::icon::kChevronRight, free}};
                if (!flow.appOk)
                    row.push_back({tr("Use a ready-made APK"), ButtonStyle::Ghost, theme::icon::kOpenFile, free});
                if (flow.next != flow_ns::Do::FindPhone) // (that step's own button already looks again)
                    row.push_back({tr("Look again"), ButtonStyle::Ghost, theme::icon::kRefresh, free});
                const int pressed = ui::buttonRow(r, y, row, 38);
                if (pressed == 0)
                    doStep(app, flow.next);
                else if (pressed >= 1 && row[size_t(pressed)].label == tr("Use a ready-made APK"))
                    chooseApk(app);
                else if (pressed >= 1)
                {
                    app.mobileDoctorAsked = false;
                    app.startPhoneStatus();
                }
            }
            para(r, y, flow.why, theme::kFaint);
            if (!flow.appOk && flow.next != flow_ns::Do::BuildApp)
                para(r, y, tr("A ready-made APK from a release skips the build."), theme::kFaint);
            if (flow.next == flow_ns::Do::PreparePack || flow.next == flow_ns::Do::ChooseDisc)
                para(r, y, tr("The pack is made from your disc. Keep it to yourself."), theme::kFaint);
            if (!app.mobileNote.empty())
                para(r, y, app.mobileNote, theme::kTeal);

            // several phones: which one
            if (flow.ready > 1)
            {
                eyebrowRow(r, y, tr("WHICH PHONE?"));
                for (const flow_ns::PhoneRow &ph : flow.phones)
                {
                    if (!ph.ready)
                        continue;
                    const bool chosen = ph.serial == flow.phoneSerial;
                    const int pressed = ui::buttonRow(r, y, {{chosen ? trf("Using {0}", {ph.name}) : trf("Use {0}", {ph.name}),
                                                          chosen ? ButtonStyle::Primary : ButtonStyle::Ghost, theme::icon::kCheck, free && !chosen}}, 38);
                    if (pressed == 0)
                        app.startPhoneSelect(ph.serial);
                    if (ph.kind == "emulator")
                        para(r, y, tr("This one is an emulator, not a real phone."), theme::kFaint);
                }
            }
            if (flow.hint == "usb")
            {
                y += px(6);
                usbGuide(r, y);
            }
            divider(r, y);

            // ---- details (folded): the tools, the files, the phone, the other buttons ----
            if (foldHeader(r, y, tr("Show details"), tr("Hide details"), g_details))
                g_details = !g_details;
            if (g_details)
            {
                eyebrowRow(r, y, tr("BUILD TOOLS FOR ANDROID"));
                statusRow(r, y, p["java"]["ok"].boolean(), "JDK 17+", p["java"]["ok"].boolean() ? tr("installed") : tr("missing"));
                statusRow(r, y, !p["sdk"].str().empty(), "Android SDK", p["sdk"].str().empty() ? tr("missing") : p["sdk"].str());
                statusRow(r, y, p["ndk"].boolean(), "NDK 28.2", p["ndk"].boolean() ? tr("installed") : tr("missing"));
                statusRow(r, y, p["cmake"].boolean(), "CMake 3.31.5", p["cmake"].boolean() ? tr("installed") : tr("missing"));
                const std::string gl = p["glslang"].str();
                statusRow(r, y, true, tr("Shader compiler"), // nothing to install: the first Android build makes it
                           gl.empty() ? tr("glslang is built at the first Android build")
                           : gl.find("shader-tools") != std::string::npos ? tr("glslang, built by this project")
                                                                           : trf("glslang: {0}", {gl}));
                // what the doctor adds (tools/android.py doctor --json): the licences, Gradle, the pinned source libraries
                for (size_t i = 0; i < app.mobileDoctor["items"].size(); ++i)
                {
                    const launcher::Json &it = app.mobileDoctor["items"][i];
                    const std::string id = it["id"].str();
                    if (id == "licences" || id == "gradle" || id == "deps")
                        statusRow(r, y, it["ok"].boolean(),
                                   id == "licences" ? tr("Google's licences") : id == "gradle" ? "Gradle" : tr("Source libraries"), it["ok"].boolean() ? tr("ready") : it["detail"].str());
                }
                y += px(8);
                eyebrowRow(r, y, tr("THE APP"));
                if (apk["present"].boolean())
                {
                    y += row({r.x, y, r.w, 0}, apk["prebuilt"].boolean() ? tr("APK (prebuilt)") : tr("APK (built here)"), apk["path"].str());
                    y += row({r.x, y, r.w, 0}, tr("Size"), core::sizeText(apk["size"].num()));
                }
                else
                    para(r, y, tr("Build the app or use a ready-made APK."), theme::kFaint);
                if (action(r, y, tr("Choose the APK file"), ButtonStyle::Ghost, theme::icon::kOpenFile, free))
                    chooseApk(app);
                y += px(8);
                eyebrowRow(r, y, tr("THE GAME PACK"));
                if (pk["present"].boolean())
                {
                    y += row({r.x, y, r.w, 0}, tr("Pack"), pk["path"].str());
                    y += row({r.x, y, r.w, 0}, tr("Size"), core::sizeText(pk["size"].num()));
                    y += row({r.x, y, r.w, 0}, tr("Interface"), pk["abi"].str());
                }
                if (p["abi_match"].type() == launcher::Json::Type::Bool)
                    para(r, y, p["abi_match"].boolean() ? tr("The app and the pack are from the same version.")
                                                        : tr("Versions differ. Prepare the pack or rebuild the app."),
                         p["abi_match"].boolean() ? theme::kTeal : theme::kAmber);
                const bool packReady = free && app.disc.ok && flow.toolsOk;
                if (action(r, y, app.busy() && app.task->kind == "android_pack" ? tr("Preparing the pack...") : tr("Prepare game pack"),
                           ButtonStyle::Primary, theme::icon::kChip, packReady))
                    app.startAndroidPack();
                if (!app.disc.ok)
                    because(r, y, tr("Choose your disc first. The pack is made from it."));
                else if (!flow.toolsOk)
                    because(r, y, tr("Set up the Android tools first."));
                para(r, y, tr("The pack is made from your disc. Keep it to yourself."), theme::kFaint);
                y += px(8);

                eyebrowRow(r, y, tr("THE PHONE"));
                for (const flow_ns::PhoneRow &ph : flow.phones)
                    statusRow(r, y, ph.ready,
                               ph.ready ? tr("Phone") : ph.unsupported ? tr("Phone (can't run the game)") : tr("Phone (not allowed)"), ph.ready ? ph.name : ph.name + ": " + ph.problem);
                if (flow.phones.empty())
                    para(r, y, p["adb"].str().empty() ? tr("adb is missing. It comes with the Android SDK's platform-tools.")
                                                       : tr("No phone found. Connect it by USB with USB debugging on."), theme::kFaint);
                const bool canInstall = free && flow.installBlocked.empty();
                if (action(r, y, tr("Install on phone"), ButtonStyle::Primary, theme::icon::kDownload, canInstall))
                    g_confirm = "install";
                if (!flow.installBlocked.empty())
                {
                    because(r, y, flow.installBlocked);
                    if (action(r, y, stepName(flow.installFix), ButtonStyle::Secondary, theme::icon::kChevronRight, free))
                        doStep(app, flow.installFix);
                }
                {
                    const std::string copyLabel = tr("Copy to a folder"), logLabel = tr("Phone log");
                    const int pressed = ui::buttonRow(r, y, {{copyLabel, ButtonStyle::Ghost, theme::icon::kFolder, free && (apk["present"].boolean() || pk["present"].boolean())},
                                                         {logLabel, ButtonStyle::Ghost, theme::icon::kDocument, free && flow.ready >= 1}}, 38);
                    if (pressed == 0)
                        pickFolder(tr("Copy the app and the pack to"), launcher::knownFolder(launcher::Folder::Documents),
                                   [&app](const std::filesystem::path &f) { app.startPhoneCopy(f); });
                    else if (pressed == 1)
                        app.startPhoneLog();
                }
                para(r, y, tr("No USB? Copy both files to the phone and import the pack in the app."), theme::kFaint);
                divider(r, y);
            }

            // ---- sharing your own APK (folded): for whoever hands the app to others ----
            if (foldHeader(r, y, tr("Share your APK"), tr("Share your APK"), g_maintainer))
                g_maintainer = !g_maintainer;
            if (g_maintainer)
            {
                const flow_ns::Key key = flow_ns::keyOf(app.mobileKey, app.mobileDoctor);
                const std::filesystem::path apkDir = std::filesystem::path(apk["path"].str()).parent_path();
                const std::filesystem::path releaseApk = apkDir / "GTASARecompiled-release.apk";
                std::error_code ec;
                const bool haveRelease = !apk["path"].str().empty() && std::filesystem::is_regular_file(releaseApk, ec);
                para(r, y, tr("To share your build, sign it with your own key. Back the key up and never share it."));
                statusRow(r, y, key.present, tr("Signing key"),
                           key.present ? (key.fingerprint.empty() ? tr("Made") : trf("Fingerprint {0}", {key.fingerprint}))
                           : key.known ? tr("None yet") : tr("Not known yet"));
                if (g_confirm == "key")
                {
                    para(r, y, tr("Back up this key and never share it. Without it you can't update your app, and users would lose their saves reinstalling."), theme::kText);
                    const int pressed = ui::buttonRow(r, y, {{tr("Create the key"), ButtonStyle::Primary, theme::icon::kCheck, free},
                                                         {tr("Not now"), ButtonStyle::Ghost, 0, true}}, 38);
                    if (pressed == 0)
                    {
                        g_confirm.clear();
                        app.startKeyCreate();
                    }
                    else if (pressed == 1)
                        g_confirm.clear();
                }
                else
                {
                    const bool canBuild = free && key.present && flow.toolsOk;
                    const int pressed = ui::buttonRow(r, y, {{tr("Create my signing key"), key.present ? ButtonStyle::Ghost : ButtonStyle::Primary, theme::icon::kRepair, free && !key.present},
                                                         {tr("Back up the key"), ButtonStyle::Ghost, theme::icon::kSave, free && key.present},
                                                         {tr("Build the release APK"), ButtonStyle::Ghost, theme::icon::kChip, canBuild}}, 38);
                    if (pressed == 0)
                        g_confirm = "key";
                    else if (pressed == 1)
                        pickFolder(tr("Back up the key to"), launcher::knownFolder(launcher::Folder::Documents),
                                   [&app](const std::filesystem::path &f) { app.startKeyBackup(f); });
                    else if (pressed == 2)
                        app.startAndroidBuild(true);
                    if (key.present)
                        para(r, y, tr("Keep a backup of your key on another drive."), theme::kFaint);
                    else
                        because(r, y, tr("Create the key first."));
                    if (key.present && !flow.toolsOk)
                        because(r, y, tr("Set up the Android tools first."));
                    const bool fileManager = launcher::caps().hasFileManager;
                    const int shown = ui::buttonRow(r, y, {{tr("Show the APK file"), ButtonStyle::Ghost, theme::icon::kFolder, haveRelease && fileManager},
                                                       {tr("Copy the APK to a folder"), ButtonStyle::Ghost, theme::icon::kOpenFile, haveRelease && free}}, 38);
                    if (shown == 0)
                        launcher::openFolder(apkDir);
                    else if (shown == 1)
                        pickFolder(tr("Copy the APK to"), launcher::knownFolder(launcher::Folder::Documents),
                                   [&app, releaseApk](const std::filesystem::path &f) {
                                       std::error_code e;
                                       std::filesystem::create_directories(f, e);
                                       std::filesystem::copy_file(releaseApk, f / releaseApk.filename(),
                                                                  std::filesystem::copy_options::overwrite_existing, e);
                                       app.say(e ? tr("The APK couldn't be copied there.") : trf("Copied to {0}", {launcher::pathText(f)}));
                                   });
                    if (!haveRelease)
                        because(r, y, tr("There is no release APK yet: build it first."));
                }
                divider(r, y);
            }

            eyebrowRow(r, y, tr("IPHONE AND IPAD"));
            y = iosSection(app, r, y);
            return y;
        }

        // a screenshot run takes SA_LAUNCHER_PICK_FILE instead of opening a dialog (tools/saves_launcher_check.py)
        bool savesPickInTest(std::filesystem::path &out)
        {
            if (!shell.options.screenshot)
                return false;
            out = launcher::pathFrom(sa_env::strOr("SA_LAUNCHER_PICK_FILE"));
            return !out.empty();
        }

        void savesDialog(std::function<void()> work)
        {
            if (shell.options.screenshot)
                work(); // no dialog in a screenshot run
            else
                shell.pending = std::move(work);
        }

        // ---- Saves: the memory card (tools/backup.py) ------------------------------------------------------------
        float saves(App &app, Rect r)
        {
            float y = r.y;
            if (!shell.backupsAsked && !app.busy())
            {
                shell.backupsAsked = true;
                app.startBackupList();
            }
            eyebrowRow(r, y, tr("MEMORY CARD"));
            para(r, y, tr("Rebuilds and updates never touch your saves."));
            y += row({r.x, y, r.w, 0}, tr("Folder"), launcher::pathText(app.savesFolder()));
            y += px(6);
            const std::string backUpLabel = tr("Back up now"), openLabel = tr("Open the folder");
            const float w1 = ui::buttonWidth(backUpLabel, theme::icon::kSave);
            if (ui::button(backUpLabel, {r.x, y, w1, px(theme::tap(38))}, ButtonStyle::Primary, theme::icon::kSave, !app.busy()))
                app.startBackup();
            if (launcher::caps().hasFileManager &&
                ui::button(openLabel, {r.x + w1 + px(8), y, ui::buttonWidth(openLabel, theme::icon::kFolder), px(theme::tap(38))},
                           ButtonStyle::Ghost, theme::icon::kFolder))
                launcher::openFolder(app.savesFolder());
            y += px(theme::tap(38) + 10);
            divider(r, y);

            // ---- import and export (model/saves_native.h): a PS2 save, a save folder, a zip, a PS2 memory card image ----
            eyebrowRow(r, y, tr("IMPORT AND EXPORT"));
            para(r, y, tr("Import a PS2 or PC save: a save file, .psu or .max file, .zip or memory card image, or a save folder. Your saves are backed up first and never overwritten."));
            const bool free = !app.busy() && !app.gameRunning;
            if (action(r, y, tr("Import a PS2 or PC save"), ButtonStyle::Primary, theme::icon::kDownload, free))
                savesDialog([&app] {
                    std::filesystem::path picked;
                    const std::string title = tr("Choose a save, a .psu file, a zip or a memory card image"), all = tr("All files");
                    if (savesPickInTest(picked) || platform::openFileDialog(picked, title.c_str(), {{all.c_str(), "*"}}))
                        app.startSavesImport(picked);
                });
            if (action(r, y, tr("Import a save folder"), ButtonStyle::Ghost, theme::icon::kFolder, free))
                savesDialog([&app] {
                    std::filesystem::path picked;
                    if (savesPickInTest(picked) || platform::openFolderDialog(picked, tr("Choose the save folder (or the memory card folder)").c_str(),
                                                                              launcher::knownFolder(launcher::Folder::Documents)))
                        app.startSavesImport(picked);
                });
            if (action(r, y, tr("Export my saves (zip)"), ButtonStyle::Ghost, theme::icon::kSave, free && app.saves.size() > 0))
            {
                if (launcher::share::isSheet())
                    app.startSavesExport(); // a phone: the share sheet
                else
                    savesDialog([&app] {
                        std::filesystem::path picked;
                        if (savesPickInTest(picked) || platform::openFolderDialog(picked, tr("Export the saves to").c_str(), launcher::knownFolder(launcher::Folder::Documents)))
                            app.startSavesExport(picked);
                    });
            }
            if (action(r, y, tr("Export as a memory card image (.ps2)"), ButtonStyle::Ghost, theme::icon::kSave, free && app.saves.size() > 0))
            {
                if (launcher::share::isSheet())
                    app.startSavesExportCard();
                else
                    savesDialog([&app] {
                        std::filesystem::path picked;
                        if (savesPickInTest(picked) || platform::openFolderDialog(picked, tr("Export the saves to").c_str(), launcher::knownFolder(launcher::Folder::Documents)))
                            app.startSavesExportCard(picked);
                    });
            }
            if (app.saves.size() > 0)
                para(r, y, tr("To export one save as a zip or a .psu file, use Export on its row below."), theme::kFaint);
            if (app.busy() && app.task->kind.rfind("saves_", 0) == 0)
            {
                busyLine(r, y, app.task->title);
                y += px(34);
            }
            if (!app.savesError.empty())
                para(r, y, app.savesError, theme::kRed);
            else if (!app.savesNote.empty())
                para(r, y, app.savesNote, theme::kTeal);
            divider(r, y);

            eyebrowRow(r, y, tr("ON THE CARD"));
            if (!app.saves.size())
                para(r, y, app.busy() && app.task->kind == "backup_list" ? tr("Loading...") : tr("Nothing yet. Save in the game and it "
                                                                                                 "shows up here."), theme::kFaint);
            for (size_t i = 0; i < app.saves.size(); ++i)
            {
                const launcher::Json &sv = app.saves[i];
                const Rect item{r.x - px(10), y, r.w + px(20), px(50)};
                ui::pushId(1000 + int(i));
                rect(item, theme::ink(ui::mouseOver(item) ? 0.035f : 0.0f), px(10));
                const std::string saveName = sv["name"].str();
                const bool isSaveFile = saveName.size() > 2 && saveName.compare(saveName.size() - 2, 2, ".b") == 0; // the gallery etc. have no export
                const std::string exportLabel = tr("Export");
                const float ew = isSaveFile ? ui::buttonWidth(exportLabel, theme::icon::kSave) : 0.0f;
                drawIcon(kFontIcons, px(15), item.x + px(26), item.cy(), theme::kTeal, theme::icon::kSave);
                const float textW = item.w - px(60) - (ew > 0 ? ew + px(8) : 0.0f);
                ui::label(kFontSemibold, px(theme::bodyText()), {item.x + px(48), item.y + px(5), textW, px(22)}, theme::kText, saveName);
                ui::label(kFontBody, px(theme::smallText()), {item.x + px(48), item.y + px(26), textW, px(20)}, theme::kFaint,
                          launcher::report::whenText(sv["time"].num()) + "  \xC2\xB7  " + core::sizeText(sv["size"].num()) + "  \xC2\xB7  " + sv["folder"].str());
                const bool opened = isSaveFile && shell.exportSave == saveName;
                if (isSaveFile && ui::button(exportLabel, {item.right() - ew - px(10), item.cy() - px(theme::tap(36)) / 2, ew, px(theme::tap(36))},
                                             opened ? ButtonStyle::Secondary : ButtonStyle::Ghost, theme::icon::kSave, free))
                    shell.exportSave = opened ? std::string() : saveName;
                ui::popId();
                y += item.h + px(4);
                if (opened) // the formats of one save: a folder zip (any platform imports it), a .psu (PS2 tools, other emulators)
                {
                    const struct
                    {
                        const char *format;
                        std::string label;
                    } formats[] = {{"zip", tr("As a zip (the save folder)")}, {"psu", tr("As a .psu file")}};
                    for (const auto &f : formats)
                    {
                        ui::pushId(2000 + int(i) * 4 + (f.format[0] == 'z' ? 0 : 1));
                        if (action({r.x + px(24), 0, r.w - px(24), 0}, y, f.label, ButtonStyle::Ghost, theme::icon::kSave, free))
                        {
                            const std::string fmt = f.format;
                            shell.exportSave.clear();
                            if (launcher::share::isSheet())
                                app.startSavesExportOne(saveName, fmt);
                            else
                                savesDialog([&app, saveName, fmt] {
                                    std::filesystem::path picked;
                                    if (savesPickInTest(picked) || platform::openFolderDialog(picked, tr("Export the save to").c_str(),
                                                                                              launcher::knownFolder(launcher::Folder::Documents)))
                                        app.startSavesExportOne(saveName, fmt, picked);
                                });
                        }
                        ui::popId();
                    }
                }
            }
            y += px(4);
            divider(r, y);

            eyebrowRow(r, y, tr("BACKUPS"));
            if (app.busy() && (app.task->kind == "backup_list" || app.task->kind == "backup"))
            {
                busyLine(r, y, tr("Loading..."));
                y += px(34);
            }
            else if (!app.backups.size())
                para(r, y, tr("None yet."), theme::kFaint);
            else
                for (size_t i = 0; i < app.backups.size(); ++i)
                {
                    const launcher::Json &b = app.backups[i];
                    const std::string name = b["name"].str();
                    const Rect item{r.x - px(10), y, r.w + px(20), px(56)};
                    ui::pushId(int(i));
                    const bool over = ui::mouseOver(item);
                    rect(item, theme::ink(over ? 0.035f : 0.0f), px(10));
                    drawIcon(kFontIcons, px(15), item.x + px(26), item.cy(), theme::kPink, theme::icon::kSave);
                    ui::label(kFontSemibold, px(theme::bodyText()), {item.x + px(48), item.y + px(8), item.w - px(170), px(22)}, theme::kText, name);
                    ui::label(kFontBody, px(theme::smallText()), {item.x + px(48), item.y + px(29), item.w - px(170), px(20)}, theme::kFaint,
                              launcher::report::whenText(b["time"].num()) + "  \xC2\xB7  " + b["saves"].str());
                    const std::string restoreLabel = tr("Restore");
                    const float bw = ui::buttonWidth(restoreLabel, theme::icon::kUndo);
                    if (ui::button(restoreLabel, {item.right() - bw - px(10), item.y + px(10), bw, px(theme::tap(36))}, ButtonStyle::Ghost, theme::icon::kUndo,
                                   !app.busy() && !app.gameRunning))
                    {
                        shell.restoreName = name;
                        openDialog(Dialog::Restore);
                    }
                    ui::popId();
                    y += item.h + px(4);
                }
            if (app.gameRunning)
                para(r, y, tr("Quit the game to restore a backup."), theme::kAmber);
            y += px(4);
            if (launcher::caps().hasFileManager && action(r, y, tr("Open the backups folder"), ButtonStyle::Ghost, theme::icon::kFolder))
                launcher::openFolder(app.savesFolder() / "backups");
            return y;
        }

        // ---- Settings: the launcher's own options -------------------------------------------------------------------
        // `label` and `detail` are already translated
        bool toggleRow(Rect r, float &y, const char *id, std::string_view label, bool &value, std::string_view detail = {})
        {
            const Rect line{r.x, y, r.w, px(theme::tap(30))};
            ui::label(kFontBody, px(theme::bodyText()), {line.x, line.y, line.w - px(60), line.h}, theme::kText, label);
            const bool changed = ui::toggle(id, {line.right() - px(44), line.y, px(44), line.h}, value);
            y += px(theme::tap(30) + 4);
            if (!detail.empty())
                para(r, y, detail, theme::kFaint);
            return changed;
        }

        // ---- Language: the launcher's own language, a sheet of its own -----------------------------------------------
        float language(App &app, Rect r)
        {
            float y = r.y;
            std::vector<i18n::Language> options = {{"system", tr("Same as the system")}};
            for (const i18n::Language &l : i18n::languages())
                options.push_back(l);
            bool changed = false;
            for (size_t i = 0; i < options.size(); ++i)
            {
                const float h = px(theme::tap(44));
                if (ui::choiceRow("#lang" + options[i].code, {r.x - px(10), y, r.w + px(20), h}, options[i].name, "",
                                  app.settings.language == options[i].code))
                {
                    app.settings.language = options[i].code;
                    app.applyLanguage();
                    changed = true;
                }
                y += h + px(2);
            }
            if (changed)
                app.saveSettings();
            return y;
        }

        // ---- Game language: the language of the game's own text (sa.ini game.language), beside Play ------------------------
        // What the "Add a language" part keeps between frames: the file picked, the name typed, the slot chosen
        namespace fs = std::filesystem;
        struct LanguagePick
        {
            fs::path source;
            std::string name;
            int slot = 0; // 2..5
        };
        LanguagePick g_langPick;

        // the file (or folder) of a language to add; a dialog between frames, the choice kept for the Install button
        // (a screenshot run takes SA_LAUNCHER_PICK_FILE instead of opening a dialog: tests)
        void pickLanguageSource(bool folder)
        {
            if (shell.options.screenshot)
            {
                g_langPick.source = launcher::pathFrom(sa_env::strOr("SA_LAUNCHER_PICK_FILE"));
                return;
            }
            shell.pending = [folder] {
                fs::path picked;
                const std::string title = folder ? tr("Add a language: choose the folder with its text file") : tr("Add a language: choose its .gxt text file");
                const std::string typeName = tr("Text files (*.gxt)"), allName = tr("All files");
                const bool ok = folder ? platform::openFolderDialog(picked, title.c_str(), launcher::knownFolder(launcher::Folder::Downloads))
                                       : platform::openFileDialog(picked, title.c_str(), {{typeName.c_str(), "*.gxt"}, {allName.c_str(), "*"}});
                if (ok)
                    g_langPick.source = picked;
            };
        }

        float addLanguage(App &app, Rect r, float y)
        {
            divider(r, y);
            eyebrowRow(r, y, tr("Add a language"));
            para(r, y, tr("Add your own .gxt translation to a spare slot. Pick the slot that has your accents."), theme::kFaint);
            if (action(r, y, tr("Choose a text file..."), ButtonStyle::Secondary, theme::icon::kOpenFile))
                pickLanguageSource(false);
            if (action(r, y, tr("Choose a folder..."), ButtonStyle::Ghost, theme::icon::kFolder))
                pickLanguageSource(true);
            const unsigned onDisc = app.gameLanguagesOnDisc();
            const unsigned have = app.gameLanguagesAvailable();
            if (g_langPick.source.empty())
                return y;
            if (g_langPick.slot < 2 || g_langPick.slot > 5 || (onDisc >> (g_langPick.slot - 1) & 1u))
            {
                g_langPick.slot = 0; // the first slot the disc does not have, empty ones first
                for (int pass = 0; pass < 2 && !g_langPick.slot; ++pass)
                    for (int v = 2; v <= 5 && !g_langPick.slot; ++v)
                        if (!(onDisc >> (v - 1) & 1u) && (pass == 1 || !(have >> (v - 1) & 1u)))
                            g_langPick.slot = v;
            }
            para(r, y, trf("File: {0}", {launcher::documents::displayName(g_langPick.source)}), theme::kText);
            ui::textField("#langname", {r.x, y, r.w, px(theme::tap(36))}, g_langPick.name, tr("Its name, e.g. Português (empty: the slot's name)"), 60);
            y += px(theme::tap(36) + 8);
            for (int v = 2; v <= 5; ++v)
            {
                const bool disc = (onDisc >> (v - 1) & 1u) != 0, there = (have >> (v - 1) & 1u) != 0;
                std::string title = std::string(gameLanguageNative(v));
                const std::string given = app.gameLanguageName(v);
                if (!given.empty())
                    title += "  (" + given + ")";
                const std::string detail = disc ? tr("Your disc has it: never replaced") : there ? tr("A text file is there: it is replaced") : tr("Free");
                const float h = px(56);
                if (ui::choiceRow("#langslot" + std::to_string(v), {r.x - px(10), y, r.w + px(20), h}, title, detail, g_langPick.slot == v, !disc))
                    g_langPick.slot = v;
                y += h + px(2);
            }
            if (action(r, y, tr("Add the language"), ButtonStyle::Primary, theme::icon::kDownload, g_langPick.slot >= 2))
            {
                std::string error;
                if (app.installGameLanguage(g_langPick.source, g_langPick.slot, g_langPick.name, error))
                {
                    toast(tr("Language added. Choose it above."), 0);
                    g_langPick = {};
                }
                else
                    toast(error, theme::kRed);
            }
            return y;
        }

        // ---- Frame generation (Lossless Scaling), Android: the game's display.lsfg* keys and the player's own Lossless.dll -------
        // (the game keeps the copy in its private folder; docs/ANDROID.md "Frame generation (LSFG)". Nothing of it is shipped.)
        std::string g_lsfgMessage;
        void pickLsfgDll(App &app)
        {
            if (shell.options.screenshot)
                return;
            shell.pending = [&app] {
                fs::path picked;
                const std::string title = tr("Choose your Lossless.dll");
                const std::string typeName = tr("Lossless.dll"), allName = tr("All files");
                if (!platform::openFileDialog(picked, title.c_str(), {{typeName.c_str(), "*.dll"}, {allName.c_str(), "*"}}))
                    return;
                std::string error;
                if (app.installLsfgDll(picked, error))
                {
                    g_lsfgMessage.clear();
                    toast(tr("Lossless.dll chosen. Turn frame generation on below."), 0);
                }
                else
                {
                    g_lsfgMessage = error;
                    toast(error, theme::kRed);
                }
            };
        }

        void drawLsfgSettings(App &app, Rect r, float &y)
        {
            const bool locked = app.gameRunning;
            eyebrowRow(r, y, tr("FRAME GENERATION (LOSSLESS SCALING)"));
            para(r, y, tr("Uses Lossless.dll from your own copy of Lossless Scaling. Choose it, then turn this on."),
                 theme::kFaint);
            const sa_lsfg_store::Info dll = app.lsfgDll();
            if (!dll.present)
                para(r, y, tr("No Lossless.dll chosen yet."), theme::kAmber);
            else
                para(r, y, trf("Lossless.dll: {0}, {1}, SHA-1 {2}{3}", {dll.name, sa_lsfg_store::lsfgMegabytes(dll.size), dll.sha1.substr(0, 8),
                                                                         dll.looksLikeDll ? "" : std::string(" ") + tr("(not a Windows DLL)")}),
                     dll.looksLikeDll ? theme::kText : theme::kAmber);
            if (!g_lsfgMessage.empty())
                para(r, y, g_lsfgMessage, theme::kRed);
            if (action(r, y, dll.present ? tr("Choose another Lossless.dll...") : tr("Choose Lossless.dll..."), ButtonStyle::Secondary,
                       theme::icon::kOpenFile, !locked))
                pickLsfgDll(app);
            if (dll.present && action(r, y, tr("Remove the copy"), ButtonStyle::Ghost, theme::icon::kClose, !locked))
            {
                app.removeLsfgDll();
                g_lsfgMessage.clear();
                toast(tr("Lossless.dll removed. Your original file is untouched."), 0);
            }

            App::LsfgChoice c = app.lsfgChoice();
            bool changed = false;
            int on = c.on ? 1 : 0;
            if (ui::segmented("#lsfg-on", {r.x, y, std::min(r.w, px(340)), px(theme::tap(38))}, {tr("Off"), tr("On")}, on, !locked && dll.present))
            {
                c.on = on == 1;
                changed = true;
            }
            y += px(theme::tap(38) + 10);
            int mult = c.mult - 2;
            if (ui::segmented("#lsfg-mult", {r.x, y, std::min(r.w, px(340)), px(theme::tap(38))}, {"2x", "3x", "4x"}, mult, !locked))
            {
                c.mult = mult + 2;
                changed = true;
            }
            y += px(theme::tap(38) + 10);
            static const int flows[] = {25, 50, 75, 100};
            int flow = 1;
            for (int i = 0; i < 4; ++i)
                if (flows[i] <= c.flow)
                    flow = i;
            if (ui::segmented("#lsfg-flow", {r.x, y, std::min(r.w, px(420)), px(theme::tap(38))}, {"25%", "50%", "75%", "100%"}, flow, !locked))
            {
                c.flow = flows[flow];
                changed = true;
            }
            y += px(theme::tap(38) + 10);
            para(r, y, tr("Shows extra frames between game frames. Lower detail costs less GPU."),
                 theme::kFaint);
            if (changed)
            {
                if (app.setLsfgChoice(c))
                    toast(tr("Saved. It applies the next time the game starts."), 0);
                else
                    toast(tr("Couldn't save the choice. Is sa.ini read-only?"), theme::kAmber);
            }
            if (locked)
                para(r, y, tr("The game is running. Change these after you quit it."), theme::kFaint);
        }

        float gameLanguage(App &app, Rect r)
        {
            float y = r.y;
            para(r, y, tr("\"Automatic\" keeps what your save already uses."),
                 theme::kFaint);
            para(r, y, tr("The USA disc is English only. For other languages, add your own text file."), theme::kFaint);
            const int now = app.gameLanguage();
            const bool locked = app.gameRunning;
            const unsigned have = app.gameLanguagesAvailable();
            const unsigned onDisc = app.gameLanguagesOnDisc();
            for (int v = 0; v <= 5; ++v)
            {
                const bool there = v == 0 || (have >> (v - 1) & 1u) != 0;
                const float h = v == 0 || !there ? px(56) : px(theme::tap(44));
                const std::string title = v == 0 ? tr("Automatic") : gameLanguageLabel(app, v);
                const std::string detail = v == 0   ? tr("The game's own choice (its Menu > Language)")
                                           : !there ? tr("No text file yet: add one below")
                                           : (onDisc >> (v - 1) & 1u) ? std::string() : v >= 2 ? tr("From your languages folder") : std::string();
                if (ui::choiceRow("#gamelang" + std::to_string(v), {r.x - px(10), y, r.w + px(20), h}, title, detail, now == v, !locked && (there || now == v)))
                {
                    if (!app.setGameLanguage(v))
                        toast(tr("Couldn't save the choice. Is sa.ini read-only?"), theme::kAmber);
                    else if (v != now)
                        toast(tr("Game language saved."), 0);
                }
                y += h + px(2);
            }
            para(r, y, tr("Languages folder (you can also copy FRENCH.GXT, GERMAN.GXT and so on here):"), theme::kFaint);
            para(r, y, launcher::pathText(app.languagesFolder()), theme::kFaint);
            if (locked)
                para(r, y, tr("The game is running. Change these after you quit it."), theme::kFaint);
            else
            y = addLanguage(app, r, y);
            for (int v = 2; v <= 5; ++v)
                if ((app.gameLanguagesAvailable() >> (v - 1) & 1u) && !(app.gameLanguagesOnDisc() >> (v - 1) & 1u))
                    if (action(r, y, trf("Remove {0}", {gameLanguageLabel(app, v)}), ButtonStyle::Ghost, theme::icon::kClose, !locked))
                        app.removeGameLanguage(v);
            return y;
        }

        // ---- Game keys: what the F keys do in the game, beside Play (the defaults: docs/CONTROLS.md "Menu keys") -------------
        void keycap(Rect r, std::string_view key)
        {
            const float radius = px(6);
            rect(r.offset(0, px(2)), theme::ink(0.10f), radius); // the key's side, under it
            rectEx(r, theme::kSurfaceTop, theme::kSurfaceHi, radius, theme::ink(0.12f), ui::hairline());
            ui::label(kFontSemibold, px(theme::smallText()), r, theme::kText, key, ui::Align::Centre);
        }

        float gameKeys(App &, Rect r)
        {
            struct Key
            {
                const char *key, *title, *detail;
            };
            struct Group
            {
                const char *title;
                std::vector<Key> keys;
            };
            const Group groups[] = {
                {TR_NOOP("MENUS"),
                 {{"F2", TR_NOOP("Settings"), TR_NOOP("The game's options: display, controls, sound")},
                  {"F5", TR_NOOP("Trainer"), TR_NOOP("Player, vehicles, teleport, mods and more (also Insert)")},
                  {"F10", TR_NOOP("Report page"), TR_NOOP("Game status and a problem report")}}},
                {TR_NOOP("CAPTURE"),
                 {{"F8", TR_NOOP("Screenshot"), TR_NOOP("The window as you see it, in Media")},
                  {"F9", TR_NOOP("Bug capture"), TR_NOOP("The frames around the press and the game's state")},
                  {"F12", TR_NOOP("Record video"), TR_NOOP("Press again to stop")}}},
                {TR_NOOP("DEBUG"), {{"F3", TR_NOOP("Debug overlay"), TR_NOOP("Each press shows the next page: performance, target, info, boxes")}}},
            };
            float y = r.y;
            const float capW = px(48), textX = r.x + capW + px(16), textW = r.w - capW - px(16);
            for (const Group &g : groups)
            {
                eyebrowRow(r, y, tr(g.title));
                for (const Key &k : g.keys)
                {
                    const std::string detail = tr(k.detail);
                    const float detailH = ui::paragraphHeight(kFontBody, px(theme::smallText()), textW, detail);
                    keycap({r.x, y + px(2), capW, px(28)}, k.key);
                    ui::label(kFontSemibold, px(theme::bodyText()), {textX, y, textW, px(20)}, theme::kText, tr(k.title));
                    ui::paragraph(kFontBody, px(theme::smallText()), {textX, y + px(21), textW, 0}, theme::kDim, detail);
                    y += std::max(px(34), px(21) + detailH) + px(14);
                }
                y += px(10);
            }
            para(r, y, tr("You can change most of these in the game (F2 > Keyboard & mouse)."),
                 theme::kFaint);
            return y;
        }

        float settings(App &app, Rect r)
        {
            float y = r.y;
            bool changed = false;
            eyebrowRow(r, y, tr("INTERFACE SIZE") + (r.w < px(440) ? " (%)" : ""));
            {
                std::vector<std::string> names;
                const bool narrow = r.w < px(440); // seven segments on a phone upright: the numbers alone
                int selected = 3;
                for (int i = 0; i < int(std::size(theme::kUiSizes)); ++i)
                {
                    names.push_back(std::to_string(theme::kUiSizes[i]) + (narrow ? "" : "%"));
                    if (app.settings.uiSize >= theme::kUiSizes[i])
                        selected = i;
                }
                if (r.w >= px(340))
                {
                    if (ui::segmented("#ui-size", {r.x, y, std::min(r.w, px(480)), px(theme::tap(36))}, names, selected))
                    {
                        app.settings.uiSize = theme::kUiSizes[selected];
                        changed = true;
                    }
                    y += px(theme::tap(36) + 8);
                }
                else // too narrow for one row: buttons that wrap
                {
                    std::vector<ui::RowButton> sizes;
                    for (int i = 0; i < int(names.size()); ++i)
                        sizes.push_back({names[size_t(i)] + "##size", i == selected ? ButtonStyle::Primary : ButtonStyle::Secondary});
                    sizes[0].label = std::to_string(theme::kUiSizes[0]) + "##size0";
                    for (int i = 1; i < int(sizes.size()); ++i)
                        sizes[size_t(i)].label += std::to_string(i);
                    if (const int hit = ui::buttonRow(r, y, sizes, theme::tap(36)); hit >= 0)
                    {
                        app.settings.uiSize = theme::kUiSizes[hit];
                        changed = true;
                    }
                }
            }
            {
                std::vector<ui::RowButton> links;
                if (theme::touchFirst) // the bottom tab strip has no room for a Language tab: it opens from here
                    links.push_back({tr("Language"), ButtonStyle::Ghost, theme::icon::kGlobe});
                links.push_back({tr("Help"), ButtonStyle::Ghost, theme::icon::kHelp});
                links.push_back({tr("Mods guide"), ButtonStyle::Ghost, theme::icon::kHelp});
                const int hit = ui::buttonRow(r, y, links, theme::tap(34));
                const int lang = theme::touchFirst ? 1 : 0;
                if (theme::touchFirst && hit == 0)
                    openSheet(Sheet::Language);
                else if (hit == lang)
                    openHelp("GETTING_STARTED.md");
                else if (hit == lang + 1)
                    openHelp("MODS_GUIDE.md");
                divider(r, y);
            }
            if (launcher::caps().spawnsGame) // a game that replaces the launcher has no "after it starts"
            {
                eyebrowRow(r, y, tr("WHEN THE GAME STARTS"));
                const char *values[] = {"minimize", "close", "stay"};
                const char *titles[] = {TR_NOOP("Minimize the launcher"), TR_NOOP("Close the launcher"), TR_NOOP("Keep the launcher open")};
                const char *details[] = {TR_NOOP("It returns when the game ends"), "", ""};
                for (int i = 0; i < 3; ++i)
                {
                    const float h = details[i][0] ? px(56) : px(theme::tap(44));
                    const std::string detailText = details[i][0] ? tr(details[i]) : std::string();
                    if (ui::choiceRow(values[i], {r.x - px(10), y, r.w + px(20), h}, tr(titles[i]), detailText, app.settings.afterLaunch == values[i]))
                    {
                        app.settings.afterLaunch = values[i];
                        changed = true;
                    }
                    y += h + px(2);
                }
                divider(r, y);
            }

            eyebrowRow(r, y, tr("AT START-UP"));
            changed |= toggleRow(r, y, "#skip-intro", tr("Skip the intro movies"), app.settings.skipIntro,
                                 tr("Skips the logos and intro video."));
            divider(r, y);

            if (const launcher::phone::DeviceHooks *device = launcher::phone::deviceHooks()) // a phone: what its GPU can do
            {
                eyebrowRow(r, y, tr("DEVICE"));
                const int level = device->level ? device->level() : 0;
                statusRow(r, y, level == 1, tr("Device check"), device->summary());
                if (device->driverLine)
                    y += row({r.x, y, r.w, 0}, tr("GPU driver"), device->driverLine());
                std::vector<ui::RowButton> actions{{tr("Show the check") + "##device", ButtonStyle::Ghost}};
                std::vector<std::function<void()>> run{device->check};
                if (device->driver)
                    actions.push_back({tr("GPU driver") + "##device", ButtonStyle::Ghost}), run.push_back(device->driver);
                if (device->problem)
                    actions.push_back({tr("Last problem") + "##device", ButtonStyle::Ghost}), run.push_back(device->problem);
                if (const int hit = ui::buttonRow(r, y, actions, 38); hit >= 0)
                    run[size_t(hit)]();
                divider(r, y);
            }

            eyebrowRow(r, y, tr("YOUR DATA"));
            {
                const bool locked = app.busy() || app.gameRunning;
                if (launcher::caps().hasDiscInstall) // moving the data home is a desktop's business
                {
                    para(r, y, app.homeMode()
                                   ? tr("Your game, settings, saves, mods and logs live here.")
                                   : tr("Your game and settings are inside the source folder. Copy them to the data folder? Nothing is deleted."),
                         theme::kFaint);
                    y += row({r.x, y, r.w, 0}, app.homeMode() ? tr("Data folder") : tr("Build folder"), launcher::pathText(app.gameBuild()));
                    y += row({r.x, y, r.w, 0}, tr("Saves and mods"), launcher::pathText(app.savesFolder()));
                    float bx = r.x;
                    const std::string openLabel = tr("Open") + "##home";
                    const float w0 = ui::buttonWidth(openLabel, theme::icon::kFolder);
                    if (launcher::caps().hasFileManager)
                    {
                        if (ui::button(openLabel, {bx, y, w0, px(theme::tap(38))}, ButtonStyle::Ghost, theme::icon::kFolder))
                            launcher::openFolder(app.gameBuild());
                        bx += w0 + px(8);
                    }
                    if (app.homeMode())
                    {
                        const std::string anotherLabel = tr("Change folder"), defaultLabel = tr("Use the default");
                        const std::string mode = app.paths.mode; // "env", "setting" or "default"
                        const float w1 = ui::buttonWidth(anotherLabel);
                        if (ui::button(anotherLabel, {bx, y, w1, px(theme::tap(38))}, ButtonStyle::Ghost, 0, !locked && mode != "env"))
                            pickFolder(tr("Choose the data folder"), app.paths.home.parent_path(),
                                       [&app](const std::filesystem::path &f) { app.startHomeSet(f); });
                        bx += w1 + px(8);
                        if (mode == "setting" && ui::button(defaultLabel, {bx, y, ui::buttonWidth(defaultLabel), px(theme::tap(38))},
                                                            ButtonStyle::Ghost, 0, !locked))
                            app.startHomeReset();
                    }
                    else
                    {
                        const std::string changeLabel = tr("Change build folder");
                        const float w1 = ui::buttonWidth(changeLabel, theme::icon::kFolder);
                        if (ui::button(changeLabel, {bx, y, w1, px(theme::tap(38))}, ButtonStyle::Ghost, theme::icon::kFolder, !locked))
                            openSheet(Sheet::Folder);
                    }
                    y += px(theme::tap(38) + 10);
                    if (!app.homeMode())
                    {
                        const launcher::Json &plan = app.homeResult;
                        if (g_confirm == "migrate" && plan.has("bytes"))
                        {
                            const std::string need = core::sizeText(plan["bytes"].num()), freeSpace = core::sizeText(plan["free"].num());
                            if (!plan["problem"].str().empty())
                                para(r, y, trf("Can't copy: {0}", {plan["problem"].str()}), theme::kAmber);
                            else
                            {
                                para(r, y, trf("Copies {0} of your data to {1} ({2} free). Nothing is deleted.", {need, plan["target"].str(), freeSpace}), theme::kText);
                                if (action(r, y, tr("Copy now"), ButtonStyle::Primary, theme::icon::kSave, !locked))
                                {
                                    g_confirm.clear();
                                    app.startMigrate(false);
                                }
                            }
                        }
                        else if (action(r, y, app.busy() && app.task->kind == "home_plan" ? tr("Measuring...") : tr("Move my data to the data folder"),
                                        ButtonStyle::Secondary, theme::icon::kSave, !locked))
                        {
                            g_confirm = "migrate";
                            app.startMigrate(true);
                        }
                    }
                }
                // the disc: where it is, remembered; a copy into the data home only when asked
                if (app.disc.ok)
                {
                    y += row({r.x, y, r.w, 0}, tr("Disc"),
                                 launcher::documents::isUri(app.iso) ? launcher::documents::displayName(app.iso) : launcher::pathText(app.iso));
                    const bool inHome = launcher::pathText(app.iso).rfind(launcher::pathText(app.paths.disc), 0) == 0;
                    if (app.homeMode() && !inHome && launcher::caps().hasDiscInstall)
                    {
                        std::error_code ec;
                        const double size = double(std::filesystem::file_size(app.iso, ec));
                        const double freeSpace = double(launcher::freeBytes(app.paths.home.parent_path()));
                        if (g_confirm == "disc")
                        {
                            para(r, y, trf("Copies the disc ({0}) into the data folder ({1} free). The original stays.", {core::sizeText(size), core::sizeText(freeSpace)}), theme::kText);
                            if (action(r, y, tr("Copy the disc"), ButtonStyle::Primary, theme::icon::kDisc, !locked && freeSpace > size))
                            {
                                g_confirm.clear();
                                app.startCopyDisc();
                            }
                        }
                        else if (action(r, y, tr("Copy the disc to the data folder"), ButtonStyle::Ghost, theme::icon::kDisc, !locked))
                            g_confirm = "disc";
                    }
                    para(r, y, tr("Checked each time the launcher starts."),
                         theme::kFaint);
                }
            }
            divider(r, y);

            if (launcher::os::kWindows && launcher::caps().spawnsGame) // the renderer, the upscaler, DLSS (graphics_page.cpp)
            {
                drawGraphicsSettings(app, r, y);
                divider(r, y);
            }
            else if (launcher::os::kMac && launcher::caps().spawnsGame) // [sa] M1: the upscaler and MetalFX frame generation
            {
                drawMacGraphicsSettings(app, r, y);
                divider(r, y);
            }

            if (launcher::os::kAndroid)
            {
                drawLsfgSettings(app, r, y);
                divider(r, y);
            }

            eyebrowRow(r, y, tr("APPEARANCE"));
            {
                static const char *themes[] = {"system", "light", "dark"};
                int selected = 0;
                for (int i = 0; i < 3; ++i)
                    if (app.settings.theme == themes[i])
                        selected = i;
                if (ui::segmented("#theme", {r.x, y, std::min(r.w, px(340)), px(theme::tap(38))}, {tr("System"), tr("Light"), tr("Dark")}, selected))
                {
                    app.settings.theme = themes[selected];
                    changed = true;
                }
                y += px(theme::tap(38) + 10);
                para(r, y, selected == 0 ? (platform::window.darkMode ? tr("Follows your system (now dark).") : tr("Follows your system (now light)."))
                                         : (selected == 1 ? tr("Always light.") : tr("Always dark.")),
                     theme::kFaint);
                bool reduce = reduceMotion(app);
                if (toggleRow(r, y, "#reduce-motion", tr("Reduce motion"), reduce,
                              tr("Turns off animations.")))
                {
                    app.settings.reduceMotion = reduce;
                    changed = true;
                }
            }
            divider(r, y);
            if (launcher::caps().hasUpdateCheck)
            {
                eyebrowRow(r, y, tr("UPDATES"));
                {
                    const bool canApply = launcher::caps().runsTools;
                    para(r, y, canApply ? tr("Checks GitHub once a day and sends nothing about you. Updates only install when you press Update.")
                                        : tr("Checks GitHub once a day and sends nothing about you. Nothing is installed."),
                         theme::kFaint);
                    changed |= toggleRow(r, y, "#check-updates", tr("Check for updates"), app.settings.checkUpdates);
                    if (canApply)
                    {
                        // which newest thing is offered: the published releases, or the newest commit of the main branch
                        ui::label(kFontBody, px(theme::bodyText()), {r.x, y, r.w, px(theme::tap(30))}, theme::kText, tr("Updates from"));
                        y += px(theme::tap(30) + 2);
                        int channel = app.settings.updateChannel == "main" ? 1 : 0;
                        if (ui::segmented("#update-channel", {r.x, y, std::min(r.w, px(340)), px(theme::tap(38))}, {tr("Releases"), tr("Latest main")}, channel))
                            app.setUpdateChannel(channel == 1 ? "main" : "releases"), changed = true;
                        y += px(theme::tap(38) + 10);
                        para(r, y, channel == 1 ? tr("For testers: the newest code, which may be unfinished.")
                                                : tr("Published releases only (the default)."),
                             channel == 1 ? theme::kAmber : theme::kFaint);
                    }
                    if (app.settings.updateChannel != "main")
                        changed |= toggleRow(r, y, "#update-pre", tr("Include pre-releases"), app.settings.updatePrerelease);
                    y += row({r.x, y, r.w, 0}, tr("Installed"), app.installedVersionText().empty() ? tr("unknown") : app.installedVersionText());
                    if (!app.sourceCommit.empty())
                        y += row({r.x, y, r.w, 0}, tr("Commit"), app.sourceCommit.substr(0, 7));
                    if (!app.updateStatus.empty())
                        y += row({r.x, y, r.w, 0}, tr("Last check"), app.updateStatus);
                    if (!app.updateNote.empty())
                        para(r, y, app.updateNote, app.updateNoteOk ? theme::kDim : theme::kAmber);
                    if (app.updateResult.outcome == update::Outcome::Available && !app.updateResult.release.notes.empty())
                        para(r, y, app.updateResult.release.notes, theme::kDim);
                    if (action(r, y, app.updateChecking ? tr("Checking...") : tr("Check now"), ButtonStyle::Ghost, theme::icon::kRefresh, !app.updateChecking))
                        app.startUpdateCheck(true);
                    if (app.updateAvailable() && action(r, y, tr("Update..."), ButtonStyle::Primary, theme::icon::kDownload, !app.busy()))
                    {
                        app.openUpdatePanel(); // Home shows the panel
                        shell.sheet = Sheet::None;
                    }
                    if (app.updateResult.outcome == update::Outcome::Available && action(r, y, tr("Open the release page"), ButtonStyle::Secondary, theme::icon::kOpen))
                        app.openUpdatePage();
                    if (canApply && action(r, y, tr("Install manually"), ButtonStyle::Ghost, theme::icon::kDownload))
                        offlineOpen(app, "update-release");
                    // the source an update replaced stays next to the install until it is let go
                    if (canApply && app.updatePrevExists())
                    {
                        static bool confirmBack = false;
                        const std::string was = app.updatePrevVersion();
                        para(r, y, trf("The previous version ({0}) is kept beside this one.", {was.empty() ? tr("an earlier version") : was}),
                             theme::kFaint);
                        if (action(r, y, confirmBack ? tr("Press again: go back (the launcher restarts)") : tr("Go back to the previous version"),
                                   ButtonStyle::Secondary, theme::icon::kRepair, !app.busy() && !app.gameRunning))
                        {
                            if (confirmBack)
                                app.rollbackUpdate();
                            confirmBack = !confirmBack;
                        }
                        if (action(r, y, tr("Delete the old copy"), ButtonStyle::Ghost, theme::icon::kClose, !app.busy()))
                            app.removeUpdatePrev(), confirmBack = false;
                    }
                }
                divider(r, y);
            }
            if (launcher::caps().runsTools) // a phone downloads nothing (the app has no network permission)
            {
                eyebrowRow(r, y, tr("DOWNLOADS"));
                para(r, y, tr("If downloads are blocked, you can save the files by hand."),
                     theme::kFaint);
                if (action(r, y, tr("Manual setup..."), ButtonStyle::Secondary, theme::icon::kDownload))
                    offlineOpen(app);
                divider(r, y);
            }

            eyebrowRow(r, y, tr("PROFILES"));
            {
                const bool busy = app.busy();
                para(r, y, tr("A profile is a copy of your settings that you can share. It holds no saves or personal details."),
                     theme::kFaint);
                static std::string selected;
                if (app.profileList.empty())
                    app.refreshProfiles();
                bool known = false;
                for (const auto &p : app.profileList)
                    known = known || p.name == selected;
                if (!known)
                    selected = app.profileList.empty() ? std::string() : app.profileList.front().name;
                for (const auto &p : app.profileList)
                {
                    const std::string label = p.name + (p.isDefault ? "  " + tr("(default)") : std::string()) +
                                              (p.active ? "  " + tr("(in use)") : std::string());
                    if (ui::choiceRow(("#profile-" + p.slug).c_str(), {r.x - px(10), y, r.w + px(20), px(theme::tap(44))}, label, "", p.name == selected))
                        selected = p.name;
                    y += px(theme::tap(44) + 2);
                }
                if (app.profileList.empty())
                    para(r, y, tr("No profile yet. Save the current settings to make one."), theme::kDim);
                // a name for the next one: Profile 1, 2, ... (rename with the game's control channel; the file is plain json)
                std::string fresh;
                for (int i = 1; i < 1000; ++i)
                {
                    fresh = "Profile " + std::to_string(i);
                    if (std::none_of(app.profileList.begin(), app.profileList.end(), [&](const auto &p) { return p.slug == settings::profiles::slugFor(fresh); }))
                        break;
                }
                const bool have = !selected.empty();
                if (action(r, y, trf("Save current settings as {0}", {fresh}), ButtonStyle::Secondary, theme::icon::kSave, !busy))
                {
                    app.profileAction("save", fresh);
                    selected = fresh;
                }
                if (action(r, y, tr("Update the selected profile with current settings"), ButtonStyle::Ghost, theme::icon::kSave, have && !busy))
                    app.profileAction("save", selected);
                if (action(r, y, tr("Use the selected profile"), ButtonStyle::Primary, theme::icon::kRefresh, have && !busy && !app.gameRunning))
                    app.profileAction("load", selected);
                if (action(r, y, tr("Make it the default"), ButtonStyle::Ghost, 0, have && !busy))
                    app.profileAction("default", selected);
                if (action(r, y, tr("Export as one file"), ButtonStyle::Ghost, theme::icon::kOpenFile, have))
                    app.profileAction("export", selected);
                if (action(r, y, tr("Import from the imports folder"), ButtonStyle::Ghost, theme::icon::kOpenFile, !busy))
                {
                    app.profileAction("import", "");
                    launcher::openFolder(settings::profiles::importsDir(app.profileRoots()));
                }
                if (action(r, y, tr("Delete the selected profile"), ButtonStyle::Ghost, theme::icon::kClose, have && !busy))
                    app.profileAction("delete", selected);
                if (action(r, y, tr("Restore the latest settings backup"), ButtonStyle::Ghost, theme::icon::kRefresh, !busy && !app.gameRunning))
                    app.profileAction("restore", "");
                if (!app.profileMessage.empty())
                    para(r, y, app.profileMessage, theme::kTeal);
            }
            divider(r, y);
            eyebrowRow(r, y, tr("THE GAME'S SETTINGS"));
            para(r, y, launcher::caps().touchFirst
                      ? tr("Graphics, sound and controls are in the game's pause menu.")
                      : tr("Graphics, sound and controls are in the game: press F2."),
                 theme::kFaint);
            if (changed)
                app.saveSettings();
            return y;
        }

        // ---- Logs: what the checks found, the logs, a report for help ------------------------------------------------
        // the folder warnings that need action (the doctor's level "info" ones work as they are)
        bool hasFolderWarnings(const launcher::Json &folder)
        {
            const launcher::Json &list = folder["warnings"];
            for (size_t i = 0; i < list.size(); ++i)
                if (list[i]["level"].str() != "info")
                    return true;
            return false;
        }

        float logs(App &app, Rect r)
        {
            float y = r.y;
            eyebrowRow(r, y, tr("CHECKS"));
            const launcher::Json &d = app.doctor;
            if (!app.doctorDone || app.doctorCached)
            {
                busyLine(r, y, tr("Checking..."));
                y += px(34);
            }
            else if (app.doctorFailed())
                para(r, y, app.doctorError.empty() ? tr("The checks gave no answer.") : app.doctorError, theme::kRed);
            else
            {
                struct Check
                {
                    const char *name;
                    bool ok;
                    std::string what;
                };
                const Check checks[] = {
                    {TR_NOOP("Folder"), !hasFolderWarnings(d["folder"]), trf("{0} free", {gigabytes(d["folder"]["free_bytes"].num())})},
                    {TR_NOOP("Memory"), d["memory"]["ok"].boolean(), d["memory"]["message"].str()},
                    {TR_NOOP("Processor"), d["cpu"]["ok"].boolean(), d["cpu"]["message"].str()},
                    {TR_NOOP("Compiler"), d["compiler"]["ok"].boolean(), d["compiler"]["message"].str()},
                    {TR_NOOP("Downloads"), d["downloads"]["ok"].boolean(), d["downloads"]["message"].str()},
                    {TR_NOOP("Disc"), app.disc.ok, app.disc.ok ? app.disc.message : (app.discChecked ? app.disc.message : tr("not chosen yet"))},
                    {TR_NOOP("Game"), d["build"]["current"].boolean(), gameLine(app)},
                };
                for (const Check &c : checks)
                {
                    circle(r.x + px(6), y + px(11), px(4), c.ok ? theme::kTeal : theme::kAmber);
                    y += row({r.x + px(18), y, r.w - px(18), 0}, tr(c.name), c.what);
                }
                for (size_t i = 0; i < d["folder"]["warnings"].size(); ++i)
                    para(r, y, "\xE2\x80\xA2  " + d["folder"]["warnings"][i]["message"].str(),
                         d["folder"]["warnings"][i]["level"].str() == "info" ? theme::kFaint : theme::kAmber);
                for (size_t i = 0; i < d["build"]["reasons"].size(); ++i)
                    para(r, y, "\xE2\x80\xA2  " + d["build"]["reasons"][i].str(), theme::kFaint);
            }
            if (action(r, y, app.doctorRunning ? tr("Checking...") : tr("Check again"), ButtonStyle::Ghost, theme::icon::kRefresh, !app.doctorRunning))
                app.refresh();
            divider(r, y);

            eyebrowRow(r, y, tr("LOGS"));
            struct File
            {
                const char *label;
                std::filesystem::path path;
            };
            const File files[] = {{TR_NOOP("The game's last run"), app.gameBuild() / "run" / "launcher_game.log"},
                                  {TR_NOOP("Build log"), app.gameBuild() / "build.log"},
                                  {TR_NOOP("Configure log"), app.gameBuild() / "configure.log"},
                                  {TR_NOOP("Recompiler log"), app.gameBuild() / "recomp.log"},
                                  {TR_NOOP("Build information"), app.gameBuild() / "build_info.json"}};
            for (const File &f : files)
            {
                std::error_code ec;
                const bool there = std::filesystem::is_regular_file(f.path, ec);
                const std::string &label = tr(f.label); // the button's id follows its text; the tooltip uses the same id
                const Rect b{r.x - px(4), y, ui::buttonWidth(label, theme::icon::kDocument), px(theme::tap(36))};
                if (!launcher::caps().hasFileManager)
                    continue;
                if (ui::button(label, b, ButtonStyle::Ghost, theme::icon::kDocument, there))
                    launcher::openFile(f.path);
                ui::tooltip(ui::id(label), b, there ? launcher::pathText(f.path) : trf("Not written yet: {0}", {launcher::pathText(f.path)}));
                y += px(theme::tap(36) + 4);
            }
            if (launcher::caps().hasFileManager) // (a phone has no file manager to open them in)
            {
                // the game's own folders (docs/REPORTING.md, docs/RECORDING.md): each opens in the file manager
                struct Place
                {
                    const char *label;
                    std::filesystem::path path;
                };
                const Place places[] = {{TR_NOOP("Run logs"), app.logsFolder()},
                                        {TR_NOOP("Crash reports"), app.crashesFolder()},
                                        {TR_NOOP("Bug captures (F9)"), app.capturesFolder()},
                                        {TR_NOOP("Screenshots (F8)"), app.screenshotsFolder()},
                                        {TR_NOOP("Recordings (F12)"), app.recordingsFolder()},
                                        {TR_NOOP("Build folder"), app.gameBuild()}};
                float bx = r.x;
                for (const Place &pl : places)
                {
                    std::error_code ec;
                    const bool there = std::filesystem::is_directory(pl.path, ec);
                    const std::string &label = tr(pl.label);
                    const float w = ui::buttonWidth(label, theme::icon::kFolder);
                    if (bx + w > r.right())
                    {
                        bx = r.x;
                        y += px(theme::tap(36) + 8);
                    }
                    const Rect b{bx, y, w, px(theme::tap(36))};
                    if (ui::button(label, b, ButtonStyle::Ghost, theme::icon::kFolder, there))
                        launcher::openFolder(pl.path);
                    ui::tooltip(ui::id(label), b, there ? launcher::pathText(pl.path) : trf("Nothing yet: {0}", {launcher::pathText(pl.path)}));
                    bx += w + px(8);
                }
                y += px(theme::tap(38) + 10);
            }
            divider(r, y);

            // every task's output (model/tasklog.h): the newest few, each to open or copy
            eyebrowRow(r, y, tr("TASK LOGS"));
            para(r, y, tr("The newest 20 logs are kept. Send one when something fails."));
            {
                static std::vector<launcher::tasklog::Entry> entries;
                static double readAt = -100;
                if (ui::state.wall - readAt > 1.5)
                {
                    entries = launcher::tasklog::list(app.taskLogsFolder());
                    readAt = ui::state.wall;
                }
                if (entries.empty())
                    para(r, y, tr("Nothing has run yet."), theme::kFaint);
                const bool fileManager = launcher::caps().hasFileManager;
                for (size_t i = 0; i < entries.size() && i < 6; ++i)
                {
                    const launcher::tasklog::Entry &e = entries[i];
                    const std::string &copy = tr("Copy"), &open = tr("Open");
                    const float copyW = ui::buttonWidth(copy), openW = fileManager ? ui::buttonWidth(open) : 0;
                    const float rowH = px(theme::tap(36));
                    float bx = r.right() - copyW;
                    if (ui::button(copy + "##task" + std::to_string(i), {bx, y, copyW, rowH}, ButtonStyle::Ghost))
                        app.say(launcher::copyText(launcher::tasklog::scrub(launcher::tasklog::tail(e.path, launcher::tasklog::kCopyLines)))
                                    ? tr("Log copied, without your name or device ids.")
                                    : tr("Couldn't reach the clipboard."));
                    if (fileManager)
                    {
                        bx -= openW + px(6);
                        if (ui::button(open + "##task" + std::to_string(i), {bx, y, openW, rowH}, ButtonStyle::Ghost))
                            launcher::openFile(e.path);
                    }
                    ui::label(kFontBody, px(theme::bodyText()), {r.x, y, bx - r.x - px(8), rowH * 0.5f}, theme::kText, e.when + "   " + e.kind);
                    ui::label(kFontBody, px(theme::smallText()), {r.x, y + rowH * 0.5f, bx - r.x - px(8), rowH * 0.5f}, theme::kFaint,
                              e.result.empty() ? "-" : e.result);
                    y += rowH + px(4);
                }
                y += px(6);
            }
            divider(r, y);

            eyebrowRow(r, y, tr("DOWNLOADS BLOCKED"));
            para(r, y, tr("Downloads failing? Manual setup lists every file you need."));
            if (action(r, y, tr("Manual setup..."), ButtonStyle::Secondary, theme::icon::kDownload))
                offlineOpen(app);
            divider(r, y);

            eyebrowRow(r, y, tr("REPORT A PROBLEM"));
            para(r, y, tr("One zip with logs, settings and any crash report. No disc or mod files, no user name. You send it yourself."));
            if (launcher::caps().hasReportPanel) // choose what goes in, add screenshots and your own words, share it
            {
                if (action(r, y, tr("Report a problem..."), ButtonStyle::Primary, theme::icon::kBug, !app.busy()))
                    openSheet(Sheet::Report);
                para(r, y, tr("You choose what goes in: logs, screenshots, a recording, your own words."), theme::kFaint);
            }
            else
            {
                toggleRow(r, y, "#report-saves", tr("Include my saves"), app.reportWithSaves,
                          tr("Only for save problems: the card holds your progress."));
                if (action(r, y, app.busy() && app.task->kind == "report" ? tr("Making the report...") : tr("Make a report"), ButtonStyle::Primary,
                           theme::icon::kBug, !app.busy()))
                    app.startReport(app.reportWithSaves);
            }
            if (!app.reportPath.empty())
            {
                y += row({r.x, y, r.w, 0}, tr("Last report"), app.reportPath);
                if (action(r, y, tr("Export / share"), ButtonStyle::Ghost, theme::icon::kFolder, app.reportResult.isObject()))
                    openDialog(Dialog::Report);
            }
            divider(r, y);

            const bool showKeys = launcher::caps().hasFileManager; // keyboard keys: a phone has none (its caps stand for "a desktop")
            if (showKeys)
                eyebrowRow(r, y, tr("KEYS"));
            const char *keys[][2] = {{"Enter", TR_NOOP("The highlighted button (Play, Build...)")},
                                     {"Esc", TR_NOOP("Close a panel or dialog")},
                                     {"F1", TR_NOOP("Open these logs")},
                                     {"Ctrl+L", TR_NOOP("The log of the running task")},
                                     {"F2", TR_NOOP("In the game: settings")},
                                     {"F3", TR_NOOP("In the game: performance overlay")},
                                     {"F5", TR_NOOP("In the game: trainer")},
                                     {"F8", TR_NOOP("In the game: screenshot")},
                                     {"F9", TR_NOOP("In the game: bug capture")},
                                     {"F10", TR_NOOP("In the game: report page")},
                                     {"F12", TR_NOOP("In the game: record video")}};
            for (size_t ki = 0; showKeys && ki < std::size(keys); ++ki)
            {
                const auto &k = keys[ki];
                const float kw = measure(kFontSemibold, px(12), k[0]) + px(16);
                rectEx({r.x, y + px(3), kw, px(22)}, theme::kSurfaceHi, theme::kSurfaceHi, px(5), theme::ink(0.10f), ui::hairline());
                ui::label(kFontSemibold, px(12), {r.x, y + px(3), kw, px(22)}, theme::kText, k[0], ui::Align::Centre);
                ui::label(kFontBody, px(theme::smallText()), {r.x + px(84), y, r.w - px(84), px(28)}, theme::kDim, tr(k[1]));
                y += px(32);
            }
            if (showKeys)
                divider(r, y);
            eyebrowRow(r, y, tr("ABOUT"));
            y += row({r.x, y, r.w, 0}, tr("App"), "GTA San Andreas Recompiled");
            y += row({r.x, y, r.w, 0}, tr("Version"), app.sourceVersion);
            y += row({r.x, y, r.w, 0}, tr("Folder"), launcher::pathText(app.root));
            y += row({r.x, y, r.w, 0}, "Python", app.pythonText);
            y += px(6);
            para(r, y, tr("Unofficial, GPL-3.0. Grand Theft Auto belongs to Rockstar Games / Take-Two. No game code or data is included."),
                 theme::kFaint);
            return y;
        }

        float folder(App &, Rect r)
        {
            float y = r.y;
            drawFolderBody(r, y);
            return y;
        }
    }

    void drawSheets(Rect window)
    {
        App &app = *shell.app;
        const Sheet want = shell.sheet == Sheet::Mods ? Sheet::None : shell.sheet; // Mods is a page (mods.cpp)
        if (want != Sheet::None)
            shell.sheetShown = want;
        ui::Widget &w = ui::widget(ui::id("#sheet"));
        if (w.fresh)
            shell.sheetSpring.snap(0);
        ui::spring(shell.sheetSpring, want != Sheet::None ? 1.0f : 0.0f, 340, 0.88f);
        const float open = shell.sheetSpring.value;
        if (open <= 0.002f && want == Sheet::None)
        {
            shell.sheetShown = Sheet::None;
            return;
        }
        Rect area = window;
        if (theme::touchFirst)
            area = {window.x, window.y, window.w, layout.content.bottom() - window.y}; // a page from the top edge to the tabs
        else
            core::cutTop(area, px(theme::titleBar()));
        const Layer previous = setLayer(Layer::Overlay);
        ui::beginLayer(kLayerSheet, want != Sheet::None);

        // the tabs are pages (the whole window under the title bar, a centred column, like Mods); Folder is a side panel
        const bool page = fullPage(shell.sheetShown);
        if (page)
        {
            render::pushOpacity(core::clamp01(open));
            render::pushOffset(0, std::round((1 - core::clamp01(open)) * px(14)));
        }
        Rect panel;
        if (page)
        {
            panel = area;
            ui::blockInput(panel);
            rect(panel, withAlpha(theme::kBase, 0.93f)); // the backdrop shows through a little
        }
        else
        {
            // the scrim: clicking it closes the sheet
            rect(area, withAlpha(theme::kScrim, alphaOf(theme::kScrim) * core::clamp01(open)));
            const ui::Interaction scrim = ui::interact(ui::id("#scrim"), area, false);
            if (scrim.clicked)
                shell.sheet = Sheet::None;
            // a phone: the sheet is edge to edge; a tablet keeps the side panel
            float width = std::min(px(480), area.w * 0.9f);
            if (phoneLike())
                width = area.w;
            else if (theme::touchFirst)
                width = std::min(px(640), area.w * 0.7f);
            panel = {area.right() - width * open, area.y, width, area.h};
            ui::blockInput(panel);
            shadow(panel.offset(-px(6), 0), theme::shade(0.8f * core::clamp01(open)), px(24), 0);
            rectEx(panel, theme::kBase, mix(theme::kBase, theme::kNight, 0.5f), {phoneLike() ? 0.0f : px(14), 0, 0, 0}, theme::ink(0.06f), ui::hairline());
        }

        const char *title = "";
        switch (shell.sheetShown)
        {
        case Sheet::Saves: title = TR_NOOP("Saves"); break;
        case Sheet::Settings: title = TR_NOOP("Settings"); break;
        case Sheet::Language: title = TR_NOOP("Language"); break;
        case Sheet::Logs: title = TR_NOOP("Logs"); break;
        case Sheet::GameLanguage: title = TR_NOOP("Game language"); break;
        case Sheet::GameKeys: title = TR_NOOP("Game keys"); break;
        case Sheet::Folder: title = TR_NOOP("Build folder"); break;
        case Sheet::Mobile: title = TR_NOOP("Mobile"); break;
        case Sheet::Media: title = TR_NOOP("Media"); break;
        case Sheet::Offline: title = TR_NOOP("Manual setup"); break;
        case Sheet::Report: title = TR_NOOP("Report a problem"); break;
        default: break;
        }
        const std::string titleText = title[0] ? tr(title) : std::string();
        const platform::Insets &safe = platform::window.safeArea;
        Rect inner = theme::touchFirst ? Rect{panel.x + px(20) + safe.left, panel.y, panel.w - px(40) - safe.left - safe.right, panel.h}
                                       : panel.inset(px(32), 0);
        if (page) // a centred column; the wide tabs (logs, phone) get more room
        {
            const float column = std::min(px(shell.sheetShown == Sheet::Logs || shell.sheetShown == Sheet::Mobile || shell.sheetShown == Sheet::Media || shell.sheetShown == Sheet::Offline ? 980 : 760), inner.w);
            inner = {inner.x + (inner.w - column) / 2, panel.y, column, panel.h};
        }
        float y = theme::touchFirst ? panel.y + safe.top + px(10) : panel.y + px(22);
        {
            const float room = inner.w - (page ? ui::buttonWidth(tr("Back"), theme::icon::kBack) : px(48)) - px(8);
            float size = px(22);
            if (const float need = measure(kFontSemibold, size, titleText); need > room && need > 0)
                size = std::max(px(14), std::floor(size * room / need)); // a long title (or a large size) shrinks to fit
            drawText(kFontSemibold, size, inner.x, (theme::touchFirst ? y + px(7) : y) + metrics(kFontSemibold, size).ascent, theme::kText, titleText);
        }
        if (page) // a labelled way back to the game (or Setup)
        {
            const std::string backLabel = tr("Back");
            const float bw = ui::buttonWidth(backLabel, theme::icon::kBack);
            const float bh = px(theme::tap(34));
            if (ui::button(backLabel, {inner.right() - bw, y - px(2), bw, bh}, ButtonStyle::Ghost, theme::icon::kBack))
                shell.sheet = Sheet::None;
        }
        else if (ui::iconButton("#closesheet", theme::icon::kClose,
                                theme::touchFirst ? Rect{panel.right() - safe.right - px(12) - px(theme::minTap()), y - px(2), px(theme::minTap()), px(theme::minTap())}
                                                  : Rect{panel.right() - px(56), y - px(2), px(34), px(34)},
                                tr("Close (Esc)"), true, px(12)))
            shell.sheet = Sheet::None;
        y += px(theme::touchFirst ? 54 : 40);

        const Rect view{panel.x, y, panel.w, panel.bottom() - y};
        const ui::Id scroll = ui::id("#sheet-scroll", int(shell.sheetShown));
        // the Mobile page's steps keep a card and its footer in the room there is, and scroll inside the card (mobile.cpp)
        const bool ownScroll = shell.sheetShown == Sheet::Mobile && !mobileOverview();
        if (!ownScroll)
            ui::beginScroll(scroll, view);
        const Rect content{inner.x, y + px(4), inner.w, 0};
        // the side panel's content follows a beat behind it (a page moves as a whole)
        render::pushOffset(page ? 0.0f : std::round((1 - core::clamp01(open)) * px(40)), 0);
        float bottom = y;
        switch (shell.sheetShown)
        {
        case Sheet::Saves: bottom = saves(app, content); break;
        case Sheet::Settings: bottom = settings(app, content); break;
        case Sheet::Language: bottom = language(app, content); break;
        case Sheet::Logs: bottom = logs(app, content); break;
        case Sheet::Folder: bottom = folder(app, content); break;
        case Sheet::GameLanguage: bottom = gameLanguage(app, content); break;
        case Sheet::GameKeys: bottom = gameKeys(app, content); break;
        case Sheet::Mobile:
        {
            const float top = drawMobileHeader(content);
            bottom = ownScroll ? drawMobileWizard({content.x, top, content.w, 0}, view) : mobile(app, {content.x, top, content.w, 0});
            break;
        }
        case Sheet::Report: bottom = drawReportBody(app, content); break;
        case Sheet::Media: bottom = drawMediaBody(app, content); break;
        case Sheet::Offline: bottom = drawOfflineBody(app, content); break;
        default: break;
        }
        render::popOffset();
        if (!ownScroll)
            ui::endScroll(scroll, bottom + px(24));
        if (page)
        {
            render::popOffset();
            render::popOpacity();
        }
        ui::endLayer();
        setLayer(previous);
    }
}
