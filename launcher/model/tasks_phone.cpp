// The phone set's half of tasks.h: what tasks_tools.cpp (the Python tools) defines on the desktop, as nothing. Built
// instead of tasks_tools.cpp when the launcher is configured with LAUNCHER_PHONE_SET (SA_NO_TOOLS). The screens still
// name these calls, but a phone's caps (model/caps.h: runsTools off) never lead to one; each is a no-op so the build
// links without a tool runner. The mods commands are not here: they are in tasks_core.cpp, native.
#include "tasks.h"
#include "core/i18n.h"

namespace launcher
{
    void App::checkToolScripts() {}
    bool App::findPython(std::string &) { return true; }
    bool App::syncBundledSource(std::string &) { return true; }

    // no tools, no check: nothing to wait for
    void App::refresh()
    {
        if (m_doctor)
            return;
        doctor = Json();
        doctorDone = true;
        doctorCached = doctorRunning = false;
    }

    void App::runTool(const std::string &, const std::string &, const std::vector<std::string> &) {}

    // updating from GitHub is the desktop's (tasks_update.cpp): a store updates a phone
    void App::openUpdatePanel() {}
    void App::startUpdateApply() {}
    void App::pollUpdateJob() {}
    bool App::spawnUpdateHandoff(std::string &) { return false; }
    void App::readUpdateNote() {}
    bool App::updatePrevExists() const { return false; }
    std::string App::updatePrevVersion() const { return std::string(); }
    void App::rollbackUpdate() {}
    void App::removeUpdatePrev() {}

    void App::startBuild() {}
    void App::startBuildOf(const core::Title &) {}
    std::vector<std::string> App::titleTool(const char *, const std::vector<std::string> &) const { return {}; }
    std::vector<std::string> App::iosTool(const std::vector<std::string> &) const { return {}; }
    void App::startDlssGet() {}
    void App::startGameCopy(bool, const std::filesystem::path &, const std::vector<const core::Title *> &) {}
    void App::startPrepare(bool) {}
    void App::startPhoneStatus() {}
    void App::startApkBuild() {}
    void App::startSdkSetup(bool) {}
    void App::startPhoneInstall(bool) {}
    void App::startPhoneCopy(const std::filesystem::path &) {}
    void App::startPhoneLog() {}
    void App::startAndroidDoctor() {}
    void App::startAndroidLicences() {}
    void App::startAndroidSetup(bool) {}
    void App::startIosSelect(const std::string &, const std::string &) {}
    void App::startAndroidBuild(bool) {}
    void App::startPhoneOpen() {}
    void App::startPhoneSelect(const std::string &) {}
    void App::startKeyCreate() {}
    void App::startKeyBackup(const std::filesystem::path &) {}
    void App::startIosStatus() {}
    void App::startIosProvision() {}
    void App::startIosFile() {}
    void App::startIosBuild() {}
    void App::startIosInstall() {}
    void App::startIosRun() {}
    bool App::iosAppBuilt() const { return false; }
    void App::startIosPushDisc() {}
    void App::startIosLog() {}
    void App::startMigrate(bool) {}
    void App::startHomeSet(const std::filesystem::path &) {}
    void App::startHomeReset() {}
    void App::startCopyDisc() {}
    void App::startBugReport() {}
    void App::startInstallTools() {}
    // the Saves page runs in C++ here (tasks_saves.cpp): no Python on a phone
    void App::startBackup() { runSavesNative("backup", tr("Backing up your saves"), {"backup"}); }
    void App::startBackupList() { runSavesNative("backup_list", tr("Listing backups"), {"list"}); }
    void App::startRestore(const std::string &name) { runSavesNative("restore", tr("Restoring your saves"), {"restore", name}); }
    void App::startReport(bool, const std::vector<std::string> &) {}
    void App::startTaskTest(const std::string &, const std::string &) {}
    void App::startAndroidPack() {}
    void App::startBuildDirCheck(const std::filesystem::path &) {}
    void App::startBuildDirSet(const std::filesystem::path &) {}
    void App::startRipList() {}
    void App::startRip(const std::string &, const std::filesystem::path &) {}
}
