@echo off
rem Build browser3ds.3dsx. Run this file in the project folder.
setlocal
pushd "%~dp0"

rem Find a devkitPro MSYS2 (bash) install.
set "BASH="
if defined DEVKITPRO if exist "%DEVKITPRO%\msys2\usr\bin\bash.exe" set "BASH=%DEVKITPRO%\msys2\usr\bin\bash.exe"
if not defined BASH if exist "%LOCALAPPDATA%\Freebuff\3ds-sdk\msys64\usr\bin\bash.exe" set "BASH=%LOCALAPPDATA%\Freebuff\3ds-sdk\msys64\usr\bin\bash.exe"
if not defined BASH if exist "C:\devkitPro\msys2\usr\bin\bash.exe" set "BASH=C:\devkitPro\msys2\usr\bin\bash.exe"

if not defined BASH goto :nobash

"%BASH%" -lc "bash build.sh"
set "RC=%ERRORLEVEL%"
if not "%RC%"=="0" echo Build failed.
goto :report

:nobash
echo devkitPro was not found.
echo Open the devkitPro MSYS2 shell, go to this folder and run: bash build.sh
set "RC=1"

:report
popd
rem A double-click runs "cmd /c", which closes the window at once: wait.
echo %CMDCMDLINE% | "%SystemRoot%\System32\find.exe" /i " /c " >nul
if not errorlevel 1 pause
exit /b %RC%
