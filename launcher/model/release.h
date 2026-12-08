// What the launcher may carry. The launcher is the project's own code only: it builds the game from the player's
// disc on the player's computer, and nothing that comes from the game - the disc image, SLUS_209.46, the code
// recompiled from it, the files on the disc, saves - may ever be put into the launcher's app bundle or into anything
// made from this repository for others. isGameDerived() is that rule for one path; bundleIsClean() applies it to the
// launcher's own bundle (macOS: GTASALauncher.app); the build checks the bundle the same way after every link
// (cmake/check_bundle.cmake) and the self-test runs both.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace launcher
{
    // a relative or absolute path, '/' or '\\'
    bool isGameDerived(const std::string &path);
    // the same for a file of the project's source the app carries (Resources/source): disc images, executables,
    // generated code and cards only (its folders may be called disc/ or audio/)
    bool isGameDerivedSource(const std::string &path);
    // the folder that is shipped with the launcher: the .app on macOS, else the executable alone
    std::filesystem::path bundleRoot(const std::filesystem::path &exe);
    // every file of the bundle checked; the first few that are not allowed in `offenders`
    bool bundleIsClean(const std::filesystem::path &exe, std::vector<std::string> &offenders);
}
