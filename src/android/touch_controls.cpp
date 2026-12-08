// [android] The JNI bridge of the on-screen controls (touch_controls.h): the launcher's settings to the native controls
// (src/platform/touch); for the retired Java overlay (fallback) its virtual pad and camera drags in, the game's state it
// needs out. Atomics and one small lock: Java calls from Android's UI thread, the platform layer reads on the main
// thread, the game thread reads the pad.
#include "android/touch_controls.h"

#include "platform/input_router.h"
#include "platform/touch/touch.h"

#include <jni.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>

namespace sa_android
{
    namespace
    {
        std::atomic<bool> g_on{false};
        std::atomic<bool> g_lookWanted{false};
        std::atomic<bool> g_realGamepad{false};
        std::atomic<bool> g_panelOpen{false};
        std::atomic<bool> g_hostPaused{false};
        std::atomic<uint32_t> g_realButtons{0};
        std::atomic<float> g_realAxes[platform::AXIS_COUNT]{};
        std::mutex g_keyMutex;
        struct HeldKey
        {
            int key, frames;
        };
        HeldKey g_heldKeys[8]{};
        int g_heldCount = 0;
        std::atomic<int> g_gameState{0};
        std::atomic<uint32_t> g_rumble{0};
    }

    void noteLookWanted(bool wanted) { g_lookWanted.store(wanted, std::memory_order_relaxed); }
    void noteRealGamepad(bool connected) { g_realGamepad.store(connected, std::memory_order_relaxed); }

    void setPanelOpen(bool open)
    {
        if (g_panelOpen.exchange(open, std::memory_order_relaxed) != open)
            std::fprintf(stderr, "[panel] %s\n", open ? "open" : "closed");
    }
    bool panelOpen() { return g_panelOpen.load(std::memory_order_relaxed); }

    void setHostPaused(bool paused)
    {
        if (g_hostPaused.exchange(paused, std::memory_order_relaxed) != paused)
            std::fprintf(stderr, "[panel] game %s\n", paused ? "paused" : "resumed");
    }
    bool hostPaused() { return g_hostPaused.load(std::memory_order_relaxed); }

    void noteRealPad(uint32_t buttons, const float axes[platform::AXIS_COUNT])
    {
        for (int a = 0; a < platform::AXIS_COUNT; ++a)
            g_realAxes[a].store(axes[a], std::memory_order_relaxed);
        g_realButtons.store(buttons, std::memory_order_relaxed);
    }

    uint32_t realPad(float axes[platform::AXIS_COUNT])
    {
        for (int a = 0; a < platform::AXIS_COUNT; ++a)
            axes[a] = g_realAxes[a].load(std::memory_order_relaxed);
        return g_realButtons.load(std::memory_order_relaxed);
    }

    void injectKey(int key, int frames)
    {
        if (key <= 0 || key >= platform::KEY_COUNT || frames <= 0)
            return;
        std::lock_guard<std::mutex> lock(g_keyMutex);
        for (int i = 0; i < g_heldCount; ++i)
            if (g_heldKeys[i].key == key)
            {
                g_heldKeys[i].frames = std::max(g_heldKeys[i].frames, frames);
                return;
            }
        if (g_heldCount < static_cast<int>(sizeof(g_heldKeys) / sizeof(g_heldKeys[0])))
            g_heldKeys[g_heldCount++] = {key, frames};
    }

    void applyInjectedKeys(bool *keys, int count, bool frameStart)
    {
        std::lock_guard<std::mutex> lock(g_keyMutex);
        for (int i = 0; i < g_heldCount;)
        {
            HeldKey &k = g_heldKeys[i];
            if (k.key < count)
                keys[k.key] = true;
            if (frameStart && --k.frames <= 0)
                k = g_heldKeys[--g_heldCount];
            else
                ++i;
        }
    }

    void noteGameState(int bits) { g_gameState.store(bits, std::memory_order_relaxed); }
    void noteRumble(uint32_t packed) { g_rumble.store(packed, std::memory_order_relaxed); }

    std::atomic<float> g_foldAngle{-1.0f};
    std::atomic<int> g_foldRotation{0};
    void foldState(float &angle, bool &vertical)
    {
        angle = g_foldAngle.load(std::memory_order_relaxed);
        // a book-style foldable folds from top to bottom in its natural orientation: across when turned a quarter
        vertical = (g_foldRotation.load(std::memory_order_relaxed) & 1) == 0;
    }

    std::atomic<float> g_cornerPx{0.0f};
    float cornerRadiusPx() { return g_cornerPx.load(std::memory_order_relaxed); }

    // [sa] TOUCHGAP: the cutout's safe insets (pixels), -1 until SAActivity.java has sent them
    std::atomic<int> g_cutout[4]{{-1}, {-1}, {-1}, {-1}};
    bool cutoutInsetsPx(float out[4])
    {
        for (int i = 0; i < 4; ++i)
        {
            const int v = g_cutout[i].load(std::memory_order_relaxed);
            if (v < 0)
                return false;
            out[i] = static_cast<float>(v);
        }
        return true;
    }
}

using namespace sa_android;

