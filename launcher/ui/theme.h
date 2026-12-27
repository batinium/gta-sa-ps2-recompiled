// The look - San Andreas at sundown: a warm sunset orange for the thing to do, on a deep plum-black (dark) or on warm
// paper (light); Grove green for done, gold and red for attention, and nothing else. Which of the two follows the OS's
// appearance unless the player picks one (Settings). Every colour the UI draws comes from here; sizes are logical
// units. (The palette's members keep their first names - "pink" is the primary - so the screens read the same as the
// launcher this one grew from.)
#pragma once

#include "core/game.h"
#include "core/math.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include <cstdlib>
#include <iterator>

namespace theme
{
    using core::Color;
    using core::rgb;

    struct Palette
    {
        // surfaces, back to front
        Color night;      // behind everything
        Color base;       // sheets, drawers
        Color surface;    // cards
        Color surfaceHi;  // hovered cards, controls
        Color surfaceTop; // what sits on controls
        // text
        Color text, dim, faint;
        // signal colours
        Color pink;   // the primary: the thing to do, the selection
        Color pinkHi; // its gradients' lighter end
        Color onPink; // text and marks on pink
        Color teal, amber, red;
        Color second, secondHi, secondLine, secondText; // the button beside the primary (Multiplayer)
        // what is laid over surfaces at an alpha: hover tints, hairlines, dividers (its own alpha scales them)
        Color ink;
        Color shadow; // its alpha scales every shadow
        Color scrim;  // behind dialogs and sheets
        // particular fills
        Color errorFill, doneFill;                     // a failure's card, a finished task's card
        Color dangerFill, dangerFillHi, dangerText;    // the danger button
        Color logFill;                                 // the log's well
        Color well, wellBottom, wellGlow, wellGlowBottom; // the disc drop zone, idle and with a file over it
        Color sky, sea;                                // the backdrop's top and its sea
        Color horizon;                                 // the sky's glow at the horizon
        Color skyline, cloud, lights;                  // silhouettes (towers), cloud streaks, lit windows
        Color contrail;                                // jet trails, lit by the low sun
    };

    inline constexpr Palette kDarkPalette{
        .night = rgb(0x0C0910),
        .base = rgb(0x120E16),
        .surface = rgb(0x19141E),
        .surfaceHi = rgb(0x221B28),
        .surfaceTop = rgb(0x2E2534),
        .text = rgb(0xF7F2EC),
        .dim = rgb(0xB0A69F),
        .faint = rgb(0x746A6B),
        .pink = rgb(0xFF8A2A),
        .pinkHi = rgb(0xFFB45C),
        .onPink = rgb(0x1E0F04),
        .teal = rgb(0x4CC27A),
        .amber = rgb(0xF2D04B),
        .red = rgb(0xF0605A),
        .second = rgb(0x4A2450),
        .secondHi = rgb(0x5C2E63),
        .secondLine = rgb(0xC98BD0),
        .secondText = rgb(0xF9ECF8),
        .ink = rgb(0xFFFFFF),
        .shadow = rgb(0x000000),
        .scrim = rgb(0x07050A, 185),
        .errorFill = rgb(0x2A1314),
        .doneFill = rgb(0x11211A),
        .dangerFill = rgb(0x3B1A1A),
        .dangerFillHi = rgb(0x4B2020),
        .dangerText = rgb(0xFFCBC4),
        .logFill = rgb(0x0B0810),
        .well = rgb(0x15111A),
        .wellBottom = rgb(0x100C14),
        .wellGlow = rgb(0x2E1A0C),
        .wellGlowBottom = rgb(0x22130A),
        .sky = rgb(0x1A0F26),
        .sea = rgb(0x120A14),
        .horizon = rgb(0x7A2A1E),
        .skyline = rgb(0x0E0812),
        .cloud = rgb(0x2A1424),
        .lights = rgb(0xFFD27A),
        .contrail = rgb(0xFFD8B0),
    };

