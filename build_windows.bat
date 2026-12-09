@echo off
setlocal EnableExtensions

rem ============================================================
rem  Chrome++ Next Mini - fully automatic local build on Windows
rem    build_windows.bat                    output in dist\
rem    build_windows.bat "D:\Chrome\App"    build and copy version.dll there
rem
rem  Missing tools are installed automatically: winget, xmake and
rem  Visual Studio Build Tools (MSVC + Windows SDK). Each one is installed
rem  with winget first, then downloaded directly if winget fails.
rem  Detours is downloaded as a zip from GitHub (git is not needed).
rem  Requires: Windows 10 1803 or newer (curl.exe, tar.exe) + internet.
rem ============================================================

set "SRC=%~dp0"
if "%SRC:~-1%"=="\" set "SRC=%SRC:~0,-1%"
set "TARGET=%~1"

rem Keep the window open at the end only when started by double-click
set "PAUSE_AT_END="
echo %cmdcmdline% | findstr /i /c:"%~nx0" >nul
if not errorlevel 1 set "PAUSE_AT_END=1"

set "CURL=%SystemRoot%\System32\curl.exe"
set "TAR=%SystemRoot%\System32\tar.exe"
set "PS=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe -NoProfile -ExecutionPolicy Bypass"
rem Where tools downloaded directly (without winget) are kept
set "TOOLS=%LOCALAPPDATA%\chrome-next-mini\tools"
rem Minimal Visual Studio Build Tools set: MSVC x64 compiler + Windows SDK
set "VS_ARGS=--passive --wait --norestart --add Microsoft.VisualStudio.Component.VC.CoreBuildTools --add Microsoft.VisualStudio.Component.VC.Tools.x86.x64 --add Microsoft.VisualStudio.Component.Windows11SDK.22621"

if not exist "%CURL%" goto :nocurl
if not exist "%TAR%" goto :nocurl

echo [1/5] Checking build tools...
call :find_xmake
call :find_msvc
if not defined HAVE_XMAKE call :install_xmake
if not defined HAVE_XMAKE goto :noxmake
if not defined HAVE_MSVC call :install_msvc
if not defined HAVE_MSVC goto :nomsvc
echo   xmake: OK
echo   Visual Studio Build Tools: OK

rem Path with spaces or parentheses - copy to %TEMP% and build there
set "WORK=%SRC%"
echo "%SRC%"| findstr /c:" " /c:"(" /c:")" >nul
if errorlevel 1 goto :workready
set "WORK=%TEMP%\cnm_build"
echo Path contains spaces or parentheses, building in: %WORK%
robocopy "%SRC%" "%WORK%" /E /XD build dist .git /NFL /NDL /NJH /NJS /NP >nul
if errorlevel 8 goto :fail
:workready

cd /d "%WORK%"

if exist "detours\src\detours.cpp" goto :detoursok
echo [2/5] Downloading Detours...
if exist detours rmdir /s /q detours
if exist Detours-main rmdir /s /q Detours-main
"%CURL%" -L --fail --retry 3 -o "%TEMP%\cnm_detours.zip" https://github.com/microsoft/detours/archive/refs/heads/main.zip
if errorlevel 1 goto :fail
"%TAR%" -xf "%TEMP%\cnm_detours.zip" -C "%WORK%"
if errorlevel 1 goto :fail
del "%TEMP%\cnm_detours.zip" >nul 2>nul
ren Detours-main detours
if errorlevel 1 goto :fail
:detoursok

echo [3/5] xmake f -P . -p windows -a x64 -m release
call xmake --version
call xmake f -P . -p windows -a x64 -m release
if errorlevel 1 goto :fail

echo [4/5] xmake -P . -r
call xmake -P . -r
if errorlevel 1 goto :buildfail

echo [5/5] Packaging dist\
if exist dist rmdir /s /q dist
mkdir dist
copy /y "build\release\version.dll" "dist\" >nul
if errorlevel 1 goto :fail
copy /y "build\release\setdll-x64.exe" "dist\" >nul
if errorlevel 1 goto :fail
copy /y "chrome++.ini" "dist\" >nul

if /i "%WORK%"=="%SRC%" goto :listing
if exist "%SRC%\dist" rmdir /s /q "%SRC%\dist"
robocopy "%WORK%\dist" "%SRC%\dist" /E /NFL /NDL /NJH /NJS /NP >nul

