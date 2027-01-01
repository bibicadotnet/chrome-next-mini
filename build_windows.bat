@echo off
setlocal EnableExtensions

rem ============================================================
rem  Chrome++ Next Mini - one build script for GitHub Actions and local Windows
rem    build_windows.bat                    output in dist\
rem    build_windows.bat "D:\Chrome\App"    build and copy version.dll there
rem
rem  The toolchain is always the pinned portable one in .toolchain
rem  (installed Visual Studio / LLVM / CMake are ignored).
rem  Compiler/linker: clang-cl + lld-link; MSVC only provides headers and libs.
rem  Download links are at the end of this file, written by update_toolchain.ps1.
rem  Build OS: Windows 10 1803+ x64.
rem ============================================================

set "APP_VERSION=1.1.6"

rem Pinned versions
set "MSVCVER=14.51"
set "LLVMVER=22.1.3"
set "SDKVER=10.0.26100.0"
set "VCLTLVER=5.3.1"
set "VCLTL_SHA256=7a18799ed3aa84a225610a5447a56bc534c5c98ccb8dec05caba0e3f633431ad"
set "DETOURS_COMMIT=8ec477064c39a260fb6d9916c3e602168e63c0a4"
set "DETOURS_SHA256=45a0354e4e0d1bbafc4c12a42d4e3e42aa1bcd3733c3a811dafbd8f77077160e"

rem Variables that silently change what cl, link or VC-LTL produce
set "CL="
set "CCC_OVERRIDE_OPTIONS="
set "_CL_="
set "LINK="
set "_LINK_="
set "LIBPATH="
set "SupportLTL="
set "SupportWinXP="
set "VC_LTL_Helper_Load="

set "SRC=%~dp0"
if "%SRC:~-1%"=="\" set "SRC=%SRC:~0,-1%"
set "TARGET=%~1"
set "TOOLS=%SRC%\.toolchain"
set "WORK=%SRC%\build"
set "DETOURS=%TOOLS%\detours-%DETOURS_COMMIT%"
set "VCLTL=%TOOLS%\vcltl-%VCLTLVER%"
set "CURL=%SystemRoot%\System32\curl.exe"
set "TAR=%SystemRoot%\System32\tar.exe"

set "PAUSE_AT_END="
echo %cmdcmdline% | findstr /i /c:"%~nx0" >nul
if not errorlevel 1 if not defined CI set "PAUSE_AT_END=1"

if not exist "%CURL%" goto :nocurl
if not exist "%TAR%" goto :nocurl
findstr /b /c:"::DL|" "%~f0" >nul
if errorlevel 1 goto :nolinks

cd /d "%SRC%"
if exist "%WORK%" rmdir /s /q "%WORK%"
if exist "%SRC%\dist" rmdir /s /q "%SRC%\dist"
if exist "%SRC%\dist" goto :locked
mkdir "%WORK%\dll" "%WORK%\exe" "%SRC%\dist"
if not exist "%TOOLS%" mkdir "%TOOLS%"

echo [1/4] Checking toolchain...
rem The folder name carries a hash of the link list, so a changed list is never served from an old cache
findstr /b /c:"::DL|" "%~f0" > "%WORK%\links.txt"
call :sha256 "%WORK%\links.txt"
if not defined HASH goto :fail
set "PORTMSVC=%TOOLS%\msvc-%MSVCVER%-%HASH:~0,12%"
if not exist "%PORTMSVC%\env.bat" call :install_msvc
if not exist "%PORTMSVC%\env.bat" goto :nomsvc
call "%PORTMSVC%\env.bat"
clang-cl.exe --version
if errorlevel 1 goto :fail

if not exist "%DETOURS%\src\detours.cpp" call :get_detours
if not exist "%DETOURS%\src\detours.cpp" goto :fail
if not exist "%VCLTL%\config\config.cmd" call :get_vcltl
if not exist "%VCLTL%\config\config.cmd" goto :fail

rem Sources are passed as relative paths, so the project folder never ends up in the output
xcopy "%DETOURS%\src" "%WORK%\detours\src" /e /i /q /y >nul
if errorlevel 1 goto :fail
xcopy "%DETOURS%\samples\setdll" "%WORK%\detours\setdll" /e /i /q /y >nul
if errorlevel 1 goto :fail

