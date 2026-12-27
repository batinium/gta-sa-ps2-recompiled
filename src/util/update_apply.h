// What "Update" does, once for every launcher that updates itself (docs/LAUNCHER.md, "Updating from GitHub"): the rules
// that decide whether a download is trusted and how the new source replaces the old one. The game is never shipped, so an
// update is: download the tagged source tarball, check its SHA-256 when the release lists one, unpack it next to the
// install, swap the source tree, rebuild on the player's machine.
//
// This file holds the decisions and the file moves, with no network and no process of its own: the caller (the launcher's
// model/tasks_update.cpp) runs curl, tar and git and hands the answers here, so tests/update runs on canned data and temp
// folders.
//
//   * where to download from: api.github.com / github.com only, https only, the repository pinned (update::repoSlug)
//   * the hash: SHA-256, read from a "sha256:" line in the release notes or a .sha256 asset (docs/RELEASING.md)
//   * the tarball's entries, checked before anything is unpacked
//   * what an update never touches (protectedPath): the player's disc, game pack, mods, saves, settings, deps/, build
//     outputs and .git
//   * the swap: the old source is parked in <install>.prev (kept until the player drops it), the new one moved in, one
//     journal that rollback() reads; a failure half way puts everything back
//   * which way to update (git fast-forward on a clean checkout of the project, else the tarball)
//
// Header + update_apply.cpp: standard C++ and update_check.h only.
#pragma once

#include "util/sha256.h" // sha256Hex: the one SHA-256
#include "util/update_check.h"

#include <filesystem>
#include <string>
#include <vector>

namespace update
{
    // --- the hash ------------------------------------------------------------------------------------------------
    using sa_util::sha256Hex;                                              // lower case, 64 digits (src/util/sha256.h)
    bool sha256File(const std::filesystem::path &file, std::string &hex); // streams the file
    // The expected SHA-256 of the source tarball, from the release notes (markdown): a line like
    //     sha256: 0123...cdef            or    - SHA256 (source tarball): `0123...cdef`  [name]
    // `fileName` empty: the line must name no file (or "source"), and one that says "source" wins. A bare line whose digest another
    // line gives to a file (GTA Stories' APK, for its phone app) is that file's. A named one must match `fileName`. "" when none.
    std::string hashFromNotes(const std::string &markdown, const std::string &fileName = "");
    // a .sha256 file's text: "<hex>  name" or "SHA256 (name) = <hex>" -> the hex, else ""
    std::string hashFromSidecar(const std::string &text);
    // the .sha256 asset of a release that names the source tarball (name holds "source" or "tarball"; the only .sha256
    // asset counts too), only when its URL passes downloadUrlAllowed; nullptr when none
    const Asset *sidecarAsset(const Release &r);
    enum class HashCheck
    {
        Match,
        Mismatch,
        Unlisted, // the release lists no hash: the caller warns and asks the player
    };
    HashCheck checkHash(const std::string &expectedHex, const std::string &actualHex);

    // Match the exact length and SHA-256 of a regular staged or local base file.
    bool matchesArchive(const std::filesystem::path &file, uintmax_t bytes, const std::string &sha256);
    bool validArchiveDigest(const std::string &sha256);

    // --- where from ----------------------------------------------------------------------------------------------
    // https://api.github.com/repos/<owner>/<repo>/tarball/<ref> for a tag ("v1.2.3") or "main"; "" when `ref` is not a
    // plain name ([A-Za-z0-9._-], not starting with - or ., no "..", at most 100 characters)
    std::string tarballUrl(const std::string &ref, const std::string &repo = "");
    // the first URL of a download: https, host api.github.com (path /repos/<repo>/...) or github.com / codeload.github.com
    // (path /<repo>/...), the pinned repository, no user name, no port, no spaces or quotes
    bool downloadUrlAllowed(const std::string &url, const std::string &repo = "");
    // where a redirect may lead: https, github.com / codeload.github.com / api.github.com or *.githubusercontent.com
    bool redirectTargetAllowed(const std::string &url);
    // the Location of a 3xx answer from `curl -D` header text (the last response block); "" when none
    std::string redirectLocation(const std::string &headerText);
    // the HTTP status of the last response block of `curl -D` header text (0 when none)
    int headerStatus(const std::string &headerText);

    // --- the archive ---------------------------------------------------------------------------------------------
    struct TarCheck
    {
        bool ok = false;
        std::string root;    // the one top-level folder ("batinium-gta-sa-ps2-recompiled-1a2b3c4")
        std::string problem; // one line when !ok
    };
    // the entry names `tar -tzf` printed: no absolute path, no "..", no drive letter, one top-level folder, not empty
    TarCheck checkTarEntries(const std::vector<std::string> &entries);
    // GitHub names the folder "<owner>-<repo>-<short sha>": the sha (7 to 40 hex digits), else ""
    std::string commitFromRootFolder(const std::string &folderName);
    inline constexpr const char *kCommitFile = ".sa-source-commit"; // written into the new tree: the commit it was made from
    inline constexpr const char *kJournalFile = ".sa-update-journal.json";