extern "C"
{
    // on: the overlay is shown (off: the pad reads as not there, nothing held); buttons: 1 << platform::GamepadButton;
    // sticks -1..1 (down / right +), triggers 0..1
    JNIEXPORT void JNICALL Java_io_github_batinium_sarecomp_TouchControls_nativeSetPad(JNIEnv *, jclass, jboolean on, jint buttons,
                                                                                       jfloat lx, jfloat ly, jfloat rx, jfloat ry,
                                                                                       jfloat lt, jfloat rt)
    {
        input::VirtualPad pad;
        pad.on = on != JNI_FALSE;
        pad.buttons = static_cast<uint32_t>(buttons);
        const float axes[platform::AXIS_COUNT] = {lx, ly, rx, ry, lt, rt};
        for (int a = 0; a < platform::AXIS_COUNT; ++a)
            pad.axes[a] = axes[a];
        input::setVirtualPad(input::Source::LegacyTouch, pad);
        if (g_on.exchange(on != JNI_FALSE, std::memory_order_relaxed) != (on != JNI_FALSE))
            std::fprintf(stderr, "[touch] on-screen controls %s\n", on ? "shown" : "hidden");
    }

    // a camera drag, in mouse counts (the view scales the finger's movement)
    JNIEXPORT void JNICALL Java_io_github_batinium_sarecomp_TouchControls_nativeLook(JNIEnv *, jclass, jfloat dx, jfloat dy)
    {
        input::addLook(dx, dy);
    }

    JNIEXPORT jboolean JNICALL Java_io_github_batinium_sarecomp_TouchControls_nativeLookWanted(JNIEnv *, jclass)
    {
        return g_lookWanted.load(std::memory_order_relaxed) ? JNI_TRUE : JNI_FALSE;
    }

    JNIEXPORT jboolean JNICALL Java_io_github_batinium_sarecomp_TouchControls_nativeRealGamepad(JNIEnv *, jclass)
    {
        return g_realGamepad.load(std::memory_order_relaxed) ? JNI_TRUE : JNI_FALSE;
    }

    // the settings button: opens the game's settings menu, or closes it when open
    JNIEXPORT void JNICALL Java_io_github_batinium_sarecomp_TouchControls_nativeToggleMenu(JNIEnv *, jclass)
    {
        input::request(input::Request::SettingsMenu);
    }

    // the trainer button: opens the trainer, or closes it when open
    JNIEXPORT void JNICALL Java_io_github_batinium_sarecomp_TouchControls_nativeToggleTrainer(JNIEnv *, jclass)
    {
        input::request(input::Request::Trainer);
    }

    // the game's state for the controls' layout (GameStateBits): in a vehicle, aiming, a menu open...
    JNIEXPORT jint JNICALL Java_io_github_batinium_sarecomp_TouchControls_nativeGameState(JNIEnv *, jclass)
    {
        return g_gameState.load(std::memory_order_relaxed);
    }

    // Which on-screen controls this run uses: the native ones (src/platform/touch; Java's view steps aside) or, with the
    // "java_touch" preference, the retired Java overlay (the native ones step aside). Called once when the view is made.
    JNIEXPORT void JNICALL Java_io_github_batinium_sarecomp_TouchControls_nativeUseNativeControls(JNIEnv *, jclass, jboolean on)
    {
        touch::setEnabled(on != JNI_FALSE);
    }

    // The launcher's Controls settings (SharedPreferences "touch_controls") and the Java editor's group moves (6 groups,
    // x / y in layout units), at game start: the native controls take them when they changed since the last time.
    JNIEXPORT void JNICALL Java_io_github_batinium_sarecomp_TouchControls_nativeSyncPrefs(JNIEnv *env, jclass, jint mode, jint size,
                                                                                         jint opacity, jboolean haptics,
                                                                                         jfloatArray offsets)
    {
        float buf[32] = {};
        int n = 0;
        if (offsets)
        {
            n = std::min<int>(env->GetArrayLength(offsets), 32);
            env->GetFloatArrayRegion(offsets, 0, n, buf);
        }
        touch::importLauncherPrefs(mode, size, opacity, haptics != JNI_FALSE, buf, n / 2);
    }

    // the hinge's angle (degrees; -1: no hinge sensor) and the display's rotation (Surface.ROTATION_*: 0..3)
    JNIEXPORT void JNICALL Java_io_github_batinium_sarecomp_SAActivity_nativeFold(JNIEnv *, jclass, jfloat angle, jint rotation)
    {
        g_foldAngle.store(angle, std::memory_order_relaxed);
        g_foldRotation.store(rotation, std::memory_order_relaxed);
    }

    // the display's rounded corners' radius in pixels (0: none or unknown)
    JNIEXPORT void JNICALL Java_io_github_batinium_sarecomp_SAActivity_nativeCornerRadius(JNIEnv *, jclass, jfloat px)
    {
        g_cornerPx.store(px > 0.0f && px < 400.0f ? px : 0.0f, std::memory_order_relaxed);
    }

    // [sa] TOUCHGAP: the display cutout's safe insets in pixels (left, top, right, bottom) as the screen is turned now
    JNIEXPORT void JNICALL Java_io_github_batinium_sarecomp_SAActivity_nativeCutout(JNIEnv *, jclass, jint l, jint t, jint r, jint b)
    {
        const jint v[4] = {l, t, r, b};
        bool changed = false;
        for (int i = 0; i < 4; ++i)
        {
            const int px = std::clamp(static_cast<int>(v[i]), 0, 2000);
            changed |= g_cutout[i].exchange(px, std::memory_order_relaxed) != px;
        }
        if (changed)
            std::fprintf(stderr, "[touch] display cutout insets %d,%d,%d,%d px\n", l, t, r, b);
    }

    // the game's vibration now: low << 16 | high (0..65535 each)
    JNIEXPORT jint JNICALL Java_io_github_batinium_sarecomp_SAActivity_nativeRumbleLevel(JNIEnv *, jclass)
    {
        return static_cast<jint>(g_rumble.load(std::memory_order_relaxed));
    }
}
