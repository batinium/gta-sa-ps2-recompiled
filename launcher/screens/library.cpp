// Game library: shared cards and a title detail page. Each game keeps its own setup and runtime.
#include "shell.h"
#include "library_art.h"
#include "library_wave.h"
#include "library_features.h"
#include "model/library_covers.h"
#include "model/library_preferences.h"
#include "model/achievements.h"

#include "core/library.h"
#include "model/library.h"
#include "model/library_catalog.h"
#include "model/phone_hooks.h"
#include "model/system.h"
#include "model/os.h"
#if !defined(__ANDROID__) && !defined(SA_IOS)
#include "model/process.h"
#endif
#include "model/caps.h"
#include "ui/text_field.h"
#include "util/env.h"
#include "util/str.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <ctime>
#include <map>
#include <string>

namespace screens
{
    using namespace render;

    static launcher::library::Catalog &libraryCatalog();

    namespace
    {
        int selected = 0;
        bool desktopLibrary() { return launcher::caps().runsTools && sa_env::isNonEmpty("DT_BOOTSTRAP"); }
        bool managesLibraryCovers()
        {
            // Standalone Android has the native downloader but no desktop tools.
            // A game process inside the unified app delegates to its library.
            const auto *apps = launcher::phone::appHooks();
            return launcher::phone::libraryHost() || launcher::caps().runsTools ||
                   (launcher::caps().apkUpdates && (!apps || !apps->returnToLibrary));
        }
        std::string desktopVersion()
        {
            return desktopLibrary() ? sa_env::strOr("DT_VERSION") : core::library::launcherVersion;
        }
        std::string selectedDiscovery, catalogueAddress;
        std::string requestTitle, requestPlatform, requestNotes;
        launcher::library::Feeds feeds;
        launcher::library::LauncherChannel &officialLauncher()
        {
            static launcher::library::LauncherChannel channel(core::library::launcherRepository, desktopVersion());
            return channel;
        }
        bool announced = false;
        launcher::library::Popularity popularity;

        bool addressLoaded = false, customSource = false;
        launcher::library::InterestReports interest(core::library::interestEndpoint);
        // Preview jackets have no download target, executable, install ID or reporting.
        constexpr core::library::Entry previews[] = {
            {"piglet", "Piglet's Big Game", "", "", "", "", "", 0xFF83C1, 4, "", false},
            {"etheria", "The Sword of Etheria", "", "", "", "", "", 0x709EEF, 5, "", false},
        };
        int preview = -1;
        struct MobileLibrary
        {
            bool started = false, welcome = false;
            std::string version, offer, message, saveStatus;
            std::map<std::string, std::string> notes;
            double next = 0;
        };
        MobileLibrary mobile;

        std::string platformAction(const std::string &command)
        {
            return launcher::phone::appHooks()->libraryCommand(command);
        }

        bool included(const std::string &id)
        {
            return launcher::phone::libraryHost() && mobile.notes.count(id);
        }

        void mobileLibraryTick(App &app)
        {
            if (!mobile.started)
            {
                mobile.started = true;
                mobile.welcome = platformAction("first") == "1";
                mobile.version = platformAction("version");
                for (const auto &entry : core::library::titles)
                    if (entry.published && platformAction(std::string("contains:") + entry.id) == "1")
                        mobile.notes.emplace(entry.id, platformAction(std::string("note:") + entry.id));
                // Carry over the first preview's cover cache and cover opt-out once.
                const auto root = launcher::library::preferencesRoot();
                std::error_code ec;
                if (!root.empty() && !std::filesystem::exists(root / "covers" / "automatic-downloads", ec) && !ec)
                {
                    launcher::library::importCovers(app.build.parent_path() / "library-covers");
                    launcher::library::setAutomaticCoverDownloads(platformAction("old-covers") == "1");
                }
                if (app.settings.checkLauncherUpdates && !sa_env::off("SA_UPDATE_CHECK"))
                    platformAction("daily");
            }
            const std::string route = platformAction("route");
            if (included(route))
            {
                mobile.welcome = false;
                openSheet(Sheet::Library);
                platformAction(route);
            }
            else if (route == "account" || route == "settings" || route == "library")
                openSheet(route == "account" ? Sheet::LibraryAccount :
                          route == "settings" ? Sheet::LibraryOptions : Sheet::Library);
            if (ui::state.wall >= mobile.next)
            {
                mobile.next = ui::state.wall + .6;
                mobile.offer = platformAction("offer");
                if (shell.sheet == Sheet::LibraryImport)
                    mobile.saveStatus = platformAction("save-status");
                const auto status = platformAction("status");
                if (mobile.message != status)
                {
                    mobile.message = status;
                    for (auto &[id, note] : mobile.notes)
                        note = platformAction("note:" + id);
                }
            }
            ui::wakeAt(mobile.next);
        }

        Color librarySurface()
        {
            return core::withAlpha(libraryColors(shell.app->settings.libraryPalette).surface, .94f);
        }

        bool inThisLauncher(const core::library::Entry &e)
        {
            if (!e.published)
                return false;
            if (launcher::phone::libraryHost())
                return included(e.id);
            if (desktopLibrary())
                return false;
            for (const core::Title &t : core::kTitles)
                if (std::string_view(t.id) == e.id)
                    return true;
            return false;
        }

        core::library::Entry cardFor(const launcher::library::Discovery &d)
        {
            return {d.id.c_str(), d.name.c_str(), d.group.c_str(), d.repo.c_str(), "", "", "", d.color, d.art};
        }

        void decorateJacket(Rect r, const core::library::Entry &e);

        void jacket(Rect r, const core::library::Entry &e, bool builtin)
        {
            const float radius = px(10);
            shadow(r.offset(0, px(5)), theme::shade(.48f), px(12), radius);
            if (const auto *art = builtin || !*e.repo ? launcher::library::cover(e.id) : nullptr)
            {
                const float scale = std::min(r.w / art->width, r.h / art->height);
                rect(r, theme::ink(.055f), radius);
                if (!image(core::centred(r, scale * art->width, scale * art->height), art->key, art->width, art->height,
                           art->rgb.data(), 1, radius))
                    ui::keepAnimating();
            }
            else
                posters::landscapeCover(r, e, radius);
            outline(r, theme::ink(.14f), ui::hairline(), radius);
            if (builtin || !*e.repo)
                decorateJacket(r, e);
        }

        constexpr float downloadLine = 17;

