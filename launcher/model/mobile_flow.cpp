#include "mobile_flow.h"

#include "core/i18n.h"
#include "core/text.h"

namespace launcher::mobile
{
    namespace
    {
        // the words for an adb state (the keys tools/phone.py ADB_STATES knows; its own English `state_reason` is the fallback
        // for the launcher's languages not having a state yet)
        std::string stateProblem(const std::string &state, const std::string &toolReason)
        {
            if (state == "unauthorized")
                return tr("On the phone, tap Allow for USB debugging, then try again.");
            if (state == "offline")
                return tr("Unplug the phone, unlock it and plug it in again.");
            if (state == "no permissions")
                return tr("Check the cable and choose File transfer on the phone.");
            if (state == "authorizing" || state == "connecting")
                return tr("Accept the question on the phone, then look again.");
            if (state == "recovery" || state == "bootloader")
                return tr("Restart the phone normally, then look again.");
            if (!toolReason.empty())
                return toolReason;
            return trf("Unplug the phone, plug it in again and retry.", {state});
        }

        // one phone as tools/phone.py devices --json writes it: {serial, kind, state, state_reason, model, android, sdk, abi,
        // vulkan, gpu, verdict: {ok, text}}. A phone adb sees but the app cannot run on (too old, 32-bit, no Vulkan 1.3) is
        // not ready, with the tool's own sentence as the reason.
        PhoneRow rowOf(const Json &d)
        {
            PhoneRow r;
            r.serial = d["serial"].str();
            r.state = d["state"].str();
            r.name = d["model"].str().empty() ? r.serial : d["model"].str();
            r.kind = d["kind"].str().empty() ? "physical" : d["kind"].str();
            r.android = d["android"].str();
            r.ready = r.state == "device";
            if (!r.ready)
                r.problem = stateProblem(r.state, d["state_reason"].str());
            else if (d["verdict"].isObject() && d["verdict"].has("ok") && !d["verdict"]["ok"].boolean(true))
            {
                r.ready = false;
                r.unsupported = true;
                r.problem = d["verdict"]["text"].str();
            }
            else if (d["verdict"].isObject() && d["verdict"]["ok"].boolean(false))
                r.note = d["verdict"]["text"].str();
            return r;
        }

        std::string firstProblem(const std::vector<PhoneRow> &rows)
        {
            for (const PhoneRow &r : rows)
                if (!r.problem.empty())
                    return r.problem;
            return {};
        }

        std::vector<PhoneRow> phonesOf(const Json &status, const Json &doctor)
        {
            std::vector<PhoneRow> rows;
            const Json &devs = status["devices"];
            for (size_t i = 0; i < devs.size(); ++i)
                rows.push_back(rowOf(devs[i]));
            // the doctor lists the phones too (the same entries); one only it knows is added
            const Json &docs = doctor["phones"];
            for (size_t i = 0; i < docs.size(); ++i)
            {
                bool known = false;
                for (const PhoneRow &r : rows)
                    known |= r.serial == docs[i]["serial"].str();
                if (!known && !docs[i]["serial"].str().empty())
                    rows.push_back(rowOf(docs[i]));
            }
            return rows;
        }
    }

    // tools/android.py key-status --json: {keystore (the path), exists, alias, password_available, fingerprint_sha256, created,
    // backup_hint, ...}; the doctor's optional `release_key` item says the same in words when key-status wasn't asked.
    Key keyOf(const Json &keyStatus, const Json &doctor)
    {
        Key k;
        if (keyStatus.isObject() && keyStatus.has("exists"))
        {
            k.known = true;
            k.present = keyStatus["exists"].boolean() && keyStatus["password_available"].boolean(true);
            k.keystoreExists = keyStatus["exists"].boolean();
            const std::string fp = keyStatus["fingerprint_sha256"].str();
            k.fingerprint = fp.size() > 23 ? fp.substr(0, 23) + "..." : fp;
            return k;
        }
        const Json &items = doctor["items"];
        for (size_t i = 0; i < items.size(); ++i)
            if (items[i]["id"].str() == "release_key")
            {
                k.known = true;
                k.present = items[i]["ok"].boolean();
                k.keystoreExists = k.present;
            }
        return k;
    }