set "D=build\detours\src"
set "DSRC=%D%\detours.cpp %D%\disasm.cpp %D%\image.cpp %D%\modules.cpp %D%\disolx64.cpp"
set "CFLAGS=/nologo /c /Brepro /O1 /Ob2 /clang:-Oz /MT -flto /Gw /GR- /W3 /std:c++latest /source-charset:utf-8 /DNDEBUG /DWIN32 /D_WINDOWS /DUNICODE /D_UNICODE /D_AMD64_"
set "LFLAGS=/nologo /Brepro /MACHINE:X64 /OPT:REF /OPT:ICF /INCREMENTAL:NO"
set "LIBS=kernel32.lib user32.lib gdi32.lib shell32.lib ole32.lib oleaut32.lib uuid.lib advapi32.lib shlwapi.lib"

echo [2/4] Building setdll-x64.exe
clang-cl.exe %CFLAGS% /EHsc %DSRC% build\detours\setdll\setdll.cpp /I%D% /Fobuild\exe\
if errorlevel 1 goto :fail
lld-link.exe %LFLAGS% /SUBSYSTEM:CONSOLE /MANIFEST:EMBED /OUT:dist\setdll-x64.exe build\exe\setdll.obj build\exe\detours.obj build\exe\disasm.obj build\exe\image.obj build\exe\modules.obj build\exe\disolx64.obj %LIBS%
if errorlevel 1 goto :fail

echo [3/4] Building version.dll (x64)
rem VC-LTL is for version.dll only
set "WindowsTargetPlatformMinVersion=6.0.6000.0"
call "%VCLTL%\config\config.cmd" >nul
if errorlevel 1 goto :fail
clang-cl.exe %CFLAGS% /EHs-c- %DSRC% /I%D% /Fobuild\dll\
if errorlevel 1 goto :fail
llvm-lib.exe /nologo /OUT:build\dll\detours.lib build\dll\detours.obj build\dll\disasm.obj build\dll\image.obj build\dll\modules.obj build\dll\disolx64.obj
if errorlevel 1 goto :fail
clang-cl.exe %CFLAGS% /EHs-c- /D_HAS_EXCEPTIONS=0 /D_USE_STD_VECTOR_ALGORITHMS=0 /I%D% src\edge_portable.cc /Fobuild\dll\
if errorlevel 1 goto :fail
for /f "tokens=1-3 delims=." %%a in ("%APP_VERSION%") do set "VER_MAJOR=%%a" & set "VER_MINOR=%%b" & set "VER_PATCH=%%c"
rc.exe /nologo /l 0x409 /dVER_MAJOR=%VER_MAJOR% /dVER_MINOR=%VER_MINOR% /dVER_PATCH=%VER_PATCH% /dVER_STR=\"%APP_VERSION%\" /fo build\dll\version.res src\version.rc
if errorlevel 1 goto :fail
lld-link.exe %LFLAGS% /DLL /DYNAMICBASE /MANIFEST:NO /OUT:dist\version.dll /IMPLIB:build\dll\version.lib build\dll\edge_portable.obj build\dll\version.res build\dll\detours.lib %LIBS% crypt32.lib psapi.lib propsys.lib
if errorlevel 1 goto :fail

echo [4/4] Packaging dist\
copy /y "chrome++.ini" "dist\" >nul
if errorlevel 1 goto :fail
rem version.exp / version.lib are not shipped
del /q dist\*.exp dist\*.lib >nul 2>nul
taskkill /f /im mspdbsrv.exe /im vctip.exe >nul 2>nul
rmdir /s /q "%WORK%" >nul 2>nul

echo.
echo ===== RESULT =====
for %%F in ("%SRC%\dist\*") do echo   %%~nxF   %%~zF bytes
echo   (folder: %SRC%\dist)

if "%TARGET%"=="" goto :tips
if not exist "%TARGET%\" goto :notarget
if exist "%TARGET%\version.dll" copy /y "%TARGET%\version.dll" "%TARGET%\version.dll.bak" >nul
copy /y "%SRC%\dist\version.dll" "%TARGET%\" >nul
if errorlevel 1 goto :fail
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
:nolinks
echo [ERROR] No toolchain links in this file yet. Run once, then commit build_windows.bat:
echo           powershell -ExecutionPolicy Bypass -File update_toolchain.ps1
goto :fail
:nomsvc
echo [ERROR] Could not set up MSVC %MSVCVER% + SDK %SDKVER% in %TOOLS%
goto :fail
:locked
echo [ERROR] Cannot delete dist\. Close any program using it, then run again.
goto :fail
:notarget
echo [ERROR] Target folder does not exist: %TARGET%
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
rem  Subroutines.
rem ============================================================

