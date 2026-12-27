// The Android half of the launcher's hooks (android_bridge.h). Every call into Java goes to a static method of
// LauncherBridge, found through the class reference its nativeInit handed over: the launcher's thread (SDL's main) is a
// native thread, and FindClass from one cannot see the app's classes. Local references are scoped per call.
#include "android_bridge.h"

#include "apk_update.h"
#include "documents.h"
#include "game_launcher.h"
#include "pack_status.h"
#include "phone_build.h"
#include "phone_hooks.h"
#include "report_share.h"
#include "system.h"

#include "platform/platform_sdl3.h"

#include <SDL3/SDL.h>
#include <jni.h>
#include <fcntl.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <map>
#include <mutex>

namespace launcher::android
{
    namespace fs = std::filesystem;

    namespace
    {
        jclass g_bridge = nullptr; // LauncherBridge, a global reference

        JNIEnv *env() { return static_cast<JNIEnv *>(SDL_GetAndroidJNIEnv()); }

        // references made inside a call are dropped at its end (a native thread never returns to Java to drop them)
        struct Frame
        {
            JNIEnv *e;
            explicit Frame(JNIEnv *e) : e(e) { e->PushLocalFrame(32); }
            ~Frame() { e->PopLocalFrame(nullptr); }
        };

        bool failed(JNIEnv *e)
        {
            if (!e->ExceptionCheck())
                return false;
            e->ExceptionDescribe();
            e->ExceptionClear();
            return true;
        }

        jmethodID method(JNIEnv *e, const char *name, const char *signature)
        {
            static std::mutex lock;
            static std::map<std::string, jmethodID> cache;
            std::lock_guard<std::mutex> guard(lock);
            const std::string key = std::string(name) + signature;
            if (const auto it = cache.find(key); it != cache.end())
                return it->second;
            jmethodID m = g_bridge ? e->GetStaticMethodID(g_bridge, name, signature) : nullptr;
            if (failed(e))
                m = nullptr;
            if (!m)
                SDL_Log("launcher: LauncherBridge.%s%s is missing", name, signature);
            cache[key] = m;
            return m;
        }

        std::string text(JNIEnv *e, jstring s)
        {
            if (!s)
                return {};
            const char *c = e->GetStringUTFChars(s, nullptr);
            std::string out = c ? c : "";
            if (c)
                e->ReleaseStringUTFChars(s, c);
            return out;
        }

        jobjectArray textArray(JNIEnv *e, const std::vector<std::string> &list)
        {
            jobjectArray array = e->NewObjectArray(jsize(list.size()), e->FindClass("java/lang/String"), nullptr);
            for (size_t i = 0; i < list.size(); ++i)
                e->SetObjectArrayElement(array, jsize(i), e->NewStringUTF(list[i].c_str()));
            return array;
        }

        // (String) -> String
        std::string callText(const char *name, const std::string &arg)
        {
            JNIEnv *e = env();
            if (!e || !g_bridge)
                return {};
            Frame frame(e);
            jmethodID m = method(e, name, "(Ljava/lang/String;)Ljava/lang/String;");
            if (!m)
                return {};
            jobject r = e->CallStaticObjectMethod(g_bridge, m, e->NewStringUTF(arg.c_str()));
            return failed(e) ? std::string() : text(e, static_cast<jstring>(r));
        }

        // () -> String
        std::string callText(const char *name)
        {
            JNIEnv *e = env();
            if (!e || !g_bridge)
                return {};
            Frame frame(e);
            jmethodID m = method(e, name, "()Ljava/lang/String;");
            if (!m)
                return {};
            jobject r = e->CallStaticObjectMethod(g_bridge, m);
            return failed(e) ? std::string() : text(e, static_cast<jstring>(r));
        }

        int callInt(const char *name)
        {
            JNIEnv *e = env();
            if (!e || !g_bridge)
                return 0;
            Frame frame(e);
            jmethodID m = method(e, name, "()I");
            if (!m)
                return 0;
            const jint r = e->CallStaticIntMethod(g_bridge, m);
            return failed(e) ? 0 : int(r);
        }

