@echo off
setlocal EnableExtensions

rem ============================================================
rem  Chrome++ Next Mini - build thu tren Windows (giong CI main.yml)
rem    build_windows.bat                 -> ket qua o dist\
rem    build_windows.bat "D:\Chrome\App" -> build + chep version.dll vao do
rem  Tu dong cai qua winget neu thieu: Git, xmake, VS Build Tools (C++ x64)
rem  Detours se tu dong clone neu chua co.
rem ============================================================

set "SRC=%~dp0"
if "%SRC:~-1%"=="\" set "SRC=%SRC:~0,-1%"
set "TARGET=%~1"

rem --- Kiem tra winget (khong bat buoc; co thi uu tien dung winget) ---
where winget >nul 2>nul
if errorlevel 1 (
    echo [INFO] Khong co winget, se tai bo cai dat truc tiep tu trang chinh chu.
)

rem --- 1. Kiem tra va tu cai Git ---
where git >nul 2>nul
if errorlevel 1 (
    echo [0/4] Chua co Git, dang cai...
    where winget >nul 2>nul
    if not errorlevel 1 (
        winget install -e --id Git.Git --accept-package-agreements --accept-source-agreements
        if errorlevel 1 goto :nogit
    ) else (
        echo Dang tai Git for Windows tu GitHub...
        powershell -NoProfile -ExecutionPolicy Bypass -Command "$ErrorActionPreference='Stop'; $r=Invoke-RestMethod 'https://api.github.com/repos/git-for-windows/git/releases/latest'; $a=$r.assets | Where-Object { $_.name -match '^Git-.*-64-bit\.exe$' } | Select-Object -First 1; if (!$a) { throw 'Khong tim thay bo cai Git x64' }; $f=Join-Path $env:TEMP 'GitSetup.exe'; Invoke-WebRequest $a.browser_download_url -OutFile $f; $p=Start-Process -FilePath $f -ArgumentList '/VERYSILENT','/NORESTART','/NOCANCEL','/SP-' -Wait -PassThru; if ($p.ExitCode -ne 0) { exit $p.ExitCode }"
        if errorlevel 1 goto :nogit
    )

    rem Nap lai PATH cho phien CMD hien tai.
    if exist "%ProgramFiles%\Git\cmd\git.exe" set "PATH=%ProgramFiles%\Git\cmd;%PATH%"
    if exist "%ProgramFiles%\Git\bin\git.exe" set "PATH=%ProgramFiles%\Git\bin;%PATH%"
    if exist "%LocalAppData%\Programs\Git\cmd\git.exe" set "PATH=%LocalAppData%\Programs\Git\cmd;%PATH%"
    where git >nul 2>nul
    if errorlevel 1 goto :nogit
)

rem --- 2. Kiem tra va tu cai xmake ---
where xmake >nul 2>nul
if errorlevel 1 (
    echo [0/4] Chua co xmake, dang cai...

    where winget >nul 2>nul
    if not errorlevel 1 (
        winget install xmake --accept-package-agreements --accept-source-agreements
    )

    where xmake >nul 2>nul
    if errorlevel 1 (
        echo Dang tai xmake tu GitHub bang WebClient...
        powershell -NoProfile -ExecutionPolicy Bypass -Command "$ErrorActionPreference='Stop'; $r=Invoke-RestMethod 'https://api.github.com/repos/xmake-io/xmake/releases/latest'; $a=$r.assets | Where-Object { $_.name -match '^xmake-v[0-9].*\.win64\.exe$' } | Select-Object -First 1; if (!$a) { throw 'Khong tim thay xmake Windows x64 installer' }; $f=Join-Path $env:TEMP 'xmakeSetup.exe'; $wc=New-Object System.Net.WebClient; try { $wc.DownloadFile($a.browser_download_url,$f) } finally { $wc.Dispose() }; $p=Start-Process -FilePath $f -ArgumentList '/S' -Wait -PassThru; if ($p.ExitCode -ne 0) { exit $p.ExitCode }"
        if errorlevel 1 goto :noxmake
    )

    if exist "%ProgramFiles%\xmake\xmake.exe" set "PATH=%ProgramFiles%\xmake;%PATH%"
    if exist "%ProgramFiles(x86)%\xmake\xmake.exe" set "PATH=%ProgramFiles(x86)%\xmake;%PATH%"
    if exist "%LocalAppData%\Programs\xmake\xmake.exe" set "PATH=%LocalAppData%\Programs\xmake;%PATH%"
    if exist "%LocalAppData%\xmake\xmake.exe" set "PATH=%LocalAppData%\xmake;%PATH%"

    where xmake >nul 2>nul
    if errorlevel 1 goto :noxmake
)

rem --- 3. Kiem tra va tu cai Visual Studio Build Tools (C++ x64) ---
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "HAS_MSVC="
if exist "%VSWHERE%" (
    for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "HAS_MSVC=%%i"
)

if not defined HAS_MSVC (
    echo [0/4] Chua co MSVC C++ x64, dang cai Visual Studio Build Tools...
    where winget >nul 2>nul
    if not errorlevel 1 (
        winget install -e --id Microsoft.VisualStudio.2022.BuildTools --accept-package-agreements --accept-source-agreements --override "--quiet --wait --norestart --nocache --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
        if errorlevel 1 goto :novs
    ) else (
        echo Dang tai Visual Studio 2022 Build Tools bootstrapper...
        powershell -NoProfile -ExecutionPolicy Bypass -Command "$ErrorActionPreference='Stop'; $f=Join-Path $env:TEMP 'vs_BuildTools.exe'; Invoke-WebRequest 'https://aka.ms/vs/17/release/vs_buildtools.exe' -OutFile $f; $p=Start-Process -FilePath $f -ArgumentList '--quiet','--wait','--norestart','--nocache','--add','Microsoft.VisualStudio.Workload.VCTools','--includeRecommended' -Wait -PassThru; if (($p.ExitCode -ne 0) -and ($p.ExitCode -ne 3010)) { exit $p.ExitCode }"
        if errorlevel 1 goto :novs
    )

    rem Kiem tra lai sau khi bo cai ket thuc.
    if not exist "%VSWHERE%" goto :novs
    set "HAS_MSVC="
    for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "HAS_MSVC=%%i"
    if not defined HAS_MSVC goto :novs
)

