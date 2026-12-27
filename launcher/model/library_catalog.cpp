#include "library_catalog.h"
#include "library_preferences.h"

#include "core/library.h"
#include "model/json.h"
#include "util/file_io.h"
#include "util/clock.h"
#include "util/playtime_lock.h"
#include "util/sa_home.h"
#include "util/update_check.h"
#include "util/sha256.h"
#ifdef __ANDROID__
#include "../../src/android/https_android.h"
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string_view>

namespace launcher::library
{
    namespace
    {
        bool catalogId(const std::string &s)
        {
            if (s.empty() || s.size() > 64 || s[0] < 'a' || s[0] > 'z')
                return false;
            return std::all_of(s.begin(), s.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_'; });
        }

        bool catalogLabel(const std::string &s)
        {
            return !s.empty() && s.size() <= 120 && std::none_of(s.begin(), s.end(), [](unsigned char c) { return c < 32 || c == 127; });
        }

        bool catalogInteger(const Json &j, int min, int max, int &out)
        {
            const double n = j.num(-1);
            if (!std::isfinite(n) || n < min || n > max || std::floor(n) != n)
                return false;
            out = int(n);
            return true;
        }

        bool https(const std::string &url, std::string &host)
        {
            std::string scheme, port, path;
            return url.size() <= 2048 && sa_https::splitUrl(url, false, scheme, host, port, path) && scheme == "https" && !host.empty();
        }

        bool releaseAsset(const std::string &url, const std::string &repo)
        {
            std::string host;
            const std::string prefix = "https://github.com/" + repo + "/releases/download/";
            if (!update::validRepoSlug(repo) || !https(url, host) || host != "github.com" || url.rfind(prefix, 0) != 0)
                return false;
            const auto tail = url.substr(prefix.size());
            const auto slash = tail.find('/');
            return slash != 0 && slash != std::string::npos && slash + 1 < tail.size() &&
                   tail.find('/', slash + 1) == std::string::npos && tail.find("..") == std::string::npos &&
                   tail[0] != '.' && tail[slash + 1] != '.' &&
                   tail.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-._+/") == std::string::npos;
        }

        bool redistributableOrigin(const std::string &s)
        {
            // The publisher must also authenticate and audit the manifest.
            // Guest code, disc assets and local codepacks are never eligible.
            return s == "project-runtime" || s == "build-tool" || s == "profile-patch" || s == "launcher";
        }

        bool catalogDigest(const std::string &s)
        {
            return s.size() == 64 && s.find_first_not_of("0123456789abcdef") == std::string::npos;
        }

        std::filesystem::path catalogCacheFile(const char *name)
        {
            const auto home = preferencesRoot();
            return !home.empty() ? home / name : std::filesystem::path();
        }

        void transport()
        {
#ifdef __ANDROID__
            sa_android_https::installBackends();
#endif
        }

        std::future<sa_https::Response> fetchCatalogJson(sa_https::Request request, const std::shared_ptr<std::atomic<bool>> &cancel)
        {
            transport();
            return std::async(std::launch::async, [request, cancel] { return sa_https::perform(request, cancel.get()); });
        }
    }