        void gameCard(Rect box, float caption, const core::library::Entry &e, bool builtin,
                      const std::string &downloads = {})
        {
            rect(box, librarySurface(), px(12));
            const Rect art{box.x, box.y, box.w, box.h - caption};
            jacket(art, e, builtin);
            // A project suffix belongs on the details page. Keep the box label short.
            const auto title = *e.group && std::string_view(e.name).starts_with(std::string(e.group) + " ") ? e.group : e.name;
            const float width = box.w - px(8);
            float size = px(theme::touchFirst ? 13.5f : 14);
            auto lines = wrap(kFontSemibold, size, title, width);
            while (lines.size() > 2 && size > px(11))
            {
                size -= .5f;
                lines = wrap(kFontSemibold, size, title, width);
            }
            if (lines.size() > 2)
                lines = {title};
            const float h = size * 1.18f;
            const float extra = downloads.empty() ? 0 : px(downloadLine);
            float y = art.bottom() + (caption - extra - h * lines.size()) * .5f;
            for (const auto &line : lines)
            {
                ui::label(kFontSemibold, size, {box.x + px(4), y, width, h}, theme::kText, line, ui::Align::Centre);
                y += h;
            }
            if (!downloads.empty())
            {
                // Both cities ship together. GitHub cannot attribute a package download to one city.
                std::string project;
                for (const auto &t : core::library::titles)
                    if (t.published && core::library::sameProject(e, t))
                    {
                        if (!project.empty())
                            project += "+";
                        project += sa_util::upper(t.id);
                    }
                const bool shared = project.find('+') != std::string::npos;
                const auto label = trf("Total downloads: {0}", {downloads});
                const Rect row{box.x + px(4), box.bottom() - extra - px(2), width, extra};
                const float small = px(12);
                if (!shared && measure(kFontBody, small, label) <= width)
                    ui::label(kFontBody, small, row, theme::kFaint, label, ui::Align::Centre);
                else
                {
                    const auto text = shared ? project + " " + downloads : downloads;
                    const float avail = width - px(15);
                    const float font = small * std::min(1.f, avail / std::max(1.f, measure(kFontBody, small, text)));
                    const float left = row.x + (avail - measure(kFontBody, font, text)) * .5f;
                    drawIcon(kFontIcons, px(12), left + px(6), row.cy(), theme::kFaint, theme::icon::kDownload);
                    ui::label(kFontBody, font, {row.x + px(15), row.y, avail, extra}, theme::kFaint, text, ui::Align::Centre);
                }
            }
            outline(box, theme::ink(.12f), ui::hairline(), px(12));
        }

        void chooseJacket(App &app, const core::library::Entry &e)
        {
            shell.pending = [id = std::string(e.id), &app] {
                std::filesystem::path picked;
                if (platform::openFileDialog(picked, tr("Choose cover").c_str(), {{"PNG / JPEG", "*.png;*.jpg;*.jpeg"}}))
                    app.say(launcher::library::setCover(id, picked) ? tr("Cover saved on this device.")
                                                                   : tr("Choose a PNG or JPEG image under 8 MB."));
            };
        }

        std::string availability(const launcher::library::Discovery &d)
        {
            const char *platform = launcher::caps().touchFirst ? (launcher::caps().apkUpdates ? "android" : "ios")
                                 : launcher::os::kMac ? "macos" : launcher::os::kWindows ? "windows" : "linux";
            if (!d.platforms.empty() && std::find(d.platforms.begin(), d.platforms.end(), platform) == d.platforms.end())
                return tr("Unsupported platform");
            return d.state == "coming-soon" ? tr("Coming soon") : d.state == "available" ? tr("Available") : tr("Experimental");
        }

        // Sorted cards are copies. Match by stable title ID before indexing the installation cache.
        bool libraryTitleInstalled(const core::library::Entry &e, bool refresh = false)
        {
            if (!e.published)
                return false;
            if (launcher::phone::libraryHost())
                return included(e.id);
            const auto *hooks = launcher::phone::appHooks();
            struct Seen { bool installed = false; std::chrono::steady_clock::time_point next{}; };
            static std::array<Seen, std::size(core::library::titles)> seen{};
            const auto first = std::begin(core::library::titles), end = std::end(core::library::titles);
            const auto entry = std::find_if(first, end, [&](const auto &item) { return std::string_view(item.id) == e.id; });
            if (entry == end)
                return false;
            Seen &s = seen[static_cast<size_t>(entry - first)];
            if (const auto now = std::chrono::steady_clock::now(); refresh || now >= s.next)
            {
                s.installed = hooks ? hooks->installed(e.androidId)
                                    : !launcher::caps().touchFirst && !launcher::library::registered(e).empty();
                s.next = now + std::chrono::seconds(4);
            }
            return s.installed;
        }

        // Badges are drawn over both generated jackets and a player's cover.
        // Only public titles may use a local install to stay available during a catalogue hold.
        void decorateJacket(Rect r, const core::library::Entry &e)
        {
            const auto availability = libraryCatalog().builtinAvailability(e, std::time(nullptr));
            const bool local = e.published && *e.repo && (inThisLauncher(e) || (!launcher::phone::libraryHost() && libraryTitleInstalled(e)));
            const bool soon = availability.comingSoon && !local;
            const float inset = px(4);
            if (soon)
            {
                rect(r, core::rgb(0x10121A, 125), px(10));
                const std::string label = tr("Coming soon");
                const float h = std::min(r.h * .23f, px(34));
                const Rect ribbon{r.x + inset, r.cy() - h * .5f, r.w - 2 * inset, h};
                rect(ribbon, core::rgb(0x222936, 244), px(5));
                const float base = px(theme::smallText());
                const float textSize = std::min(base, base * std::max(1.f, ribbon.w - px(8)) /
                                                        std::max(1.f, measure(kFontSemibold, base, label)));
                ui::label(kFontSemibold, textSize, ribbon, core::rgb(0xFFFFFF), label, ui::Align::Centre);
            }
            else if (availability.isNew && !availability.comingSoon)
            {
                const std::string label = tr("New");
                const float size = px(theme::smallText());
                const float w = std::min(r.w - 2 * inset, measure(kFontSemibold, size, label) + px(18));
                const float h = std::min(r.h * .23f, px(30));
                const Rect badge{r.x + inset, r.y + inset, w, h};
                rect(badge, core::rgb(0xA8F0CE), h / 2);
                ui::label(kFontSemibold, size, badge, core::rgb(0x102B21), label, ui::Align::Centre);
            }
        }

        bool hasPublicRelease(const core::library::Entry &e)
        {
            return !libraryCatalog().builtinAvailability(e, std::time(nullptr)).comingSoon;
        }

        std::string status(App &app, const core::library::Entry &e)
        {
            if (inThisLauncher(e))
            {
                if (std::string_view(core::openTitle().id) == e.id)
                    return app.next() == "play" ? tr("Ready to play") : tr("Setup needed");
                return tr("Available in this launcher");
            }
            if (libraryTitleInstalled(e))
                return launcher::caps().touchFirst ? tr("App installed") : tr("Launcher linked");
            return hasPublicRelease(e) ? tr("Available") : tr("Coming soon");
        }

#if !defined(__ANDROID__) && !defined(SA_IOS)
        void pickLinkedLauncher(const core::library::Entry &e, App &app, bool folder)
        {
            shell.pending = [entry = &e, &app, folder] {
                std::filesystem::path picked;
                const bool chosen = folder
                    ? platform::openFolderDialog(picked, tr("Choose the folder containing the launcher").c_str(), {})
                    : platform::openFileDialog(picked, tr("Choose the launcher").c_str(), {});
                std::string error;
                if (chosen && !launcher::library::registerLauncher(*entry, picked, error))
                    app.say(error);
                else if (chosen)
                    libraryTitleInstalled(*entry, true);
            };
        }
#endif

