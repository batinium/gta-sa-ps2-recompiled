@echo off
rem RecompLauncher's entry (recomplauncher.json): "prepare" builds the game from your disc, "play" starts it.
rem Without an argument it is start-windows.bat. With one it never asks anything.
cd /d "%~dp0"
if not "%~1"=="" goto step
rem Easy Setup turned off: our own launcher, its data still in RecompLauncher's folder
if defined RECOMPLAUNCHER_DATA set "SA_HOME=%RECOMPLAUNCHER_DATA%\h"
call start-windows.bat
exit /b
:step
set "PY="
python -c "import sys; sys.exit(0 if sys.version_info >= (3, 8) else 1)" >nul 2>nul && set "PY=python"
if not defined PY py -3 -c "import sys; sys.exit(0 if sys.version_info >= (3, 8) else 1)" >nul 2>nul && set "PY=py -3"
if not defined PY goto nopython
%PY% -I tools\recomplauncher.py %*
exit /b %errorlevel%
:nopython
echo Python 3.8 or newer is needed: install it from https://www.python.org/downloads/ with "Add python.exe to PATH" ticked, then press Set Up again.
exit /b 1
