# Chrome++ Next Mini

**English** | [Tiếng Việt](README.vi.md)

A minimal portable build based on the existing logic of [Chrome++ Next](https://github.com/Bush2021/chrome_plus). It keeps only the Portable feature and drops most of the advanced features of the original.

## Installation

Download the `edge_portable-*.zip` package from the [Releases](https://github.com/bibicadotnet/chrome-next-mini/releases/latest) page and extract it, then follow the instructions for your browser:

* **For Chrome / Chromium / Brave / Helium / Vivaldi / Cốc Cốc / Catsxp / Yandex:**
  - Copy `chrome++.ini` and `version.dll` into the same folder as the browser's main executable (`.exe`) (`chrome.exe`, `brave.exe`, `browser.exe`... depending on the browser).

* **For Edge:**
  - Copy `chrome++.ini`, `setdll-x64.exe` and `version.dll` into the same folder as `msedge.exe`.
  - Open PowerShell in that folder and run:
     ```powershell
     .\setdll-x64.exe /d:version.dll msedge.exe
     ```

## Build from source (Windows)

Prefer to build `version.dll` yourself instead of downloading the release? Use the included `build_windows.bat`. The GitHub Actions workflow runs this same file.

**Requirements:** Windows 10 (1803) or newer, x64, and an internet connection. Installed Visual Studio, LLVM and CMake are ignored: a pinned portable LLVM (clang-cl) + MSVC headers/libs + Windows SDK + VC-LTL is downloaded into `.toolchain` on the first run. Local and GitHub builds give identical `version.dll` and `setdll-x64.exe`; compare `dist\SHA256SUMS.txt`.

Maintainers: run `update_toolchain.ps1` once and commit `build_windows.bat` to pin the download links.

**Build**

1. [Download](https://github.com/bibicadotnet/chrome-next-mini/archive/main.zip) or clone this repository.
2. Double-click `build_windows.bat` (or run it from a terminal).
3. When it finishes, the result is in the `dist\` folder: `version.dll`, `setdll-x64.exe` and `chrome++.ini`. Then follow the [Installation](#installation) steps above. The window stays open when you double-click the script, so you can read the instructions.

Optionally, pass your browser's folder to copy the result there right after the build:

```bat
build_windows.bat "D:\Chrome\App"
```

This copies `version.dll` into that folder (an existing one is kept as `version.dll.bak`), and also copies `chrome++.ini` if it is not there yet.

## Warnings

- The patching method used to run in portable mode may occasionally be flagged as malware by Microsoft Defender Antivirus (usually the warning goes away after 3-7 days, once Microsoft updates its definitions).
- DRM-protected video and audio content, such as Netflix and Spotify, will not play.

## Default chrome++.ini configuration

The simplest options possible:

```ini
[general]
data_dir=%app%\..\Data
cache_dir=%app%\..\Cache
extensions_dir=%app%\..\Extensions
command_line=
policy_key=Portable
```

## Configuration

| Option | Description |
| --- | --- |
| `data_dir`, `cache_dir` | Folders where data and cache are stored. |
| `extensions_dir` | Folder for sideloaded extensions (downloaded manually, not from the Store) that you want to carry over when switching machines. [Details below](#using-external-extensions-extensions_dir). |
| `command_line` | Extra launch arguments for the browser, separated by spaces, e.g. `--lang=vi --no-first-run`. |
| `policy_key` | Set a custom name (e.g. `Portable`, `v138`) so this build reads its policy settings from its own registry branch, separate from the original installed browser and from other portable copies. Leave empty to use the default shared branch. [Details below](#custom-policy-configuration-policy_key). |

---

### Using external extensions (`extensions_dir`)
> This feature is not supported on [Chrome](https://www.google.com/chrome/)
1. Close the browser (if it is running).
2. Copy the extracted extension folder into the `Extensions` folder (created on the first run, next to `Data`/`Cache`).
3. Reopen the browser. The extension is loaded automatically, nothing else to do.

---

### Custom policy configuration (`policy_key`)

By default `policy_key=Portable` is enabled, so the portable build reads its configuration from a separate registry branch and avoids conflicts with the browser installed on your machine.

1. Set an identifying name in `chrome++.ini` (the default is `policy_key=Portable`).

2. Create a text file with the `.reg` extension (e.g. `policy.reg`) with the sample content below (change `Microsoft\Edge_Portable` to the browser you use: `Google\Chrome_Portable`, `Chromium_Portable`, `BraveSoftware\Brave_Portable`, `CocCoc_Portable`...):

```reg
Windows Registry Editor Version 5.00

; Reset to default
[-HKEY_LOCAL_MACHINE\Software\Policies\Microsoft\Edge_Portable]
; Apply settings
[HKEY_CURRENT_USER\SOFTWARE\Policies\Microsoft\Edge_Portable]
"ApplicationBoundEncryptionEnabled"=dword:00000000
```

> **Note:** `policy_key` only supports the browsers in the list below:
> * **Microsoft Edge:** `[HKEY_CURRENT_USER\SOFTWARE\Policies\Microsoft\Edge_Portable]`
> * **Google Chrome:** `[HKEY_CURRENT_USER\SOFTWARE\Policies\Google\Chrome_Portable]`
> * **Chromium:** `[HKEY_CURRENT_USER\SOFTWARE\Policies\Chromium_Portable]`
> * **Brave:** `[HKEY_CURRENT_USER\SOFTWARE\Policies\BraveSoftware\Brave_Portable]`
> * **Cốc Cốc:** `[HKEY_CURRENT_USER\SOFTWARE\Policies\CocCoc_Portable]`
> * **Catsxp:** `[HKEY_CURRENT_USER\SOFTWARE\Policies\CatsxpSoftware\Catsxp_Portable]`
> * **Helium:** `[HKEY_CURRENT_USER\SOFTWARE\Policies\Helium_Portable]`
> * **Vivaldi:** `[HKEY_CURRENT_USER\SOFTWARE\Policies\Vivaldi_Portable]`
> * **Yandex Browser:** `[HKEY_CURRENT_USER\SOFTWARE\Policies\YandexBrowser_Portable]`
>
> *(If you change `policy_key` to another name, replace the `_Portable` suffix with `_<new_name>` accordingly).*

3. Double-click the `.reg` file you just created to load it into the Registry, then restart the browser (check at `edge://policy` or `chrome://policy`). If you want to use the system's default policy instead, just leave it empty: `policy_key=`.