        void enter(App &app, const core::library::Entry &e, bool configure, bool setup = false)
        {
            if (!e.published)
                return;
            if (inThisLauncher(e))
            {
                if (!app.selectTitle(e.id))
                    return;
                shell.libraryRoot = false;
                if (configure)
                    openSheet(Sheet::Settings);
                else if (setup)
                    openSetup(-1);
                else
                {
                    // [sa] Opening a title is navigation. Only Play on Home starts a game.
                    // A city switch refreshes the disc check, so let the new title pick its own page.
                    shell.setupOpen = false;
                    shell.pinnedStep = shell.walkStep = -1;
                    openSheet(Sheet::None);
                }
                return;
            }
            if (const launcher::phone::AppHooks *hooks = launcher::phone::appHooks(); hooks && hooks->installed(e.androidId))
            {
                if (!hooks->open(e.androidId, e.id))
                    app.say(tr("The title app could not be opened."));
                return;
            }
            std::string error;
            if (!launcher::library::openLauncher(e, launcher::library::registered(e), configure, error))
                app.say(error);
        }

        bool libraryAction(Rect r, float &y, const std::string &label, ui::ButtonStyle style, char32_t icon)
        {
            const float h = px(theme::tap(40));
            const bool hit = ui::button(label, {r.x, y, std::min(r.w, ui::buttonWidth(label, icon)), h}, style, icon);
            y += h + px(10);
            return hit;
        }
    }

#if !defined(__ANDROID__) && !defined(SA_IOS)
    namespace
    {
        struct PackageJob
        {
            launcher::Process child;
            const core::library::Entry *title = nullptr;
            std::string output;
            bool previous = false;
        };
        std::unique_ptr<PackageJob> packageJob;
        std::set<std::string> canRestore;

        void changePackage(const core::library::Entry *title, bool rollback)
        {
            if (!desktopLibrary() || packageJob || (title && !title->published) ||
                (shell.options.screenshot && !launcher::pathFrom(sa_env::strOr("DT_INDEX")).is_absolute()))
                return;
            const std::string project = title ? title->project : "launcher";
            auto job = std::make_unique<PackageJob>();
            job->title = title;
            std::string error;
            launcher::Process::Options options;
            options.cwd = launcher::pathFrom(sa_env::strOr("DT_STORE")).parent_path();
            options.env.push_back({"PYTHONIOENCODING", "utf-8"});
            if (job->child.start({sa_env::strOr("DT_PYTHON"), "-X", "utf8", sa_env::strOr("DT_BOOTSTRAP"), "--package", project,
                                  "--action", rollback ? "rollback" : "install"}, options, error))
                packageJob = std::move(job);
            else
                shell.app->say(error);
        }

        void pollPackage(App &app)
        {
            if (!packageJob)
                return;
            auto &job = *packageJob;
            const bool running = job.child.running();
            for (const auto &line : job.child.takeLines())
                if (line == "previous=1")
                    job.previous = true;
                else if (!line.empty())
                    job.output = line;
            if (running)
            {
                ui::wakeAt(ui::state.wall + .2);
                return;
            }
            std::string error;
            if (job.child.exitCode() || job.output.empty())
                app.say(job.output.empty() ? tr("Couldn't check for updates") : job.output);
            else if (!job.title)
                shell.quitNow = true; // the bootstrap reopens the selected version after process exit
            else
            {
                const auto path = launcher::pathFrom(job.output);
                if (!launcher::library::registerLauncher(*job.title, path, error))
                    app.say(error);
                else
                {
                    if (job.previous)
                        canRestore.insert(job.title->repo);
                    libraryTitleInstalled(*job.title, true);
                    app.say(tr("Installed"));
                }
            }
            packageJob.reset();
        }

        void packageRows(Rect r, float &y, const core::library::Entry *title, bool installed)
        {
            if (!desktopLibrary() || (title && !title->published))
                return;
            if (packageJob)
            {
                busyLine(r, y, tr("Installing"));
                y += px(30);
                return;
            }
            const auto label = !title ? tr("Update and restart") : installed ? tr("Update") : tr("Install");
            if (libraryAction(r, y, label, installed ? ui::ButtonStyle::Secondary : ui::ButtonStyle::Primary, theme::icon::kDownload))
                changePackage(title, false);
            const auto key = "DT_PREV_" + sa_util::upper(title ? title->project : "launcher");
            if (installed && (sa_env::is1(key.c_str()) || (title && canRestore.count(title->repo))) &&
                libraryAction(r, y, tr("Go back to the previous version"), ui::ButtonStyle::Ghost, theme::icon::kRefresh))
                changePackage(title, true);
        }
    }
#endif

    static launcher::library::Catalog &libraryCatalog()
    {
        static launcher::library::Catalog catalogue;
        return catalogue;
    }

    static void packageDetails(Rect r, float &y, launcher::library::Catalog &catalogue, const std::string &repo)
    {
        if (catalogue.hasManifest(repo))
        {
            if (libraryAction(r, y, tr("Inspect package manifest"), ui::ButtonStyle::Secondary, theme::icon::kOpen))
                catalogue.inspectManifest(repo);
            if (const auto message = catalogue.manifestMessage(repo); !message.empty())
                para(r, y, message);
            if (const auto *info = catalogue.manifest(repo))
                para(r, y, trf("Package version {0} · minimum launcher API {1} · minimum runtime API {2}.",
                              {info->version, std::to_string(info->minLauncherApi), std::to_string(info->minRuntimeApi)}), theme::kDim);
        }
    }

    // A launcher shortcut can name a built-in title, never a URL, executable or disc.
    void openLibraryCard(const std::string &id)
    {
        shell.libraryRoot = true;
        selectedDiscovery.clear();
        preview = -1;
        for (size_t i = 0; i < std::size(core::library::titles); ++i)
            if (id == core::library::titles[i].id)
            {
                selected = int(i);
                openSheet(Sheet::LibraryDetail);
                return;
            }
        openSheet(Sheet::Library);
    }

    bool libraryDownloadsPending()
    {
#if !defined(__ANDROID__) && !defined(SA_IOS)
        if (packageJob)
            return true;
#endif
        return popularity.busy();
    }

    void startLauncherCheck(App &app)
    {
        if (launcher::caps().hasUpdateCheck && !sa_env::off("SA_UPDATE_CHECK"))
            officialLauncher().check(app.settings.checkLauncherUpdates, false, std::time(nullptr));
    }