:listing
echo.
echo ===== RESULT =====
for %%F in ("%SRC%\dist\*") do echo   %%~nxF   %%~zF bytes
echo   (folder: %SRC%\dist)

if "%TARGET%"=="" goto :tips
if not exist "%TARGET%\" goto :notarget
if exist "%TARGET%\version.dll" copy /y "%TARGET%\version.dll" "%TARGET%\version.dll.bak" >nul
copy /y "%SRC%\dist\version.dll" "%TARGET%\" >nul
if not exist "%TARGET%\chrome++.ini" copy /y "%SRC%\dist\chrome++.ini" "%TARGET%\" >nul
echo Copied version.dll to "%TARGET%" (previous one saved as version.dll.bak)

:tips
echo.
echo ===== HOW TO USE =====
echo  * Chrome / Chromium / Brave / Helium / Vivaldi / Coc Coc / Catsxp / Yandex:
echo      - Copy chrome++.ini and version.dll into the same folder as the
echo        browser's main .exe (chrome.exe, brave.exe, browser.exe...).
echo  * Edge:
echo      - Copy chrome++.ini, setdll-x64.exe and version.dll into the same
echo        folder as msedge.exe.
echo      - Open PowerShell in that folder and run:
echo          .\setdll-x64.exe /d:version.dll msedge.exe
set "EXITCODE=0"
goto :done

:nocurl
echo [ERROR] curl.exe or tar.exe not found. Windows 10 version 1803 or newer is required.
goto :fail
:noxmake
echo [ERROR] Could not install xmake automatically. Install it from https://xmake.io and run this script again.
goto :fail
:nomsvc
echo [ERROR] Could not install Visual Studio Build Tools automatically.
echo         Install it from https://visualstudio.microsoft.com/visual-cpp-build-tools/
echo         (workload: Desktop development with C++) and run this script again.
goto :fail
:notarget
echo [ERROR] Target folder does not exist: %TARGET%
goto :fail
:buildfail
echo.
echo --- .lib files produced (to locate detours.lib) ---
dir /s /b build\*.lib
:fail
echo.
echo ===== FAILED =====
set "EXITCODE=1"

:done
if not defined PAUSE_AT_END goto :finish
echo.
echo Press any key to close this window...
pause >nul
:finish
endlocal & exit /b %EXITCODE%

rem ============================================================
rem  Subroutines. They only set variables and return with exit /b.
rem ============================================================

:find_xmake
set "HAVE_XMAKE="
where xmake >nul 2>nul
if not errorlevel 1 set "HAVE_XMAKE=1"
if defined HAVE_XMAKE exit /b 0
rem Copy downloaded earlier by this script
if exist "%TOOLS%\xmake\xmake.exe" set "PATH=%TOOLS%\xmake;%PATH%"
where xmake >nul 2>nul
if not errorlevel 1 set "HAVE_XMAKE=1"
exit /b 0

:find_msvc
set "HAVE_MSVC="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" exit /b 0
set "VSPATH="
"%VSWHERE%" -products * -latest -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath > "%TEMP%\cnm_vswhere.txt" 2>nul
set /p VSPATH=<"%TEMP%\cnm_vswhere.txt"
del "%TEMP%\cnm_vswhere.txt" >nul 2>nul
if defined VSPATH set "HAVE_MSVC=1"
exit /b 0

:refresh_path
rem Reload PATH from the registry, so tools installed a moment ago are found
for /f "usebackq delims=" %%P in (`%PS% -Command "[Environment]::GetEnvironmentVariable('Path','Machine') + ';' + [Environment]::GetEnvironmentVariable('Path','User')"`) do set "PATH=%%P;%PATH%"
exit /b 0