rem %1 = file. Sets HASH
:sha256
set "HASH="
for /f "skip=1 delims=" %%H in ('certutil -hashfile "%~1" SHA256') do if not defined HASH set "HASH=%%H"
if defined HASH set "HASH=%HASH: =%"
exit /b 0

rem %1 = file, %2 = expected SHA256
:verify
call :sha256 "%~1"
if /i "%HASH%"=="%~2" exit /b 0
echo [ERROR] SHA256 mismatch: %~nx1
del /q "%~1" >nul 2>nul
exit /b 1

:get_detours
echo   Downloading Detours...
if exist "%DETOURS%" rmdir /s /q "%DETOURS%"
if exist "%TOOLS%\Detours-%DETOURS_COMMIT%" rmdir /s /q "%TOOLS%\Detours-%DETOURS_COMMIT%"
"%CURL%" -sSfL --retry 3 -o "%WORK%\detours.zip" "https://github.com/microsoft/detours/archive/%DETOURS_COMMIT%.zip"
if errorlevel 1 exit /b 1
call :verify "%WORK%\detours.zip" %DETOURS_SHA256%
if errorlevel 1 exit /b 1
"%TAR%" -xf "%WORK%\detours.zip" -C "%TOOLS%"
if errorlevel 1 exit /b 1
ren "%TOOLS%\Detours-%DETOURS_COMMIT%" "detours-%DETOURS_COMMIT%"
exit /b %errorlevel%

:get_vcltl
echo   Downloading VC-LTL5 %VCLTLVER%...
"%CURL%" -sSfL --retry 3 -o "%WORK%\vcltl.7z" "https://github.com/Chuyu-Team/VC-LTL5/releases/download/v%VCLTLVER%/VC-LTL-Binary.7z"
if errorlevel 1 exit /b 1
call :verify "%WORK%\vcltl.7z" %VCLTL_SHA256%
if errorlevel 1 exit /b 1
call :ensure_7z
if errorlevel 1 exit /b 1
"%SZ%" x "%WORK%\vcltl.7z" -o"%WORK%\vcltl" -y >nul
if errorlevel 1 exit /b 1
if exist "%VCLTL%" rmdir /s /q "%VCLTL%"
move "%WORK%\vcltl" "%VCLTL%" >nul
exit /b %errorlevel%

rem Sets SZ to a working 7z.exe
:ensure_7z
set "SZ="
if exist "%ProgramFiles%\7-Zip\7z.exe" set "SZ=%ProgramFiles%\7-Zip\7z.exe"
if not defined SZ for /f "delims=" %%I in ('where 7z.exe 2^>nul') do if not defined SZ set "SZ=%%I"
if defined SZ exit /b 0
echo   Downloading 7-Zip 26.07...
if not exist "%WORK%\7z" mkdir "%WORK%\7z"
"%CURL%" -sSfL --retry 3 -o "%WORK%\7z\7z.msi" "https://github.com/ip7z/7zip/releases/download/26.07/7z2607-x64.msi"
if errorlevel 1 exit /b 1
call :verify "%WORK%\7z\7z.msi" 0b3eed0aafd44d1a22052d84f487ab563fc05ba46260c3181436f2b9f4c3b82b
if errorlevel 1 exit /b 1
start /wait "" msiexec.exe /a "%WORK%\7z\7z.msi" /qn TARGETDIR="%WORK%\7z\x"
set "SZ=%WORK%\7z\x\Files\7-Zip\7z.exe"
if not exist "%SZ%" exit /b 1
exit /b 0

rem Fixed links + SHA256, curl + 7-Zip + msiexec only
:install_msvc
echo   Downloading portable MSVC %MSVCVER% + SDK %SDKVER% (first run only)...
call :ensure_7z
if errorlevel 1 exit /b 1
set "DL=%WORK%\msvc_dl"
if exist "%PORTMSVC%" rmdir /s /q "%PORTMSVC%"
mkdir "%DL%" "%PORTMSVC%"
set "DLFAIL="
for /f "usebackq tokens=2,3,4 delims=|" %%A in (`findstr /b /c:"::DL|" "%~f0"`) do if not defined DLFAIL (
  echo   Downloading %%A
  "%CURL%" -sSfL --retry 3 -o "%DL%\%%A" "%%B" || set "DLFAIL=1"
  call :verify "%DL%\%%A" %%C || set "DLFAIL=1"
)
if defined DLFAIL exit /b 1