    bool packageManifest(const std::string &body, const std::string &repo, PackageInfo &out, std::string &error)
    {
        bool ok = false;
        const Json j = Json::parse(body, &ok);
        int schema = 0, launcher = 0, runtime = 0;
        const auto &assets = j["assets"];
        const std::string version = j["version"].str();
        if (!ok || !j.isObject() || !catalogInteger(j["schema"], 1, 1, schema) || j["repository"].str() != repo ||
            !update::validRepoSlug(repo) || j["distribution"].str() != "redistributable" || !update::parseVersion(version).ok ||
            !catalogInteger(j["min_launcher_api"], 1, 100000, launcher) ||
            !catalogInteger(j["min_runtime_api"], 1, 100000, runtime) || assets.type() != Json::Type::Array ||
            !assets.size() || assets.size() > 128)
        {
            error = "Invalid package manifest.";
            return false;
        }
        PackageInfo result;
        result.version = version;
        result.minLauncherApi = launcher;
        result.minRuntimeApi = runtime;
        std::vector<std::string> fullTargets, deltaTargets;
        auto validId = [](const std::string &s) { return catalogId(s); };
        for (size_t i = 0; i < assets.size(); ++i)
        {
            const Json &asset = assets[i];
            PackageAsset a;
            a.platform = asset["platform"].str();
            a.arch = asset["arch"].str();
            a.abi = asset["abi"].str();
            a.kind = asset["kind"].str();
            a.url = asset["url"].str();
            a.sha256 = asset["sha256"].str();
            a.origin = asset["origin"].str();
            const double bytes = asset["size"].num(-1);
            const bool platformOk = a.platform == "windows" || a.platform == "macos" || a.platform == "linux" ||
                                    a.platform == "android" || a.platform == "ios";
            if (!platformOk || (a.arch != "x64" && a.arch != "arm64") || !validId(a.abi) || !releaseAsset(a.url, repo) ||
                !catalogDigest(a.sha256) || !redistributableOrigin(a.origin) || !std::isfinite(bytes) || bytes < 1 || bytes > 100000000000.0 ||
                std::floor(bytes) != bytes || (a.kind != "full" && a.kind != "delta"))
            {
                error = "Invalid package asset.";
                return false;
            }
            a.bytes = uint64_t(bytes);
            const std::string target = a.platform + "/" + a.arch + "/" + a.abi;
            if (a.kind == "full")
            {
                if (std::find(fullTargets.begin(), fullTargets.end(), target) != fullTargets.end())
                {
                    error = "Duplicate full package target.";
                    return false;
                }
                fullTargets.push_back(target);
                a.targetSha256 = a.sha256;
                const Json &pins = asset["components"];
                if (pins.type() != Json::Type::Array || !pins.size() || pins.size() > 64)
                {
                    error = "A full package needs pinned components.";
                    return false;
                }
                for (size_t j = 0; j < pins.size(); ++j)
                {
                    ComponentPin pin{pins[j]["id"].str(), pins[j]["compatibility"].str(), pins[j]["sha256"].str(), pins[j]["origin"].str()};
                    if (!validId(pin.id) || !validId(pin.compatibility) || !catalogDigest(pin.sha256) ||
                        (pin.origin != "project-runtime" && pin.origin != "build-tool" && pin.origin != "profile-patch") ||
                        std::any_of(a.components.begin(), a.components.end(), [&](const auto &p) { return p.id == pin.id; }))
                    {
                        error = "Invalid or duplicate component pin.";
                        return false;
                    }
                    a.components.push_back(std::move(pin));
                }
            }
            else
            {
                a.baseVersion = asset["base_version"].str();
                a.baseSha256 = asset["base_sha256"].str();
                a.targetSha256 = asset["target_sha256"].str();
                a.codec = asset["codec"].str();
                if (!update::parseVersion(a.baseVersion).ok || !catalogDigest(a.baseSha256) || !catalogDigest(a.targetSha256) ||
                    a.codec != "zstd-patch-from")
                {
                    error = "Invalid delta base, target or codec.";
                    return false;
                }
                deltaTargets.push_back(target + "/" + a.targetSha256);
            }
            result.assets.push_back(std::move(a));
        }
        for (const std::string &target : deltaTargets)
        {
            const bool fallback = std::any_of(result.assets.begin(), result.assets.end(), [&](const PackageAsset &a) {
                return a.kind == "full" && a.platform + "/" + a.arch + "/" + a.abi + "/" + a.sha256 == target;
            });
            if (!fallback)
            {
                error = "A delta needs an identical full package fallback.";
                return false;
            }
        }
        out = std::move(result);
        return true;
    }