    inline constexpr Palette kLightPalette{
        .night = rgb(0xFBF4EA),
        .base = rgb(0xFFFFFF),
        .surface = rgb(0xFFFFFF),
        .surfaceHi = rgb(0xFFF3E4),
        .surfaceTop = rgb(0xFCE5C8),
        .text = rgb(0x1E1612),
        .dim = rgb(0x6A5D54),
        .faint = rgb(0x9F9289),
        .pink = rgb(0xE86A12),
        .pinkHi = rgb(0xFF9A3C),
        .onPink = rgb(0xFFFFFF),
        .teal = rgb(0x1F8F4E),
        .amber = rgb(0xB08A00),
        .red = rgb(0xCC2F2F),
        .second = rgb(0x70426F),
        .secondHi = rgb(0x82507F),
        .secondLine = rgb(0x55305A),
        .secondText = rgb(0xFFFFFF),
        .ink = rgb(0x3A2010, 200),
        .shadow = rgb(0x7A3A10, 80),
        .scrim = rgb(0xFBF4EA, 160), // light: the content behind washes out
        .errorFill = rgb(0xFFF0EE),
        .doneFill = rgb(0xEEF8F1),
        .dangerFill = rgb(0xFFE5E2),
        .dangerFillHi = rgb(0xFFD6D2),
        .dangerText = rgb(0xA8261F),
        .logFill = rgb(0xFFFBF6),
        .well = rgb(0xFFFFFF),
        .wellBottom = rgb(0xFFF9F1),
        .wellGlow = rgb(0xFFEBD2),
        .wellGlowBottom = rgb(0xFFDDB6),
        .sky = rgb(0xFFDDB8),
        .sea = rgb(0xF3D8C0),
        .horizon = rgb(0xFFB070),
        .skyline = rgb(0x8A3E3A),
        .cloud = rgb(0xFFF8EE),
        .lights = rgb(0xFFF2D6),
        .contrail = rgb(0xFFFFFF),
    };

}
#include "theme_faces.h" // the other faces' palettes, and kFaces
namespace theme
{
    // the palette in use: between the two while it changes (apply)
    inline Palette current = kDarkPalette;
    inline float darkness = 1; // 1 dark, 0 light

    // The backdrop's look in the dark theme: its sky, sea, haze and silhouettes only (the UI's colours stay). 0 is the
    // sunset as it always was; 1..3 are the palettes of the 2026-11-28 art concepts (A golden hour basin, B painted wall at
    // dusk, C PS2-era gradient; their pictures and notes are outside the repository). Choosing one is this one line;
    // SA_LAUNCHER_LOOK=0..3 previews one without a rebuild.
    constexpr int kBackdropLook = 0;
    struct BackdropLook
    {
        Color sky, sea, horizon, skyline, cloud, lights, contrail;
    };
    inline constexpr BackdropLook kBackdropLooks[] = {
        {0, 0, 0, 0, 0, 0, 0}, // 0: the dark palette's own
        {rgb(0x1B0B2E), rgb(0x1A0A1C), rgb(0xD2463F), rgb(0x2A0F2A), rgb(0x5A1748), rgb(0xFFD27A), rgb(0xFFE2B8)},
        {rgb(0x181320), rgb(0x0D0A12), rgb(0x5B2A8A), rgb(0x0E0B14), rgb(0x2B1F3D), rgb(0x39E07A), rgb(0xC9B8FF)},
        {rgb(0x14082A), rgb(0x2A0E30), rgb(0xFF8A3A), rgb(0x3A1240), rgb(0x7A1F6A), rgb(0xFFB45C), rgb(0xFFD0A0)},
    };
    inline int backdropLook()
    {
        static const int look = [] {
            const int v = sa_env::intOr("SA_LAUNCHER_LOOK", kBackdropLook);
            return v >= 0 && v < int(std::size(kBackdropLooks)) ? v : 0;
        }();
        return look;
    }

    inline core::Face faceWas = core::kTitles[0].face, faceNow = core::kTitles[0].face; // another title opened: from one to the other
    inline float faceMix = 1;
    // how much of a face is in what is drawn now: 1 it alone, 0 nothing of it
    inline float faceShare(core::Face f) { return (faceNow == f ? faceMix : 0) + (faceWas == f ? 1 - faceMix : 0); }