echo   Extracting compiler...
for %%F in ("%DL%\*.zip") do (
  "%SZ%" x "%%~fF" -o"%DL%\vsix" -y >nul || set "DLFAIL=1"
)
if defined DLFAIL exit /b 1
xcopy "%DL%\vsix\Contents\VC" "%PORTMSVC%\VC" /e /i /q /y >nul
if errorlevel 1 exit /b 1
del /s /q "%PORTMSVC%\vctip.exe" >nul 2>nul

echo   Extracting LLVM %LLVMVER%...
"%SZ%" x "%DL%\llvm.exe" -o"%PORTMSVC%\llvm" bin\clang-cl.exe bin\lld-link.exe bin\llvm-lib.exe lib\clang -y >nul
if errorlevel 1 exit /b 1
if not exist "%PORTMSVC%\llvm\bin\clang-cl.exe" exit /b 1

echo   Extracting Windows SDK...
for %%F in ("%DL%\*.msi") do (
  start /wait "" msiexec.exe /a "%%~fF" /qn TARGETDIR="%DL%\sdk"
)
move "%DL%\sdk\Windows Kits" "%PORTMSVC%\Windows Kits" >nul
if errorlevel 1 exit /b 1

set "VCVER="
for /d %%D in ("%PORTMSVC%\VC\Tools\MSVC\*") do set "VCVER=%%~nxD"
if not defined VCVER exit /b 1
set "E=%PORTMSVC%\env.bat"
> "%E%" echo @echo off
>> "%E%" echo set "VCToolsVersion=%VCVER%"
>> "%E%" echo set "VCToolsInstallDir=%%~dp0VC\Tools\MSVC\%VCVER%\"
>> "%E%" echo set "WindowsSdkDir=%%~dp0Windows Kits\10\"
>> "%E%" echo set "WindowsSDKVersion=%SDKVER%\"
>> "%E%" echo set "UCRTVersion=%SDKVER%"
>> "%E%" echo set "Platform=x64"
>> "%E%" echo set "PATH=%%~dp0llvm\bin;%%~dp0VC\Tools\MSVC\%VCVER%\bin\Hostx64\x64;%%~dp0Windows Kits\10\bin\%SDKVER%\x64;%%PATH%%"
>> "%E%" echo set "INCLUDE=%%~dp0VC\Tools\MSVC\%VCVER%\include;%%~dp0Windows Kits\10\Include\%SDKVER%\ucrt;%%~dp0Windows Kits\10\Include\%SDKVER%\shared;%%~dp0Windows Kits\10\Include\%SDKVER%\um;%%~dp0Windows Kits\10\Include\%SDKVER%\winrt"
>> "%E%" echo set "LIB=%%~dp0VC\Tools\MSVC\%VCVER%\lib\x64;%%~dp0Windows Kits\10\Lib\%SDKVER%\ucrt\x64;%%~dp0Windows Kits\10\Lib\%SDKVER%\um\x64"
rmdir /s /q "%DL%" >nul 2>nul
exit /b 0