        bool callBool(const char *name)
        {
            JNIEnv *e = env();
            if (!e || !g_bridge)
                return false;
            Frame frame(e);
            jmethodID m = method(e, name, "()Z");
            if (!m)
                return false;
            const jboolean r = e->CallStaticBooleanMethod(g_bridge, m);
            return !failed(e) && r;
        }

        void callVoid(const char *name)
        {
            JNIEnv *e = env();
            if (!e || !g_bridge)
                return;
            Frame frame(e);
            if (jmethodID m = method(e, name, "()V"))
            {
                e->CallStaticVoidMethod(g_bridge, m);
                failed(e);
            }
        }

        void callVoid(const char *name, const std::string &arg)
        {
            JNIEnv *e = env();
            if (!e || !g_bridge)
                return;
            Frame frame(e);
            if (jmethodID m = method(e, name, "(Ljava/lang/String;)V"))
            {
                e->CallStaticVoidMethod(g_bridge, m, e->NewStringUTF(arg.c_str()));
                failed(e);
            }
        }

        void callAction(int which)
        {
            JNIEnv *e = env();
            if (!e || !g_bridge)
                return;
            Frame frame(e);
            if (jmethodID m = method(e, "deviceAction", "(I)V"))
            {
                e->CallStaticVoidMethod(g_bridge, m, jint(which));
                failed(e);
            }
        }

        // ---- the problem report's share sheet: LauncherBridge.shareFiles(String[], String, String) -> int ------------------
        int shareFiles(const std::vector<std::string> &paths, const std::string &mime, const std::string &title)
        {
            JNIEnv *e = env();
            if (!e || !g_bridge)
                return 0;
            Frame frame(e);
            jmethodID m = method(e, "shareFiles", "([Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)I");
            if (!m)
                return 0;
            const jint n = e->CallStaticIntMethod(g_bridge, m, textArray(e, paths), e->NewStringUTF(mime.c_str()), e->NewStringUTF(title.c_str()));
            return failed(e) ? 0 : int(n);
        }