    Flow evaluate(const Inputs &in)
    {
        Flow f;
        const Json &st = in.status;
        const Json &dr = in.doctor;

        // ---- the computer ----
        // tools/android.py doctor --json: {ok, items: [{id, name, ok, optional?, detail, fix}], missing: [ids of what a
        // person needs and lacks], download_mb, licences: {known, accepted, pending: [{id, text}]}, phones}. An optional item
        // (the release key) never blocks. Without it (an older tools folder) tools/phone.py status's own `missing` ids say it.
        std::vector<std::string> missing;
        const Json &items = dr["items"];
        bool doctorOk = true;
        for (size_t i = 0; i < items.size(); ++i)
            if (!items[i]["ok"].boolean() && !items[i]["optional"].boolean())
            {
                doctorOk = false;
                missing.push_back(items[i]["name"].str().empty() ? items[i]["id"].str() : items[i]["name"].str());
            }
        bool statusOk = st.isObject();
        for (size_t i = 0; i < st["missing"].size(); ++i)
        {
            statusOk = false;
            const std::string id = st["missing"][i].str();
            const std::string name = id == "jdk" ? "JDK 17" : id == "sdk" ? "Android SDK" : id == "ndk" ? "NDK 28.2"
                                   : id == "cmake" ? "CMake 3.31.5" : id;
            bool dup = false;
            for (const std::string &m : missing)
                dup |= m == name || (id == "jdk" && m.rfind("Java", 0) == 0);
            if (!dup)
                missing.push_back(name);
        }
        f.toolsOk = doctorOk && statusOk;
        f.missingTools = missing;
        f.downloadMb = dr.has("download_mb") ? int(dr["download_mb"].num()) : int(st["download_mb"].num());
        const Json &pending = dr["licences"]["pending"];
        f.licencesPending = dr["licences"]["known"].boolean() && !dr["licences"]["accepted"].boolean(true) ? int(pending.size()) : 0;
        const bool haveAdb = !st.isObject() || !st["adb"].str().empty();

        // ---- the app, the pack ----
        const Json &apk = st["apk"], &pk = st["pack"];
        f.appOk = apk["present"].boolean();
        f.packOk = pk["present"].boolean();
        f.mismatch = st["abi_match"].type() == Json::Type::Bool && !st["abi_match"].boolean();

        // ---- the phone ----
        f.phones = phonesOf(st, dr);
        for (const PhoneRow &p : f.phones)
            f.ready += p.ready ? 1 : 0;
        const PhoneRow *use = nullptr;
        for (const PhoneRow &p : f.phones)
            if (p.ready && (f.ready == 1 || p.serial == in.chosenSerial))
                use = &p;
        f.phoneOk = use != nullptr;
        if (use)
        {
            f.phoneName = use->name;
            f.phoneSerial = use->serial;
        }
        f.installed = f.phoneOk && in.installedThisRun;

        // ---- the checklist ----
        auto add = [&f](Step s, bool ok, std::string title, std::string detail) {
            f.items.push_back({s, ok ? Mark::Ok : Mark::Todo, std::move(title), std::move(detail)});
        };
        std::string list;
        for (const std::string &m : missing)
            list += (list.empty() ? "" : ", ") + m;
        add(Step::Tools, f.toolsOk, tr("Computer ready"),
            !st.isObject() && !dr.isObject() ? tr("Checking...")
            : f.toolsOk ? tr("Java, the Android SDK and NDK are installed")
            : list.empty() ? tr("Some of the Android tools are missing") : trf("Missing: {0}", {list}));
        add(Step::Disc, in.discOk, tr("Your disc"),
            in.discOk ? tr("Chosen and checked") : tr("Not chosen yet."));
        add(Step::App, f.appOk, tr("The app"),
            f.appOk ? (apk["prebuilt"].boolean() ? trf("Ready-made APK: {0}", {core::leafName(apk["path"].str())})
                                                 : trf("Built here: {0}", {core::leafName(apk["path"].str())}))
                    : tr("Build the app or use a ready-made APK."));
        add(Step::Pack, f.packOk && !f.mismatch, tr("Game pack"),
            f.packOk ? (f.mismatch ? tr("Made for another version of the app. Prepare it again.")
                                   : trf("Ready: {0}", {core::leafName(pk["path"].str())}))
                     : tr("Not made yet. This takes a while, once."));
        add(Step::Phone, f.phoneOk, tr("Phone"),
            f.phoneOk ? trf("Connected and allowed: {0}, Android {1}", {f.phoneName, use->android.empty() ? std::string("?") : use->android})
            : f.ready > 1 ? tr("Several devices are connected. Choose one.")
            : !f.phones.empty() ? firstProblem(f.phones)
            : !haveAdb ? tr("The phone tool (adb) isn't installed.")
                       : tr("No phone found. Connect it with a cable."));
        add(Step::Installed, f.installed, tr("Installed"),
            f.installed ? tr("The app and the pack are on the phone") : tr("Not installed from here yet"));

        // ---- the next step ----
        const bool needTools = !f.toolsOk && (!f.appOk || !f.packOk || f.mismatch);
        f.toolsNeeded = needTools || (!haveAdb && f.appOk && f.packOk && !f.phoneOk && !f.toolsOk);
        if (f.toolsNeeded)
        {
            f.next = Do::SetupTools;
            f.label = f.downloadMb > 0 ? trf("Set up the Android tools (about {0} MB)", {std::to_string(f.downloadMb)})
                                       : tr("Set up the Android tools");
            f.why = tr("Downloads the missing Android build tools into this app's folder. You accept Google's licence first.");
        }
        else if (!f.appOk)
        {
            f.next = Do::BuildApp;
            f.label = tr("Build the app");
            f.why = tr("Build the app here, or use a ready-made APK.");
        }
        else if (!f.packOk || f.mismatch)
        {
            if (!in.discOk)
            {
                f.next = Do::ChooseDisc;
                f.label = tr("Choose your disc");
                f.why = tr("Made from your own disc. Nothing is uploaded.");
            }
            else
            {
                f.next = Do::PreparePack;
                f.label = f.mismatch ? tr("Prepare the game pack again") : tr("Prepare the game pack");
                f.why = tr("Made once from your disc. It takes a while. Never share it.");
            }
        }
        else if (!f.phoneOk)
        {
            f.next = Do::FindPhone;
            f.label = f.ready > 1 ? tr("Look again") : tr("Look for the phone");
            f.why = f.ready > 1 ? tr("Choose the phone to use below.") : tr("Connect and unlock the phone, then follow these steps.");
            bool unsupported = false;
            for (const PhoneRow &p : f.phones)
                unsupported |= p.unsupported;
            f.hint = f.ready > 1 || unsupported ? std::string() : "usb"; // a key: the page draws the steps (tr() there)
        }
        else if (!f.installed)
        {
            f.next = Do::Install;
            f.label = trf("Install on {0}", {f.phoneName});
            f.why = tr("Installs the app and copies the game pack. Saves on the phone stay.");
        }
        else
        {
            f.next = Do::OpenApp;
            f.label = tr("Open the app on the phone");
            f.why = tr("The app asks for your disc, so put the .iso in the phone's Downloads first.");
        }

        // ---- why "Install app + pack" can't act ----
        auto blocked = [&f](Do fix, std::string why) {
            f.installFix = fix;
            f.installBlocked = std::move(why);
        };
        if (!f.appOk && !f.packOk)
            blocked(f.toolsOk ? Do::BuildApp : Do::SetupTools,
                    tr("Make the app and the game pack first, using the main button."));
        else if (!f.appOk)
            blocked(f.toolsOk ? Do::BuildApp : Do::SetupTools, tr("Build the app or use a ready-made APK."));
        else if (!f.packOk)
            blocked(in.discOk ? (f.toolsOk ? Do::PreparePack : Do::SetupTools) : Do::ChooseDisc,
                    tr("There is no game pack yet."));
        else if (f.mismatch)
            blocked(Do::PreparePack, tr("Prepare the pack again: versions differ."));
        else if (f.ready > 1 && !f.phoneOk)
            blocked(Do::FindPhone, tr("Several devices are connected. Choose one."));
        else if (!f.phoneOk)
            blocked(Do::FindPhone, f.phones.empty() ? tr("No phone is connected yet.") : firstProblem(f.phones));
        return f;
    }

