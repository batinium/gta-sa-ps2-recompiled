// An explicitly configured HTTPS catalogue can add discovery cards. It never
// supplies commands or replaces the launch targets built into this application.
#pragma once

#include <atomic>
#include <cstdint>
#include <ctime>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "util/https.h"

namespace core::library { struct Entry; }

namespace launcher::library
{
    struct Discovery
    {
        std::string id, project, name, group, repo;
        std::string state;
        std::vector<std::string> platforms;
        unsigned color = 0;
        int art = 0;
    };

    struct ComponentPin
    {
        std::string id, compatibility, sha256, origin;
    };

    struct PackageAsset
    {
        std::string platform, arch, abi, kind, url, sha256, origin;
        std::string baseVersion, baseSha256, targetSha256, codec;
        uint64_t bytes = 0;
        std::vector<ComponentPin> components;
    };

    struct PackageInfo
    {
        std::string version;
        int minLauncherApi = 0, minRuntimeApi = 0;
        std::vector<PackageAsset> assets;
    };

    struct Target
    {
        std::string platform, arch, abi;
        int launcherApi = 0, runtimeApi = 0;
    };

    // Verified flags must come from actual local hash/signature verification,
    // never from a downloaded manifest's own assertions.
    struct LocalBase
    {
        std::string version, sha256;
        bool verified = false;
    };
    struct LocalComponent
    {
        ComponentPin pin;
        Target target;
        bool verified = false;
    };
    // Local-only codepacks are generated from the player's disc. None of these
    // fields is an address or a network artifact.
    struct LocalCodepackIdentity
    {
        std::string title, discSha256, profileSha256, generator, runtimeAbi, componentSetSha256;
        std::string platform, arch, toolchain, flagsSha256;
    };
    struct LocalCodepack
    {
        std::string key, outputSha256;
        bool verified = false;
    };
    std::string codepackKey(const LocalCodepackIdentity &identity);
    bool canReuseCodepack(const LocalCodepackIdentity &identity, const LocalCodepack &local);

    struct UpdatePlan
    {
        bool allowed = false;
        std::string reason;
        std::optional<PackageAsset> full, delta; // full remains the fallback
        std::vector<ComponentPin> missing;
    };

    UpdatePlan planUpdate(const PackageInfo &manifest, bool signatureVerified, const Target &target,
                          const LocalBase &base, const std::vector<LocalComponent> &components, bool deltaCodecAvailable);

    // Checks metadata only. No URL is downloaded or executable launched here.
    bool packageManifest(const std::string &body, const std::string &repo, PackageInfo &out, std::string &error);

    // An opt-in count of explicitly opened public cards. No device or player identifier.
    class InterestReports
    {
      public:
        explicit InterestReports(const std::string &endpoint);
        ~InterestReports();
        void record(bool optedIn, const std::string &title, std::time_t now);
        void cancel();
        bool available() const { return !m_host.empty(); }

      private:
        std::string m_endpoint, m_host;
        std::shared_ptr<std::atomic<bool>> m_cancel;
        std::map<std::string, std::future<void>> m_pending;
    };

    struct BuiltinAvailability
    {
        bool comingSoon = false;
        bool isNew = false;
    };

    class Catalog
    {
      public:
        Catalog();
        explicit Catalog(std::string officialEndpoint);
        ~Catalog();
        Catalog(const Catalog &) = delete;
        Catalog &operator=(const Catalog &) = delete;

        const std::string &source() const { return m_source; }
        const std::string &message() const { return m_message; }
        const std::string &launcherRepo() const { return m_launcherRepo; }
        const std::vector<Discovery> &discoveries() const { return m_discoveries; }
        bool busy() const { return m_request.valid(); }
        void refresh(const std::string &source);
        void useDefault();
        void refreshDefault(std::time_t now);
        void poll();
        BuiltinAvailability builtinAvailability(const core::library::Entry &entry, int64_t now) const;

        // Only an explicitly advertised GitHub release asset for this project.
        bool hasManifest(const std::string &repo) const;
        void inspectManifest(const std::string &repo);
        const PackageInfo *manifest(const std::string &repo) const;
        std::string manifestMessage(const std::string &repo) const { return repo == m_manifestRepo ? m_manifestMessage : ""; }
        bool manifestBusy() const { return m_manifestRequest.valid(); }

      private:
        struct Availability
        {
            std::string repository;
            bool comingSoon = false;
            int64_t publishedAt = 0;
        };
        bool accept(const std::string &body, bool official, std::string &error);
        const std::string m_officialEndpoint;
        std::map<std::string, Availability> m_availability;
        std::string m_source, m_message, m_launcherRepo, m_requestedSource;
        std::vector<Discovery> m_discoveries;
        std::map<std::string, std::string> m_manifestUrls;
        std::future<sa_https::Response> m_request, m_manifestRequest;
        std::shared_ptr<std::atomic<bool>> m_cancel, m_manifestCancel;
        std::string m_manifestRepo, m_manifestUrlInFlight, m_manifestMessage;
        std::map<std::string, PackageInfo> m_manifests;
    };
}
