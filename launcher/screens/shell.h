// What the screens share: the window's UI state (mode, setup step, open sheet and dialog, toasts) and the readings of
// the model they all use. Internal to screens/.
#pragma once

#include "model/tasks.h"
#include "platform/platform.h"
#include "render/draw.h"
#include "render/font.h"
#include "screens/screens.h"
#include "ui/theme.h"
#include "ui/widgets.h"

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

namespace launcher::thumbs
{
    struct Mosaic;
}

namespace screens
{
    using core::Color;
    using core::Rect;
    using launcher::App;
    using ui::px;

    enum class Mode
    {
        Setup,
        Home,
        Task,
    };

    enum class Sheet
    {
        None,
        Saves,
        Settings, // the launcher's own options
        Language, // the launcher's language (it was a section of Settings)
        Logs,     // logs and diagnostics: the checks, the logs, a report for help
        Folder,
        Mods,     // the mods page (mods.cpp): a page of its own under the title bar, not a side panel
        Mobile,   // phones: the Android app and game pack (tools/phone.py, tools/android.py), iOS' status
        Offline,  // Manual setup: the downloads an antivirus or proxy can block, done by hand (offline_page.cpp)
        Media,    // what F8 / F12 / F9 saved: screenshots, videos, bug captures (media_page.cpp)
        Report,   // Report a problem: what to include, make the zip, share it (report.cpp)
        GameLanguage, // the game's text language (sa.ini game.language), a side panel opened from the button beside Play
        GameKeys,     // the keys that work in the game (F2 settings, F5 trainer ...), a side panel opened from the button beside Play
    };

    // The game's text languages by their sa.ini value (1..5), in their own names: the disc's five tables. 0 (Auto) has no
    // name of its own: Home and the panel say it in the launcher's language.
    inline const char *gameLanguageNative(int value)
    {
        static const char *const names[] = {"", "English", ("Fran\xC3\xA7" "ais"), "Deutsch", "Italiano", "Espa\xC3\xB1ol"};
        return value >= 1 && value <= 5 ? names[value] : "";
    }

    // what the launcher calls a game language: the name the player gave a slot they added, else its own name
    inline std::string gameLanguageLabel(App &app, int value)
    {
        const std::string given = app.gameLanguageName(value);
        return given.empty() ? std::string(gameLanguageNative(value)) : given;
    }

    // the tabs that are pages of their own under the title bar (Mods has its own page, mods.cpp); Folder stays a side panel
    // because it is a step's drill-down, not a destination
    inline bool fullPage(Sheet s)
    {
        return s == Sheet::Saves || s == Sheet::Settings || s == Sheet::Language || s == Sheet::Logs || s == Sheet::Mobile || s == Sheet::Report || s == Sheet::Media || s == Sheet::Offline;
    }

    enum class Dialog
    {
        None,
        Restore,
        Quit,
        CancelTask,
        BuildDir,
        Report,  // a report was made: what is in it, export / share it
        Crashed, // the game stopped unexpectedly: make a report?
        Archive, // a phone: a .rar / .7z was added, which may not unpack here
    };

    // input layers (ui::beginLayer)
    constexpr int kLayerSheet = 2, kLayerDialog = 3;

    enum Step
    {
        kStepFolder,
        kStepDisc,
        kStepTools,
        kStepGame,
        kStepCount
    };
    // the phone's second step: the game pack (after the disc). Not one of the desktop's four, so not in the rail or the count.
    constexpr int kStepPack = kStepCount;

    struct Toast
    {
        std::string text;
        double since = 0;
        Color color = 0;
    };

    struct Shell
    {
        App *app = nullptr;
        Options options;

        Mode mode = Mode::Home, previousMode = Mode::Home;
        double modeSince = -10;  // animation clock
        bool setupOpen = false;  // the player opened Setup from Home (everything is ready)

        int step = kStepDisc, previousStep = -1;
        double stepSince = -10;
        int pinnedStep = -1;     // picked on the rail; -1: follow what's next
        // Setup is walked, never jumped through: the step on screen changes only by a button of its own or by the rail
        int walkStep = -1; // -1: its first step

        Sheet sheet = Sheet::None, sheetShown = Sheet::None;
        core::Spring sheetSpring;

        Dialog dialog = Dialog::None, dialogShown = Dialog::None;
        float dialogT = 0;

        std::string restoreName, ripDrive, archiveNames;
        std::string exportSave; // the Saves page's row whose export formats are showing ("" none)
        bool showDrives = false;
        bool showLog = false;
        bool backupsAsked = false;
        bool modsAsked = false; // the list read since the sheet opened
        bool awaitingBuildDir = false;
        bool minimizedForGame = false;
        bool quitNow = false;
        bool gameErrorDismissed = false;
        bool manualHint = false;  // a download failed the way a blocked one does: Home offers Manual setup (offline_page.cpp)
        std::string manualEntry;  // ... and the entry it was about

        std::vector<Toast> toasts;
        std::string lastToast;
        double lastToastTime = -1;