    namespace
    {
        Wizard finish(Wizard w)
        {
            w.first = int(w.steps.size()) - 1;
            for (size_t i = 0; i < w.steps.size(); ++i)
                if (!w.steps[i].done)
                {
                    w.first = int(i);
                    break;
                }
            return w;
        }

        using sa_util::contains; // text holds part (src/util/str.h)

        // the last line the tool said that is not a marker: what it stopped on
        std::string lastWords(const std::vector<std::string> &lines)
        {
            for (auto it = lines.rbegin(); it != lines.rend(); ++it)
                if (it->find_first_not_of(' ') != std::string::npos && it->rfind("[ios]", 0) != 0)
                    return it->substr(it->find_first_not_of(' '));
            return {};
        }
    }

    // ---- the Android wizard: the order a person does things in ----
    Wizard androidWizard(const Flow &f, bool discOk)
    {
        Wizard w;
        auto detailOf = [&f](Step s) {
            for (const Item &it : f.items)
                if (it.step == s)
                    return it.detail;
            return std::string();
        };
        auto add = [&w](const char *id, std::string title, bool done, std::string detail) {
            w.steps.push_back({id, std::move(title), std::move(detail), done});
        };
        // the tools are only asked for while something has to be built: with the app and the pack in hand they are not
        add("computer", tr("Your computer"), f.toolsOk || !f.toolsNeeded,
            f.toolsOk ? detailOf(Step::Tools) : !f.toolsNeeded ? tr("Nothing to build") : detailOf(Step::Tools));
        add("disc", tr("Your disc"), discOk, detailOf(Step::Disc));
        add("app", tr("The app"), f.appOk, detailOf(Step::App));
        add("pack", tr("The game pack"), f.packOk && !f.mismatch, detailOf(Step::Pack));
        add("phone", tr("Your phone"), f.phoneOk, detailOf(Step::Phone));
        add("install", tr("Install"), f.installed, detailOf(Step::Installed));
        add("ready", tr("Ready"), f.installed, f.installed ? tr("Open the app on the phone") : tr("After the install"));
        return finish(std::move(w));
    }

