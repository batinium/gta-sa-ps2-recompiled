// The build service's JNI end (BuildService.java, its own process): runs the job of phone_build.h with the platform's
// HTTPS and xz. Called on a Java thread, so the service's class and its static methods are at hand.
#include "phone_build.h"

#include <jni.h>
#include <unistd.h>

#include <string>

namespace
{
    std::string javaText(JNIEnv *e, jstring s)
    {
        const char *c = s ? e->GetStringUTFChars(s, nullptr) : nullptr;
        std::string out = c ? c : "";
        if (c)
            e->ReleaseStringUTFChars(s, c);
        return out;
    }
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_batinium_sarecomp_BuildService_nativeRun(JNIEnv *e, jclass service, jstring root,
                                                                                           jstring kit, jstring programs,
                                                                                           jstring source, jint disc)
{
    namespace pb = launcher::phonebuild;
    pb::Job job;
    job.root = javaText(e, root);
    job.kit = javaText(e, kit);
    job.programs = javaText(e, programs);
    job.linker = "/system/bin/linker64";
    if (const std::string given = javaText(e, source); !given.empty())
        job.source = given;
    job.disc = disc;
    const jmethodID fetch = e->GetStaticMethodID(service, "fetch", "(Ljava/lang/String;Ljava/lang/String;)I");
    const jmethodID unxz = e->GetStaticMethodID(service, "unxz", "(Ljava/lang/String;Ljava/lang/String;)Z");
    if (!fetch || !unxz)
        return JNI_FALSE;
    auto call = [&](const std::string &a, const std::string &b, auto &&invoke) {
        jstring ja = e->NewStringUTF(a.c_str()), jb = e->NewStringUTF(b.c_str());
        auto result = invoke(ja, jb);
        e->DeleteLocalRef(ja);
        e->DeleteLocalRef(jb);
        if (e->ExceptionCheck())
        {
            e->ExceptionClear();
            result = {};
        }
        return result;
    };
    pb::Hooks hooks;
    hooks.fetch = [&](const std::string &url, const std::filesystem::path &to) {
        return int(call(url, to.string(), [&](jstring a, jstring b) { return e->CallStaticIntMethod(service, fetch, a, b); }));
    };
    hooks.unxz = [&](const std::filesystem::path &xz, const std::filesystem::path &plain) {
        return call(xz.string(), plain.string(), [&](jstring a, jstring b) { return e->CallStaticBooleanMethod(service, unxz, a, b); }) != 0;
    };
    const bool ok = pb::run(job, hooks);
    if (disc >= 0)
        close(disc);
    return ok ? JNI_TRUE : JNI_FALSE;
}