    void pollLauncherCheck(App &app)
    {
        const bool host = launcher::phone::libraryHost();
        if (app.announcementPending())
            ui::wakeAt(ui::state.wall + .5);
        if (host)
            mobileLibraryTick(app);
#if !defined(__ANDROID__) && !defined(SA_IOS)
        pollPackage(app);
#endif
        const bool automaticPending = launcher::library::queueAutomaticCovers(
            managesLibraryCovers() && (host || !sa_env::off("SA_UPDATE_CHECK")) && !shell.options.screenshot && !app.gameRunning);
        if (const int result = launcher::library::pollCover())
            app.say(result > 0 ? tr("Cover saved on this device.") : tr("Could not download the cover."));
        if (launcher::library::coverBusy())
            ui::wakeAt(ui::state.wall + .20);
        else if (automaticPending)
            ui::wakeAt(ui::state.wall + 1.0);
        if (host || !officialLauncher().enabled())
            return;
        if (officialLauncher().checking())
        {
            officialLauncher().poll(std::time(nullptr));
            ui::wakeAt(ui::state.wall + .5);
        }
        if (!announced && !shell.options.screenshot && !sa_env::off("SA_UPDATE_CHECK") && app.settings.checkLauncherUpdates && !officialLauncher().availableTag().empty() && !app.gameRunning)
        {
            app.say("DiscTailor · " + trf("Update available: {0}", {officialLauncher().availableTag()}));
            announced = true;
        }
    }

    bool launcherUpdateOffer(Rect r, float &y)
    {
        const std::string url = officialLauncher().availableReleaseUrl();
        if (url.empty())
            return false;
        para(r, y, "DiscTailor · " + trf("Update available: {0}", {officialLauncher().availableTag()}), theme::kAmber);
        if (desktopLibrary())
            return true;
        if (libraryAction(r, y, tr("Open launcher update"), ui::ButtonStyle::Secondary, theme::icon::kOpen))
            launcher::openUrl(url);
        para(r, y, tr("Download the launcher for your platform, close DiscTailor, then open the new launcher."), theme::kDim);
        return true;
    }

    void launcherReleaseRows(Rect r, float &y)
    {
        eyebrowRow(r, y, tr("Launcher updates"));
        const std::string repo = core::library::launcherRepository;
        if (!repo.empty() && libraryAction(r, y, std::string("DiscTailor · ") + tr("Project page"), ui::ButtonStyle::Ghost, theme::icon::kOpen))
            launcher::openUrl("https://github.com/" + repo);
#if !defined(__ANDROID__) && !defined(SA_IOS)
        packageRows(r, y, nullptr, true);
#endif
        if (!officialLauncher().enabled())
        {
            para(r, y, tr("This build has no official launcher feed. Game updates still come from each game’s project."), theme::kDim);
            return;
        }
        para(r, y, std::string("DiscTailor ") + desktopVersion() + " · " + repo, theme::kText);
        const bool offered = launcherUpdateOffer(r, y);
        if (const auto *answer = officialLauncher().latest(); !offered && answer)
            para(r, y, answer->release.version.ok ? trf("Latest launcher release: {0}", {answer->release.tag})
                                                   : tr("No release information available. Try again later."));
        if (officialLauncher().checking())
            para(r, y, tr("Checking releases..."));
        else if (!sa_env::off("SA_UPDATE_CHECK") &&
                 libraryAction(r, y, tr("Check launcher releases"), ui::ButtonStyle::Secondary, theme::icon::kRefresh))
        {
            shell.app->checkAnnouncements(true);
            officialLauncher().check(false, true, std::time(nullptr));
        }
        if (libraryAction(r, y, tr("Launcher releases"), ui::ButtonStyle::Ghost, theme::icon::kOpen))
            launcher::openUrl("https://github.com/" + repo + "/releases");
    }

    static void libraryOptions(App &app, Rect r, float &y)
    {
        const bool mobileHost = launcher::phone::libraryHost();
        const auto entry = [&](const std::string &label, const std::string &line, char32_t icon) {
            const Rect hit{r.x, y, r.w, px(theme::touchFirst ? 63 : 66)};
            y = hit.bottom() + px(8);
            return glassCard(label, hit, icon, theme::kPink, label, line);
        };
        if (launcher::caps().hasAchievements && (launcher::caps().runsTools || mobileHost || shell.options.screenshot))
        {
            const auto account = launcher::achievements::accountView();
            const auto line = account.ready && account.shared && account.state == core::ach::State::SignedIn
                ? trf("Signed in as {0}.", {account.user}) : tr("Sign in for all games");
            if (entry(tr("RetroAchievements"), line, theme::icon::kTrophy))
                openSheet(Sheet::LibraryAccount);
        }
        std::string language = tr("System");
        for (const auto &lang : i18n::languages())
            if (lang.code == app.settings.language)
                language = lang.name;
        if (entry(tr("Language"), language, theme::icon::kGlobe))
            openSheet(Sheet::Language);
        if (entry(tr("Appearance"), tr("Theme, background and size"), theme::icon::kImage))
            openSheet(Sheet::LibraryAppearance);
        if (mobileHost && entry(tr("Import saves"), tr("From an older launcher"), theme::icon::kSave))
        {
            mobile.welcome = false;
            platformAction("dismiss");
            openSheet(Sheet::LibraryImport);
        }
        if (entry(tr("Catalogue and updates"), mobileHost ? "DiscTailor " + mobile.version : tr("Sources and release checks"), theme::icon::kRefresh))
            openSheet(Sheet::LibrarySources);
        const auto coverHint = managesLibraryCovers() ? tr("Download missing covers") + " · " +
                               (launcher::library::automaticCoverDownloads() ? tr("On") : tr("Off")) : tr("Choose cover");
        if (entry(tr("Cover files"), coverHint, theme::icon::kImage))
            openSheet(Sheet::LibraryCovers);
        if (launcher::caps().runsTools &&
            entry(tr("Linked launchers"), tr("Find an existing installation"), theme::icon::kLink))
            openSheet(Sheet::LibraryLinks);
        if (entry(tr("About"), "DiscTailor", theme::icon::kInfo))
            openSheet(Sheet::LibraryAbout);
        if (entry(tr("Licences"), tr("This app") + " · " + tr("Parts by others"), theme::icon::kDocument))
            openSheet(Sheet::LibraryLicences);
    }