    // --- what an update never touches ------------------------------------------------------------------------------
    // `rel`: a path under the install folder, with / (a leading "./" is ignored). True for the player's data and builds:
    // build/, deps/, .git, the launcher's own app, sa.ini, launcher.ini, the disc and game pack files (*.iso, *.sapack ...),
    // memory cards, mods/, saves, logs, signing keys, and the parallel-gs checkout (a submodule, which GitHub's tarballs omit).
    bool protectedPath(const std::string &rel);
    // the same list as text, for the docs and a test
    std::vector<std::string> protectedTopLevel();

    // --- the swap ---------------------------------------------------------------------------------------------------
    struct Op
    {
        enum Kind
        {
            Park,    // the old entry goes to <install>.prev/<rel>
            Install, // the new entry goes from the staging folder into <install>/<rel>
        } kind = Park;
        std::string rel;
    };
    struct Plan
    {
        bool ok = false;
        std::string error;
        std::vector<Op> ops;                  // all the parks, then all the installs
        std::vector<std::string> skippedNew;  // entries of the new tree that are protected: not installed
        std::vector<std::string> localRoots;  // configured player data and build paths relative to the install
    };
    std::filesystem::path stagingDir(const std::filesystem::path &install); // <install>.update (a sibling)
    std::filesystem::path updateCacheDir(const std::filesystem::path &install); // verified source archive and the updater lock
    bool prepareUpdateCache(const std::filesystem::path &cache);
    std::filesystem::path prevDir(const std::filesystem::path &install);    // <install>.prev (a sibling)
    // `staged`: the unpacked tree (the folder inside the tarball's root). The old tree is only read.
    Plan planSwap(const std::filesystem::path &install, const std::filesystem::path &staged,
                  const std::vector<std::filesystem::path> &playerPaths = std::vector<std::filesystem::path>());
    // Does the new tree look like this project and is it the release asked for? `expected` not ok: only the shape is checked.
    // Also refuses a symlink that points outside the tree. "" when fine, else one line.
    std::string checkStaged(const std::filesystem::path &staged, const Version &expected);
    // Runs the plan: parks into `prev` (which must not exist), installs from `staged`, writes `prev`/kJournalFile. A failure
    // undoes what was done and returns false with `error`; nothing of the player's data is moved either way.
    bool applySwap(const Plan &plan, const std::filesystem::path &install, const std::filesystem::path &staged,
                   const std::filesystem::path &prev, const std::string &fromVersion, const std::string &toVersion, std::string &error);
    // Puts the parked tree back (what the journal lists), removing the new one. False with `error` when there is nothing to roll back.
    bool rollbackSwap(const std::filesystem::path &install, const std::filesystem::path &prev, std::string &error);
    // "swapping" (the swap did not finish: the launcher was closed or the power went), "swapped", or "" (no journal)
    std::string journalState(const std::filesystem::path &prev);
    // Confirm that a completed backup contains only paths recorded by its journal.
    bool ownedPreviousSwap(const std::filesystem::path &prev);
    // the journal's "from" version ("" when there is none): what rollback would return to
    std::string journalFromVersion(const std::filesystem::path &prev);

    // --- which way ---------------------------------------------------------------------------------------------------
    struct InstallFacts
    {
        bool bundledApp = false;     // the launcher's app carries its own source (a dmg / a bundled folder): it is replaced by a new release
        bool writable = true;        // the install folder and its parent can be written
        bool isGit = false;          // the install has a .git
        bool gitAvailable = false;   // a git program runs
        bool gitClean = false;       // `git status --porcelain --untracked-files=no` printed nothing
        bool originPinned = false;   // `origin` is this project's repository (originMatchesRepo)
        std::string branch;          // the checked-out branch ("" detached)
    };
    enum class Method
    {
        Tarball,
        Git,
        Unsupported,
    };
    enum class Why
    {
        None,
        BundledApp,     // update by installing the new release of the app
        ReadOnly,       // the install folder is not writable
        GitNoGit,       // a git checkout, but no git program
        GitDirty,       // a git checkout with local changes: update it with git yourself
        GitForeign,     // a git checkout whose origin is not this project
        GitBranch,      // Latest main on a branch other than main
    };
    struct MethodChoice
    {
        Method method = Method::Unsupported;
        Why why = Why::None;
    };
    MethodChoice chooseMethod(const InstallFacts &facts, Channel channel);
    // https://github.com/<repo>[.git], git@github.com:<repo>[.git], ssh://git@github.com/<repo>
    bool originMatchesRepo(const std::string &originUrl, const std::string &repo = "");
    // the git commands (arguments after "git -C <install>") that bring a clean checkout to the offer: for a release
    // `fetch origin tag <tag>` + `merge --ff-only refs/tags/<tag>`; for main `pull --ff-only origin main`
    std::vector<std::vector<std::string>> gitSteps(Channel channel, const std::string &tag);
    // The text for each entry of `git status` ("" when nothing is changed): true when the tree is clean
    bool gitStatusClean(const std::string &porcelain);
}