rem Nap moi truong compiler x64 cua Visual Studio vao CMD hien tai.
set "VCVARS=%HAS_MSVC%\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" goto :novs
echo [0/4] Nap moi truong MSVC x64...
call "%VCVARS%" >nul
if errorlevel 1 goto :novs
where cl >nul 2>nul
if errorlevel 1 goto :novs

rem --- Chon thu muc build ---
rem Neu duong dan nguon co dau cach/ngoac, copy sang thu muc tam de tranh loi tool.
set "WORK=%SRC%"
echo "%SRC%"| findstr /c:" " /c:"(" /c:")" >nul
if errorlevel 1 goto :workready

set "WORK=%TEMP%\cnm_build"
echo Duong dan co dau cach/ngoac, build trong: "%WORK%"
if exist "%WORK%" rmdir /s /q "%WORK%"
robocopy "%SRC%" "%WORK%" /E /XD build dist .git /NFL /NDL /NJH /NJS /NP >nul
if errorlevel 8 goto :fail

:workready
cd /d "%WORK%"
if errorlevel 1 goto :fail

rem --- Tai Detours neu chua co ---
if exist "detours\src\detours.cpp" goto :detoursok
echo [1/4] Tai Detours...
if exist detours rmdir /s /q detours
git clone --depth=1 https://github.com/microsoft/detours detours
if errorlevel 1 goto :fail

:detoursok
rem --- Cau hinh va build ---
echo [2/4] xmake f -P . -p windows -a x64 -m release
call xmake --version
if errorlevel 1 goto :fail
call xmake f -P . -p windows -a x64 -m release
if errorlevel 1 goto :fail

echo [3/4] xmake -P . -r
call xmake -P . -r
if errorlevel 1 goto :buildfail

rem --- Dong goi ---
echo [4/4] Dong goi dist\
if exist dist rmdir /s /q dist
mkdir dist
if errorlevel 1 goto :fail

copy /y "build\release\version.dll" "dist\" >nul
if errorlevel 1 goto :fail
copy /y "build\release\setdll-x64.exe" "dist\" >nul
if errorlevel 1 goto :fail
if exist "chrome++.ini" copy /y "chrome++.ini" "dist\" >nul

rem Neu build trong thu muc tam, dua dist ve thu muc nguon.
if /i "%WORK%"=="%SRC%" goto :listing
if exist "%SRC%\dist" rmdir /s /q "%SRC%\dist"
robocopy "%WORK%\dist" "%SRC%\dist" /E /NFL /NDL /NJH /NJS /NP >nul
if errorlevel 8 goto :fail

:listing
echo.
echo ===== KET QUA =====
for %%F in ("%SRC%\dist\*") do if exist "%%~fF" echo   %%~nxF   %%~zF bytes
echo   (thu muc: "%SRC%\dist")

if "%TARGET%"=="" goto :tips
if not exist "%TARGET%\" goto :notarget
if exist "%TARGET%\version.dll" copy /y "%TARGET%\version.dll" "%TARGET%\version.dll.bak" >nul
copy /y "%SRC%\dist\version.dll" "%TARGET%\" >nul
if errorlevel 1 goto :fail
if exist "%SRC%\dist\chrome++.ini" if not exist "%TARGET%\chrome++.ini" copy /y "%SRC%\dist\chrome++.ini" "%TARGET%\" >nul
echo Da chep version.dll vao "%TARGET%" (ban cu duoc sao luu thanh version.dll.bak)

:tips
echo.
echo ===== TEST NHANH =====
echo  1. Chep dist\version.dll canh chrome.exe, kem chrome++.ini neu can.
echo  2. Kiem tra data_dir va cache_dir trong chrome++.ini de biet vi tri Data/Cache.
echo  3. Edge: setdll-x64.exe /d:version.dll msedge.exe
echo  4. Thu mo chrome.exe voi URL: https://example.com/?content-type=x
echo  5. Neu hook loi: mo DebugView va tim "chrome++ mini:".
endlocal
exit /b 0

:nogit
echo [LOI] Tu dong tai/cai Git that bai hoac khong tim thay git.exe sau khi cai.
echo Kiem tra ket noi Internet va thu cai Git for Windows: https://git-scm.com/download/win
goto :fail

:noxmake
echo [LOI] Tu dong tai/cai xmake that bai hoac khong tim thay xmake.exe sau khi cai.
echo Kiem tra ket noi Internet va thu cai theo huong dan: https://xmake.io
goto :fail

:novs
echo [LOI] Khong tim thay MSVC C++ x64 hoac moi truong compiler chua san sang.
echo Can Visual Studio 2022 Build Tools voi workload Desktop development with C++.
echo Neu can cai thu cong: https://aka.ms/vs/17/release/vs_buildtools.exe
goto :fail

:notarget
echo [LOI] Thu muc dich khong ton tai: "%TARGET%"
goto :fail

:buildfail
echo.
echo --- Cac file .lib da tao ra (de tim detours.lib) ---
dir /s /b build\*.lib 2>nul

:fail
echo.
echo ===== THAT BAI =====
endlocal
exit /b 1