        std::function<void()> pending; // a file dialog, run between frames

        // Where a task goes back to when it ends. A task started from a page (Mobile, Settings...) takes the window; when
        // it is dismissed, success or failure, that page comes back at the place it was left (`returnPos`: the page's own
        // number for it, written each frame by the page that wants it back) with the result in `outcome`.
        Sheet returnSheet = Sheet::None;
        int returnPos = -1, pagePos = -1;
        bool returned = false; // the page was just reopened by a task's end: it reads returnPos and the outcome, then clears this
        struct Outcome
        {
            bool valid = false, ok = false, cancelled = false;
            std::string kind, title, text; // the task kind; a failure's title and what to do; a success's sentence
        } outcome;
    };
    extern Shell shell;

    // Where the screens may put things this frame (screens.cpp, frameLayout). Desktop: the window under the title bar.
    // Touch-first: inside the safe area, above the tab strip, or above the soft keyboard while one is up. Pixels.
    struct Layout
    {
        Rect window;
        Rect content;
        float tabs = 0;     // the tab strip's height with the gesture bar's inset (0: none, or the keyboard hides it)
        float keyboard = 0; // the soft keyboard's height, eased
    };
    extern Layout layout;

    // The touch layout by the window's shape, in dp: a phone upright (one narrow column), a phone on its side (wide and
    // short), a tablet (wide and tall). The short side tells a phone from a tablet whichever way it is held.
    inline float shortSideDp()
    {
        return float(std::min(platform::window.width, platform::window.height)) / std::max(platform::window.dpiScale, 0.01f);
    }
    inline bool phoneUpright() { return theme::touchFirst && platform::window.sizeClass == platform::SizeClass::Compact; }
    inline bool phoneLike() { return theme::touchFirst && shortSideDp() < 600; }   // a phone, either way up
    inline bool tabletLike() { return theme::touchFirst && shortSideDp() >= 600; }
    inline bool phoneSideways() { return phoneLike() && !phoneUpright(); }

    // ---- readings of the model (screens.cpp) -----------------------------------------------------------------------
    ui::Status folderStatus(const App &app);
    ui::Status discStatus(const App &app);
    ui::Status toolsStatus(const App &app);
    ui::Status gameStatus(const App &app);
    ui::Status stepStatus(const App &app, int step);
    std::string folderLine(const App &app);
    std::string discLine(const App &app);
    std::string toolsLine(const App &app);
    std::string gameLine(const App &app);
    std::string stepLine(const App &app, int step);
    const char *stepName(int step);
    bool cpuUnsupported(const App &app);
    bool takesOver(const launcher::Task &t); // a task that takes the window (Task mode)
    std::string duration(double seconds);
    std::string gigabytes(double bytes);
    std::string buildSummary(const App &app); // "Standard · built 2 days ago"
    bool sheetAvailable(Sheet sheet); // the caps (model/caps.h) leave some sheets out
    bool canPlay(const App &app);
    bool reduceMotion(const App &app); // the launcher's setting (off until set)
    bool darkTheme(const App &app);    // the player's choice, else the OS's appearance

    // ---- actions shared by several screens -------------------------------------------------------------------------
    void chooseIso();                        // the file dialog
    void chooseBuildDir(const std::filesystem::path &start);
    void chooseRipTarget();
    // a mod to install (mods.py install): a zip or a single file, or a folder
    void chooseModFile();
    void chooseModFolder();
    void installMod(const std::filesystem::path &path);
    void installMods(const std::vector<std::filesystem::path> &paths); // files dropped on the Mods page: one command
    void play(App &app);
    // a page of the project's docs/ on its public repository, in the browser (kit.cpp)
    void openHelp(const char *page);
    void pollPhoneBuild();                   // a pack built on the phone is imported when it is done (setup.cpp)
    void choosePack();                       // the file dialog for a .sapack (setup.cpp); a scripted pick under SA_LAUNCHER_PICK_PACK
    void applyPackDemo(App &app);            // --demo pack:none|ok|old|bad: the status and a verified disc, no files read
    ui::Status packStatus(const App &app);   // the pack step's badge: Good / Warning (old) / Failed / Missing
    void openSheet(Sheet sheet);
    void openDialog(Dialog dialog);
    void openSetup(int step);
    void toast(const std::string &text, Color color = 0);

    // ---- layout helpers --------------------------------------------------------------------------------------------
    // a group appearing: index i of a staggered entrance that began at `since` (animation clock); 0..1
    float reveal(double since, int index);
    // pushes the entrance's opacity and slide; pop with popReveal()
    void pushReveal(double since, int index, float distance = 14);
    void popReveal();
    // a heading block: eyebrow, title and description from r.y; returns the y under it
    float header(Rect r, std::string_view eyebrow, Color eyebrowColor, std::string_view title, std::string_view description);
    // a label / value row; returns its height
    float row(Rect r, std::string_view name, std::string_view value, Color valueColor = 0);
    float windowScale();

