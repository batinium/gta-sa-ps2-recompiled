@echo off
rem Builds the launcher from this clone (seconds when nothing changed) and starts it.
rem   start-windows.bat           build the launcher, start it
rem   start-windows.bat pull      git pull first (fast-forward only; a git clone only), then build and start
rem   start-windows.bat update    GTA Stories' ...-source.zip folder only: update it to the newest release first
rem   start-windows.bat --no-launch   build, but do not open the launcher (also after pull or update)
rem The same script serves every game; tools\games.py says which one this folder is for (RECOMP_GAME names one when there are several).
rem The launcher then builds the game from your own disc; nothing from the game is in this folder.
rem The release's zip carries Python (python\) and the libraries (bundled\): nothing has to be installed. A git clone without
rem them uses your Python 3.8+, or offers to install it through winget (Windows' own package installer, for your user only).
rem The compiler, CMake and Ninja are downloaded by the build into the build folder. Git is never needed, except for "pull".
setlocal
rem files and names in UTF-8 whatever the code page (a user name in another alphabet)
set "PYTHONUTF8=1"
if /i "%~1"=="--help" goto help
if /i "%~1"=="-h" goto help
if /i "%~1"=="/?" goto help
rem --updated: this script started again by "update" (the new copy of itself). Anything else is a mistake: say so and stop
rem (shift /1 leaves %0, this script's path, alone)
set "DO="
set "NO_LAUNCH="
:nextarg
if "%~1"=="" goto argok
if /i "%~1"=="pull" (set "DO=pull" & shift /1 & goto nextarg)
if /i "%~1"=="update" (set "DO=update" & shift /1 & goto nextarg)
if /i "%~1"=="--updated" (shift /1 & goto nextarg)
if /i "%~1"=="--no-launch" (set "NO_LAUNCH=--no-launch" & shift /1 & goto nextarg)
echo Unknown option: %~1 (see start-windows.bat --help)
exit /b 2
:argok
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
echo If you report it, attach setup-report.txt from this folder if it is there (your user name and home folder are removed; nothing is sent)
echo or a screenshot of this window to the project's page on GitHub: Issues, New issue.
pause
exit /b %RC%

:main
cd /d "%~dp0" || exit /b 1

rem Never write the PATH variable between brackets here: cmd fills it in while it reads the whole block, and a program
rem that put a quoted folder with a bracket there ("C:\Program Files (x86)\AOMEI...") ends the script (issue 4).
rem The carried Python first, by its relative path: no quotes needed whatever this folder is called.
set "PY="
if exist python\python.exe python\python.exe -c "import sys; sys.exit(0 if sys.version_info >= (3, 8) else 1)" >nul 2>nul && set "PY=python\python.exe"
if defined PY goto havepy
if exist python\python.exe echo [!] The Python in this folder does not start ^(an antivirus program may have removed a part^). Looking for an installed one.
set "PY=python"
set "NEED_PY="
where python >nul 2>nul || set "NEED_PY=1"
if not defined NEED_PY python -c "import sys; sys.exit(0 if sys.version_info >= (3, 8) else 1)" >nul 2>nul || set "NEED_PY=1"
if defined NEED_PY (
  call :install "Python 3.12" Python.Python.3.12 "--scope user"
  if errorlevel 1 exit /b 1
  call :add_python
  python -c "import sys; sys.exit(0 if sys.version_info >= (3, 8) else 1)" >nul 2>nul
  if errorlevel 1 (
    echo Python was installed, but this window cannot see it yet. Close it and run this again.
    exit /b 1
  )
)

:havepy
rem names and tools of the game this folder is for: GAME_LAUNCHER, GAME_SCRIPT ... (nothing in them needs quotes)
set "GAME_ID="
for /f "delims=" %%L in ('%PY% -I -X utf8 tools\games.py --batch') do set "%%L"
if not defined GAME_ID (
  echo Part of this folder is missing. Unpack the whole download again.
  exit /b 1
)
rem opened by hand in a folder RecompLauncher set up: the same data folder and build (tools\recomplauncher.py)
if not exist recomplauncher-data.txt goto nolink
if not exist "%~dp0tools\recomplauncher.py" goto nolink
chcp 65001 >nul
for /f "usebackq delims=" %%L in (`%PY% -I -X utf8 tools\recomplauncher.py env --batch`) do set "%%L"
:nolink
if defined GAME_LONG_FOLDER echo [!] This folder's path is long: move the folder to a short path such as C:\%GAME_ID% (Windows stops at 260 characters when it builds).
if "%DO%"=="pull" (
  if not exist "%~dp0.git" (echo This folder is not a git clone, so there is nothing to pull: update it from the launcher ^(Settings ^> Updates^). & exit /b 1)
  git pull --ff-only || (echo git pull failed: fix that first. & exit /b 1)
)
if not "%DO%"=="update" goto updated
if exist "%~dp0.git" (echo This folder is a git clone: update it with: start-windows.bat pull & exit /b 1)
if not defined GAME_UPDATE (echo Update it from the launcher: Settings ^> Updates. & exit /b 1)
%PY% -I -X utf8 %GAME_UPDATE% apply
if errorlevel 1 (
  echo The update did not finish: nothing was changed ^(see above^).
  exit /b 1
)
rem the update may have replaced this file: the new copy builds and starts (no call: this one is not read again)
"%~f0" --updated %NO_LAUNCH%
:updated
rem A current launcher can open immediately. Explicit updates and build-only requests still run below.
if defined DO goto fullsetup
if defined NO_LAUNCH goto fullsetup
%PY% -I -X utf8 tools\start_launcher.py %GAME_ID% >nul 2>nul
if errorlevel 1 goto fullsetup
start "" "%~dp0%GAME_LAUNCHER%.exe"
exit /b 0
:fullsetup
rem libraries in deps\ (a Windows bundle of GTA Stories 0.3.3) that this version no longer fits: fetched again
if not defined GAME_UPDATE goto depsok
if not exist "deps\manifest.json" goto depsok
%PY% -I -X utf8 tools\deps.py check >nul 2>nul
if not errorlevel 1 goto depsok
echo The libraries in deps\ are not the ones this version needs. Fetching them now ^(a few minutes^)...
%PY% -I -X utf8 tools\deps.py fetch
if errorlevel 1 (
  echo The libraries could not be fetched: see the output above. Check the internet connection, then run this again.
  exit /b 1
)
:depsok
rem a person starting the game never waits in the dev build queue (tools/slots.py)
set SA_NO_SLOT=1
echo --- checking this computer (nothing is changed) ---
%PY% -I -X utf8 %GAME_DOCTOR%
rem a first start downloads and builds: say so before it looks stuck
%PY% -I -X utf8 tools\setup_report.py --first-start
echo --- building the launcher ---
%PY% -I -X utf8 %GAME_SCRIPT% %GAME_ARGS%
if errorlevel 1 (
  %PY% -I -X utf8 tools\setup_report.py --step "building the launcher"
  exit /b 1
)
if not exist "%~dp0%GAME_LAUNCHER%.exe" (
  %PY% -I -X utf8 tools\setup_report.py --step "starting the launcher (%GAME_LAUNCHER%.exe was not made)"
  exit /b 1
)
if defined NO_LAUNCH (echo Built. Not starting the launcher ^(--no-launch^). & exit /b 0)
start "" "%~dp0%GAME_LAUNCHER%.exe"
exit /b 0
:help
echo Usage: start-windows.bat [pull ^| update] [--no-launch]
echo Checks this computer, builds the launcher from this clone and starts it.
echo   pull     git pull first (fast-forward only; a git clone only)
echo   update   GTA Stories' ...-source.zip folder only: update it to the newest release first (the download's checksum
echo            is checked). Everything else updates from the launcher (Settings, Updates)
echo   --no-launch   build, but do not open the launcher
exit /b 0

rem :install "name" wingetId "extra winget arguments" - asks first, then installs with winget
:add_python
set "PATH=%LOCALAPPDATA%\Programs\Python\Python312;%LOCALAPPDATA%\Programs\Python\Python312\Scripts;%PATH%"
exit /b 0
:install
where winget >nul 2>nul
if errorlevel 1 (
  echo %~1 is not installed, and Windows cannot install it by itself here. The easiest way: unpack the zip from the Releases page, which brings it along.
  echo Or install it from python.org with "Add python.exe to PATH" ticked, then run this again.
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