    // ---- iPhone / iPad ----
    IosFlow iosEvaluate(const IosInputs &in)
    {
        IosFlow f;
        f.built = in.built;
        f.installed = in.installed;
        f.discDone = in.discDone;
        f.discOk = in.discOk;
        const Json &st = in.setup;
        f.checked = st.isObject();
        f.team = st["team"].str();

        // what setup printed: Xcode's version, the 7-day note, the profile without the memory limit
        for (const std::string &l : in.lines)
        {
            const size_t i = l.find_first_not_of(' ');
            if (i == std::string::npos)
                continue;
            const std::string t = l.substr(i);
            if (t.rfind("Xcode ", 0) == 0 && f.xcode.empty())
                f.xcode = t;
            if (contains(t, "a free (Personal Team)"))
                f.freeAccount = true;
            if (contains(t, "wildcard profile has no increased memory"))
                f.needProfile = true;
        }

        // the problems, each to the step it belongs to, in plain words (the tool's own sentence names commands and files)
        const std::string result = st["result"].str();
        if (result == "error")
        {
            const std::string said = lastWords(in.lines);
            f.macProblems.push_back(contains(said, "Xcode not found") ? tr("Xcode isn't installed")
                                    : contains(said, "no iOS SDK")    ? tr("Xcode has no iOS platform")
                                    : said.empty()               ? tr("Couldn't check Xcode.") : said);
        }
        for (size_t i = 0; i < st["problems"].size(); ++i)
        {
            const std::string p = st["problems"][i].str();
            if (contains(p, "not paired"))
                f.deviceProblems.push_back(p);
            else if (contains(p, "recompiled code"))
                f.codeMissing = true;
            else if (contains(p, "signing identity"))
                f.signingProblems.push_back(tr("Add your Apple ID in Xcode > Settings > Accounts, then check again."));
            else if (contains(p, "team id"))
                f.signingProblems.push_back(tr("Choose your team in Xcode > Settings > Accounts, then check again."));
            else if (contains(p, "provisioning profile"))
            {
                f.signingProblems.push_back(tr("Xcode still has to make the permission to install on your device."));
                f.needProfile |= contains(p, "--provision");
            }
            else if (contains(p, "cmake not found") || contains(p, "ninja not found"))
                f.macProblems.push_back(tr("Install CMake and Ninja: brew install cmake ninja"));
            else
                f.macProblems.push_back(p);
        }
        f.xcodeOk = f.checked && f.macProblems.empty();
        f.signingOk = f.checked && result != "error" && f.signingProblems.empty();

        // the devices: a simulator is not where this app is meant to run, so none is offered
        const Json &devs = in.devices;
        for (size_t i = 0; i < devs.size(); ++i)
        {
            const Json &d = devs[i];
            if (d["kind"].str() == "simulator")
                continue;
            IosDevice x;
            x.id = d["id"].str();
            x.name = d["name"].str().empty() ? d["model"].str() : d["name"].str();
            x.model = d["model"].str();
            x.os = d["os"].str();
            x.state = d["state"].str();
            x.usable = d["paired"].boolean(true) && x.state != "offline" && x.state != "unpaired";
            if (x.state == "unpaired")
                x.problem = tr("Unlock it and tap Trust on its screen.");
            else if (!x.usable)
                x.problem = d["why"].str();
            f.usable += x.usable ? 1 : 0;
            f.devices.push_back(x);
        }
        for (const IosDevice &d : f.devices)
            if (d.usable && (f.usable == 1 || d.id == in.chosen))
            {
                f.deviceOk = true;
                f.deviceId = d.id;
                f.deviceName = d.name;
            }
        return f;
    }