:ensure_winget
if defined WINGET_TRIED exit /b 0
set "WINGET_TRIED=1"
set "HAVE_WINGET="
winget --version >nul 2>nul
if not errorlevel 1 goto :winget_ok
echo   winget not found, installing it...
rem Attempt 1: register the App Installer package that ships with Windows
%PS% -Command "Add-AppxPackage -RegisterByFamilyName -MainPackage Microsoft.DesktopAppInstaller_8wekyb3d8bbwe" >nul 2>nul
call :refresh_path
winget --version >nul 2>nul
if not errorlevel 1 goto :winget_ok
rem Attempt 2: download App Installer from GitHub
set "WG_DIR=%TEMP%\cnm_winget"
if exist "%WG_DIR%" rmdir /s /q "%WG_DIR%"
mkdir "%WG_DIR%"
"%CURL%" -L --fail --retry 3 -o "%WG_DIR%\winget.msixbundle" https://github.com/microsoft/winget-cli/releases/latest/download/Microsoft.DesktopAppInstaller_8wekyb3d8bbwe.msixbundle
if errorlevel 1 exit /b 0
%PS% -Command "Add-AppxPackage -Path '%WG_DIR%\winget.msixbundle'" >nul 2>nul
call :refresh_path
winget --version >nul 2>nul
if not errorlevel 1 goto :winget_ok
rem Attempt 3: same, but install the dependencies first
"%CURL%" -L --fail --retry 3 -o "%WG_DIR%\deps.zip" https://github.com/microsoft/winget-cli/releases/latest/download/DesktopAppInstaller_Dependencies.zip
if errorlevel 1 exit /b 0
%PS% -Command "$d='%WG_DIR%'; Expand-Archive -Force -LiteralPath ($d+'\deps.zip') -DestinationPath ($d+'\deps'); Get-ChildItem ($d+'\deps\x64\*.appx') | ForEach-Object { Add-AppxPackage -Path $_.FullName -ErrorAction SilentlyContinue }; Add-AppxPackage -Path ($d+'\winget.msixbundle')" >nul 2>nul
call :refresh_path
winget --version >nul 2>nul
if errorlevel 1 exit /b 0
:winget_ok
set "HAVE_WINGET=1"
exit /b 0

:install_xmake
echo   xmake not found, installing it...
call :ensure_winget
if not defined HAVE_WINGET goto :xmake_direct
winget install --id xmake-io.xmake -e --silent --accept-source-agreements --accept-package-agreements
call :refresh_path
call :find_xmake
if defined HAVE_XMAKE exit /b 0
echo   winget could not install xmake.
:xmake_direct
echo   Downloading xmake from GitHub...
set "XM_URL="
"%CURL%" -s -L -o NUL -w "%%{url_effective}" https://github.com/xmake-io/xmake/releases/latest > "%TEMP%\cnm_xmake_url.txt"
set /p XM_URL=<"%TEMP%\cnm_xmake_url.txt"
del "%TEMP%\cnm_xmake_url.txt" >nul 2>nul
if not defined XM_URL exit /b 0
set "XM_TAG=%XM_URL:*/tag/=%"
if "%XM_TAG%"=="%XM_URL%" exit /b 0
if not exist "%TOOLS%" mkdir "%TOOLS%"
"%CURL%" -L --fail --retry 3 -o "%TOOLS%\xmake.zip" https://github.com/xmake-io/xmake/releases/download/%XM_TAG%/xmake-%XM_TAG%.win64.zip
if errorlevel 1 exit /b 0
if exist "%TOOLS%\xmake" rmdir /s /q "%TOOLS%\xmake"
"%TAR%" -xf "%TOOLS%\xmake.zip" -C "%TOOLS%"
del "%TOOLS%\xmake.zip" >nul 2>nul
call :find_xmake
exit /b 0

:install_msvc
echo   Visual Studio Build Tools (C++) not found, installing it...
echo   This is a large download and can take a while. Accept the UAC prompt if it appears.
call :ensure_winget
if not defined HAVE_WINGET goto :msvc_direct
winget install --id Microsoft.VisualStudio.2022.BuildTools -e --accept-source-agreements --accept-package-agreements --override "%VS_ARGS%"
call :find_msvc
if defined HAVE_MSVC exit /b 0
echo   winget could not install Visual Studio Build Tools.
:msvc_direct
echo   Downloading the Visual Studio Build Tools installer from Microsoft...
"%CURL%" -L --fail --retry 3 -o "%TEMP%\vs_BuildTools.exe" https://aka.ms/vs/17/release/vs_BuildTools.exe
if errorlevel 1 exit /b 0
start "" /wait "%TEMP%\vs_BuildTools.exe" %VS_ARGS%
call :find_msvc
exit /b 0
