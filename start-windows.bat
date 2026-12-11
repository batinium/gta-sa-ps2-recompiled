@echo off
rem Builds the launcher from this clone (seconds when nothing changed) and starts it.
rem   start-windows.bat           build the launcher, start it
rem   start-windows.bat pull      git pull first (fast-forward only; a git clone only), then build and start
rem The launcher then builds the game from your own disc; nothing from the game is in this folder.
rem What is missing is offered for installation: Python 3.8+ and git through winget (Windows' own package installer,
rem for your user only where possible); the compiler, CMake and Ninja are downloaded by the build into the build folder.
setlocal
if /i "%~1"=="--help" goto help
if /i "%~1"=="-h" goto help
if /i "%~1"=="/?" goto help
rem A double-clicked window closes the moment this script ends, taking any message with it. So the work runs in a child
rem cmd (/d: without the computer's AutoRun commands) and this window stays open whenever it ends in an error, even one
rem cmd itself stops on. Only a started launcher closes it.
if defined SA_START_CHILD goto main
set "SA_START_CHILD=1"
cmd /d /c call "%~f0" %*
set "RC=%errorlevel%"
if "%RC%"=="0" exit /b 0
echo.
echo Setup stopped (exit code %RC%). The lines above say why.
echo If you report it, include a screenshot or a copy of this window: github.com/batinium/gta-sa-ps2-recompiled/issues
pause
exit /b %RC%

:main
cd /d "%~dp0" || exit /b 1

set "NEED_PY="
where python >nul 2>nul || set "NEED_PY=1"
if not defined NEED_PY python -c "import sys; sys.exit(0 if sys.version_info >= (3, 8) else 1)" >nul 2>nul || set "NEED_PY=1"
if defined NEED_PY (
  call :install "Python 3.12" Python.Python.3.12 "--scope user"
  if errorlevel 1 exit /b 1
  set "PATH=%LOCALAPPDATA%\Programs\Python\Python312;%LOCALAPPDATA%\Programs\Python\Python312\Scripts;%PATH%"
  python -c "import sys; sys.exit(0 if sys.version_info >= (3, 8) else 1)" >nul 2>nul
  if errorlevel 1 (
    echo Python was installed, but this window cannot see it yet. Close it and run this again.
    exit /b 1
  )
)

rem git is only needed when the libraries are not bundled in deps\ (a release bundles them)
where git >nul 2>nul
if errorlevel 1 if not exist "%~dp0deps\" (
  call :install "Git" Git.Git ""
  if not errorlevel 1 set "PATH=%ProgramFiles%\Git\cmd;%PATH%"
  where git >nul 2>nul || echo [!] git is not visible here: the first build downloads the libraries with it. Get it from git-scm.com, then run this again.
)

set "HERE=%~dp0"
if not "%HERE:~100,1%"=="" echo [!] This folder's path is long: move the clone to something like C:\sa (Windows stops at 260 characters when it builds).
if /i "%~1"=="pull" (
  if not exist "%~dp0.git" (echo This folder is not a git clone, so there is nothing to pull: update it from the launcher ^(Settings ^> Updates^). & exit /b 1)
  git pull --ff-only || (echo git pull failed: fix that first. & exit /b 1)
)
rem a person starting the game never waits in the dev build queue (tools/slots.py)
set SA_NO_SLOT=1
echo --- checking this computer (nothing is changed) ---
python tools\doctor.py
echo --- building the launcher ---
python tools\build.py --launcher || (echo The launcher did not build: see the output above and build\build_launcher.log. & exit /b 1)
if not exist "%~dp0GTASALauncher.exe" (echo The launcher was built but GTASALauncher.exe is not in this folder. & exit /b 1)
start "" "%~dp0GTASALauncher.exe"
exit /b 0
:help
echo Usage: start-windows.bat [pull]
echo Checks this computer, builds the launcher from this clone and starts it.
echo   pull   git pull first (fast-forward only; a git clone only)
exit /b 0

rem :install "name" wingetId "extra winget arguments" - asks first, then installs with winget
:install
where winget >nul 2>nul
if errorlevel 1 (
  echo %~1 is not installed, and winget is not available to install it. Get it from the web ^(python.org, git-scm.com^), then run this again.
  exit /b 1
)
echo %~1 is needed and is not installed on this computer.
choice /c YN /n /m "Install it now with winget? [Y/N] "
if errorlevel 2 (
  echo Skipped. Install %~1 yourself, then run this again.
  exit /b 1
)
winget install -e --id %~2 %~3 --accept-package-agreements --accept-source-agreements
if errorlevel 1 (
  echo The installation of %~1 did not finish. Install it yourself, then run this again.
  exit /b 1
)
exit /b 0