    Wizard iosFileWizard(bool sourceOk, const std::string &shell, const std::string &made)
    {
        Wizard w;
        w.steps.push_back({"disc", tr("Game source"), sourceOk ? tr("Taken care of") : tr("Not chosen yet."), sourceOk});
        w.steps.push_back({"shell", tr("The app"), shell.empty() ? tr("Not chosen yet.") : shell, !shell.empty()});
        w.steps.push_back({"file", tr("Your own app"), made.empty() ? tr("Not made yet.") : made, !made.empty()});
        w.steps.push_back({"sideload", tr("Install"), tr("With a sideload tool and your Apple ID"), false});
        return finish(std::move(w));
    }

    Wizard iosWizard(const IosFlow &f)
    {
        Wizard w;
        auto add = [&w](const char *id, std::string title, bool done, std::string detail) {
            w.steps.push_back({id, std::move(title), std::move(detail), done});
        };
        add("mac", tr("Your Mac"), f.xcodeOk,
            !f.checked ? tr("Checking...") : f.xcodeOk ? (f.xcode.empty() ? tr("Xcode is installed") : f.xcode) : f.macProblems.front());
        add("signing", tr("Your Apple ID"), f.signingOk,
            !f.checked ? tr("Checking...")
            : f.signingOk ? (f.team.empty() ? tr("Signing is set up") : trf("Signing is set up (team {0})", {f.team}))
            : f.signingProblems.empty() ? tr("Not checked yet") : f.signingProblems.front());
        add("device", tr("Your iPhone / iPad"), f.deviceOk,
            f.deviceOk ? trf("{0} is ready", {f.deviceName})
            : f.usable > 1 ? tr("Several devices are connected. Choose one.")
            : f.devices.empty() ? tr("None found. Connect it with a cable.") : f.devices.front().problem);
        add("build", tr("Build the app"), f.built, f.built ? tr("The app is built") : tr("Not built yet"));
        add("install", tr("Install"), f.installed, f.installed ? tr("Installed on the device") : tr("Not installed from here yet"));
        add("disc", tr("Your disc"), f.discDone, f.discDone ? tr("Taken care of") : tr("You choose it in the app, on the device"));
        add("ready", tr("Ready"), f.installed && f.discDone, f.installed ? tr("Open the app on the device") : tr("After the install"));
        return finish(std::move(w));
    }
}
