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
#include <optional>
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
        Library, // independently installed games
        LibraryDetail, // one title in the library
        LibraryOptions,
        LibraryAbout,
        LibraryLicences,
        LibraryLinks,
        LibraryAccount,
        LibraryAppearance,
        LibraryCovers,
        LibraryImport,
        LibrarySources,
        LibraryRequest, // a local request draft
        Settings, // the selected title and its installation
        Language, // the launcher's language (it was a section of Settings)
        Logs,     // logs and diagnostics: the checks, the logs, a report for help
        Folder,
        Mods,     // the mods page (mods.cpp): a page of its own under the title bar, not a side panel
        Mobile,   // phones: the Android app and game pack (tools/phone.py, tools/android.py), iOS' status
        Achievements, // RetroAchievements: the switch, the sign-in and the player's list (achievements_page.cpp)
        Offline,  // Manual setup: the downloads an antivirus or proxy can block, done by hand (offline_page.cpp)
        Media,    // what F8 / F12 / F9 saved: screenshots, videos, bug captures (media_page.cpp)
        Report,   // Report a problem: what to include, make the zip, share it (report.cpp)
        GameLanguage, // the game's text language (sa.ini game.language), a side panel opened from the button beside Play
        GameKeys,     // the keys that work in the game (F2 settings, F5 trainer ...), a side panel opened from the button beside Play
        GameSettings, // the open title's own settings, read from its program (game_settings.cpp; core/game.h settingsDump)
        Licences,     // the licence texts that ship with the app (sheets.cpp), opened from Settings
        Multiplayer,  // host or join a game (multiplayer.cpp), a side panel opened from the button beside Play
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
    inline bool libraryPage(Sheet s)
    {
        switch (s)
        {
        case Sheet::Library:
        case Sheet::LibraryDetail:
        case Sheet::LibraryOptions:
        case Sheet::LibraryAbout:
        case Sheet::LibraryLicences:
        case Sheet::LibraryLinks:
        case Sheet::LibraryAccount:
        case Sheet::LibraryAppearance:
        case Sheet::LibraryCovers:
        case Sheet::LibraryImport:
        case Sheet::LibrarySources:
        case Sheet::LibraryRequest:
        case Sheet::Language:
            return true;
        default:
            return false;
        }
    }

    inline bool fullPage(Sheet s)
    {
        return libraryPage(s) || s == Sheet::Saves || s == Sheet::Settings || s == Sheet::Logs || s == Sheet::Mobile || s == Sheet::Report || s == Sheet::Media || s == Sheet::Offline || s == Sheet::Achievements || s == Sheet::GameSettings || s == Sheet::Licences;
    }

    enum class Dialog
    {
        None,
        Restore,
        RestoreAll, // [stories] both games' saves from one file (Shell::restoreFile)
        RestoreGame, // the compiled game from a backup (Shell::restoreFile, restoreTitles)
        DeleteSave, // a quick save or autosave
        CleanBuild, // "Delete build files" (model/build_clean.h)
        Quit,
        CancelTask,
        BuildDir,
        Report,  // a report was made: what is in it, export / share it
        Crashed, // the game stopped unexpectedly: make a report?
        ShrinkDisc, // once after the first setup: make the disc image smaller?
        DeleteIso,  // the smaller copy is made and the .iso is the app's own: delete it? (App::shrunkIso)
        MakeAgain, // Play, but the build or pack was made before a fix: make it once more?
        ChipNotTested, // Play on a phone whose chip nobody here has tested: play anyway?
    };

    // input layers (ui::beginLayer)
    constexpr int kLayerSheet = 2, kLayerDialog = 3, kLayerPicker = 4;

    enum Step
    {
        kStepDisc,
        kStepFolder,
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
        bool setupStays = false; // another title was chosen in Setup: its Setup opens, not its Home

        Sheet sheet = Sheet::None, sheetShown = Sheet::None;
        core::Spring sheetSpring;

        Dialog dialog = Dialog::None, dialogShown = Dialog::None;
        float dialogT = 0;

        std::optional<launcher::netplay::Start> playNet; // what Dialog::MakeAgain's and ChipNotTested's "Play anyway" starts (empty: plain Play)
        bool playAutomatic = false; // preserve auto-start across confirmation dialogs
        int playSlot = 0;        // ... and straight into which save (0: the menu)
        bool chipWarned = false; // Dialog::ChipNotTested was answered for this start
        bool shrinkChecked = false; // this stay on Home or Setup: whether Dialog::ShrinkDisc is due was looked up
        bool shrinkWanted = false;  // its yes, until the quiet lists Home reads are done
        std::string restoreName, ripDrive;
        std::filesystem::path restoreFile; // the backup of both games that Dialog::RestoreAll is about
        std::vector<const core::Title *> restoreTitles; // the titles Dialog::RestoreGame puts back
        std::function<void()> restoreThen; // ... and what follows it (a phone: the other title's file)
        std::string deleteSave; // the quick save the delete dialog is about: its file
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
        bool libraryRoot = false; // A launch into the catalogue has no previous game page.
        Sheet manageParent = Sheet::None;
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

    // Keep the same way back for the visible button and Escape.
    inline Sheet sheetBehind(Sheet s)
    {
        switch (s)
        {
        case Sheet::Library: return shell.libraryRoot ? Sheet::Library : Sheet::None;
        case Sheet::LibraryOptions: return Sheet::Library;
        case Sheet::LibraryAbout:
        case Sheet::LibraryLicences:
        case Sheet::LibraryLinks:
        case Sheet::LibraryAccount:
        case Sheet::LibraryAppearance:
        case Sheet::LibraryCovers:
        case Sheet::LibraryImport:
        case Sheet::LibrarySources:
        case Sheet::Language: return Sheet::LibraryOptions;
        case Sheet::Settings: return shell.manageParent;
        case Sheet::LibraryDetail:
        case Sheet::LibraryRequest: return Sheet::Library;
        case Sheet::GameLanguage:
        case Sheet::Licences:
        case Sheet::GameSettings: return Sheet::Settings;
        default: return Sheet::None;
        }
    }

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
    std::string buildSummary(const App &app); // "Built 2 days ago"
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
    void play(App &app, const launcher::netplay::Start *net = nullptr, int slot = 0, bool automatic = false); // net: the Multiplayer panel's start; slot: straight into that save
    // a page of the project's docs/ on its public repository, in the browser (kit.cpp)
    void openHelp(const char *page);
    void pollPhoneBuild();                   // a pack built on the phone is imported when it is done (setup.cpp)
    void makeAgain(App &app);                // a build (a pack, on a phone) once more, from Dialog::MakeAgain (setup.cpp)
    void choosePack();                       // the file dialog for a .sapack (setup.cpp); a scripted pick under SA_LAUNCHER_PICK_PACK
    void applyPackDemo(App &app);            // --demo pack:none|ok|old|bad: the status and a verified disc, no files read
    ui::Status packStatus(const App &app);   // the pack step's badge: Good / Warning (old) / Failed / Missing
    std::string shrinkText(const App &app);  // what "Make the disc image smaller" does, with this disc's sizes (sheets.cpp)
    void openSheet(Sheet sheet);
    void discMark(float cx, float cy, float radius);
    void openDialog(Dialog dialog);
    void openSetup(int step);
    std::string phoneBuildLine(bool packReady); // the home card's line while a pack is built on the phone, "" otherwise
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
    bool glassCard(std::string_view idLabel, Rect r, char32_t icon, Color iconColor, std::string_view title, std::string_view line);
    Rect glassPanel(Rect r, float hover, float fill, float fillLow);
    // a switch with its label, and a line under it; `label` and `detail` are already translated. True: it was changed
    bool optionRow(Rect r, float &y, const char *id, std::string_view label, bool &value, std::string_view detail = std::string_view());
    // a choice of a few words as one segmented control at y, at most `maxWidth` dp wide; `selected` is the index; y moves past it
    bool segmentRow(Rect r, float &y, const char *id, const std::vector<std::string> &options, int &selected, float maxWidth, bool enabled = true);
    // a launcher.ini word setting as a segmented control: `value` is one of `values` (the first when it is none of them)
    bool wordSegments(Rect r, float &y, const char *id, std::string &value, const std::vector<const char *> &values,
                      const std::vector<std::string> &labels, float maxWidth);
    // a folder from the system's dialog, then `then` with it (between frames: shell.pending)
    void pickFolder(const std::string &title, const std::filesystem::path &start, std::function<void(const std::filesystem::path &)> then);

    // ---- the parts (each in its own file) --------------------------------------------------------------------------
    void drawBackdrop(Rect r, float hero, bool alive = false); // hero: 0..1, the scene of Home; alive: it moves
    float drawTitleBar(Rect r);              // returns its height
    float drawTitleSwitch(float x, float y, float w); // the titles' tabs on a phone's Home, which has no title bar: how wide they are (0: one title)
    void drawTabStrip(Rect window);          // touch-first: the thumb's tabs along the bottom (titlebar.cpp)
    Rect frameLayout(Rect window);           // the title bar or the tab strip's room, the safe area; the content rect
    std::string deviceWarningText();
    void beforeStart(Rect r, float &y);
    void drawSetup(Rect r);
    void drawHome(Rect r);
    float stopGameButton(App &app, Rect indicator, float right); // "Stop game" beside or under the playing indicator (home.cpp)
    void drawTask(Rect r);
    // the compiled game's backup (game_backup.cpp): Settings' rows, "I have a backup" in Setup, what a running or ended one says
    bool gameBackupHere(); // this launcher can keep one (an iPhone's game is in its app)
    void gameBackupRows(App &app, Rect r, float &y);
    void gameBackupNote(App &app, Rect r, float &y);
    void haveBackupButton(App &app, Rect r, float &y);
    void restoreGameNow(App &app); // the dialog's yes
    void savePacks(App &app, const std::vector<const core::Title *> &titles); // a phone: the packs of these into Downloads
    bool savingPacks();
    void pollSavedPacks();
    void pollLauncherCheck(App &app);
    float drawLibraryAccount(App &app, Rect r);
    float drawTouchHeader(Rect content);
    void launcherReleaseRows(Rect r, float &y);
    float drawLibrary(App &app, Rect r, bool detail);
    float drawLibraryRequest(App &app, Rect r);
    const core::Title *titleToAdd(App &app); // [stories] a title of this launcher that is not set up yet, while the open one is (null: none)
    void addTitle(App &app, const core::Title &t);
    void showModsSection(const std::string &which); // --screen mods:cleo|conflicts|inbox|packs|log
    bool modsShowsPacks();                          // the Mods page is on its Mod packs section (a drop chooses the pack file)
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
    void licencesDemo(bool others);         // --screen sheet:licences / licences-others: which text (sheets.cpp)
    // The Game settings page (game_settings.cpp): its body; one of its groups by name (--screen gamesettings:world)
    float drawGameSettings(App &app, Rect r);
    void showGameSettingsGroup(const std::string &name);
    // buttons of the given widths laid in rows that wrap at w (media_page.cpp); returns the height, `out` gets each rectangle
    float flowRects(const std::vector<float> &widths, float x, float y, float w, float lineH, std::vector<Rect> *out);
    // the Multiplayer panel (multiplayer.cpp): its content in the room down to view's bottom (it scrolls by itself, over a footer with the
    // page's button), what it reads when it opens, Escape (true: one step back inside it), its --screen states
    void drawMultiplayerBody(App &app, Rect r, Rect view);
    bool multiplayerBack();
    void multiplayerOpened(App &app);
    void multiplayerTitleChanged(App &app); // another title's tab: nothing of the last one's stays
    void multiplayerDemo(App &app, const std::string &which);
    float drawOfflineBody(App &app, Rect r); // the Manual setup page (offline_page.cpp)
    // The Achievements page (achievements_page.cpp): the body; the call every frame that wipes the password once the page is left; the
    // demo states (--screen sheet:achievements[-demo]); Home's one quiet line (the height it took, 0: none); Settings' switch and link
    float drawAchievementsBody(App &app, Rect r);
    void achievementsLeft();
    void achievementsTitle(App &app, bool library = false); // the shared account or the current title's own progress
    void achievementsDemo(const std::string &which);
    float achievementsHomeLine(Rect r);
    void drawAchievementsSettings(App &app, Rect r, float &y);
    void drawLookSettings(App &app, Rect r, float &y); // Settings > Look (every platform; graphics_page.cpp)
    // Settings > Graphics and Setup's optional DLSS row (graphics_page.cpp; Windows only, nothing elsewhere): draw at y, move y
    void drawGraphicsSettings(App &app, Rect r, float &y);
    void drawMacGraphicsSettings(App &app, Rect r, float &y); // [sa] M1: macOS: MetalFX upscaler and frame generation
    void drawRendererChoice(App &app, Rect r, float &y, bool setup); // Direct3D 11 / Vulkan: Setup's build step and Settings
    void drawDlssSetupRow(App &app, Rect r, float &y);              // the Renderer choice, then DLSS (not with an RTX-less PC)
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