    // ---- the pages' small building blocks (kit.cpp): each draws at y and moves y past what it drew -----------------
    void eyebrowRow(Rect r, float &y, std::string_view title); // a small-capitals eyebrow over a group
    // wrapped text, gap under it; maxWidth (dp, 0: all of r.w) keeps a long line readable on a wide page
    void para(Rect r, float &y, std::string_view text, Color color = theme::kDim, float maxWidth = 0, float gap = 8);
    void divider(Rect r, float &y);                         // a hairline between groups
    void statusRow(Rect r, float &y, bool ok, std::string_view name, std::string_view value); // a green / amber dot + row()
    void busyLine(Rect r, float y, std::string_view text);  // a spinner and what it waits for (the caller moves y)
    void dialogPanel(Rect box);                             // a dialog's raised box: takes the input, its shadow, its surface
    // a translucent card over the backdrop that lifts when hovered (Home's cards, the gallery tile); the lifted box.
    // fill / fillLow: the surface's opacity at the top and the bottom
    Rect glassPanel(Rect r, float hover, float fill, float fillLow);
    // a folder from the system's dialog, then `then` with it (between frames: shell.pending)
    void pickFolder(const std::string &title, const std::filesystem::path &start, std::function<void(const std::filesystem::path &)> then);

    // ---- the parts (each in its own file) --------------------------------------------------------------------------
    void drawBackdrop(Rect r, float hero, bool alive = false); // hero: 0..1, the scene of Home; alive: it moves
    float drawTitleBar(Rect r);              // returns its height
    void drawTabStrip(Rect window);          // touch-first: the thumb's tabs along the bottom (titlebar.cpp)
    Rect frameLayout(Rect window);           // the title bar or the tab strip's room, the safe area; the content rect
    void drawSetup(Rect r);
    void drawHome(Rect r);
    void stopGameButton(App &app, Rect indicator); // "Stop game" beside the playing indicator (home.cpp)
    void sunLogo(float cx, float cy, float r);     // the title bar's mark: a low sun behind a ridge (titlebar.cpp)
    void drawTask(Rect r);
    void showModsSection(const std::string &which); // --screen mods:cleo|conflicts|inbox|log
    void drawModsPage(Rect r);               // the Mods page (mods.cpp)
    void drawSheets(Rect window);
    void drawDialogs(Rect window);
    void drawToasts(Rect window);
    void drawGallery(Rect r);

    // ---- the Mobile page's guided steps (mobile.cpp) ----------------------------------------------------------------
    bool mobileOverview();                          // the Overview toggle is on: the whole checklist page (sheets.cpp)
    float drawMobileHeader(Rect content);           // the platform switch and the Overview toggle; the y under them
    float drawMobileWizard(Rect content, Rect view); // one step at a time, in the room down to view's bottom; the y it ends at
    void chooseApk(launcher::App &app);             // the file dialog for a ready-made APK
    std::vector<std::string> usbSteps();            // turning on USB debugging, in words (the last one is a side note)
    void drawFolderBody(Rect r, float &y);   // the folder step's content, also the Folder sheet's
    // Report a problem (report.cpp): the page's content, a failed task's way in, the screenshots' demo states, and whether
    // Home should point at it on a computer (the last run or task ended badly)
    float drawReportBody(App &app, Rect r);
    float drawMediaBody(App &app, Rect r); // the Media page (media_page.cpp)
    // buttons of the given widths laid in rows that wrap at w (media_page.cpp); returns the height, `out` gets each rectangle
    float flowRects(const std::vector<float> &widths, float x, float y, float w, float lineH, std::vector<Rect> *out);
    float drawOfflineBody(App &app, Rect r); // the Manual setup page (offline_page.cpp)
    // Settings > Graphics and Setup's optional DLSS row (graphics_page.cpp; Windows only, nothing elsewhere): draw at y, move y
    void drawGraphicsSettings(App &app, Rect r, float &y);
    void drawMacGraphicsSettings(App &app, Rect r, float &y); // [sa] M1: macOS: MetalFX upscaler and frame generation
    void drawDlssSetupRow(App &app, Rect r, float &y);
    void offlineOpen(App &app, const std::string &entry = std::string()); // the page, at that entry ("": the top)
    void offlineDemo(const std::string &which); // --screen sheet:offline[-missing|-some|-blocked] (screenshots, tests)
    // Home's gallery tile (media_page.cpp): the newest pictures crossfading, a click opens the Media page. `still`: no fade
    // (reduced motion, or the game running: the launcher stays idle then)
    void drawGalleryTile(App &app, Rect box, bool still);
    float galleryTileHeight(float width);
    void drawMosaic(Rect r, const launcher::thumbs::Mosaic &m, float alpha, float radius = 0); // a thumbnail (media_page.cpp)
    void mediaDemo(const std::string &which); // --screen sheet:media-details | media-delete | media-videos (screenshots)
    void reportOpenFor(App &app, const std::string &taskKind);
    void reportDemo(const std::string &which);
    bool reportAttention(const App &app);
}