    std::string codepackKey(const LocalCodepackIdentity &identity)
    {
        // Length-prefixed UTF-8 fields match the local build cache contract.
        const std::pair<const char *, const std::string *> fields[] = {
            {"title", &identity.title}, {"disc_sha256", &identity.discSha256},
            {"profile_sha256", &identity.profileSha256}, {"generator", &identity.generator},
            {"runtime_abi", &identity.runtimeAbi}, {"component_set_sha256", &identity.componentSetSha256},
            {"platform", &identity.platform}, {"arch", &identity.arch}, {"toolchain", &identity.toolchain},
            {"flags_sha256", &identity.flagsSha256}};
        if (!catalogId(identity.title) || !catalogDigest(identity.discSha256) || !catalogDigest(identity.profileSha256) ||
            !catalogDigest(identity.componentSetSha256) || !catalogDigest(identity.flagsSha256))
            return {};
        std::string canonical = "codepack-key-v1\n";
        for (const auto &[name, value] : fields)
        {
            if (value->empty() || value->size() > 4096)
                return {};
            canonical += std::string(name) + ":" + std::to_string(value->size()) + ":" + *value + "\n";
        }
        return sa_util::sha256Hex(canonical.data(), canonical.size());
    }

    bool canReuseCodepack(const LocalCodepackIdentity &identity, const LocalCodepack &local)
    {
        const std::string key = codepackKey(identity);
        return !key.empty() && local.verified && catalogDigest(local.outputSha256) && local.key == key;
    }

    UpdatePlan planUpdate(const PackageInfo &manifest, bool signatureVerified, const Target &target,
                          const LocalBase &base, const std::vector<LocalComponent> &components, bool deltaCodecAvailable)
    {
        UpdatePlan plan;
        if (!signatureVerified)
        {
            plan.reason = "The manifest signature has not been verified.";
            return plan;
        }
        if (target.launcherApi < manifest.minLauncherApi || target.runtimeApi < manifest.minRuntimeApi)
        {
            plan.reason = "The launcher or runtime API is too old.";
            return plan;
        }
        for (const PackageAsset &a : manifest.assets)
            if (a.kind == "full" && redistributableOrigin(a.origin) && a.platform == target.platform && a.arch == target.arch && a.abi == target.abi)
            {
                plan.full = a;
                break;
            }
        if (!plan.full)
        {
            plan.reason = "No full package matches this platform, architecture and ABI.";
            return plan;
        }
        for (const ComponentPin &pin : plan.full->components)
        {
            const bool found = std::any_of(components.begin(), components.end(), [&](const LocalComponent &c) {
                return c.verified && c.pin.id == pin.id && c.pin.compatibility == pin.compatibility && c.pin.sha256 == pin.sha256 &&
                       c.pin.origin == pin.origin &&
                       c.target.platform == target.platform && c.target.arch == target.arch && c.target.abi == target.abi;
            });
            if (!found)
                plan.missing.push_back(pin);
        }
        if (!plan.missing.empty())
        {
            plan.reason = "Required components are missing or incompatible.";
            return plan;
        }
        if (deltaCodecAvailable && base.verified)
            for (const PackageAsset &a : manifest.assets)
                if (a.kind == "delta" && redistributableOrigin(a.origin) && a.platform == target.platform && a.arch == target.arch && a.abi == target.abi &&
                    a.origin == plan.full->origin && a.baseVersion == base.version && a.baseSha256 == base.sha256 && a.targetSha256 == plan.full->sha256 &&
                    a.bytes < plan.full->bytes && (!plan.delta || a.bytes < plan.delta->bytes))
                    plan.delta = a;
        plan.allowed = true;
        plan.reason = plan.delta ? "Use the matching delta; fall back to the verified full package on failure."
                                 : "Use the full package.";
        return plan;
    }

    InterestReports::InterestReports(const std::string &endpoint) : m_endpoint(endpoint)
    {
        if (!https(endpoint, m_host) || endpoint != "https://" + m_host + "/v1/usage")
            m_host.clear();
    }

    InterestReports::~InterestReports()
    {
        for (auto &[title, pending] : m_pending)
            if (pending.valid())
                pending.wait();
    }

    void InterestReports::cancel()
    {
        if (m_cancel)
            *m_cancel = true;
        m_cancel.reset();
    }

