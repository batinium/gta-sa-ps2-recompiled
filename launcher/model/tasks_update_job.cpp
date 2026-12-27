// See tasks_update_job.h.
#include "tasks_update_job.h"

#include "core/files.h"
#include "core/text.h"
#include "process.h"
#include "system.h"

#include "platform/touch/touch_json.h"
#include "util/str.h"
#include "util/playtime_lock.h"

#include <algorithm>
#include <chrono>
#include <charconv>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string_view>
#include <thread>

namespace fs = std::filesystem;
namespace J = touch::json;

namespace launcher::updatejob
{
    namespace
    {
        constexpr uintmax_t kMaxDownload = 1024ull * 1024 * 1024; // a source tarball is tens of MB: a gigabyte is not one
        constexpr uint64_t kNeedFree = 600ull * 1024 * 1024;      // the download, its unpacked copy, and room to swap

        struct Run
        {
            const Request *request = nullptr;
            const Events *events = nullptr;
            Outcome out;

            bool cancelled() const { return events->cancel && events->cancel->load(); }
            void say(const std::string &text) const
            {
                if (events->line)
                    events->line(text);
            }
            // touch::json writes indented lines: an event is one line (a newline inside a string is already escaped)
            void event(const J::Value &v) const
            {
                std::string one;
                bool lineStart = false;
                for (const char c : J::write(v))
                {
                    if (c == '\n')
                        lineStart = true;
                    else if (!(lineStart && c == ' '))
                        one += c, lineStart = false;
                }
                say(events->eventPrefix + one);
            }
            void stage(const std::string &id, const std::string &title) const
            {
                J::Value v = J::Value::makeObject();
                v.set("stage", J::Value::makeString(id));
                v.set("title", J::Value::makeString(title));
                event(v);
            }
            void progress(int done, int total, const std::string &note) const
            {
                J::Value v = J::Value::makeObject();
                v.set("progress", J::Value::makeNumber(done));
                v.set("total", J::Value::makeNumber(total));
                v.set("note", J::Value::makeString(note));
                event(v);
            }
            bool fail(const std::string &code, const std::string &message)
            {
                out.ok = false;
                out.code = code;
                out.message = message;
                J::Value v = J::Value::makeObject();
                v.set("error", J::Value::makeString(code));
                v.set("message", J::Value::makeString(message));
                event(v);
                return false;
            }
        };

        std::string megabytes(uintmax_t bytes)
        {
            char buf[32];
            std::snprintf(buf, sizeof buf, "%.1f MB", double(bytes) / (1024.0 * 1024.0));
            return buf;
        }

