@echo off
setlocal EnableExtensions

rem ============================================================
rem  Chrome++ Next Mini - build thu tren Windows (giong CI main.yml)
rem    build_windows.bat                    -> ket qua o dist\
rem    build_windows.bat "D:\Chrome\App"    -> build + chep version.dll vao do
rem  Can: git, xmake, Visual Studio Build Tools (C++ desktop)
rem ============================================================

set "SRC=%~dp0"
if "%SRC:~-1%"=="\" set "SRC=%SRC:~0,-1%"
set "TARGET=%~1"

where git >nul 2>nul
if errorlevel 1 goto :nogit
where xmake >nul 2>nul
if errorlevel 1 goto :noxmake

rem Duong dan co dau cach hoac ngoac -> chep sang %TEMP% de build
set "WORK=%SRC%"
echo "%SRC%"| findstr /c:" " /c:"(" /c:")" >nul
if errorlevel 1 goto :workready
set "WORK=%TEMP%\cnm_build"
echo Duong dan co dau cach/ngoac, build o: %WORK%
robocopy "%SRC%" "%WORK%" /E /XD build dist .git /NFL /NDL /NJH /NJS /NP >nul
if errorlevel 8 goto :fail
:workready

cd /d "%WORK%"

if exist "detours\src\detours.cpp" goto :detoursok
echo [1/4] Tai Detours...
if exist detours rmdir /s /q detours
git clone --depth=1 https://github.com/microsoft/detours detours
if errorlevel 1 goto :fail
:detoursok

echo [2/4] xmake f -P . -p windows -a x64 -m release
call xmake --version
call xmake f -P . -p windows -a x64 -m release
if errorlevel 1 goto :fail

echo [3/4] xmake -P . -r
call xmake -P . -r
if errorlevel 1 goto :buildfail

echo [4/4] Dong goi dist\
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
echo ===== KET QUA =====
for %%F in ("%SRC%\dist\*") do echo   %%~nxF   %%~zF bytes
echo   (thu muc: %SRC%\dist)

if "%TARGET%"=="" goto :tips
if not exist "%TARGET%\" goto :notarget
if exist "%TARGET%\version.dll" copy /y "%TARGET%\version.dll" "%TARGET%\version.dll.bak" >nul
copy /y "%SRC%\dist\version.dll" "%TARGET%\" >nul
if not exist "%TARGET%\chrome++.ini" copy /y "%SRC%\dist\chrome++.ini" "%TARGET%\" >nul
echo Da chep version.dll vao "%TARGET%" (ban cu luu thanh version.dll.bak)

:tips
echo.
echo ===== TEST NHANH =====
echo  1. Chep dist\version.dll + chrome++.ini canh chrome.exe, mo trinh duyet.
echo     Data va Cache phai nam o ..\Data va ..\Cache.
echo  2. Edge: setdll-x64.exe /d:version.dll msedge.exe
echo  3. chrome.exe "https://example.com/?content-type=x"  van phai chay portable.
echo  4. Log hook loi: DebugView, tim "chrome++ mini:".
endlocal
exit /b 0

:nogit
echo [LOI] Chua co git. Cai: winget install Git.Git
goto :fail
:noxmake
echo [LOI] Chua co xmake. Cai: winget install xmake-io.xmake  (roi mo lai terminal)
goto :fail
:notarget
echo [LOI] Thu muc dich khong ton tai: %TARGET%
goto :fail
:buildfail
echo.
echo --- Cac file .lib da tao ra (de tim detours.lib) ---
dir /s /b build\*.lib
:fail
echo.
echo ===== THAT BAI =====
endlocal
exit /b 1