    // every colour, blended: 0 is light, 1 is dark (a switch crossfades), and from the last title's face to the open one's
    inline void apply(float dark)
    {
        static_assert(sizeof(Palette) % sizeof(Color) == 0);
        constexpr int n = int(sizeof(Palette) / sizeof(Color));
        auto colours = [](const Palette *p) { return reinterpret_cast<const Color *>(p); };
        const FacePalettes &now = kFaces[int(faceNow)], &was = kFaces[int(faceWas)];
        Color *out = reinterpret_cast<Color *>(&current);
        for (int i = 0; i < n; ++i)
        {
            out[i] = core::mix(colours(now.light)[i], colours(now.dark)[i], dark);
            if (faceMix < 1)
                out[i] = core::mix(core::mix(colours(was.light)[i], colours(was.dark)[i], dark), out[i], faceMix);
        }
        if (const int look = backdropLook(); look > 0)
        {
            const BackdropLook &L = kBackdropLooks[look];
            current.sky = core::mix(kLightPalette.sky, L.sky, dark);
            current.sea = core::mix(kLightPalette.sea, L.sea, dark);
            current.horizon = core::mix(kLightPalette.horizon, L.horizon, dark);
            current.skyline = core::mix(kLightPalette.skyline, L.skyline, dark);
            current.cloud = core::mix(kLightPalette.cloud, L.cloud, dark);
            current.lights = core::mix(kLightPalette.lights, L.lights, dark);
            current.contrail = core::mix(kLightPalette.contrail, L.contrail, dark);
        }
        darkness = dark;
    }

    // the names the UI draws with
    inline Color &kNight = current.night;
    inline Color &kBase = current.base;
    inline Color &kSurface = current.surface;
    inline Color &kSurfaceHi = current.surfaceHi;
    inline Color &kSurfaceTop = current.surfaceTop;
    inline Color &kText = current.text;
    inline Color &kDim = current.dim;
    inline Color &kFaint = current.faint;
    inline Color &kPink = current.pink;
    inline Color &kPinkHi = current.pinkHi;
    inline Color &kOnPink = current.onPink;
    inline Color &kTeal = current.teal;
    inline Color &kAmber = current.amber;
    inline Color &kRed = current.red;
    inline Color &kSecond = current.second;
    inline Color &kSecondHi = current.secondHi;
    inline Color &kSecondLine = current.secondLine;
    inline Color &kSecondText = current.secondText;
    inline Color &kScrim = current.scrim;
    inline Color &kErrorFill = current.errorFill;
    inline Color &kDoneFill = current.doneFill;
    inline Color &kDangerFill = current.dangerFill;
    inline Color &kDangerFillHi = current.dangerFillHi;
    inline Color &kDangerText = current.dangerText;
    inline Color &kLogFill = current.logFill;
    inline Color &kWell = current.well;
    inline Color &kWellBottom = current.wellBottom;
    inline Color &kWellGlow = current.wellGlow;
    inline Color &kWellGlowBottom = current.wellGlowBottom;
    inline Color &kSky = current.sky;
    inline Color &kSea = current.sea;
    inline Color &kHorizon = current.horizon;
    inline Color &kSkyline = current.skyline;
    inline Color &kCloud = current.cloud;
    inline Color &kLights = current.lights;
    inline Color &kContrail = current.contrail;

    // a tint over a surface (white on dark, a deep brown on light)
    inline Color ink(float a) { return core::withAlpha(current.ink, a * core::alphaOf(current.ink)); }
    // a shadow's colour at strength a (light mode's are softer and warmer)
    inline Color shade(float a) { return core::withAlpha(current.shadow, a * core::alphaOf(current.shadow)); }

    // type sizes
    constexpr float kWordmark = 46;
    constexpr float kTitle = 25;
    constexpr float kHeading = 17;
    constexpr float kBody = 14.5f;
    constexpr float kSmall = 13;
    constexpr float kEyebrow = 11.5f;

    // shape
    constexpr float kRadius = 12;      // cards
    constexpr float kRadiusSmall = 8;  // buttons, controls
    constexpr float kTitleBar = 44;

    // Touch-first layout (the caps' touchFirst; screens::frame sets it before anything is drawn). Sizes stay logical
    // units (dp): the same numbers at any display scale. With it off, tap() and space() return their
    // argument unchanged.
    inline bool touchFirst = false;