        // ---- "Save a copy" of the game pack: LauncherBridge.savePack(folder, library, sha256, name) -> the name in Downloads ---
        std::string savePack(const fs::path &packDir, const std::string &library, const std::string &sha256, const std::string &name)
        {
            JNIEnv *e = env();
            if (!e || !g_bridge)
                return {};
            Frame frame(e);
            jmethodID m = method(e, "savePack", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;");
            if (!m)
                return {};
            jobject r = e->CallStaticObjectMethod(g_bridge, m, e->NewStringUTF(packDir.c_str()), e->NewStringUTF(library.c_str()),
                                                  e->NewStringUTF(sha256.c_str()), e->NewStringUTF(name.c_str()));
            return failed(e) ? std::string() : text(e, static_cast<jstring>(r));
        }

        // ---- the update check's GET: LauncherBridge.updateGet(url, userAgent, accept) -> "status\nbody" ("" = no answer) ----------
        // Called on the check's own thread (SDL attaches it to the VM). The rules are the shared code's; Java only moves bytes.
        bool updateGet(const std::string &url, const std::string &userAgent, const std::string &accept, int &status, std::string &body)
        {
            JNIEnv *e = env();
            if (!e || !g_bridge)
                return false;
            Frame frame(e);
            jmethodID m = method(e, "updateGet", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;");
            if (!m)
                return false;
            jobject r = e->CallStaticObjectMethod(g_bridge, m, e->NewStringUTF(url.c_str()), e->NewStringUTF(userAgent.c_str()),
                                                  e->NewStringUTF(accept.c_str()));
            const std::string answer = failed(e) ? std::string() : text(e, static_cast<jstring>(r));
            const size_t cut = answer.find('\n');
            if (cut == std::string::npos)
                return false;
            status = std::atoi(answer.substr(0, cut).c_str());
            body = answer.substr(cut + 1);
            return status != 0;
        }

        bool downloadApk(const apkupdate::Offer &offer, bool changesOnly)
        {
            JNIEnv *e = env();
            if (!e || !g_bridge || !offer.valid() || (changesOnly && !offer.hasPatch()))
                return false;
            Frame frame(e);
            jmethodID m = method(e, "downloadApk", "(Ljava/lang/String;JLjava/lang/String;Ljava/lang/String;J)Z");
            if (!m)
                return false;
            const std::string &url = changesOnly ? offer.patchUrl : offer.url;
            const jboolean ok = e->CallStaticBooleanMethod(g_bridge, m, e->NewStringUTF(url.c_str()),
                jlong(changesOnly ? offer.patchSize : offer.size), e->NewStringUTF(changesOnly ? offer.patchSha.c_str() : ""),
                e->NewStringUTF(offer.sha.c_str()), jlong(offer.size));
            return !failed(e) && ok;
        }

        int installApk()
        {
            JNIEnv *e = env();
            if (!e || !g_bridge)
                return 0;
            Frame frame(e);
            jmethodID m = method(e, "installApk", "()I");
            if (!m)
                return 0;
            const jint result = e->CallStaticIntMethod(g_bridge, m);
            return failed(e) ? 0 : result;
        }

        // ---- documents --------------------------------------------------------------------------------------------
        int openDocument(const std::string &uri)
        {
            JNIEnv *e = env();
            if (!e || !g_bridge)
                return -1;
            Frame frame(e);
            jmethodID m = method(e, "openFd", "(Ljava/lang/String;)I");
            if (!m)
                return -1;
            const jint fd = e->CallStaticIntMethod(g_bridge, m, e->NewStringUTF(uri.c_str()));
            return failed(e) ? -1 : int(fd);
        }

        // ---- the pickers --------------------------------------------------------------------------------------------
        std::mutex g_pendingLock;
        std::map<jlong, std::function<void(const char *)>> g_pending;
        jlong g_nextToken = 0;

        // Files read in place (the disc image and the game pack: far too large to copy) come back as a document address
        // that documents::openable() turns into a descriptor; everything else (a mod's archive, a folder of one) is copied by
        // Java into the app's cache and comes back as a real path, because the installers want names and folders.
        bool readInPlace(const platform::sdl3::DialogRequest &request)
        {
            if (request.kind != platform::sdl3::DialogRequest::OpenFile)
                return false;
            for (const std::string &pattern : request.patterns)
                if (pattern.rfind("*.iso", 0) == 0 || pattern == "*" + pack::fileEnding())
                    return true;
            return false;
        }

        bool startDialog(const platform::sdl3::DialogRequest &request, std::function<void(const char *)> done)
        {
            if (request.kind == platform::sdl3::DialogRequest::SaveFile)
                return false; // SDL's (ACTION_CREATE_DOCUMENT): nothing in the phone's launcher saves to a chosen file
            JNIEnv *e = env();
            if (!e || !g_bridge)
                return false;
            jlong token;
            {
                std::lock_guard<std::mutex> guard(g_pendingLock);
                token = ++g_nextToken;
                g_pending[token] = std::move(done);
            }
            bool started = false;
            {
                Frame frame(e);
                if (jmethodID m = method(e, "pick", "(ILjava/lang/String;ZJ)V"))
                {
                    e->CallStaticVoidMethod(g_bridge, m, jint(request.kind == platform::sdl3::DialogRequest::OpenFolder ? 1 : 0),
                                            e->NewStringUTF(request.title.c_str()), jboolean(readInPlace(request)), token);
                    started = !failed(e);
                }
            }
            if (!started)
            {
                std::function<void(const char *)> answer;
                {
                    std::lock_guard<std::mutex> guard(g_pendingLock);
                    answer = std::move(g_pending[token]);
                    g_pending.erase(token);
                }
                if (answer)
                    answer(nullptr);
            }
            return true;
        }

        // ---- the game pack --------------------------------------------------------------------------------------------
        // The portable importer reads a descriptor; this one gets it from the picked document and hands it over. The archive
        // is read where it is, entry by entry (pack_status.cpp inflates in chunks): nothing is copied or held whole.
        class DescriptorImporter : public pack::PackImporter
        {
        public:
            const char *name() const override { return "android"; }
            pack::ImportResult importPack(const pack::PackSource &source, const fs::path &packDir, const pack::Expect &expect) override
            {
                pack::PackSource use = source;
                int fd = -1;
                if (documents::isUri(source.path))
                {
                    fd = openDocument(source.path.generic_string());
                    if (fd < 0)
                    {
                        pack::ImportResult r;
                        r.status.state = pack::State::Bad;
                        r.status.code = "unreadable";
                        return r;
                    }
                    use.fd = fd;
                }
                const pack::ImportResult r = m_archive.importPack(use, packDir, expect);
                if (fd >= 0)
                    ::close(fd);
                return r;
            }

        private:
            pack::ArchiveImporter m_archive;
        };

        DescriptorImporter g_importer;

        // ---- Play -----------------------------------------------------------------------------------------------------
        bool enterGame(const GameLaunch &launch, std::string &error)
        {
            JNIEnv *e = env();
            if (!e || !g_bridge)
            {
                error = "The app's Java side is not there.";
                return false;
            }
            Frame frame(e);
            jmethodID m = method(e, "startGame", "(Ljava/lang/String;[Ljava/lang/String;)Ljava/lang/String;");
            if (!m)
            {
                error = "The app's Java side is not there.";
                return false;
            }
            jclass stringClass = e->FindClass("java/lang/String");
            jobjectArray flat = e->NewObjectArray(jsize(launch.env.size() * 2), stringClass, nullptr);
            jsize at = 0;
            for (const auto &kv : launch.env)
            {
                e->SetObjectArrayElement(flat, at++, e->NewStringUTF(kv.first.c_str()));
                e->SetObjectArrayElement(flat, at++, e->NewStringUTF(kv.second.c_str()));
            }
            jobject r = e->CallStaticObjectMethod(g_bridge, m, e->NewStringUTF(pathText(launch.disc).c_str()), flat);
            if (failed(e))
            {
                error = "The game could not be started.";
                return false;
            }
            error = text(e, static_cast<jstring>(r)); // empty: started; else why not (the device check's reason)
            return error.empty();
        }

        // Asking Android which processes run is not free: at most once a second
        bool gameAlive()
        {
            static double last = -10;
            static bool alive = false;
            const double now = double(SDL_GetTicksNS()) * 1e-9;
            if (now - last >= 1.0)
            {
                alive = callBool("gameAlive");
                last = now;
            }
            return alive;
        }

        void setEnvDefault(const char *name, const std::string &value)
        {
            if (!value.empty())
                ::setenv(name, value.c_str(), 0); // an environment that was given wins (a test over adb)
        }
    }

    void install()
    {
        // the app's folders, the ones the game reads too (SAActivity: SA_APP_DIR is files/, SA_DATA_DIR files/userdata): the
        // launcher's data home is the app's private folder, so its settings, saves, mods and pack are the game's own
        const char *internal = SDL_GetAndroidInternalStoragePath();
        if (internal && *internal)
        {
            const std::string home = internal;
            setEnvDefault("SA_HOME", home);
            setEnvDefault("SA_HOME_DEFAULT", home);
            setEnvDefault("SA_DATA_DIR", home + "/userdata");
            if (core::kGame.dataEnv && !core::kSeveralTitles) // the game's own name for that folder (each title has its own: App::titleData)
                setEnvDefault(core::kGame.dataEnv, home + "/userdata");
            setEnvDefault("SA_PACK_DIR", home + "/pack");
            // a temp folder the app may write (without TMPDIR the standard library says /data/local/tmp, which an app cannot use)
            const char *cache = SDL_GetAndroidCachePath();
            setEnvDefault("TMPDIR", cache && *cache ? std::string(cache) : home + "/cache");
        }

        documents::Hooks docs;
        docs.openFd = openDocument;
        docs.name = [](const std::string &uri) { return callText("documentName", uri); };
        documents::setHooks(std::move(docs));

        platform::sdl3::setDialogHook(startDialog);
        pack::setImporter(&g_importer);

        HandoverHooks hooks;
        hooks.enter = enterGame;
        hooks.alive = gameAlive;
        hooks.close = [] { callVoid("closeGame"); };
        hooks.kill = [] { callVoid("killGame"); };
        hooks.show = [] { callVoid("showGame"); };
        setHandoverHooks(std::move(hooks));

        phone::DeviceHooks device;
        device.summary = [] { return callText("deviceSummary"); };
        device.level = [] { return callInt("deviceLevel"); };
        device.gpuName = [] { return callText("deviceGpuName"); };
        device.unsupportedChip = [] { return callBool("deviceUnsupportedChip"); };
        device.blocker = [] { return callText("deviceBlocker"); };
        device.driverLine = [] { return callText("driverLine"); };
        device.check = [] { callAction(0); };
        device.driver = [] { callAction(1); };
        device.problem = [] { callAction(2); };
        device.storageLine = [] { return callText("storageLine"); };
        device.storage = [] { callAction(3); };
        device.background = [] { return callBool("inBackground"); };
        device.battery = [] { return callInt("battery"); };
        phone::setDeviceHooks(std::move(device));

        phone::AppHooks apps;
        apps.installed = [](const std::string &id) { return !callText("otherApp", id).empty(); };
        apps.open = [](const std::string &id, const std::string &title) {
            JNIEnv *e = env();
            if (!e || !g_bridge)
                return false;
            Frame frame(e);
            jmethodID m = method(e, "openOtherApp", "(Ljava/lang/String;Ljava/lang/String;)Z");
            if (!m)
                return false;
            const jboolean result = e->CallStaticBooleanMethod(g_bridge, m, e->NewStringUTF(id.c_str()), e->NewStringUTF(title.c_str()));
            return !failed(e) && result == JNI_TRUE;
        };
        if (callBool("libraryHost"))
            apps.libraryCommand = [](const std::string &command) { return callText("libraryCommand", command); };
        else if (callBool("unifiedLibrary"))
        {
            apps.returnToLibrary = [](bool settings) { callVoid(settings ? "librarySettings" : "returnToLibrary"); };
            apps.libraryAccount = [] { callVoid("libraryAccount"); };
        }
        phone::setAppHooks(std::move(apps));

        phone::UpdateHooks updates;
        updates.get = updateGet;
        updates.downloadApk = downloadApk;
        updates.installApk = installApk;
        phone::setUpdateHooks(std::move(updates));

        share::setHook(shareFiles); // "Report a problem" > Share: the system's sheet

        pack::setSaver(savePack);

        phonebuild::Control build;
        build.available = [] { static const bool has = callBool("buildAvailable"); return has; };
        build.carriesTools = [] { static const bool has = callBool("buildToolsCarried"); return has; };
        build.root = [] { // the shown title's own when there are several (phone_build.h)
            const fs::path folder = knownFolder(Folder::LocalAppData) / "phonebuild";
            return core::kSeveralTitles ? folder / core::packGame() : folder;
        };
        build.running = [] { return callBool("buildRunning"); };
        build.start = [](const std::string &request) { callVoid("buildStart", request); };
        build.stop = [] { callVoid("buildStop"); };
        build.hold = [] { callVoid("buildHold"); };
        phonebuild::setControl(std::move(build));
    }

    std::string gameTool(const std::vector<std::string> &args)
    {
        JNIEnv *e = env();
        if (!e || !g_bridge)
            return {};
        Frame frame(e);
        jmethodID m = method(e, "gameTool", "([Ljava/lang/String;)Ljava/lang/String;");
        if (!m)
            return {};
        jobject r = e->CallStaticObjectMethod(g_bridge, m, textArray(e, args));
        return failed(e) ? std::string() : text(e, static_cast<jstring>(r));
    }

    bool importPushedPacks()
    {
        const int shown = core::g_titleShown;
        bool any = false;
        for (core::g_titleShown = 0; core::g_titleShown < core::kTitleCount; ++core::g_titleShown) // the pack of each title
            any = importPushedPack() || any;
        core::g_titleShown = shown;
        return any;
    }

    bool importPushedPack()
    {
        std::error_code ec;
        const fs::path file = knownFolder(Folder::Desktop) / core::packFileName(); // the app's folder on shared storage
        if (!fs::is_regular_file(file, ec))
            return false;
        const fs::path dir = pack::installedIn(knownFolder(Folder::LocalAppData));
        const std::string stamp = std::to_string(fs::file_size(file, ec)) + ":" +
                                  std::to_string(std::chrono::duration_cast<std::chrono::seconds>(
                                                     fs::last_write_time(file, ec).time_since_epoch()).count());
        const fs::path stampFile = dir / ".pushed";
        {
            std::ifstream in(stampFile);
            std::string seen;
            std::getline(in, seen);
            if (seen == stamp && fs::is_regular_file(dir / pack::expected().library, ec))
                return false;
        }
        pack::PackSource source;
        source.path = file;
        source.name = core::packFileName();
        const pack::ImportResult r = pack::importer().importPack(source, dir, pack::expected());
        SDL_Log("launcher: the pack pushed with adb: %s (%s)", r.ok ? "imported" : "refused", r.status.code.c_str());
        fs::create_directories(dir, ec);
        std::ofstream(stampFile, std::ios::trunc) << stamp << '\n';
        return true;
    }
}

extern "C"
{
    // LauncherBridge.nativeInit: the class reference every later call goes through
    JNIEXPORT void JNICALL Java_io_github_batinium_sarecomp_LauncherBridge_nativeInit(JNIEnv *env, jclass cls)
    {
        launcher::android::g_bridge = static_cast<jclass>(env->NewGlobalRef(cls));
    }

    // LauncherBridge.dropFileCache: a file that was just written and synced is read from the card again, not from memory
    JNIEXPORT void JNICALL Java_io_github_batinium_sarecomp_LauncherBridge_dropFileCache(JNIEnv *, jclass, jint fd)
    {
        ::posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
    }

    // LauncherBridge.nativePicked: the answer of a picker the launcher started (null: cancelled)
    JNIEXPORT void JNICALL Java_io_github_batinium_sarecomp_LauncherBridge_nativePicked(JNIEnv *env, jclass, jlong token, jstring result)
    {
        std::function<void(const char *)> answer;
        {
            std::lock_guard<std::mutex> guard(launcher::android::g_pendingLock);
            if (const auto it = launcher::android::g_pending.find(token); it != launcher::android::g_pending.end())
            {
                answer = std::move(it->second);
                launcher::android::g_pending.erase(it);
            }
        }
        if (!answer)
            return;
        if (!result)
        {
            answer(nullptr);
            return;
        }
        const char *chars = env->GetStringUTFChars(result, nullptr);
        answer(chars);
        if (chars)
            env->ReleaseStringUTFChars(result, chars);
    }
}

// The private transfer activity shares the library process. Its only input is
// a bounded copy of an Android picker result, never a URI or an intent path.
#include "saves_native.h"
#include "json.h"

extern "C" JNIEXPORT jstring JNICALL Java_io_github_batinium_sarecomp_LegacySaves_nativeImportSavesOnly(
    JNIEnv *env, jclass, jstring staged, jboolean install)
{
    if (!staged)
        return nullptr;
    const char *chars = env->GetStringUTFChars(staged, nullptr);
    if (!chars)
        return nullptr;
    try
    {
        const std::filesystem::path file(chars);
        env->ReleaseStringUTFChars(staged, chars);
        chars = nullptr;
        if (!file.is_absolute() || file.filename().string().rfind(".picked-saves-", 0) != 0 || file.extension() != ".zip")
            return nullptr;
        const auto result = launcher::savesnative::importSavesOnly(file.parent_path() / "projects", file, install == JNI_TRUE);
        if (!result.ok)
            return result.errorCode == "occupied" ? env->NewStringUTF("") : nullptr;
        return env->NewStringUTF(launcher::Json::parse(result.json)["message"].str().c_str());
    }
    catch (...)
    {
        if (chars)
            env->ReleaseStringUTFChars(staged, chars);
        return nullptr;
    }
}