        // runs a program to its end; its output lines go to `lines` (and the log). Cancel kills it. `watch`: called about
        // every 200 ms (progress)
        int runProgram(const Run &run, const std::vector<std::string> &argv, const fs::path &cwd, std::vector<std::string> &lines,
                       const std::function<bool()> &watch = {}, bool noGitPrompt = false)
        {
            Process p;
            Process::Options options;
            options.cwd = cwd;
            if (noGitPrompt)
                options.env = {{"GIT_TERMINAL_PROMPT", "0"}};
            std::string error;
            if (!p.start(argv, options, error))
            {
                lines.push_back(error);
                return 127;
            }
            auto drain = [&] {
                for (std::string &l : p.takeLines())
                {
                    run.say(l);
                    lines.push_back(std::move(l));
                }
            };
            while (p.running())
            {
                drain();
                if (run.cancelled() || (watch && !watch()))
                {
                    p.kill();
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            const int code = p.wait();
            drain();
            return run.cancelled() ? 130 : code;
        }

        std::string tail(const std::vector<std::string> &lines)
        {
            std::string t;
            for (size_t i = lines.size() > 3 ? lines.size() - 3 : 0; i < lines.size(); ++i)
                t += (t.empty() ? "" : " | ") + lines[i];
            return t;
        }

        // GET `url` to `out`, following redirects by hand so each hop is checked (https; GitHub's hosts only)
        bool download(Run &run, const std::string &firstUrl, const fs::path &out, const std::string &what, uintmax_t limit = kMaxDownload)
        {
            std::string url = firstUrl;
            const fs::path headers = fs::path(out).concat(".headers");
            for (int hop = 0; hop < 6; ++hop)
            {
                const bool allowed = hop == 0 ? update::downloadUrlAllowed(url) : update::redirectTargetAllowed(url);
                if (!allowed)
                    return run.fail("update_unsafe", "refusing to download from " + url.substr(0, 120));
                std::error_code ec;
                fs::remove(out, ec);
                std::vector<std::string> argv = {"curl", "-q", "-sS", "--max-filesize", std::to_string(limit), "--proto", update::testApiActive() ? "=https,http" : "=https", "--max-time", "1200",
                                                 "--connect-timeout", "20", "-A", update::kUserAgent, "-H", "Accept: application/vnd.github+json",
                                                 "-D", pathText(headers), "-o", pathText(out), url};
                std::vector<std::string> lines;
                bool tooBig = false;
                const int code = runProgram(run, argv, run.request->root.parent_path(), lines, [&] {
                    std::error_code e;
                    const uintmax_t size = fs::exists(out, e) ? fs::file_size(out, e) : 0;
                    run.progress(0, 0, what + " " + megabytes(size));
                    if (!e && size > limit)
                        tooBig = true;
                    return !tooBig;
                });
                if (run.cancelled())
                {
                    run.out.cancelled = true;
                    return run.fail("cancelled", "stopped");
                }
                const auto finalSize = fs::file_size(out, ec);
                if (tooBig || code == 63 || (!ec && finalSize > limit))
                    return run.fail("update_download", "the download is larger than a source archive can be");
                if (code != 0)
                    return run.fail("update_download", "curl failed (" + std::to_string(code) + "): " + tail(lines));
                const std::string head = core::readFile(headers);
                const int status = update::headerStatus(head);
                if (status >= 300 && status < 400)
                {
                    url = update::redirectLocation(head);
                    if (url.empty())
                        return run.fail("update_download", "a redirect without a place to go");
                    continue;
                }
                if (status == 200)
                {
                    fs::remove(headers, ec);
                    return true;
                }
                if (status == 403 || status == 429)
                    return run.fail("update_download", "GitHub is limiting requests (" + std::to_string(status) + "): try again later");
                if (status == 404)
                    return run.fail("update_download", "GitHub has no source archive for this release (404)");
                return run.fail("update_download", "the server answered " + std::to_string(status));
            }
            return run.fail("update_download", "too many redirects");
        }
        bool approvedAsset(const SourceAsset &asset)
        {
            return asset.bytes > 0 && asset.bytes <= kMaxDownload && update::validArchiveDigest(asset.sha256) &&
                   update::downloadUrlAllowed(asset.url);
        }

        bool stagedProjectMatches(const fs::path &staged, const Request &request)
        {
            if (request.projectId.empty() || request.projectRepo.empty() ||
                !std::all_of(request.projectId.begin(), request.projectId.end(), [](char c) { return c >= 'a' && c <= 'z'; }))
                return false;
            const fs::path tools = staged / "tools";
            const fs::path games = tools / "games";
            const fs::path descriptor = games / (request.projectId + ".json");
            std::error_code ec;
            if (!fs::is_directory(fs::symlink_status(tools, ec)) || ec ||
                !fs::is_directory(fs::symlink_status(games, ec)) || ec ||
                !fs::is_regular_file(fs::symlink_status(descriptor, ec)) || ec ||
                fs::file_size(descriptor, ec) > 128 * 1024 || ec)
                return false;
            J::Value game;
            std::string error;
            if (!J::parse(core::readFile(descriptor), game, error) || !game.isObject() || game.string("id") != request.projectId)
                return false;
            // A configured fork may retain the upstream descriptor or name its
            // own repository. Both still have to identify the same project.
            const std::string repo = game.string("repository");
            return repo == request.projectRepo || repo == update::repoSlug();
        }

        fs::path sourceCacheRecord(const fs::path &cache)
        {
            fs::path record = cache;
            record += ".verified";
            return record;
        }

        std::string sourceCacheContents(const std::string &repo, const std::string &hash, uintmax_t bytes)
        {
            return repo + "\n" + hash + "\n" + std::to_string(bytes) + "\n";
        }

        bool ownedCachedSource(const fs::path &cache, const std::string &repo, std::string &hash, uintmax_t &bytes)
        {
            std::error_code ec;
            const auto record = sourceCacheRecord(cache);
            if (!fs::is_directory(fs::symlink_status(cache.parent_path(), ec)) || ec ||
                !fs::is_regular_file(fs::symlink_status(cache, ec)) || ec ||
                !fs::is_regular_file(fs::symlink_status(record, ec)) || ec ||
                fs::file_size(record, ec) > 256 || ec)
                return false;
            const std::string contents = core::readFile(record);
            if (!sa_util::startsWith(contents, repo + "\n"))
                return false;
            bytes = fs::file_size(cache, ec);
            return !ec && bytes && bytes <= kMaxDownload && update::sha256File(cache, hash) &&
                   contents == sourceCacheContents(repo, hash, bytes);
        }

        std::optional<ApprovedSourceTransfer> pinnedReleaseDelta(const Request &request, const std::string &fullUrl,
                                                                  const std::string &fullHash, const fs::path &cache)
        {
            const auto &release = request.release;
            const std::string repo = update::repoSlug();
            if (release.fromMain || release.assets.empty() || !update::validArchiveDigest(fullHash) ||
                request.projectRepo != repo || request.projectId.empty())
                return std::nullopt;

            uintmax_t baseBytes = 0;
            std::string baseHash;
            if (!ownedCachedSource(cache, repo, baseHash, baseBytes))
                return std::nullopt;
            const std::string target = "-" + sa_util::lower(fullHash) + "-";
            const std::string origin = update::testApiActive() ? update::apiOrigin() + "/repos/" : update::kPageHost;
            const std::string assetDir = origin + repo + "/releases/download/" + release.tag + "/";
            constexpr std::string_view prefix = "source-";
            constexpr std::string_view suffix = ".tar.gz.zst";
            std::optional<ApprovedSourceTransfer> best;
            for (const update::Asset &asset : release.assets)
            {
                const std::string_view name = asset.name;
                const size_t targetStart = prefix.size() + 64;
                const size_t lengthStart = targetStart + target.size();
                if (name.size() <= lengthStart + suffix.size() || !sa_util::startsWith(name, prefix) || !sa_util::endsWith(name, suffix) ||
                    name.substr(targetStart, target.size()) != target || asset.url != assetDir + asset.name ||
                    !update::downloadUrlAllowed(asset.url) || asset.size <= 0 || !sa_util::startsWith(asset.digest, "sha256:"))
                    continue;
                const std::string patchHash = asset.digest.substr(7);
                const auto length = name.substr(lengthStart, name.size() - lengthStart - suffix.size());
                uintmax_t fullBytes = 0;
                const auto parsed = std::from_chars(length.data(), length.data() + length.size(), fullBytes);
                if (parsed.ec != std::errc{} || parsed.ptr != length.data() + length.size() || length.front() == '0' ||
                    fullBytes > kMaxDownload || static_cast<uintmax_t>(asset.size) >= fullBytes || !update::validArchiveDigest(patchHash))
                    continue;
                if (name.substr(prefix.size(), 64) != baseHash)
                    continue;
                if (!best || static_cast<uintmax_t>(asset.size) < best->delta->patch.bytes)
                    best = ApprovedSourceTransfer{{fullUrl, fullHash, fullBytes},
                                                  SourceDelta{{asset.url, patchHash, static_cast<uintmax_t>(asset.size)},
                                                              cache, baseHash, baseBytes}};
            }
            return best;
        }

        void retainVerifiedSource(const Run &run, const fs::path &tarball, const fs::path &cache, const std::string &hash)
        {
            std::error_code ec;
            const auto record = sourceCacheRecord(cache);
            const auto status = fs::symlink_status(cache, ec);
            const auto recordStatus = fs::symlink_status(record, ec);
            const bool unoccupied = status.type() == fs::file_type::not_found &&
                                    recordStatus.type() == fs::file_type::not_found;
            std::string oldHash;
            uintmax_t oldBytes = 0;
            const std::string &repo = run.request->projectRepo;
            if (!unoccupied && !ownedCachedSource(cache, repo, oldHash, oldBytes))
            {
                run.say("an existing source cache file is not owned by this updater");
                return;
            }

            const uintmax_t bytes = fs::file_size(tarball, ec);
            const fs::path pending = tarball.parent_path() / "cache-record";
            std::ofstream out(pending, std::ios::binary);
            out << sourceCacheContents(repo, hash, bytes);
            out.close();
            if (!ec && out && fs::is_directory(fs::symlink_status(cache.parent_path(), ec)) && !ec)
            {
                fs::rename(tarball, cache, ec);
                if (!ec)
                {
                    fs::rename(pending, record, ec);
                    if (!ec)
                        return;
                }
            }
            run.say("the verified source archive could not be kept for a later patch");
        }

        bool trySourceDelta(const Run &run, const ApprovedSourceTransfer &transfer, const fs::path &tarball)
        {
            if (!transfer.delta)
                return false;
            const SourceDelta &delta = *transfer.delta;
            if (!approvedAsset(delta.patch) || delta.patch.bytes >= transfer.full.bytes ||
                delta.baseBytes > kMaxDownload ||
                !update::matchesArchive(delta.baseArchive, delta.baseBytes, delta.baseSha256))
                return false;

            const fs::path stage = tarball.parent_path();
            const fs::path base = stage / "base.tar.gz";
            const fs::path patch = stage / "source.zst";
            std::error_code ec;
            if (!fs::copy_file(delta.baseArchive, base, ec) ||
                !update::matchesArchive(base, delta.baseBytes, delta.baseSha256))
                return false;

            std::vector<std::string> lines;
            if (runProgram(run, {"zstd", "--version"}, stage, lines) != 0)
                return false;
            // A patch transport failure is recoverable. Report its detail without
            // sending the task an error event, which would end the update.
            Events patchEvents = *run.events;
            patchEvents.eventPrefix = "Patch: ";
            Run patchRun;
            patchRun.request = run.request;
            patchRun.events = &patchEvents;
            if (!run.request->approvedSource)
            {
                // A release index corroborates independently pinned inputs. Older releases may omit it.
                const Request &request = *run.request;
                const std::string indexName = "disctailor-" + sa_util::lower(delta.baseSha256) + ".json";
                const update::Asset *index = nullptr;
                for (const auto &asset : request.release.assets)
                    if (asset.name == indexName)
                    {
                        if (index)
                            return false;
                        index = &asset;
                    }
                if (index)
                {
                    constexpr uintmax_t maxIndex = 64 * 1024;
                    const std::string origin = update::testApiActive() ? update::apiOrigin() + "/repos/" : update::kPageHost;
                    const std::string expectedUrl = origin + request.projectRepo + "/releases/download/" +
                                                    request.release.tag + "/" + indexName;
                    if (index->url != expectedUrl || !update::downloadUrlAllowed(index->url) ||
                        index->size <= 0 || static_cast<uintmax_t>(index->size) > maxIndex ||
                        !sa_util::startsWith(index->digest, "sha256:"))
                        return false;
                    const std::string indexHash = index->digest.substr(7);
                    const fs::path indexFile = stage / "source-delta-index.json";
                    const auto indexBytes = static_cast<uintmax_t>(index->size);
                    if (!update::validArchiveDigest(indexHash) ||
                        !download(patchRun, index->url, indexFile, "patch index", indexBytes) ||
                        !update::matchesArchive(indexFile, indexBytes, indexHash))
                        return false;

                    J::Value value;
                    std::string error;
                    const auto exactFields = [](const J::Value *object, std::initializer_list<std::string_view> fields) {
                        if (!object || !object->isObject() || object->obj.size() != fields.size())
                            return false;
                        return std::all_of(fields.begin(), fields.end(), [&](std::string_view field) {
                            return std::count_if(object->obj.begin(), object->obj.end(),
                                                 [&](const J::Member &m) { return m.first == field; }) == 1;
                        });
                    };
                    if (!J::parse(core::readFile(indexFile), value, error) ||
                        !exactFields(&value, {"schema", "project", "repository", "version", "base", "full", "delta"}))
                        return false;

                    const J::Value *baseRecord = value.find("base"), *fullRecord = value.find("full");
                    const J::Value *patchRecord = value.find("delta");
                    const auto installed = update::installedVersion(request.installedVersion);
                    const std::string baseHash = sa_util::lower(delta.baseSha256), fullHash = sa_util::lower(transfer.full.sha256);
                    const std::string patchName = "source-" + baseHash + "-" + fullHash + "-" +
                                                  std::to_string(transfer.full.bytes) + ".tar.gz.zst";
                    if (value.number("schema", -1) != 1 || value.string("project") != request.projectId ||
                        value.string("repository") != request.projectRepo ||
                        value.string("version") != request.release.version.text ||
                        !installed.ok || !exactFields(baseRecord, {"version", "bytes", "sha256"}) ||
                        baseRecord->string("version") != installed.text ||
                        baseRecord->number("bytes", -1) != static_cast<double>(delta.baseBytes) ||
                        baseRecord->string("sha256") != baseHash ||
                        !exactFields(fullRecord, {"name", "bytes", "sha256"}) ||
                        fullRecord->number("bytes", -1) != static_cast<double>(transfer.full.bytes) ||
                        fullRecord->string("sha256") != fullHash ||
                        !exactFields(patchRecord, {"algorithm", "name", "bytes", "sha256"}) ||
                        patchRecord->string("algorithm") != "zstd-patch-from" || patchRecord->string("name") != patchName ||
                        patchRecord->number("bytes", -1) != static_cast<double>(delta.patch.bytes) ||
                        patchRecord->string("sha256") != sa_util::lower(delta.patch.sha256))
                        return false;

                    // GitHub's generated full tarball is fetched by a pinned ref, not by the publisher's local filename.
                    const std::string fullName = fullRecord->string("name");
                    constexpr std::string_view alnum = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
                    if (fullName.size() > 220 || !fullName.ends_with(".tar.gz") || fullName.find("..") != std::string::npos ||
                        fullName.find_first_of(alnum) != 0 ||
                        fullName.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") != std::string::npos)
                        return false;
                }
            }
            if (!download(patchRun, delta.patch.url, patch, "patch", delta.patch.bytes) ||
                !update::matchesArchive(patch, delta.patch.bytes, delta.patch.sha256))
                return false;

            lines.clear();
            const int code = runProgram(run, {"zstd", "-d", "-q", "--patch-from=" + pathText(base),
                                              "-o", pathText(tarball), "--", pathText(patch)}, stage, lines, [&] {
                std::error_code sizeError;
                const auto size = fs::file_size(tarball, sizeError);
                return sizeError || size <= transfer.full.bytes;
            });
            return code == 0 && update::matchesArchive(tarball, transfer.full.bytes, transfer.full.sha256);
        }

        bool acquireApprovedSource(Run &run, const ApprovedSourceTransfer &transfer, const fs::path &tarball)
        {
            if (!approvedAsset(transfer.full))
                return run.fail("update_unsafe", "the approved source record has no usable full archive");
            if (trySourceDelta(run, transfer, tarball))
            {
                run.say("the reconstructed archive matches the approved length and SHA-256");
                return true;
            }
            if (run.cancelled())
            {
                run.out.cancelled = true;
                return run.fail("cancelled", "stopped");
            }
            if (transfer.delta)
                run.say("the patch could not be used, downloading the full archive");
            if (!download(run, transfer.full.url, tarball, "full download", transfer.full.bytes))
                return false;
            if (!update::matchesArchive(tarball, transfer.full.bytes, transfer.full.sha256))
                return run.fail("update_hash_mismatch", "the full archive does not match the approved length and SHA-256");
            return true;
        }
    }

    update::InstallFacts gatherFacts(const fs::path &root, bool bundledApp, const Events &events)
    {
        update::InstallFacts f;
        f.bundledApp = bundledApp;
        auto canWrite = [](const fs::path &dir) {
            std::error_code ec;
            const fs::path probe = dir / ".sa-write-test";
            {
                std::ofstream o(probe, std::ios::binary | std::ios::trunc);
                if (!o)
                    return false;
                o << "x";
            }
            fs::remove(probe, ec);
            return true;
        };
        f.writable = canWrite(root) && canWrite(root.parent_path());
        std::error_code ec;
        f.isGit = fs::exists(root / ".git", ec);
        if (!f.isGit)
            return f;
        Run run;
        Request none;
        none.root = root;
        run.request = &none;
        Events quiet = events;
        quiet.line = nullptr; // the answers are read here, not logged
        run.events = &quiet;
        auto git = [&](std::vector<std::string> args, std::vector<std::string> &lines) {
            std::vector<std::string> argv = {"git", "-C", pathText(root)};
            argv.insert(argv.end(), args.begin(), args.end());
            return runProgram(run, argv, root, lines, {}, true);
        };
        std::vector<std::string> lines;
        f.gitAvailable = git({"--version"}, lines) == 0;
        if (!f.gitAvailable)
            return f;
        lines.clear();
        if (git({"remote", "get-url", "origin"}, lines) == 0 && !lines.empty())
            f.originPinned = update::originMatchesRepo(lines[0]);
        lines.clear();
        if (git({"status", "--porcelain", "--untracked-files=no"}, lines) == 0)
        {
            std::string all;
            for (const std::string &l : lines)
                all += l + "\n";
            f.gitClean = update::gitStatusClean(all);
        }
        lines.clear();
        if (git({"rev-parse", "--abbrev-ref", "HEAD"}, lines) == 0 && !lines.empty() && lines[0] != "HEAD")
            f.branch = lines[0];
        return f;
    }

    Outcome apply(const Request &request, const Events &events)
    {
        // a failed or stopped update leaves no staging folder behind (its unpacked copy is a download, nothing of the player's)
        struct Tidy
        {
            fs::path folder;
            bool keep = false;
            ~Tidy()
            {
                std::error_code ec;
                if (!keep)
                    fs::remove_all(folder, ec);
            }
        };
        Run run;
        run.request = &request;
        run.events = &events;
        const Texts &t = request.texts;
        const fs::path &root = request.root;
        run.out.from = request.installedVersion;
        run.out.to = request.release.fromMain ? request.release.commit.substr(0, 7) : request.release.version.text;

        run.stage("check", t.check);
        // [sa] A migration is a page link, never a source replacement, including git installs.
        if (request.release.manualMove)
        {
            run.fail("update_blocked", "DiscTailor requires a separate download");
            return run.out;
        }
        if (!request.toolchainOk)
        {
            run.fail("update_no_toolchain", "the build tools are missing: the doctor's compiler check failed");
            return run.out;
        }
        if (request.method.method == update::Method::Unsupported)
        {
            run.fail("update_blocked", "this install cannot be updated from here (reason " + std::to_string(int(request.method.why)) + ")");
            return run.out;
        }
        const std::string ref = request.release.fromMain ? request.release.commit : request.release.tag;

        // ---- a git checkout: fast-forward it ----
        if (request.approvedSource && (request.method.method != update::Method::Tarball ||
                                       request.release.fromMain || !request.release.version.ok))
        {
            run.fail("update_unsafe", "an approved source transfer needs a versioned source archive install");
            return run.out;
        }
        if (request.method.method == update::Method::Git)
        {
            run.stage("git", t.git);
            const auto steps = update::gitSteps(request.channel, ref);
            if (steps.empty())
            {
                run.fail("update_unsafe", "the release name is not a plain tag name");
                return run.out;
            }
            for (const auto &step : steps)
            {
                std::vector<std::string> argv = {"git", "-C", pathText(root)};
                argv.insert(argv.end(), step.begin(), step.end());
                std::vector<std::string> lines;
                const int code = runProgram(run, argv, root, lines, {}, true);
                if (run.cancelled())
                {
                    run.out.cancelled = true;
                    run.fail("cancelled", "stopped");
                    return run.out;
                }
                if (code != 0)
                {
                    run.fail("update_git", "git " + step[0] + " failed (" + std::to_string(code) + "): " + tail(lines));
                    return run.out;
                }
            }
            run.out.ok = run.out.handoff = true;
            run.stage("restart", t.restart);
            return run.out;
        }

        // ---- the tarball ----
        std::error_code ec;
        if (const fs::space_info space = fs::space(root.parent_path(), ec); !ec && space.available < kNeedFree)
        {
            run.fail("disk_full", "less than 600 MB free next to the install");
            return run.out;
        }
        const fs::path stageBase = update::stagingDir(root), prev = update::prevDir(root);
        if (!core::endsWith(stageBase.filename().string(), ".update") || !core::endsWith(prev.filename().string(), ".prev"))
        {
            run.fail("update_unsafe", "the install folder has no usable name");
            return run.out;
        }
        const fs::path cacheDir = update::updateCacheDir(root);
        const fs::path sourceCache = cacheDir / "source.tar.gz";
        if (!update::prepareUpdateCache(cacheDir))
        {
            run.fail("update_swap", "the update cache folder is not usable");
            return run.out;
        }
        const sa_util::playtime::MetadataLock lock(cacheDir);
        if (!lock)
        {
            run.fail("update_swap", "another update may be in progress for this install");
            return run.out;
        }
        const auto priorStatus = fs::symlink_status(prev, ec);
        const bool hasPrevious = fs::exists(priorStatus);
        if (update::journalState(prev) == "swapping")
        {
            run.fail("update_swap", "the interrupted update must be restored before starting another");
            return run.out;
        }
        if ((ec && ec != std::errc::no_such_file_or_directory) || (hasPrevious && !update::ownedPreviousSwap(prev)))
        {
            run.fail("update_swap", "the existing previous-version folder is not owned by this updater");
            return run.out;
        }

        fs::path staging;
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        for (unsigned attempt = 0; attempt < 32; ++attempt)
        {
            staging = stageBase;
            staging += "-" + std::to_string(tick) + "-" + std::to_string(attempt);
            if (fs::create_directory(staging, ec))
                break;
            staging.clear();
            if (ec && ec != std::errc::file_exists)
                break;
        }
        if (staging.empty())
        {
            run.fail("update_swap", "cannot create a separate staging folder next to the install");
            return run.out;
        }
        Tidy tidy{staging};
        fs::create_directory(staging / "tree", ec);
        if (ec)
        {
            run.fail("update_swap", "cannot make " + pathText(staging) + ": " + ec.message());
            return run.out;
        }
        const fs::path tarball = staging / "source.tar.gz";

        // the hash the release lists: its notes, else its .sha256 asset (a tiny download of its own)
        run.stage("download", t.download);
        std::string verifiedHash;
        const bool projectFeed = !request.projectRepo.empty() && request.projectRepo == update::repoSlug();
        if (request.approvedSource)
        {
            if (!acquireApprovedSource(run, *request.approvedSource, tarball))
                return run.out;
            run.stage("verify", t.verify);
            verifiedHash = sa_util::lower(request.approvedSource->full.sha256);
        }
        else
        {
            std::string expected = update::hashFromNotes(request.release.rawNotes);
            if (expected.empty() && !request.release.fromMain)
                if (const update::Asset *side = update::sidecarAsset(request.release))
                {
                    const fs::path file = staging / "source.sha256";
                    if (!download(run, side->url, file, "checksum", 64 * 1024))
                        return run.out;
                    expected = update::hashFromSidecar(core::readFile(file));
                    if (expected.empty())
                        run.say("the .sha256 asset holds no SHA-256");
                }
            if (expected.empty() && !request.allowUnverified)
            {
                run.fail("update_unverified", "the release lists no SHA-256 and the download was not confirmed without one");
                return run.out;
            }

            const std::string url = update::tarballUrl(ref);
            if (url.empty())
            {
                run.fail("update_unsafe", "the release name is not a plain tag name");
                return run.out;
            }
            const auto delta = pinnedReleaseDelta(request, url, expected, sourceCache);
            const bool reconstructed = delta && trySourceDelta(run, *delta, tarball);
            if (!reconstructed)
            {
                if (run.cancelled())
                {
                    run.out.cancelled = true;
                    run.fail("cancelled", "stopped");
                    return run.out;
                }
                if (delta)
                    run.say("the patch could not be used, downloading the full archive");
                if (!download(run, url, tarball, "full download"))
                    return run.out;
            }

            run.stage("verify", t.verify);
            std::string actual;
            if (!update::sha256File(tarball, actual))
            {
                run.fail("update_download", "the download cannot be read back");
                return run.out;
            }
            run.say("sha256 " + actual);
            switch (update::checkHash(expected, actual))
            {
            case update::HashCheck::Match:
                run.say("the SHA-256 matches the release's");
                verifiedHash = actual;
                break;
            case update::HashCheck::Unlisted: run.say("the release lists no SHA-256: installing unverified, as the player confirmed"); break;
            case update::HashCheck::Mismatch:
                fs::remove_all(staging, ec);
                run.fail("update_hash_mismatch", "the download's SHA-256 is " + actual + ", the release says " + expected);
                return run.out;
            }
        }

        run.stage("unpack", t.unpack);
        {
            std::vector<std::string> lines;
            if (runProgram(run, {"tar", "-tzf", pathText(tarball)}, staging, lines) != 0)
            {
                if (run.cancelled())
                {
                    run.out.cancelled = true;
                    run.fail("cancelled", "stopped");
                    return run.out;
                }
                run.fail("update_unsafe", "the download is not a readable archive: " + tail(lines));
                return run.out;
            }
            const update::TarCheck check = update::checkTarEntries(lines);
            if (!check.ok)
            {
                fs::remove_all(staging, ec);
                run.fail("update_unsafe", "the archive is not safe to unpack: " + check.problem);
                return run.out;
            }
            std::vector<std::string> unpackLines;
            if (runProgram(run, {"tar", "-xzf", pathText(tarball), "-C", pathText(staging / "tree"), "--no-same-owner"}, staging, unpackLines) != 0)
            {
                if (run.cancelled())
                {
                    run.out.cancelled = true;
                    run.fail("cancelled", "stopped");
                    return run.out;
                }
                run.fail("update_unsafe", "the archive did not unpack: " + tail(unpackLines));
                return run.out;
            }
            const fs::path tree = staging / "tree" / check.root;
            const update::Version expectVersion = request.release.fromMain ? update::Version{} : request.release.version;
            if (const std::string problem = update::checkStaged(tree, expectVersion); !problem.empty())
            {
                fs::remove_all(staging, ec);
                run.fail("update_unsafe", problem);
                return run.out;
            }
            const bool projectBound = !verifiedHash.empty() && projectFeed && !request.release.fromMain;
            if (!stagedProjectMatches(tree, request))
            {
                run.fail("update_unsafe", "the staged source does not match this launcher's project descriptor");
                return run.out;
            }
            // the commit this source is: GitHub names the folder <owner>-<repo>-<short sha>
            std::string commit = update::commitFromRootFolder(check.root);
            if (commit.empty() && request.release.fromMain)
                commit = request.release.commit.substr(0, 7);
            if (!commit.empty())
            {
                const fs::path stamp = tree / update::kCommitFile;
                fs::remove(stamp, ec);
                if (!ec)
                {
                    std::ofstream c(stamp, std::ios::binary | std::ios::trunc);
                    c << commit << "\n";
                    c.close();
                    if (!c)
                    {
                        run.fail("update_swap", "cannot write the staged source commit stamp");
                        return run.out;
                    }
                }
                else
                {
                    run.fail("update_swap", "cannot prepare the staged source commit stamp: " + ec.message());
                    return run.out;
                }
            }

            // ---- the swap ----
            run.stage("swap", t.swap);
            const update::Plan plan = update::planSwap(root, tree, request.playerPaths);
            if (!plan.ok)
            {
                fs::remove_all(staging, ec);
                run.fail("update_swap", plan.error);
                return run.out;
            }
            for (const std::string &s : plan.skippedNew)
                run.say("not installed (it is yours, or generated): " + s);
            if (run.cancelled())
            {
                run.out.cancelled = true;
                run.fail("cancelled", "stopped");
                return run.out;
            }
            const fs::path retired = staging / "previous";
            if (hasPrevious)
            {
                fs::rename(prev, retired, ec);
                if (ec)
                {
                    run.fail("update_swap", "could not park the previous backup: " + ec.message());
                    return run.out;
                }
                tidy.keep = true;
            }
            std::string error;
            if (!update::applySwap(plan, root, tree, prev, request.installedVersion, run.out.to, error))
            {
                if (hasPrevious)
                {
                    const auto current = fs::symlink_status(prev, ec);
                    if (current.type() == fs::file_type::not_found)
                        fs::rename(retired, prev, ec);
                    if (!ec && current.type() == fs::file_type::not_found)
                        tidy.keep = false;
                    else
                        error += "; earlier backup retained at " + pathText(retired);
                }
                run.fail("update_swap", error);
                return run.out;
            }
            if (projectBound)
                retainVerifiedSource(run, tarball, sourceCache, verifiedHash);
            tidy.keep = false;
            run.out.prev = prev;
        }
        run.out.ok = run.out.handoff = true;
        run.stage("restart", t.restart);
        return run.out;
    }
}
