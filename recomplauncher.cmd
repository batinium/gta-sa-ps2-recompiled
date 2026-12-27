@echo off
rem RecompLauncher's entry (recomplauncher.json): "prepare" builds the game from your disc, "play" starts it.
rem Without an argument it is start-windows.bat. With one it never asks anything.
cd /d "%~dp0"
set "PY="
rem the Python this download carries (python\, relative: no quotes whatever the folder is called), else an installed one
if exist python\python.exe python\python.exe -c "import sys; sys.exit(0 if sys.version_info >= (3, 8) else 1)" >nul 2>nul && set "PY=python\python.exe"
if not defined PY python -c "import sys; sys.exit(0 if sys.version_info >= (3, 8) else 1)" >nul 2>nul && set "PY=python"
if not defined PY py -3 -c "import sys; sys.exit(0 if sys.version_info >= (3, 8) else 1)" >nul 2>nul && set "PY=py -3"
if not "%~1"=="" goto step
rem Easy Setup turned off: our own launcher, its data still in RecompLauncher's folder (which folders: tools\recomplauncher.py env)
if defined PY for /f "usebackq delims=" %%L in (`%PY% -I -X utf8 tools\recomplauncher.py env --batch`) do set "%%L"
call start-windows.bat
exit /b
:step
if not defined PY goto nopython
%PY% -I -X utf8 tools\recomplauncher.py %*
exit /b %errorlevel%
:nopython
echo Part of the game's download is missing: its python folder is not there or does not start. An antivirus program may have removed it. Install the game again, then press Set Up.
exit /b 1