    static void libraryAbout(App &app, Rect r, float &y)
    {
        const bool host = launcher::phone::libraryHost() || desktopLibrary();
        const auto version = host ? (launcher::phone::libraryHost() ? mobile.version : desktopVersion())
                                  : app.installedVersionText();
        discMark(r.x + px(23), y + px(27), px(22));
        const Rect label{r.x + px(60), y, std::max(px(1), r.w - px(60)), 0};
        y += ui::paragraph(kFontSemibold, px(26), label, theme::kText, "DiscTailor") + px(2);
        if (!version.empty())
            y += ui::paragraph(kFontBody, px(theme::smallText()), {label.x, y, label.w, 0}, theme::kDim,
                               (host ? std::string() : std::string(app.title()) + " · ") + version);
        y = std::max(y, r.y + px(54)) + px(16);
        para(r, y, tr("This is the first release of our shared launcher. We're bringing the games together in stages, so some still open in a separate app."));
        divider(r, y);
        eyebrowRow(r, y, tr("Handpicked games"));
        para(r, y, tr("We pick PS2 games that benefit from modern controls, widescreen, higher frame rates or mods. Each game gets its own native port."));
        para(r, y, tr("DiscTailor runs supported games from your own discs. For general PS2 emulation, keep using ARMSX2 or PCSX2. We may add other consoles later."), theme::kDim);
        divider(r, y);
        eyebrowRow(r, y, tr("Get involved"));
        para(r, y, tr("Community contributions are welcome. Help test a game, improve a translation or contribute code."));
        if (core::kGame.discord && libraryAction(r, y, "Discord", ui::ButtonStyle::Secondary, theme::icon::kDiscord))
            app.openDiscord();
        if (libraryAction(r, y, tr("Project page"), ui::ButtonStyle::Ghost, theme::icon::kOpen))
            launcher::openUrl(std::string("https://github.com/") + app.feedbackRepository());
    }

#if !defined(__ANDROID__) && !defined(SA_IOS)
    static void libraryLinks(App &app, Rect r, float &y)
    {
        para(r, y, tr("If DiscTailor can't find a game you've installed, choose its launcher folder or executable."));
        std::set<std::string> shown;
        for (const auto &entry : core::library::titles)
        {
            if (!entry.published || inThisLauncher(entry) || !shown.insert(entry.launcher).second)
                continue;
            std::string names = entry.name;
            for (const auto &other : core::library::titles)
                if (other.published && &other != &entry && core::library::sameProject(entry, other))
                    names += std::string(" · ") + other.name;
            divider(r, y);
            para(r, y, names);
            if (libraryTitleInstalled(entry))
                para(r, y, tr("Launcher linked"), theme::kTeal);
            const std::string suffix = std::string("##link-") + entry.id;
            if (libraryAction(r, y, tr("Locate launcher folder") + suffix, ui::ButtonStyle::Secondary, theme::icon::kOpen))
                pickLinkedLauncher(entry, app, true);
            if (libraryAction(r, y, tr("Choose launcher file") + suffix, ui::ButtonStyle::Ghost, theme::icon::kOpenFile))
                pickLinkedLauncher(entry, app, false);
        }
    }
#endif

    static void libraryCovers(App &app, Rect r, float &y)
    {
        if (managesLibraryCovers())
        {
            bool download = launcher::library::automaticCoverDownloads();
            if (optionRow(r, y, "#automatic-cover-downloads", tr("Download missing covers"), download) &&
                !launcher::library::setAutomaticCoverDownloads(download))
                app.say(tr("Could not save cover preference."));
            para(r, y, tr("Uses xlenore covers on GitHub. GitHub receives the disc serial and your IP address."), theme::kDim);
            divider(r, y);
        }
        eyebrowRow(r, y, tr("Choose cover"));
        para(r, y, tr("Choose a PNG or JPEG image under 8 MB."));
        std::vector<core::library::Entry> entries(std::begin(core::library::titles), std::end(core::library::titles));
        entries.insert(entries.end(), std::begin(previews), std::end(previews));
        std::sort(entries.begin(), entries.end(), [](const auto &a, const auto &b) {
            return sa_util::lower(a.name) < sa_util::lower(b.name);
        });
        const float gap = px(10);
        const int columns = r.w >= px(600) ? 6 : r.w >= px(280) ? 3 : 2;
        const float cell = (r.w + gap) / columns, width = std::min(cell - gap, px(122));
        const float caption = px(46), height = width / .72f + caption;
        const float action = px(theme::tap(36)), pitch = height + action + gap;
        for (size_t i = 0; i < entries.size(); ++i)
        {
            const auto &e = entries[i];
            const Rect box{r.x + cell * (i % columns) + (cell - gap - width) / 2, y + pitch * (i / columns), width, height};
            const auto hit = ui::interact(ui::id("#choose-cover", int(i)), box, true);
            gameCard(box.offset(0, -px(2) * hit.w->hover), caption, e, true);
            ui::focusRing(box.inset(-px(3)), hit.w->focus, px(13));
            if (hit.clicked)
                chooseJacket(app, e);
            const Rect control{box.cx() - action / 2, box.bottom(), action, action};
            if (launcher::library::cover(e.id))
            {
                if (ui::iconButton(std::string("#remove-cover-") + e.id, theme::icon::kClose, control, tr("Remove cover")) &&
                    !launcher::library::clearCover(e.id))
                    app.say(tr("Could not remove the cover."));
            }
            else if (managesLibraryCovers() &&
                     ui::iconButton(std::string("#download-cover-") + e.id, theme::icon::kDownload, control,
                                    tr("Download cover"), !launcher::library::coverBusy()) &&
                     !shell.options.screenshot && !launcher::library::requestCover(e.id))
                app.say(tr("Could not download the cover."));
        }
        y += ((entries.size() + columns - 1) / columns) * pitch;
#if !defined(__ANDROID__) && !defined(SA_IOS)
        if (launcher::caps().runsTools)
        {
            divider(r, y);
            if (libraryAction(r, y, tr("Import covers"), ui::ButtonStyle::Secondary, theme::icon::kImage))
                pickFolder(tr("Import covers"), {}, [&app](const std::filesystem::path &folder) {
                    const int count = launcher::library::importCovers(folder);
                    app.say(trf("Covers imported: {0}", {std::to_string(count)}));
                });
            para(r, y, tr("Choose a folder with PNG or JPEG covers named by disc serial or game ID. Existing covers stay."), theme::kDim);
            para(r, y, "sa.jpg · bully.png · lcs.jpeg · vcs.jpg · piglet.png · etheria.jpg", theme::kText);
            para(r, y, "SLUS-20946.jpg · SLUS-21269.png · SLUS-21423.jpg · SLUS-21590.png", theme::kDim);
        }
#endif
    }

    static void libraryImport(Rect r, float &y)
    {
        eyebrowRow(r, y, tr("In your old launcher"));
        para(r, y, tr("Open Saves and choose Export my saves (zip). For both Stories games, choose Back up both games. Keep the ZIP intact."), theme::kText);
        divider(r, y);
        eyebrowRow(r, y, "DiscTailor");
        para(r, y, tr("Only empty memory cards can receive saves. Settings and mods stay as they are. Keep the old app until you load a known save."));
        const auto &status = mobile.saveStatus;
        if (status == "busy")
        {
            busyLine(r, y, tr("Checking..."));
            y += px(48);
            return;
        }
        if (!status.empty())
        {
            const auto line = status.find('\n');
            if (line != std::string::npos)
            {
                para(r, y, status.compare(0, line, "Verified saves") == 0 ? tr("Verified saves") : tr("Imported saves"), theme::kPink);
                para(r, y, status.substr(line + 1), theme::kText);
            }
            else
                para(r, y, status == "running" ? tr("Close the game first.") :
                           status == "conflict" ? tr("A memory card already contains data. No saves were imported.") :
                           status == "unavailable" ? tr("The file picker is unavailable.") :
                           tr("Cannot verify this backup. Choose the original saves ZIP."), theme::kAmber);
        }
        const auto action = [&](const std::string &label, const char *command, ui::ButtonStyle style, char32_t icon) {
            if (libraryAction(r, y, label, style, icon) && launcher::phone::libraryHost())
                platformAction(command);
        };
        action(tr("Check old saves ZIP"), "check-saves", ui::ButtonStyle::Secondary, theme::icon::kCheck);
        action(tr("Import saves only"), "import-saves", ui::ButtonStyle::Primary, theme::icon::kOpenFile);
        divider(r, y);
        action(tr("Full transfer backups"), "transfer", ui::ButtonStyle::Ghost, theme::icon::kSave);
    }

