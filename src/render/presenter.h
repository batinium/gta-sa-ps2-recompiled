// Shows the game's picture in the window through the RHI (stage 2 of docs/NATIVE_RENDERER.md): the swapchain, the
// letterboxed picture, Dear ImGui on top, and off-screen screenshots. Main thread only.
#pragma once

#include "rhi/upscale.h" // [sa] P3: rhi::FrameGenStatus

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace rhi
{
    class Device;
    class Readback;
    class Texture;
}

namespace present
{
    // A picture to show: made on the CPU (software GS, paraLLEl-GS readback) or a renderer's own texture.
    struct Picture
    {
        std::shared_ptr<rhi::Texture> texture;
        int width = 0;
        int height = 0;
        bool linear = false; // bilinear filtering when scaled
    };

    // The renderer (RHI backend) to start with: SA_RHI=d3d11|vulkan|null for one run, else the Graphics > Renderer
    // setting (setBackend, before init), else rhi::defaultBackend(). One the build lacks falls back to the default.
    // [sa] P3 (docs/UPSCALING.md "DLSS Frame Generation"): the multiplier asked for (0 off, 2..4). Before init(): DLSS-G is loaded
    // with DLSS when not 0 (a restart is needed to load it); later: the multiplier changes live (0 pauses it). Its state for the FPS
    // counter, and Reflex's frame limit for the real frames (0: none). Main thread; nothing happens without DLSS-G.
    void setDlssFrameGen(int multiplier);
    rhi::FrameGenStatus dlssFrameGenStatus();
    std::string frameGenDiag(); // [sa] why frame generation got (no) inputs: counters of the presenter's hand-over (the `upscale` reply)
    void setReflexFrameLimitUs(uint32_t us);
    // [sa] NVIDIA Reflex (its own setting: 0 Off, 1 On, 2 On + Boost; frame generation forces at least On) and "Low latency"
    // (one frame in flight, two swapchain images with V-sync). The mode before init decides whether the Reflex plugin is loaded.
    void setFrameGenHold(bool hold); // [sa] the base frame rate guard pauses / resumes frame generation (the multiplier setting stays)
    void setReflexMode(int mode);
    void latencyMark(rhi::LatencyMark mark); // any thread: the game thread's Reflex / PCL markers (no-ops without Reflex)
    bool latencyAvailable();                 // Reflex is loaded and runs on this GPU
    void setLowLatency(bool on);
    // [sa] M1: MetalFX frame generation can run (the Metal device, macOS 26 or later, an Apple GPU): the Frame generation row's lock
    bool frameGenAvailable();
    void setBackend(int backend); // rhi::Backend
    int backend();                // rhi::Backend init uses (or used)
    bool backendNeedsVulkanWindow(); // platform::WindowDesc::vulkan
    // The graphics card on a PC with more than one (Graphics > Graphics card; before init): an rhi::Gpu id.
    void setGpu(int id);

    // On the platform layer's window (platform::init first).
    bool init(int width, int height);
    void shutdown();
    rhi::Device *device();

    Picture createPicture(int width, int height, bool linear);
    void updatePicture(const Picture &picture, const void *rgba); // whole picture, rows top-down, tightly packed

    // Per host frame: beginFrame() before platform::beginFrame() (Dear ImGui renderer), drawWindow() after
    // platform::endUiFrame(), then optional captures, then present().
    void beginFrame();
    // The window's back buffer (resized to windowWidth x windowHeight): black, the top-left src part of the picture
    // letterboxed at display aspect `aspect` (width / height) inside the game's frame (fitRect), the Dear ImGui output
    // on top.
    void drawWindow(const Picture &picture, int srcWidth, int srcHeight, float aspect, int windowWidth, int windowHeight,
                    float frameAspect = 0.0f);
    void present();
    // SA_PACE_LOG=<file.csv> (smoothness measurements): one line per event, any thread -
    // `kind,t_us,value` on the steady clock. present() writes P (after the swapchain's Present); the games' timing hooks
    // write S (the CTimer step they hand the game, in ms) and F (a game frame done, at the limiter). Off: one test.
    bool paceLogOn();
    void paceNote(char kind, double value);
    // [sa] The game frame the picture shows (gsHwShownSerial / gsHwShownStampNs), before present(): the present timeline
    // (rhi/present_log.h, control command `presents`) marks a present that shows the same game frame again.
    void noteShownFrame(uint64_t serial, int64_t stampNs);
    void setFrameInputTime(int64_t steadyNs); // the shown frame's input snapshot (rhi::Device::setFrameInputTime)
    // How present() shows frames (the Display > Vertical sync setting; main thread).
    void setPresentMode(int mode); // rhi::Device::PresentMode: 0 Immediate, 1 Vsync, 2 Tearing

    // The same picture and Dear ImGui output (scaled) rendered off-screen at width x height; RGB rows top-down.
    bool capture(const Picture &picture, int srcWidth, int srcHeight, float aspect, int width, int height, std::vector<uint8_t> &rgb,
                 float frameAspect = 0.0f);

    // [sa] Bug capture (game/sa_bugshot.h): capture()'s picture drawn into GPU target `slot` (0..255, made / remade at
    // width x height) and kept there, with no readback: cheap enough for every frame. readKept() reads one back (waits for
    // the GPU; RGB rows top-down); dropKept(n) frees the targets from slot n on.
    bool keep(int slot, const Picture &picture, int srcWidth, int srcHeight, float aspect, int width, int height, float frameAspect = 0.0f);
    bool readKept(int slot, std::vector<uint8_t> &rgb, int &width, int &height);
    void dropKept(int from);

    // [sa] Gameplay recording (game/sa_record.h): capture()'s picture drawn into the recording target at width x height
    // and copied out without waiting (rhi::Device::readTextureAsync: done a frame or two later). Null when it cannot.
    std::shared_ptr<rhi::Readback> grab(const Picture &picture, int srcWidth, int srcHeight, float aspect, int width, int height,
                                        float frameAspect = 0.0f);
    // [sa] A Dear ImGui draw list (an ImDrawList*) left out of every capture (screenshots, bug capture, recording) while
    // still drawn in the window: the recording indicator. nullptr: none. Main thread, set each frame it is drawn.
    void setCaptureHiddenList(const void *drawList);

    // Where a picture of display aspect `aspect` goes in a width x height target: as large as fits inside the game's
    // frame - the target letterboxed at frameAspect (0: the whole target) - and centred. A 4:3 menu in a 32:9 game on a
    // 16:9 monitor sits in the 32:9 strip, between the bars, not over them.
    void fitRect(float aspect, float frameAspect, float width, float height, float &x0, float &y0, float &w, float &h);
    // On a window taller than wide the picture sits at the top, not in the middle (the touch controls fill the space
    // below it). On by default on Android; the platform layer turns it on for any touch screen (iOS, SA_UI_TOUCH=1).
    void setUprightPictureTop(bool top);

    // Brightness probe (automation rig, docs/NATIVE_PORT_ROADMAP.md milestone 1): the picture's middle region
    // (HUD margins left out) shrunk to 32x24 and read back; mean luma 0..255. Stalls the GPU briefly: opt-in.
    bool frameLuma(const Picture &picture, int srcWidth, int srcHeight, float &mean);

    // Display aspect of the game picture (docs/SETTINGS_MENU_WIDESCREEN.md): 4:3 as on a PS2's TV, or the widescreen
    // ratio. displayAspect(false) is for frames without 3D (loading screens, menus): always 4:3. Any thread.
    void setDisplayAspect(float aspect);
    float displayAspect(bool showing3d);
}