rem ============================================================
rem  Pinned download links: ::DL|file|url|sha256
rem ============================================================
::DL|tools.hostx64.targetx64.base.zip|https://download.visualstudio.microsoft.com/download/pr/aad09a18-fd5d-45d3-91e5-9fc87e932d9f/f29d62a40d2785b7cc8cc55135af1162455e29508ae596dd7b128dacb0d0e3db/Microsoft.VC.14.51.Tools.HostX64.TargetX64.base.vsix|f29d62a40d2785b7cc8cc55135af1162455e29508ae596dd7b128dacb0d0e3db
::DL|tools.hostx64.targetx64.res.base.zip|https://download.visualstudio.microsoft.com/download/pr/aad09a18-fd5d-45d3-91e5-9fc87e932d9f/e6b9fefcd418fb94229d197cb21e83b9c4597b951cd6362979ec254bb66b52b1/Microsoft.VC.14.51.Tools.HostX64.TargetX64.Res.base.enu.vsix|e6b9fefcd418fb94229d197cb21e83b9c4597b951cd6362979ec254bb66b52b1
::DL|crt.headers.base.zip|https://download.visualstudio.microsoft.com/download/pr/a62262cf-b9f6-4770-9454-7372ad8fcec0/e6d9cc5f0750cbc40a6b2468991c57ed0044fa2e242295a6d51bc02d72502b05/Microsoft.VC.14.51.CRT.Headers.base.vsix|e6d9cc5f0750cbc40a6b2468991c57ed0044fa2e242295a6d51bc02d72502b05
::DL|crt.x64.desktop.base.zip|https://download.visualstudio.microsoft.com/download/pr/16ac3a9f-21a9-4b80-a1cb-097bd79ea455/b86f502f4092c11af0c99de3e1b535da17d0116af07e8b18dfec58e0b514485c/Microsoft.VC.14.51.CRT.x64.Desktop.base.vsix|b86f502f4092c11af0c99de3e1b535da17d0116af07e8b18dfec58e0b514485c
::DL|crt.x64.store.base.zip|https://download.visualstudio.microsoft.com/download/pr/16ac3a9f-21a9-4b80-a1cb-097bd79ea455/1f641df0650a8657f6dc4a9fd030bc11c502a3a735a64a39735b9106c353058a/Microsoft.VC.14.51.CRT.x64.Store.base.vsix|1f641df0650a8657f6dc4a9fd030bc11c502a3a735a64a39735b9106c353058a
::DL|Windows SDK Desktop Headers x86-x86_en-us.msi|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/Windows%20SDK%20Desktop%20Headers%20x86-x86_en-us.msi|A5EB35E4E836294000A72D92D18BB974DE35441B1BA6EF6FF3E6A35FB39C702F
::DL|Windows SDK Desktop Libs x64-x86_en-us.msi|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/Windows%20SDK%20Desktop%20Libs%20x64-x86_en-us.msi|07B8711BD09A5D393B44ACD893C5A4FB22FB5B209B537FE955D9E4EAA78E1CB5
::DL|Windows SDK for Windows Store Apps Libs-x86_en-us.msi|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/Windows%20SDK%20for%20Windows%20Store%20Apps%20Libs-x86_en-us.msi|6E178BA010E8217EC34BEDD636190E2B1EACC17C49029989A447B1A1CBC7AC72
::DL|Windows SDK for Windows Store Apps Tools-x86_en-us.msi|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/Windows%20SDK%20for%20Windows%20Store%20Apps%20Tools-x86_en-us.msi|25F42EC2E3BC1D10E877FAF0CB12909D6CF1B18946959C67974F471EAD63D412
::DL|Universal CRT Headers Libraries and Sources-x86_en-us.msi|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/Universal%20CRT%20Headers%20Libraries%20and%20Sources-x86_en-us.msi|34D30C0DD185017DDA4F1442BD0A67233FECCABE733D9270F0A00E70FC4A497B
::DL|Windows SDK for Windows Store Apps Headers-x86_en-us.msi|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/Windows%20SDK%20for%20Windows%20Store%20Apps%20Headers-x86_en-us.msi|F03974F3B8AB3539B7242A8B97B2B75FAF777685EB507C0BF26B5E45638E65E1
::DL|Windows SDK OnecoreUap Headers x86-x86_en-us.msi|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/Windows%20SDK%20OnecoreUap%20Headers%20x86-x86_en-us.msi|32592494E62B3DEA15A0F1A66084DC2A3B06CB1AD06B9BCB3AF2F8B3F69151DA
::DL|Windows SDK for Windows Store Apps Headers OnecoreUap-x86_en-us.msi|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/Windows%20SDK%20for%20Windows%20Store%20Apps%20Headers%20OnecoreUap-x86_en-us.msi|000706C5007E2427B9B1B6CED1FA21851E17EE53434BDB9897AA46565D172EED
::DL|05047a45609f311645eebcac2739fc4c.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/05047a45609f311645eebcac2739fc4c.cab|73DA9B2DBA27BDCC4DC3EDB93C6D3B2D9105507628A941E4566F9D7FD68A9D85
::DL|07a57cdb41ba28cced14005f087267be.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/07a57cdb41ba28cced14005f087267be.cab|1CE4CD97CE82E7B00882DEB7B0E1E57399EC6F432ED08D84AE3CACA1945AECCD
::DL|13d68b8a7b6678a368e2d13ff4027521.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/13d68b8a7b6678a368e2d13ff4027521.cab|E748753D8A519DAB087464334F029FAEAD4529AE76E6A83BF9BCF19B551B5321
::DL|16ab2ea2187acffa6435e334796c8c89.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/16ab2ea2187acffa6435e334796c8c89.cab|9B49EFDB7FE24454098C42ED8547FD64A0AA6962619E804AEE4569056603317B
::DL|2630bae9681db6a9f6722366f47d055c.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/2630bae9681db6a9f6722366f47d055c.cab|BD707835FA70EABAE13900F7EE3B21E20B27C10528A8B439CCB8FDBD112078A0
::DL|26ea25236f12b23db661acf268a70cfa.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/26ea25236f12b23db661acf268a70cfa.cab|24DF5F17FA48ABBA739EE2984F7216B123CD48B37F39AEC5BA67185491FF5FED
::DL|2a30b5d1115d515c6ddd8cd6b5173835.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/2a30b5d1115d515c6ddd8cd6b5173835.cab|CB6D0AB0C344A95ACE89E8B63DD21A118B7526B20CD82BCE901496B1BA632C21
::DL|2e876dd22fa5e6785f137e3422dd50ec.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/2e876dd22fa5e6785f137e3422dd50ec.cab|E1B42D05FB550F843EF12767DACEA7E4C1056DE690202CF645D28B5B1FFDB352
::DL|463ad1b0783ebda908fd6c16a4abfe93.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/463ad1b0783ebda908fd6c16a4abfe93.cab|A3F558196DCED66916937DD4011780EBF066027A29E2263750B205E550BE6DFA
::DL|4fe4c8b88812f5339018c0eef95acdb9.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/4fe4c8b88812f5339018c0eef95acdb9.cab|10F4D14676576F731CD9841BE48B7DD1A468F087399C84DA22FCF4D011AA35AA
::DL|58314d0646d7e1a25e97c902166c3155.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/58314d0646d7e1a25e97c902166c3155.cab|5AF04452D9EDF7222379C4E4C921C8FB5B44432768EE6250160B817EFE151A79
::DL|5a22e5cde814b041749fb271547f4dd5.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/5a22e5cde814b041749fb271547f4dd5.cab|A145DBCE9EDF79F6028BF58E67D0F9680BE1C080DF49A26CEA0CC695F8CE8D74
::DL|61d57a7a82309cd161a854a6f4619e52.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/61d57a7a82309cd161a854a6f4619e52.cab|6EF3E512E5CAB49A3F5F0DFF57408FB81D29EA591A194F6E5978F87750AF21C2
::DL|68de71e3e2fb9941ee5b7c77500c0508.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/68de71e3e2fb9941ee5b7c77500c0508.cab|3B9BDCA641AB04EAA9895409BF4E7C0AC3AA9660F764E41C8F209C700ED0B511
::DL|69661e20556b3ca9456b946c2c881ddd.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/69661e20556b3ca9456b946c2c881ddd.cab|C473B6D1082D882E48B988312980F9220E1E622101E5BFE724EB3AB1D875B0F8
::DL|6ee7bbee8435130a869cf971694fd9e2.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/6ee7bbee8435130a869cf971694fd9e2.cab|1B75F12D004A8C92616DA346228A695BFC9B60FA9DDE41B70B34827DBDF8F133
::DL|766c0ffd568bbb31bf7fb6793383e24a.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/766c0ffd568bbb31bf7fb6793383e24a.cab|B48082170E255D12DA08A2AD924CBC0AD165E748BF0FF3F294760EF0F7C02499
::DL|78fa3c824c2c48bd4a49ab5969adaaf7.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/78fa3c824c2c48bd4a49ab5969adaaf7.cab|D4F4D76EF6F4C3CBE146C623FF9F0A7EE5BA42FAB85B11A9736B84C5B1520D06
::DL|7afc7b670accd8e3cc94cfffd516f5cb.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/7afc7b670accd8e3cc94cfffd516f5cb.cab|73E568693E2F78AEBC2AED1CF07EB2F7A241EA25AD7785D2014793CEFA1CFD74
::DL|8125ee239710f33ea485965f76fae646.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/8125ee239710f33ea485965f76fae646.cab|651A4AF712B84FEB5ED1E6D49E2E5E7AB24CC4E1395922840A950C21A90DCD7B
::DL|96076045170fe5db6d5dcf14b6f6688e.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/96076045170fe5db6d5dcf14b6f6688e.cab|A1F598E2D2F3A88DFA26670C3B401EFF22C07E1463AD7F4243E33DD47E149940
::DL|a1e2a83aa8a71c48c742eeaff6e71928.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/a1e2a83aa8a71c48c742eeaff6e71928.cab|16B0E2C193CA1F6EC10659081B492AF23188C5389A167F5DD516E8D5190EF7B1
::DL|b2f03f34ff83ec013b9e45c7cd8e8a73.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/b2f03f34ff83ec013b9e45c7cd8e8a73.cab|9055EB364FF4D90354454C5A1E2F174AEBB37A8710D79BBEE90921071BE38588
::DL|b82881a61b7477bd4eb5de2cd5037fe2.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/b82881a61b7477bd4eb5de2cd5037fe2.cab|64693FC4C21A0533ED03B24D05BEBDB0889896C93FDE75F578E8D358307E9CB2
::DL|beb5360d2daaa3167dea7ad16c28f996.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/beb5360d2daaa3167dea7ad16c28f996.cab|1CC6DBDBD3635CA74E4397303BB8A4A43F26489626C8E4FF158B5A8F8FAA9C05
::DL|c0aa6d435b0851bf34365aadabd0c20f.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/c0aa6d435b0851bf34365aadabd0c20f.cab|EF6463DE6A8620229C66A6D31437CDF881EFC6E4862A1F9DA0976268E4E89436
::DL|d95da93904819b1f7e68adb98b49a9c7.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/d95da93904819b1f7e68adb98b49a9c7.cab|AC61C185604455E0B9CA383FFB934166AE7D31D995F8612AD5F19B9309DB2BA7
::DL|dcfb1aa345e349091a44e86ce1766566.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/dcfb1aa345e349091a44e86ce1766566.cab|E909F5E2BDDF16565E31F97EFD919B69C073B369D7CC08F02EBB35F864E9F1F0
::DL|e10768bb6e9d0ea730280336b697da66.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/e10768bb6e9d0ea730280336b697da66.cab|6DD0A318402F912C017F6916C33DB4EB82D508B718E30E1AE23987D5DB1B6A12
::DL|e3d1b35aecfccda1b4af6fe5988ac4be.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/e3d1b35aecfccda1b4af6fe5988ac4be.cab|E199DBFD7D577DD389FCE8D397AC3D5B4A1593BE7A455FC76742FD4AD3245766
::DL|e89e3dcbb016928c7e426238337d69eb.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/e89e3dcbb016928c7e426238337d69eb.cab|7981480B62CAB7B75F8827CC92E4A53ECB39FE2ABBDE30FD76AC24A7F80C4BB6
::DL|eca0aa33de85194cd50ed6e0aae0156f.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/eca0aa33de85194cd50ed6e0aae0156f.cab|3486309241C13DB31E35815C7EE4C594CEFE677D3B0DAD74F27AD8754339DB38
::DL|f2e05dfd38ed343d3de77209cf3ecdae.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/f2e05dfd38ed343d3de77209cf3ecdae.cab|EA067294BF3E4A9EC59520831235A74897210D70ED892F2C5BCF24E2CCA6AD8A
::DL|f9b24c8280986c0683fbceca5326d806.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/f9b24c8280986c0683fbceca5326d806.cab|E5254718441412B551FC53EFB164DCE9E8D0ED9EED356E22D02482D6BB786513
::DL|f9ff50431335056fb4fbac05b8268204.cab|https://download.visualstudio.microsoft.com/download/pr/8d9439fc-b60d-44e9-88b6-bae33b111f88/Win11Sdk/Sept2026Servicing26100/WindowsSDK261009457/Installers/f9ff50431335056fb4fbac05b8268204.cab|010E8F95A24715732467BB1D4F1C5450FA1B6D38B9A69DC6059655078FDC5D00
::DL|llvm.exe|https://github.com/llvm/llvm-project/releases/download/llvmorg-22.1.3/LLVM-22.1.3-win64.exe|72ca54c3b7940615776d8994c0b918a1d8c4981bdcf13b439eaa86a1bd477001