    float drawLibrary(App &app, Rect r, bool detail)
    {
        auto &catalogue = libraryCatalog();
        popularity.poll();
        feeds.poll();
        catalogue.poll();
        if (!addressLoaded)
        {
            customSource = !catalogue.source().empty() && catalogue.source() != core::library::catalogueEndpoint;
            if (customSource)
                catalogueAddress = catalogue.source();
            else if (!shell.options.screenshot && app.settings.autoCatalogue && !sa_env::off("SA_UPDATE_CHECK") &&
                     (!launcher::phone::libraryHost() || app.settings.checkLauncherUpdates))
                catalogue.refreshDefault(std::time(nullptr));
            addressLoaded = true;
        }
        if (catalogue.busy() || catalogue.manifestBusy())
            ui::wakeAt(ui::state.wall + 0.5);
        float y = r.y;
        if (shell.sheetShown == Sheet::LibraryAbout)
        {
            libraryAbout(app, r, y);
            return y;
        }
#if !defined(__ANDROID__) && !defined(SA_IOS)
        if (shell.sheetShown == Sheet::LibraryLinks)
        {
            libraryLinks(app, r, y);
            return y;
        }
#endif
        if (shell.sheetShown == Sheet::LibraryCovers)
        {
            libraryCovers(app, r, y);
            return y;
        }
        if (shell.sheetShown == Sheet::LibraryImport)
        {
            libraryImport(r, y);
            return y;
        }
        if (shell.sheetShown == Sheet::LibraryOptions)
        {
            libraryOptions(app, r, y);
            return y;
        }
        if (shell.sheetShown == Sheet::LibrarySources)
        {
            if (launcher::phone::libraryHost())
            {
                eyebrowRow(r, y, "DiscTailor " + mobile.version);
                if (optionRow(r, y, "#check-launcher-updates", tr("Check daily"), app.settings.checkLauncherUpdates,
                              tr("Checks the DiscTailor release and game notes on GitHub.")))
                {
                    app.settings.autoCatalogue = app.settings.checkLauncherUpdates;
                    app.saveSettings();
                }
                if (libraryAction(r, y, tr("Check for updates"), ui::ButtonStyle::Secondary, theme::icon::kRefresh))
                {
                    app.checkAnnouncements(true);
                    platformAction("check");
                }
                if (!mobile.message.empty())
                    para(r, y, mobile.message, theme::kDim);
            }
            else
            {
                if (launcher::caps().hasUpdateCheck && optionRow(r, y, "#check-launcher-updates", tr("Check for updates"),
                    app.settings.checkLauncherUpdates, tr("Once a day, from GitHub. Nothing about you is sent.")))
                    app.saveSettings();
                launcherReleaseRows(r, y);
            }
            divider(r, y);
            eyebrowRow(r, y, tr("Catalogue source"));
            if (!customSource)
            {
                if (*core::library::catalogueEndpoint)
                {
                    para(r, y, core::library::catalogueEndpoint, theme::kDim);
                    if (!launcher::phone::libraryHost() &&
                        optionRow(r, y, "#auto-catalogue", tr("Refresh the official catalogue automatically"), app.settings.autoCatalogue))
                        app.saveSettings();
                    if (libraryAction(r, y, tr("Refresh catalogue"), ui::ButtonStyle::Secondary, theme::icon::kRefresh))
                        catalogue.refresh(core::library::catalogueEndpoint);
                }
                else
                    para(r, y, tr("The built-in catalogue is ready offline."), theme::kDim);
                if (libraryAction(r, y, tr("Custom catalogue"), ui::ButtonStyle::Ghost, theme::icon::kSettings))
                    customSource = true;
            }
            else
            {
                para(r, y, tr("The included games work offline. Paste a trusted HTTPS address below to add a catalogue."), theme::kDim);
                ui::textField("#library-source", {r.x, y, r.w, px(theme::tap(40))}, catalogueAddress, tr("HTTPS catalogue address"), 2048);
                y += px(theme::tap(40) + 10);
                if (libraryAction(r, y, tr("Refresh catalogue"), ui::ButtonStyle::Secondary, theme::icon::kRefresh))
                    catalogue.refresh(catalogueAddress);
                if (!catalogue.busy() && !catalogue.manifestBusy() &&
                    libraryAction(r, y, tr("Use default catalogue"), ui::ButtonStyle::Ghost, theme::icon::kDisc))
                {
                    catalogue.useDefault();
                    customSource = !catalogue.source().empty() && catalogue.source() != core::library::catalogueEndpoint;
                    if (!customSource)
                        catalogueAddress.clear();
                }
            }
            if (!catalogue.message().empty())
                para(r, y, catalogue.message(), theme::kDim);
            if (!officialLauncher().enabled() && !catalogue.launcherRepo().empty())
            {
                const auto &repo = catalogue.launcherRepo();
                para(r, y, repo, theme::kDim);
                if (feeds.checking(repo))
                {
                    para(r, y, tr("Checking releases..."));
                    ui::wakeAt(ui::state.wall + 0.5);
                }
                else if (libraryAction(r, y, tr("Check launcher releases"), ui::ButtonStyle::Secondary, theme::icon::kOpen))
                    feeds.check(repo);
                if (const auto *result = feeds.result(repo))
                    para(r, y, result->release.version.ok ? trf("Latest launcher release: {0}", {result->release.tag})
                                                          : tr("No release information available. Try again later."));
                if (libraryAction(r, y, tr("Launcher releases"), ui::ButtonStyle::Secondary, theme::icon::kOpen))
                    launcher::openUrl("https://github.com/" + catalogue.launcherRepo() + "/releases");
            }
            divider(r, y);
            eyebrowRow(r, y, tr("Usage reporting"));
            if (!interest.available())
            {
                para(r, y, tr("Reporting is unavailable in this build."), theme::kDim);
                para(r, y, tr("Off. No usage data is collected or sent."), theme::kDim);
            }
            else
            {
                para(r, y, tr("Once per month per public game card you open. Sends the game ID and month to Cloudflare. No account or device ID."), theme::kDim);
                para(r, y, tr("The service sees your IP address. Only monthly totals are stored for up to 90 days. Turn this off at any time."), theme::kDim);
                para(r, y, core::library::interestEndpoint, theme::kDim);
                if (optionRow(r, y, "#report-interest", tr("Report game interest"), app.settings.reportCardInterest))
                {
                    if (!app.settings.reportCardInterest)
                        interest.cancel();
                    app.saveSettings();
                }
            }
            return y;
        }

        if (!detail)
        {
            const bool mobileHost = launcher::phone::libraryHost();
            if (mobileHost && !mobile.offer.empty() &&
                libraryAction(r, y, trf("Update to {0}", {mobile.offer}), ui::ButtonStyle::Primary, theme::icon::kDownload))
                platformAction("install");
            if (!mobileHost && !shell.options.screenshot && !sa_env::off("SA_UPDATE_CHECK") &&
                app.settings.checkLauncherUpdates && !app.gameRunning && launcherUpdateOffer(r, y))
                divider(r, y);
            static bool requested = false;
            if (!requested && !customSource && !shell.options.screenshot && !app.gameRunning &&
                (!mobileHost || app.settings.checkLauncherUpdates) &&
                !sa_env::off("SA_UPDATE_CHECK") && app.settings.autoCatalogue)
            {
                requested = true;
                popularity.refreshDaily();
            }
            if (popularity.busy())
                ui::wakeAt(ui::state.wall + .5);
            struct Card
            {
                core::library::Entry entry;
                int index;
                enum Kind { Builtin, Preview, Discovery } kind;
                std::string downloads{};
            };
            std::vector<Card> cards;
            int index = 0;
            for (auto e : core::library::titles)
                cards.push_back({e, index++, Card::Builtin});
            index = 0;
            for (auto e : previews)
                cards.push_back({e, index++, Card::Preview});
            index = 0;
            for (const auto &d : catalogue.discoveries())
            {
                if (std::none_of(std::begin(previews), std::end(previews), [&](const auto &e) { return e.id == d.id; }))
                    cards.push_back({cardFor(d), index, Card::Discovery});
                ++index;
            }
            std::stable_sort(cards.begin(), cards.end(), [](const Card &a, const Card &b) {
                return sa_util::lower(a.entry.name) < sa_util::lower(b.entry.name);
            });
            bool showDownloads = false;
            for (auto &card : cards)
            {
                const auto &e = card.entry;
                if (card.kind != Card::Builtin || !e.published || !hasPublicRelease(e))
                    continue;
                const auto count = popularity.totals(e.repo).full;
                if (count && *count)
                {
                    card.downloads = std::to_string(*count);
                    for (size_t i = card.downloads.size(); i > 3; i -= 3)
                        card.downloads.insert(i - 3, " ");
                    showDownloads = true;
                }
            }
            const float gap = px(phoneLike() ? 10 : 18);
            const int limit = std::clamp(int((r.w + gap) / (px(phoneLike() ? 98 : 153) + gap)), 1, 6);
            const int columns = cards.size() == 6 && limit < 6 ? std::min(3, limit) : limit;
            const float cell = (r.w - (columns - 1) * gap) / columns;
            const float caption = px(phoneSideways() ? 38 : 46) + (showDownloads ? px(downloadLine) : 0);
            // Leave the entire request button inside a short landscape viewport.
            const float footer = gap + px(6) + px(theme::tap(40)) + px(12);
            const float heightCap = phoneSideways() ? std::max(px(84), (layout.content.bottom() - y - footer - caption) * .72f) : px(218);
            const float w = std::min(cell, heightCap);
            const float h = w / .72f + caption, pitch = h + gap;
            int visible = 0;
            for (const auto &card : cards)
            {
                const auto &e = card.entry;
                const bool builtin = card.kind == Card::Builtin;
                const float x = r.x + (visible % columns) * (cell + gap) + (cell - w) * .5f;
                const Rect box{x, y + (visible / columns) * pitch, w, h};
                ++visible;
                const char *key = builtin ? "#library-card" : card.kind == Card::Preview ? "#library-preview" : "#library-discovery";
                static ui::Id lastCover = 0;
                const auto id = ui::id(key, card.index);
                const auto hit = ui::interact(id, box, true);
                if (ui::inputAllowed() && (!ui::state.preferred || id == lastCover))
                    ui::state.preferred = id;
                if (hit.clicked)
                    lastCover = id;
                gameCard(box.offset(0, -px(2) * hit.w->hover), caption, e, builtin, card.downloads);
                if (included(e.id) && !mobile.notes.at(e.id).empty())
                    ui::tooltip(id, box, mobile.notes.at(e.id));
                if (hit.w->hover > 0)
                    outline(box.inset(-px(3)), core::withAlpha(theme::kText, hit.w->hover), px(2), px(13));
                ui::focusRing(box.inset(-px(3)), hit.w->focus, px(13));
                if (hit.clicked)
                {
                    if (builtin && included(e.id))
                    {
                        mobile.welcome = false;
                        platformAction(e.id);
                        continue;
                    }
                    if (builtin)
                    {
                        selected = card.index;
                        if (!shell.options.screenshot && !sa_env::is1("PS2X_HIDDEN"))
                            interest.record(app.settings.reportCardInterest, e.id, std::time(nullptr));
                    }
                    if (mobileHost && builtin && e.published)
                    {
                        app.say(tr("Coming soon"));
                        continue;
                    }
                    preview = card.kind == Card::Preview ? card.index : -1;
                    selectedDiscovery = card.kind == Card::Discovery ? e.id : "";
                    openSheet(Sheet::LibraryDetail);
                }
            }
            y += ((visible + columns - 1) / columns) * pitch;
            if (mobileHost && mobile.welcome)
            {
                const float side = px(theme::tap(44));
                const Rect link{r.x, y, r.w - side - px(6), px(72)};
                if (glassCard("#transfer-saves", link, theme::icon::kSave, theme::kPink,
                              tr("Import saves"), tr("From an older launcher")))
                {
                    mobile.welcome = false;
                    platformAction("dismiss");
                    openSheet(Sheet::LibraryImport);
                }
                if (ui::iconButton("#dismiss-transfer", theme::icon::kClose,
                                   {r.right() - side, link.cy() - side * .5f, side, side}, tr("Dismiss")))
                {
                    mobile.welcome = false;
                    platformAction("dismiss");
                }
                y = link.bottom() + px(8);
            }
            const float width = std::min(r.w, ui::buttonWidth(tr("Request a game"), theme::icon::kGame) + px(12));
            const Rect request{r.x + (r.w - width) / 2, y + px(6), width, px(theme::tap(40))};
            rect(request, librarySurface(), px(20));
            y = request.bottom() + px(14);
            if (ui::button(tr("Request a game"), request, ui::ButtonStyle::Ghost, theme::icon::kGame))
                openSheet(Sheet::LibraryRequest);
            return y;
        }

        if (preview >= 0)
        {
            const auto &e = previews[preview];
            const float w = std::min(r.w, px(176));
            jacket({r.x, y, w, w / .72f}, e, false);
            y += w / .72f + px(20);
            y += ui::paragraph(kFontSemibold, px(26), {r.x, y, r.w, 0}, theme::kText, e.name) + px(8);
            para(r, y, tr("Coming soon"), theme::kDim);
            return y;
        }
        if (!selectedDiscovery.empty())
        {
            const auto &items = catalogue.discoveries();
            const auto it = std::find_if(items.begin(), items.end(), [](const auto &d) { return d.id == selectedDiscovery; });
            if (it == items.end())
            {
                selectedDiscovery.clear();
                openSheet(Sheet::Library);
                return y;
            }
            const auto &d = *it;
            jacket({r.x, y, px(116), px(152)}, cardFor(d), false);
            y += px(170);
            y += ui::paragraph(kFontSemibold, px(26), {r.x, y, r.w, 0}, theme::kText, d.name) + px(6);
            para(r, y, availability(d), theme::kTeal);
            para(r, y, tr("Discovery only. A supported launcher and game adapter are required before Play is available."), theme::kDim);
            if (d.state != "coming-soon" && libraryAction(r, y, tr("Releases and installation"), ui::ButtonStyle::Primary, theme::icon::kOpen))
                launcher::openUrl("https://github.com/" + d.repo + "/releases");
            if (libraryAction(r, y, tr("Project page"), ui::ButtonStyle::Ghost, theme::icon::kOpen))
                launcher::openUrl("https://github.com/" + d.repo);
            packageDetails(r, y, catalogue, d.repo);
            return y;
        }

        const auto &e = core::library::titles[selected];
        const bool here = inThisLauncher(e);
        const std::filesystem::path linked = here ? std::filesystem::path() : launcher::library::registered(e);
        const bool ready = here || !linked.empty() || (launcher::caps().touchFirst && libraryTitleInstalled(e));
        if (e.published && hasPublicRelease(e))
            beforeStart(r, y);
        const float top = y, posterWidth = std::min(px(230), r.w * .34f);
        jacket({r.x, y, posterWidth, posterWidth / .72f}, e, true);
        const Rect full = r;
        r.x += posterWidth + px(20);
        r.w = full.right() - r.x;
        y += ui::paragraph(kFontSemibold, px(26), {r.x, y, r.w, 0}, theme::kText, e.name) + px(6);
        para(r, y, status(app, e), theme::kDim);
        if (!e.published)
        {
            // A preview has artwork and features, never a compatibility verdict, install or update controls.
            if (const auto description = previewDescription(e); !description.empty())
                para(r, y, description, theme::kText);
            const bool wide = r.w >= px(465);
            if (wide)
                gameFeatures(r, y, e);
            y = std::max(y, top + posterWidth / .72f + px(16));
            libraryGallery(full, y, e);
            if (!wide)
                gameFeatures(full, y, e);
            return y;
        }
        if (here && std::string_view(core::openTitle().id) == e.id)
            if (const auto seconds = app.playedSeconds(); seconds >= 60)
                para(r, y, trf("Time played: {0}", {duration(double(seconds))}));
        if (ready)
        {
            const bool setup = here && std::string_view(core::openTitle().id) == e.id && app.next() != "play";
            const auto open = !here ? tr("Open the launcher") : setup ? tr("Set up this game") : tr("Open game");
            if (libraryAction(r, y, open, ui::ButtonStyle::Primary, here ? theme::icon::kChevronRight : theme::icon::kOpen))
                enter(app, e, false, setup);
            if ((here || !launcher::caps().touchFirst) && libraryAction(r, y, tr("Manage game"), ui::ButtonStyle::Secondary, theme::icon::kGame))
                enter(app, e, true);
            if (here && launcher::caps().hasModsPage && libraryAction(r, y, tr("Mods"), ui::ButtonStyle::Secondary, theme::icon::kList) && app.selectTitle(e.id))
                openSheet(Sheet::Mods);
            if (setup)
                para(r, y, tr("After setup, choose Play or Manage game."), theme::kDim);
            if (!here)
                para(r, y, tr("This game still opens in its own launcher."), theme::kDim);
        }
#if !defined(__ANDROID__) && !defined(SA_IOS)
        if (desktopLibrary() && hasPublicRelease(e) && e.published)
            packageRows(r, y, &e, ready);
        else
#endif
        if (!ready && hasPublicRelease(e) && e.published)
        {
            if (libraryAction(r, y, tr("Releases"), ui::ButtonStyle::Primary, theme::icon::kOpen))
                launcher::openUrl(core::library::releases(e));
            para(r, y, launcher::caps().runsTools
                           ? tr("Already installed? Open Launcher settings > Linked launchers.")
                           : tr("Open the project's releases for installation instructions."), theme::kDim);
        }

        y = std::max(y, top + posterWidth / .72f + px(16));
        r = full;
        gameFeatures(r, y, e);
        if (!hasPublicRelease(e))
            return y;
        divider(r, y);
        eyebrowRow(r, y, tr("Game updates"));
        const std::string version = here ? app.installedVersionText() : launcher::library::linkedVersion(e, linked);
        if (ready && !version.empty())
            para(r, y, trf("Installed version: {0}", {version}), theme::kDim);
        if (feeds.checking(e.repo))
        {
            busyLine(r, y, tr("Checking releases..."));
            y += px(30);
            ui::wakeAt(ui::state.wall + 0.5);
        }
        else
        {
            if (const update::Result *result = feeds.result(e.repo))
            {
                if (result->release.version.ok)
                {
                    const auto installed = update::parseVersion(version);
                    const bool newer = installed.ok && update::compareVersions(result->release.version, installed) > 0;
                    para(r, y, newer ? trf("Update available: {0}", {result->release.tag})
                                     : trf("Latest release: {0}", {result->release.tag}), newer ? theme::kAmber : theme::kDim);
                }
                else
                    para(r, y, tr("No release information available. Try again later."), theme::kDim);
            }
            if (libraryAction(r, y, tr("Check releases"), ui::ButtonStyle::Secondary, theme::icon::kOpen))
                feeds.check(e.repo);
        }
        if (ready && libraryAction(r, y, tr("Releases and installation"), ui::ButtonStyle::Secondary, theme::icon::kOpen))
            launcher::openUrl(core::library::releases(e));
        if (libraryAction(r, y, tr("Project page"), ui::ButtonStyle::Ghost, theme::icon::kOpen))
            launcher::openUrl(core::library::projectPage(e));
        packageDetails(r, y, catalogue, e.repo);
        return y;
    }