    // Interface size. A logical unit is `factor` display points: the player's percentage (Settings, "Interface size") on a
    // compact base. screens::interfaceScale() sets it before every frame, on every platform.
    constexpr int kUiSizes[] = {70, 80, 90, 100, 110, 125, 150};
    constexpr float kDensity = 0.9f; // what 100 % means
    inline float factor = kDensity;
    constexpr float kMinTap = 48;      // the smallest thing a finger is asked to hit (Material: 48 dp, Apple: 44 pt)
    constexpr float kTabStrip = 60;    // the tab strip of the phone's layout, above the gesture bar
    constexpr float kTabStripShort = 48; // the same on a phone held sideways (icon beside the name): the height is scarce
    constexpr float kTouchBar = 56;    // a page's top bar
    // lengths that must not shrink with the interface size, in logical units: what a finger hits, the desktop's title bar
    // (the system's window buttons sit in it)
    inline float minTap() { return (kMinTap + 0.1f) / factor; }
    inline float titleBar() { return kTitleBar / factor; }
    inline float tap(float h) { return touchFirst && h < minTap() ? minTap() : h; }       // a control's height
    inline float space(float gap) { return touchFirst ? gap * 1.25f : gap; }              // the room between things
    inline float type(float size) { return touchFirst ? size * 1.12f : size; }            // text, a little larger
    inline float bodyText() { return type(kBody); }
    inline float smallText() { return type(kSmall); }

    // the icons render/icons.cpp draws (their Segoe Fluent Icons code points, kept as identifiers)
    namespace icon
    {
        constexpr char32_t kPlay = 0xE768;
        constexpr char32_t kSettings = 0xE713;
        constexpr char32_t kHelp = 0xE897;
        constexpr char32_t kSave = 0xE74E;
        constexpr char32_t kFolder = 0xED25;   // an open folder
        constexpr char32_t kOpenFile = 0xE8E5; // a page with an arrow: choosing a file
        constexpr char32_t kDisc = 0xE958;
        constexpr char32_t kDiscord = 0xF392;
        constexpr char32_t kDownload = 0xE896;
        constexpr char32_t kRefresh = 0xE72C;
        constexpr char32_t kMinimize = 0xE921;
        constexpr char32_t kMaximize = 0xE922;
        constexpr char32_t kRestore = 0xE923;
        constexpr char32_t kClose = 0xE8BB;
        constexpr char32_t kCheck = 0xE73E;
        constexpr char32_t kCancel = 0xE711;
        constexpr char32_t kWarning = 0xE7BA;
        constexpr char32_t kInfo = 0xE946;
        constexpr char32_t kBack = 0xE72B;
        constexpr char32_t kChevronRight = 0xE76C;
        constexpr char32_t kChevronDown = 0xE70D;
        constexpr char32_t kDocument = 0xE8A5;
        constexpr char32_t kRepair = 0xE90F;
        constexpr char32_t kCode = 0xE943;
        constexpr char32_t kChip = 0xE950;
        constexpr char32_t kClock = 0xE823;
        constexpr char32_t kSync = 0xE895;
        constexpr char32_t kLink = 0xE71B;
        constexpr char32_t kUndo = 0xE7A7;
        constexpr char32_t kBug = 0xEBE8;
        constexpr char32_t kDrive = 0xEDA2;
        constexpr char32_t kOpen = 0xE8A7; // open in new window
        constexpr char32_t kList = 0xEA37;
        constexpr char32_t kGame = 0xE7FC;
        constexpr char32_t kStop = 0xE71A;
        constexpr char32_t kGlobe = 0xE774; // a globe: language
        constexpr char32_t kImage = 0xEB9F;  // a framed picture: Media, the gallery
        constexpr char32_t kCamera = 0xE722; // a camera: in-game photos
        constexpr char32_t kKeyboard = 0xE765; // a keyboard: the game's keys
        constexpr char32_t kSearch = 0xE721;   // a lens: a search field
        constexpr char32_t kFilter = 0xE71C;   // three shortening bars: filters
        constexpr char32_t kTrophy = 0xE7BE;   // a cup: Achievements
        constexpr char32_t kPeople = 0xE716;   // two people: Multiplayer
        constexpr char32_t kWifi = 0xE701;     // waves over a dot: the same network (Multiplayer)
        constexpr char32_t kShare = 0xE72D;    // an arrow out of a box: the system's share menu
        constexpr char32_t kCopy = 0xE8C8;     // two pages
        constexpr char32_t kMore = 0xE712;     // three dots: more actions
        constexpr char32_t kGrip = 0xE784;     // six dots: the place to hold a row by
    }
}