    void InterestReports::record(bool optedIn, const std::string &title, std::time_t now)
    {
        if (!optedIn || !available() || !catalogId(title))
            return;
        const auto found = std::find_if(std::begin(core::library::titles), std::end(core::library::titles),
                                        [&](const auto &entry) { return title == entry.id && entry.published; });
        if (found == std::end(core::library::titles))
            return;
        const auto month = sa_clock::utcStamp("%Y-%m", now);
        const auto path = catalogCacheFile(("interest-" + title + ".month").c_str());
        if (month.size() != 7 || path.empty())
            return;
        auto &pending = m_pending[title];
        if (pending.valid() && pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        if (!m_cancel)
            m_cancel = std::make_shared<std::atomic<bool>>(false);
        sa_https::Request request;
        request.url = m_endpoint;
        request.allowHosts = {m_host};
        request.method = "POST";
        request.formBody = "event=card-opened&month=" + month + "&title=" + title;
        request.userAgent = "DiscTailor";
        request.maxRedirects = 0;
        request.maxBytes = 256;
        request.timeoutSeconds = 4;
        transport();
        try
        {
            pending = std::async(std::launch::async, [request, stop = m_cancel, month, path] {
                {
                    // Reserve before sending. Lost responses must not inflate this month's total.
                    const sa_util::playtime::MetadataLock lock(path.parent_path());
                    if (!lock || *stop || sa_util::readFile(path) >= month || !sa_util::writeFileAtomic(path, month))
                        return;
                }
                if (!*stop)
                    sa_https::perform(request, stop.get());
            });
        }
        catch (const std::system_error &)
        {
            // Optional reporting must never prevent the game card from opening.
        }
    }

    void Catalog::useDefault()
    {
        if (busy() || manifestBusy())
            return;
        std::error_code ec;
        const auto file = catalogCacheFile("catalog-v1.json");
        if (!file.empty())
            std::filesystem::remove(file, ec);
        if (ec)
        {
            m_message = "Could not reset the saved catalogue.";
            return;
        }
        m_source.clear();
        m_availability.clear();
        m_discoveries.clear();
        m_manifestUrls.clear();
        m_manifests.clear();
        m_manifestMessage.clear();
        m_launcherRepo.clear();
        m_message.clear();
        if (!m_officialEndpoint.empty())
            refresh(m_officialEndpoint);
    }

    void Catalog::refreshDefault(std::time_t now)
    {
        const auto &endpoint = m_officialEndpoint;
        if (endpoint.empty() || busy() || (!m_source.empty() && m_source != endpoint))
            return;
        const auto file = catalogCacheFile("catalogue-refresh.day");
        const auto day = sa_clock::utcStamp("%Y-%m-%d", now);
        if (file.empty() || day.size() != 10)
            return;
        {
            const sa_util::playtime::MetadataLock lock(file.parent_path());
            if (!lock || sa_util::readFile(file) >= day || !sa_util::writeFileAtomic(file, day))
                return;
        }
        refresh(endpoint);
    }

    Catalog::Catalog() : Catalog(core::library::catalogueEndpoint) {}

    Catalog::Catalog(std::string officialEndpoint) : m_officialEndpoint(std::move(officialEndpoint))
    {
        // Store the source and its validated body in one atomic replacement.
        const auto file = catalogCacheFile("catalog-v1.json");
        if (file.empty())
            return;
        const auto snapshot = Json::parse(sa_util::readFile(file));
        const auto source = snapshot["source"].str();
        std::string host, error;
        const bool official = !m_officialEndpoint.empty() && source == m_officialEndpoint && snapshot["official"].boolean();
        if (https(source, host) && accept(snapshot["body"].str(), official, error))
        {
            m_source = source;
            m_message = "Showing the last saved catalogue.";
        }
    }

    Catalog::~Catalog()
    {
        if (m_cancel)
            *m_cancel = true;
        if (m_manifestCancel)
            *m_manifestCancel = true;
    }

    bool Catalog::accept(const std::string &body, bool official, std::string &error)
    {
        bool ok = false;
        const Json root = Json::parse(body, &ok);
        const Json &projects = root["projects"], &titles = root["titles"];
        int schema = 0;
        if (!ok || !root.isObject() || !catalogInteger(root["schema"], 1, 1, schema) || !projects.isObject() ||
            titles.type() != Json::Type::Array || !titles.size() || titles.size() > 256 || projects.members().size() > 256)
        {
            error = "Invalid catalogue.";
            return false;
        }
        std::map<std::string, std::string> manifests;
        std::map<std::string, std::string> repos;
        for (const auto &[project, p] : projects.members())
        {
            const std::string repo = p["repository"].str();
            if (!catalogId(project) || !update::validRepoSlug(repo))
            {
                error = "Invalid catalogue project.";
                return false;
            }
            repos[project] = repo;
            const std::string manifest = p["package_manifest"].str();
            if (!manifest.empty())
            {
                if (!releaseAsset(manifest, repo))
                {
                    error = "Invalid package manifest address.";
                    return false;
                }
                if (!core::library::unpublishedRepository(repo))
                    manifests[repo] = manifest;
            }
        }
        std::string launcherRepo = root["launcher"]["repository"].str();
        if (!launcherRepo.empty() && !update::validRepoSlug(launcherRepo))
        {
            error = "Invalid launcher repository.";
            return false;
        }
        if (core::library::unpublishedRepository(launcherRepo))
            launcherRepo.clear();
        std::vector<Discovery> discoveries;
        std::map<std::string, Availability> availability;
        std::map<std::string, bool> seen;
        for (size_t i = 0; i < titles.size(); ++i)
        {
            const Json &t = titles[i];
            Discovery d;
            d.id = t["id"].str();
            d.project = t["project"].str();
            d.name = t["name"].str();
            d.group = t["group"].str();
            d.state = t.has("state") ? t["state"].str() : "experimental";
            if (d.state != "available" && d.state != "experimental" && d.state != "coming-soon")
            {
                error = "Invalid catalogue availability.";
                return false;
            }
            if (t.has("platforms"))
            {
                const auto &platforms = t["platforms"];
                if (!platforms.size() || platforms.size() > 5)
                {
                    error = "Invalid platform list.";
                    return false;
                }
                for (size_t j = 0; j < platforms.size(); ++j)
                {
                    const auto platform = platforms[j].str();
                    if ((platform != "windows" && platform != "macos" && platform != "linux" &&
                         platform != "android" && platform != "ios") ||
                        std::find(d.platforms.begin(), d.platforms.end(), platform) != d.platforms.end())
                    {
                        error = "Invalid catalogue platform.";
                        return false;
                    }
                    d.platforms.push_back(platform);
                }
            }
            int color = 0;
            if (!catalogId(d.id) || seen[d.id] || !repos.count(d.project) || !catalogLabel(d.name) || !catalogLabel(d.group) ||
                !catalogInteger(t["color"], 0, 0xffffff, color) || !catalogInteger(t["art"], 0, 3, d.art))
            {
                error = "Invalid catalogue title.";
                return false;
            }
            seen[d.id] = true;
            d.color = unsigned(color);
            d.repo = repos[d.project];
            bool builtIn = false;
            for (const auto &e : core::library::titles)
                if (d.id == e.id)
                {
                    if (d.repo != e.repo)
                    {
                        error = "A catalogue cannot replace a built-in title's repository.";
                        return false;
                    }
                    builtIn = true;
                    if (official && t.has("state") && d.state != "experimental")
                    {
                        int64_t publishedAt = 0;
                        if (t.has("published_at"))
                        {
                            const double seconds = t["published_at"].num(-1);
                            // Keep publication timestamps in the representable UTC calendar range.
                            if (d.state != "available" || !std::isfinite(seconds) ||
                                seconds < 1 || seconds > 253402300799.0 || std::floor(seconds) != seconds)
                            {
                                error = "Invalid catalogue availability.";
                                return false;
                            }
                            publishedAt = static_cast<int64_t>(seconds);
                        }
                        availability.emplace(d.id, Availability{d.repo, d.state == "coming-soon", publishedAt});
                    }
                }
            if (!builtIn && !core::library::unpublishedRepository(d.repo))
                discoveries.push_back(std::move(d));
        }
        m_discoveries = std::move(discoveries);
        m_availability = std::move(availability);
        m_manifestUrls = std::move(manifests);
        m_manifests.clear();
        m_manifestMessage.clear();
        m_launcherRepo = std::move(launcherRepo);
        return true;
    }

    BuiltinAvailability Catalog::builtinAvailability(const core::library::Entry &entry, int64_t now) const
    {
        // [sa] Only a published build entry can go live. A cached or early
        // catalogue announcement cannot unlock an unreleased game.
        if (!entry.published)
            return {true, false};
        const auto item = m_availability.find(entry.id);
        if (item == m_availability.end() || item->second.repository != entry.repo)
            return {false, false};
        const auto &status = item->second;
        const auto publishedAt = status.publishedAt;
        if (publishedAt > now && publishedAt > 0)
            return {false, false};
        constexpr int64_t newSeconds = 14 * 24 * 60 * 60;
        return {status.comingSoon, publishedAt > 0 && now - publishedAt < newSeconds};
    }

    void Catalog::refresh(const std::string &source)
    {
        if (busy())
            return;
        std::string host;
        if (!https(source, host))
        {
            m_message = "Enter a valid HTTPS catalogue address.";
            return;
        }
        sa_https::Request request;
        request.url = source;
        request.allowHosts = {host};
        request.userAgent = "RecompiledLauncher-catalogue";
        request.accept = "application/json";
        request.maxBytes = 1u << 20;
        if (source == m_officialEndpoint)
            request.maxRedirects = 0;
        m_requestedSource = source;
        m_cancel = std::make_shared<std::atomic<bool>>(false);
        m_request = fetchCatalogJson(request, m_cancel);
        m_message = "Checking catalogue...";
    }

    void Catalog::poll()
    {
        using namespace std::chrono;
        if (busy() && m_request.wait_for(seconds(0)) == std::future_status::ready)
        {
            const auto answer = m_request.get();
            std::string error;
            const bool official = !m_officialEndpoint.empty() && m_requestedSource == m_officialEndpoint;
            if (answer.status == 200 && accept(answer.body, official, error))
            {
                const auto file = catalogCacheFile("catalog-v1.json");
                const bool saved = !file.empty() && sa_util::writeFileAtomic(file,
                    "{\"source\":" + jsonQuote(m_requestedSource) + ",\"official\":" + (official ? "true" : "false") +
                    ",\"body\":" + jsonQuote(answer.body) + "}");
                m_source = m_requestedSource;
                m_message = saved ? "Catalogue updated." : "Catalogue loaded for this session; cache could not be saved.";
            }
            else
                m_message = error.empty() ? "Catalogue unavailable. The previous catalogue is still shown." : error;
        }
        if (manifestBusy() && m_manifestRequest.wait_for(seconds(0)) == std::future_status::ready)
        {
            const auto answer = m_manifestRequest.get();
            PackageInfo info;
            std::string error;
            if (!hasManifest(m_manifestRepo) || m_manifestUrls.at(m_manifestRepo) != m_manifestUrlInFlight)
                m_manifestMessage = "The catalogue changed. Inspect the manifest again.";
            else if (answer.status == 200 && packageManifest(answer.body, m_manifestRepo, info, error))
            {
                m_manifests[m_manifestRepo] = info;
                m_manifestMessage = "Package metadata parsed. Signature and payloads remain unverified.";
            }
            else
                m_manifestMessage = error.empty() ? "Package manifest unavailable." : error;
        }
    }

    bool Catalog::hasManifest(const std::string &repo) const { return m_manifestUrls.count(repo) != 0; }

    void Catalog::inspectManifest(const std::string &repo)
    {
        if (manifestBusy() || !hasManifest(repo))
            return;
        sa_https::Request request;
        request.url = m_manifestUrls.at(repo);
        request.allowHosts = {"github.com", "release-assets.githubusercontent.com", "objects.githubusercontent.com"};
        request.redirectToAllowedHosts = true;
        request.userAgent = "RecompiledLauncher-manifest";
        request.accept = "application/json";
        request.maxBytes = 128u << 10;
        m_manifestRepo = repo;
        m_manifestUrlInFlight = request.url;
        m_manifestCancel = std::make_shared<std::atomic<bool>>(false);
        m_manifestRequest = fetchCatalogJson(request, m_manifestCancel);
        m_manifestMessage = "Checking package manifest...";
    }

    const PackageInfo *Catalog::manifest(const std::string &repo) const
    {
        const auto it = m_manifests.find(repo);
        return it == m_manifests.end() ? nullptr : &it->second;
    }
}