    float drawLibraryRequest(App &app, Rect r)
    {
        float y = r.y;
        para(r, y, tr("Requests help prioritize research. Support and release dates aren’t guaranteed."),
             theme::kDim);
        auto field = [&](const char *id, const std::string &label, std::string &value, size_t max) {
            eyebrowRow(r, y, label);
            ui::textField(id, {r.x, y, r.w, px(theme::tap(40))}, value, label, max);
            y += px(theme::tap(40) + 12);
        };
        field("#request-title", tr("Game title"), requestTitle, 120);
        field("#request-platform", tr("Platform and disc version"), requestPlatform, 160);
        field("#request-notes", tr("Why would you like this game?"), requestNotes, 600);
        if (libraryAction(r, y, tr("Copy request draft"), ui::ButtonStyle::Primary, theme::icon::kOpen) && !requestTitle.empty())
        {
            std::string text = "Game request\nRequested game: " + requestTitle + "\nPlatform / disc: " + requestPlatform + "\nNotes: " + requestNotes + "\n";
            const std::string context = launcher::library::feedbackBuildContext(core::openTitle().id, app.installedVersionText());
            if (!context.empty())
                text += context + "\n";
            app.say(launcher::copyText(text) ? tr("Request draft copied.") : tr("Couldn't reach the clipboard."));
        }
        const std::string page = launcher::library::feedbackPage(core::openTitle().id, launcher::library::Feedback::GameRequest, app.feedbackRepository());
        if (!page.empty() && libraryAction(r, y, page.ends_with("/issues/new") ? tr("Open the issue page") : tr("Open project discussions"),
                                            ui::ButtonStyle::Secondary, theme::icon::kOpen))
            launcher::openUrl(page);
        return y;
    }
}
