#include <windows.h>
#include <wincrypt.h>
#include <psapi.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <propkey.h>
#include <shobjidl.h>
#include <intrin.h>
#include <aclapi.h>
#include <sddl.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <functional>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <xutility>

#include "detours.h"

// ============================================================
// What the C++ runtime calls when it is out of memory or a container is
// misused. The runtime's own versions throw, which links in exception
// handling although nothing here catches. These end the process instead.
// Taken from Chrome++ Next (src/crt.cc), GPL-3.0.
// ============================================================
void* operator new(size_t size) {
  void* const memory = std::malloc(size ? size : 1);
  if (!memory) {
    __fastfail(FAST_FAIL_FATAL_APP_EXIT);
  }
  return memory;
}

// Without this the CRT's nothrow new is linked in. It has a try/catch, which
// brings the whole C++ exception runtime with it.
void* operator new(size_t size, const std::nothrow_t&) noexcept {
  return std::malloc(size ? size : 1);
}

void operator delete(void* memory) noexcept {
  std::free(memory);
}

void operator delete(void* memory, size_t) noexcept {
  std::free(memory);
}

namespace std {

[[noreturn]] void _Xlength_error(const char*) {
  __fastfail(FAST_FAIL_FATAL_APP_EXIT);
}

[[noreturn]] void _Xout_of_range(const char*) {
  __fastfail(FAST_FAIL_FATAL_APP_EXIT);
}

[[noreturn]] void _Xbad_function_call() {
  __fastfail(FAST_FAIL_FATAL_APP_EXIT);
}

}  // namespace std

// Lightweight lock (avoids pulling the STL mutex machinery into the DLL).
struct SrwMutex {
  SRWLOCK l = SRWLOCK_INIT;
  void lock() { ::AcquireSRWLockExclusive(&l); }
  void unlock() { ::ReleaseSRWLockExclusive(&l); }
};

// Lightweight unsigned -> wstring (avoids std::to_wstring / <charconv> bits).
static std::wstring UIntToWString(unsigned long v) {
  wchar_t buf[24];
  int i = 24;
  do { buf[--i] = static_cast<wchar_t>(L'0' + v % 10); v /= 10; } while (v);
  return std::wstring(buf + i, 24 - i);
}

// ============================================================
// The functions of Windows' version.dll. All but two are forwarded to
// kernelbase.dll, which every process has loaded. Ordinals match the system
// DLL (setdll imports ordinal 1).
// ============================================================
// lld-link (Clang build) ignores the ordinal of a forwarder. Without any
// ordinals it numbers all exports by name, which gives the same 1-17.
#ifdef __clang__
#pragma comment(linker, "/export:GetFileVersionInfoA=kernelbase.GetFileVersionInfoA")
#pragma comment(linker, "/export:GetFileVersionInfoByHandle=kernelbase.GetFileVersionInfoByHandle")
#pragma comment(linker, "/export:GetFileVersionInfoExA=kernelbase.GetFileVersionInfoExA")
#pragma comment(linker, "/export:GetFileVersionInfoExW=kernelbase.GetFileVersionInfoExW")
#pragma comment(linker, "/export:GetFileVersionInfoSizeA=kernelbase.GetFileVersionInfoSizeA")
#pragma comment(linker, "/export:GetFileVersionInfoSizeExA=kernelbase.GetFileVersionInfoSizeExA")
#pragma comment(linker, "/export:GetFileVersionInfoSizeExW=kernelbase.GetFileVersionInfoSizeExW")
#pragma comment(linker, "/export:GetFileVersionInfoSizeW=kernelbase.GetFileVersionInfoSizeW")
#pragma comment(linker, "/export:GetFileVersionInfoW=kernelbase.GetFileVersionInfoW")
#pragma comment(linker, "/export:VerFindFileA=kernelbase.VerFindFileA")
#pragma comment(linker, "/export:VerFindFileW=kernelbase.VerFindFileW")
#pragma comment(linker, "/export:VerLanguageNameA=kernelbase.VerLanguageNameA")
#pragma comment(linker, "/export:VerLanguageNameW=kernelbase.VerLanguageNameW")
#pragma comment(linker, "/export:VerQueryValueA=kernelbase.VerQueryValueA")
#pragma comment(linker, "/export:VerQueryValueW=kernelbase.VerQueryValueW")
#else
#pragma comment(linker, "/export:GetFileVersionInfoA=kernelbase.GetFileVersionInfoA,@1")
#pragma comment(linker, "/export:GetFileVersionInfoByHandle=kernelbase.GetFileVersionInfoByHandle,@2")
#pragma comment(linker, "/export:GetFileVersionInfoExA=kernelbase.GetFileVersionInfoExA,@3")
#pragma comment(linker, "/export:GetFileVersionInfoExW=kernelbase.GetFileVersionInfoExW,@4")
#pragma comment(linker, "/export:GetFileVersionInfoSizeA=kernelbase.GetFileVersionInfoSizeA,@5")
#pragma comment(linker, "/export:GetFileVersionInfoSizeExA=kernelbase.GetFileVersionInfoSizeExA,@6")
#pragma comment(linker, "/export:GetFileVersionInfoSizeExW=kernelbase.GetFileVersionInfoSizeExW,@7")
#pragma comment(linker, "/export:GetFileVersionInfoSizeW=kernelbase.GetFileVersionInfoSizeW,@8")
#pragma comment(linker, "/export:GetFileVersionInfoW=kernelbase.GetFileVersionInfoW,@9")
#pragma comment(linker, "/export:VerFindFileA=kernelbase.VerFindFileA,@10")
#pragma comment(linker, "/export:VerFindFileW=kernelbase.VerFindFileW,@11")
#pragma comment(linker, "/export:VerLanguageNameA=kernelbase.VerLanguageNameA,@14")
#pragma comment(linker, "/export:VerLanguageNameW=kernelbase.VerLanguageNameW,@15")
#pragma comment(linker, "/export:VerQueryValueA=kernelbase.VerQueryValueA,@16")
#pragma comment(linker, "/export:VerQueryValueW=kernelbase.VerQueryValueW,@17")
#endif

// x86 decorates __stdcall names (8 arguments = 32 bytes).
#ifdef _M_IX86
#pragma comment(linker, "/export:VerInstallFileA=_MyVerInstallFileA@32,@12")
#pragma comment(linker, "/export:VerInstallFileW=_MyVerInstallFileW@32,@13")
#elif defined(__clang__)
#pragma comment(linker, "/export:VerInstallFileA=MyVerInstallFileA")
#pragma comment(linker, "/export:VerInstallFileW=MyVerInstallFileW")
#else
#pragma comment(linker, "/export:VerInstallFileA=MyVerInstallFileA,@12")
#pragma comment(linker, "/export:VerInstallFileW=MyVerInstallFileW,@13")
#endif

// VerInstallFile* aren't in kernelbase.dll: load the system DLL when used.
static FARPROC FindInWindowsVersionDll(const char* name) {
  // The name alone would find this DLL.
  wchar_t directory[MAX_PATH];
  const UINT length = GetSystemDirectoryW(directory, MAX_PATH);
  if (length == 0 || length >= MAX_PATH) return nullptr;
  const std::wstring path =
      std::wstring(directory, length) + L"\\version.dll";
  const HMODULE dll = LoadLibraryW(path.c_str());
  return dll ? GetProcAddress(dll, name) : nullptr;
}

extern "C" DWORD APIENTRY MyVerInstallFileA(
    DWORD flags, LPCSTR source_name, LPCSTR target_name, LPCSTR source_dir,
    LPCSTR target_dir, LPCSTR current_dir, LPSTR temp_name,
    PUINT temp_name_size) {
  const auto install = reinterpret_cast<decltype(&VerInstallFileA)>(
      FindInWindowsVersionDll("VerInstallFileA"));
  return install ? install(flags, source_name, target_name, source_dir,
                           target_dir, current_dir, temp_name, temp_name_size)
                 : VIF_OUTOFMEMORY;
}

extern "C" DWORD APIENTRY MyVerInstallFileW(
    DWORD flags, LPCWSTR source_name, LPCWSTR target_name, LPCWSTR source_dir,
    LPCWSTR target_dir, LPCWSTR current_dir, LPWSTR temp_name,
    PUINT temp_name_size) {
  const auto install = reinterpret_cast<decltype(&VerInstallFileW)>(
      FindInWindowsVersionDll("VerInstallFileW"));
  return install ? install(flags, source_name, target_name, source_dir,
                           target_dir, current_dir, temp_name, temp_name_size)
                 : VIF_OUTOFMEMORY;
}

// ============================================================
// Helpers — mirror upstream utils.cc
// ============================================================

// With long paths enabled the path can pass MAX_PATH, up to the 32767
// characters of the `\\?\` form.
static std::wstring GetExePath() {
  constexpr DWORD kMaxLength = 32768;
  for (DWORD size = 512; size <= kMaxLength; size *= 2) {
    std::wstring path(size, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), size);
    if (length == 0) return L"";
    if (length < size) {
      path.resize(length);
      return path;
    }
  }
  return L"";
}

static const std::wstring& GetAppDir() {
  static const std::wstring app_dir = [] {
    const std::wstring path = GetExePath();
    const size_t pos = path.find_last_of(L'\\');
    if (pos == std::wstring::npos) return std::wstring();
    // "C:\chrome.exe" -> "C:\" (keep the root separator).
    if (pos == 2 && path[1] == L':') return path.substr(0, 3);
    return path.substr(0, pos);
  }();
  return app_dir;
}

static const std::wstring& GetIniPath() {
  static const std::wstring ini_path = GetAppDir() + L"\\chrome++.ini";
  return ini_path;
}

// ============================================================
// chrome++.ini sync: creates the file if missing, adds any key this build
// recognizes that the file doesn't have yet (with its default value), and
// removes any key under [general] that isn't recognized anymore (e.g.
// `win32k`, dropped once the sandbox mitigation it controlled became
// unconditional). An existing recognized key is never touched -- only its
// presence is checked, never its value.
//
// The template below is the single source of truth for which keys are
// valid and what their defaults are; it's the same content shipped as
// chrome++.ini, kept in sync with it by hand, not generated from it.
// Default values are written exactly as given here (e.g. the unexpanded
// `%app%\..\Data`) -- never a resolved absolute path, which would freeze
// the file to one machine/location and defeat the point of defaulting.
//
// Best-effort throughout: if the file is open elsewhere and a write fails,
// that key is simply left as it was; GetIniInt/GetIniString already fall
// back to the same in-code default for a key missing from the file, so
// this session's actual behavior is unaffected either way. Runs once, in
// the first-launch (pre-"--portable") process only.
static std::wstring ToLowerCopy(const std::wstring& s) {
  std::wstring out = s;
  for (wchar_t& c : out) c = static_cast<wchar_t>(::towlower(c));
  return out;
}

static const wchar_t* const kIniTemplate =
    L"data_dir=%app%\\..\\Data\r\n"
    L"cache_dir=%app%\\..\\Cache\r\n"
    L"extensions_dir=%app%\\..\\Extensions\r\n"
    L"command_line=\r\n"
    L"policy_key=Portable\r\n";

static std::vector<std::pair<std::wstring, std::wstring>> ParseIniTemplate() {
  std::vector<std::pair<std::wstring, std::wstring>> out;
  std::wstring_view rest(kIniTemplate);
  while (!rest.empty()) {
    const size_t nl = rest.find(L'\n');
    std::wstring_view line = rest.substr(0, nl);
    rest = (nl == std::wstring_view::npos) ? std::wstring_view()
                                           : rest.substr(nl + 1);
    while (!line.empty() && line.back() == L'\r') line.remove_suffix(1);
    const size_t first = line.find_first_not_of(L" \t");
    if (first == std::wstring_view::npos || line[first] == L';') continue;
    const size_t eq = line.find(L'=');
    if (eq == std::wstring_view::npos) continue;
    out.emplace_back(std::wstring(line.substr(0, eq)),
                     std::wstring(line.substr(eq + 1)));
  }
  return out;
}

// Single source of truth for every ini default: reads it straight out of
// kIniTemplate instead of a second, independently-maintained hardcoded
// value (which drifted once already -- LoadConfig's old default for
// `policy_key` was "", not kIniTemplate's "Portable", so the very first
// launch on a machine with no chrome++.ini yet used a different policy_key
// than what SyncIniWithTemplate wrote to disk moments later).
static std::wstring TemplateDefault(const wchar_t* key) {
  for (const auto& [k, v] : ParseIniTemplate())
    if (lstrcmpiW(k.c_str(), key) == 0) return v;
  return L"";  // not reached for any of the keys actually queried below
}

// GetPrivateProfile*W reads a file with no UTF-16 BOM as ANSI, so a UTF-8
// chrome++.ini holding a path like `D:\Dữ liệu\Data` would be read as
// mojibake (and a file created by WritePrivateProfileString is ANSI too).
// A missing file is therefore created as UTF-16 LE with a BOM, and an
// existing one containing non-ASCII bytes is converted to that (as UTF-8
// when it is valid UTF-8, otherwise as the ANSI code page). A pure-ASCII
// file is left alone: both encodings read identically.
static bool WriteUtf16Ini(const std::wstring& path, const std::wstring& text) {
  const std::wstring tmp = path + L".tmp";
  ::DeleteFileW(tmp.c_str());
  HANDLE h = ::CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  const wchar_t bom = 0xFEFF;
  DWORD written = 0;
  bool ok = ::WriteFile(h, &bom, sizeof(bom), &written, nullptr) &&
            written == sizeof(bom);
  if (ok && !text.empty()) {
    const DWORD bytes = static_cast<DWORD>(text.size() * sizeof(wchar_t));
    ok = ::WriteFile(h, text.data(), bytes, &written, nullptr) &&
         written == bytes;
  }
  ::CloseHandle(h);
  if (ok && ::MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING))
    return true;
  ::DeleteFileW(tmp.c_str());
  return false;
}

static std::wstring DecodeIniBytes(const std::vector<uint8_t>& bytes) {
  const uint8_t* p = bytes.data();
  size_t n = bytes.size();
  if (n >= 3 && p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF) {
    p += 3;
    n -= 3;
  }
  if (n == 0) return L"";
  UINT cp = CP_UTF8;
  DWORD flags = MB_ERR_INVALID_CHARS;
  int len = ::MultiByteToWideChar(cp, flags, reinterpret_cast<LPCSTR>(p),
                                  static_cast<int>(n), nullptr, 0);
  if (len <= 0) {
    cp = CP_ACP;
    flags = 0;
    len = ::MultiByteToWideChar(cp, flags, reinterpret_cast<LPCSTR>(p),
                                static_cast<int>(n), nullptr, 0);
  }
  if (len <= 0) return L"";
  std::wstring out(static_cast<size_t>(len), L'\0');
  ::MultiByteToWideChar(cp, flags, reinterpret_cast<LPCSTR>(p),
                        static_cast<int>(n), out.data(), len);
  return out;
}

static void EnsureIniUtf16() {
  const std::wstring& path = GetIniPath();
  HANDLE h = ::CreateFileW(
      path.c_str(), GENERIC_READ,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    if (::GetLastError() == ERROR_FILE_NOT_FOUND)
      WriteUtf16Ini(path, L"[general]\r\n");
    return;
  }
  constexpr ULONGLONG kMaxIniBytes = 1024 * 1024;
  LARGE_INTEGER size{};
  std::vector<uint8_t> bytes;
  bool ok = ::GetFileSizeEx(h, &size) && size.QuadPart >= 0 &&
            static_cast<ULONGLONG>(size.QuadPart) <= kMaxIniBytes;
  if (ok) {
    bytes.resize(static_cast<size_t>(size.QuadPart));
    DWORD read = 0;
    ok = bytes.empty() ||
         (::ReadFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &read,
                     nullptr) &&
          read == bytes.size());
  }
  ::CloseHandle(h);
  if (!ok) return;

  if (bytes.empty()) {
    WriteUtf16Ini(path, L"[general]\r\n");
    return;
  }
  // Already UTF-16 (LE or BE): nothing to do.
  if (bytes.size() >= 2 && ((bytes[0] == 0xFF && bytes[1] == 0xFE) ||
                            (bytes[0] == 0xFE && bytes[1] == 0xFF)))
    return;
  bool needs_conversion =
      bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB &&
      bytes[2] == 0xBF;
  if (!needs_conversion) {
    for (uint8_t b : bytes) {
      if (b >= 0x80) {
        needs_conversion = true;
        break;
      }
    }
  }
  if (!needs_conversion) return;

  const std::wstring decoded = DecodeIniBytes(bytes);
  std::wstring text;
  text.reserve(decoded.size() + decoded.size() / 8);
  for (wchar_t c : decoded) {
    if (c == L'\r') continue;
    if (c == L'\n') text += L"\r\n";
    else text += c;
  }
  WriteUtf16Ini(path, text);
}

static void SyncIniWithTemplate() {
  EnsureIniUtf16();

  // Read whatever [general] currently has (empty/absent if the file has no
  // such section yet -- WritePrivateProfileSectionW below creates it), both
  // as raw lines and as key (lowercased) -> value, so an existing value is
  // carried over as-is rather than reset to the template's default.
  std::vector<std::wstring> existing_lines;
  std::vector<std::pair<std::wstring, std::wstring>> existing;
  {
    std::vector<wchar_t> buffer(512);
    while (true) {
      const DWORD read = GetPrivateProfileSectionW(
          L"general", buffer.data(), static_cast<DWORD>(buffer.size()),
          GetIniPath().c_str());
      if (read < buffer.size() - 2) break;
      buffer.resize(buffer.size() * 2);
    }
    for (const wchar_t* p = buffer.data(); *p; p += wcslen(p) + 1) {
      const std::wstring entry(p);
      existing_lines.push_back(entry);
      const size_t eq = entry.find(L'=');
      if (eq == std::wstring::npos) continue;
      existing.emplace_back(ToLowerCopy(entry.substr(0, eq)),
                            entry.substr(eq + 1));
    }
  }

  // Rebuild [general] in template order: each recognized key keeps its
  // existing value if the file had one, otherwise gets the template's
  // default. Anything not in the template is left out.
  std::vector<std::wstring> new_lines;
  for (const auto& [key, default_value] : ParseIniTemplate()) {
    const std::wstring wanted = ToLowerCopy(key);
    const std::wstring* value = &default_value;
    for (const auto& [k, v] : existing)
      if (k == wanted) value = &v;  // a repeated key: the last one wins
    new_lines.push_back(key + L"=" + *value);
  }

  // Nothing to change: don't touch the file. (This runs on every launch,
  // including each link click, and a pointless rewrite costs disk I/O and
  // can fail against a file another process has open.)
  if (new_lines == existing_lines) return;

  std::wstring section;
  for (const auto& line : new_lines) {
    section += line;
    section += L'\0';
  }
  section += L'\0';
  WritePrivateProfileSectionW(L"general", section.c_str(), GetIniPath().c_str());
}

static std::wstring GetIniString(const wchar_t* section, const wchar_t* key,
                                 const wchar_t* def = L"") {
  std::vector<wchar_t> buffer(100);
  while (true) {
    const DWORD read = GetPrivateProfileStringW(
        section, key, def, buffer.data(), static_cast<DWORD>(buffer.size()),
        GetIniPath().c_str());
    if (read >= buffer.size() - 1) {
      buffer.resize(buffer.size() * 2);
    } else {
      break;
    }
  }
  return buffer.data();
}

static int GetIniInt(const wchar_t* section, const wchar_t* key, int def) {
  return static_cast<int>(
      GetPrivateProfileIntW(section, key, def, GetIniPath().c_str()));
}

// Returns the absolute, normalized form of `path`, or `path` unchanged when
// it can't be resolved.
static std::wstring GetAbsolutePath(const std::wstring& path) {
  const DWORD size = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
  if (size == 0) return path;
  std::wstring buffer(size, L'\0');
  const DWORD length =
      GetFullPathNameW(path.c_str(), size, buffer.data(), nullptr);
  if (length == 0 || length >= size) return path;
  buffer.resize(length);
  return buffer;
}

static std::wstring ExpandEnvironmentPath(const std::wstring& path) {
  std::vector<wchar_t> buffer(MAX_PATH);
  DWORD expanded = ExpandEnvironmentStringsW(
      path.c_str(), buffer.data(), static_cast<DWORD>(buffer.size()));
  if (expanded == 0) return path;
  if (expanded > buffer.size()) {
    buffer.resize(expanded);
    expanded = ExpandEnvironmentStringsW(
        path.c_str(), buffer.data(), static_cast<DWORD>(buffer.size()));
    if (expanded == 0 || expanded > buffer.size()) return path;
  }
  return std::wstring(buffer.data());
}

static void ReplaceStringInPlace(std::wstring& subject,
                                 std::wstring_view search,
                                 std::wstring_view replace) {
  size_t pos = 0;
  while ((pos = subject.find(search, pos)) != std::wstring::npos) {
    subject.replace(pos, search.size(), replace);
    pos += replace.size();
  }
}

// Wraps `str` in double quotes when it has a space, doubling any quote inside.
static std::wstring QuoteSpaceIfNeeded(const std::wstring& str) {
  if (str.find(L' ') == std::wstring::npos) return str;
  std::wstring escaped(L"\"");
  for (wchar_t c : str) {
    if (c == L'"') escaped += L'"';
    escaped += c;
  }
  // Backslashes right before the closing quote would escape it
  // (CommandLineToArgvW), so double them: `"C:\a b\"` -> `"C:\a b\\"`.
  size_t trailing = 0;
  while (trailing < str.size() && str[str.size() - 1 - trailing] == L'\\')
    ++trailing;
  escaped.append(trailing, L'\\');
  escaped += L'"';
  return escaped;
}

// Logs a failed Detours transaction to the debugger (DebugView).
static void LogDetourStatus(const wchar_t* what, LONG status) {
  if (status == NO_ERROR) return;
  wchar_t text[128];
  wsprintfW(text, L"chrome++ mini: %s failed: %ld\n", what,
            static_cast<long>(status));
  OutputDebugStringW(text);
}

// ------------------------------------------------------------
// Import-thunk skipping.
//
// Some Windows 10 exports start with an import thunk (`jmp [rip+disp32]`,
// encoded FF 25 .. or 48 FF 25 ..). Detours skips the 6-byte FF 25 form on
// its own but NOT the 7-byte REX.W form, so it would hook the thunk itself
// and relocate that rip-relative `jmp` into the trampoline. The trampoline
// is only guaranteed to sit within +-2GB of the *function*, not of the thunk's
// IAT slot, so the relocated disp32 can overflow and the jump lands on the
// wrong address (observed crash: AV at 0xFFFFFFFFFFFFFFFF inside the
// trampoline of SetCurrentProcessExplicitAppUserModelID in shell32).
// Following the thunk to the real function first avoids this: the real
// function normally starts with an ordinary prologue.
// ------------------------------------------------------------
static HMODULE ModuleOf(const void* p) {
  HMODULE m = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                         GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCWSTR>(p), &m);
  return m;
}

static void* SkipImportThunk(void* fn) {
  for (int i = 0; i < 4; ++i) {
    const BYTE* p = static_cast<const BYTE*>(fn);
    size_t len = 0;
    if (p[0] == 0xFF && p[1] == 0x25) len = 6;
    else if (p[0] == 0x48 && p[1] == 0xFF && p[2] == 0x25) len = 7;
    else break;
    int32_t disp = 0;
    memcpy(&disp, p + len - 4, sizeof(disp));
    void* next = nullptr;
    memcpy(&next, p + len + disp, sizeof(next));
    // Stop on a null slot, a target outside any loaded module (e.g. already
    // redirected by someone else), or a jump inside the same module
    // (delay-load stub and the like).
    const HMODULE next_module = next ? ModuleOf(next) : nullptr;
    if (!next_module || next_module == ModuleOf(fn)) break;
    fn = next;
  }
  return fn;
}

// Drop-in replacement for DetourAttach() on every API hook: resolves import
// thunks first, then attaches. *slot ends up holding the trampoline after a
// successful DetourTransactionCommit(), as with plain DetourAttach().
static LONG AttachHook(void** slot, void* detour) {
  *slot = SkipImportThunk(*slot);
  return DetourAttach(slot, detour);
}

// ============================================================
// Config — read chrome++.ini once, at start of the browser process.
// Hooks must never read the ini themselves (they run on every call).
// GetConfig() is first called from Loader(), before any hook is attached.
// Mirrors upstream config.cc.
// ============================================================
struct Config {
  std::wstring command_line;
  std::wstring policy_key;
  std::optional<std::wstring> user_data_dir;
  std::optional<std::wstring> disk_cache_dir;
  std::optional<std::wstring> extensions_dir;
};

// "none" -> no switch is passed (browser default); blank or missing ->
// kIniTemplate's default for this key (e.g. `%app%\..\Data`); otherwise
// env vars and %app% expand.
// Drops trailing backslashes, keeping a drive root like `C:\` intact. A
// trailing one would otherwise end up as `\"` in the relaunch command line
// and double up when a child name is appended.
static std::wstring TrimTrailingBackslash(std::wstring p) {
  while (p.size() > 1 && p.back() == L'\\') {
    if (p.size() == 3 && p[1] == L':') break;
    p.pop_back();
  }
  return p;
}

static std::optional<std::wstring> LoadDirPath(const wchar_t* key) {
  const std::wstring template_default = TemplateDefault(key);
  std::wstring value = GetIniString(L"general", key, template_default.c_str());
  if (lstrcmpiW(value.c_str(), L"none") == 0) return std::nullopt;
  if (value.empty()) value = template_default;
  std::wstring expanded = ExpandEnvironmentPath(value);
  ReplaceStringInPlace(expanded, L"%app%", GetAppDir());
  return TrimTrailingBackslash(GetAbsolutePath(expanded));
}

static Config LoadConfig() {
  Config c;
  c.command_line = GetIniString(L"general", L"command_line",
                                 TemplateDefault(L"command_line").c_str());
  c.policy_key = GetIniString(L"general", L"policy_key",
                               TemplateDefault(L"policy_key").c_str());
  c.user_data_dir = LoadDirPath(L"data_dir");
  c.disk_cache_dir = LoadDirPath(L"cache_dir");
  c.extensions_dir = LoadDirPath(L"extensions_dir");
  return c;
}

static const Config& GetConfig() {
  static const Config config = LoadConfig();
  return config;
}

// ============================================================
// FakeGetComputerName / FakeGetVolumeInformation
// Prevent profile from binding to a specific machine or drive
// https://source.chromium.org/chromium/chromium/src/+/main:rlz/win/lib/machine_id_win.cc;l=41
// ============================================================
static auto RawGetVolumeInformationW = GetVolumeInformationW;
static auto RawGetComputerNameW      = GetComputerNameW;

static BOOL WINAPI FakeGetComputerName(LPTSTR, LPDWORD) {
  return FALSE;
}

static BOOL WINAPI FakeGetVolumeInformation(
    LPCTSTR lpRootPathName, LPTSTR lpVolumeNameBuffer, DWORD nVolumeNameSize,
    LPDWORD lpVolumeSerialNumber, LPDWORD lpMaximumComponentLength,
    LPDWORD lpFileSystemFlags, LPTSTR lpFileSystemNameBuffer,
    DWORD nFileSystemNameSize) {
  if (lpVolumeSerialNumber != nullptr)
    return FALSE;
  return RawGetVolumeInformationW(
      lpRootPathName, lpVolumeNameBuffer, nVolumeNameSize,
      lpVolumeSerialNumber, lpMaximumComponentLength, lpFileSystemFlags,
      lpFileSystemNameBuffer, nFileSystemNameSize);
}

// ============================================================
// UpdateProcThreadAttribute hook
// Strips BlockNonMicrosoftBinaries so unsigned DLLs load in child processes
// ============================================================
static auto RawUpdateProcThreadAttribute = UpdateProcThreadAttribute;

static const DWORD64 kBlockNonMicrosoftBinariesAlwaysOn = 0x00000001ui64 << 44;
static const DWORD64 kWin32kSystemCallDisableAlwaysOn   = 0x00000001ui64 << 28;

static BOOL WINAPI MyUpdateProcThreadAttribute(
    LPPROC_THREAD_ATTRIBUTE_LIST lpAttributeList,
    DWORD dwFlags, DWORD_PTR Attribute,
    PVOID lpValue, SIZE_T cbSize,
    PVOID lpPreviousValue, PSIZE_T lpReturnSize) {
  if (Attribute == PROC_THREAD_ATTRIBUTE_MITIGATION_POLICY &&
      cbSize >= sizeof(DWORD64)) {
    PDWORD64 policy = static_cast<PDWORD64>(lpValue);
    policy[0] &= ~kBlockNonMicrosoftBinariesAlwaysOn;
    // Always lifted, unconditionally: without it, some machines fail to
    // start at all (STATUS_DLL_INIT_FAILED) because this DLL depends on
    // user32 in sandboxed child processes. This is one more sandbox layer
    // traded away on top of the ones the portable patch already removes
    // (unsigned DLL, DPAPI bypass) -- not configurable, since there's no
    // real benefit to keeping it conditional once that trade is accepted.
    policy[0] &= ~kWin32kSystemCallDisableAlwaysOn;
  }
  return RawUpdateProcThreadAttribute(lpAttributeList, dwFlags, Attribute,
                                      lpValue, cbSize, lpPreviousValue,
                                      lpReturnSize);
}

// ============================================================
// CryptProtect/Unprotect hooks — portable profile
// ============================================================
static auto RawCryptProtectData   = CryptProtectData;
static auto RawCryptUnprotectData = CryptUnprotectData;

static BOOL WINAPI MyCryptProtectData(
    DATA_BLOB* pDataIn, LPCWSTR, DATA_BLOB*, PVOID,
    CRYPTPROTECT_PROMPTSTRUCT*, DWORD, DATA_BLOB* pDataOut) {
  pDataOut->cbData = pDataIn->cbData;
  pDataOut->pbData = static_cast<BYTE*>(LocalAlloc(LMEM_FIXED, pDataOut->cbData));
  if (!pDataOut->pbData) return FALSE;
  memcpy(pDataOut->pbData, pDataIn->pbData, pDataOut->cbData);
  return TRUE;
}

static BOOL WINAPI MyCryptUnprotectData(
    DATA_BLOB* pDataIn, LPWSTR* ppszDataDescr, DATA_BLOB* pOptionalEntropy,
    PVOID pvReserved, CRYPTPROTECT_PROMPTSTRUCT* pPromptStruct,
    DWORD dwFlags, DATA_BLOB* pDataOut) {
  if (RawCryptUnprotectData(pDataIn, ppszDataDescr, pOptionalEntropy,
                             pvReserved, pPromptStruct, dwFlags, pDataOut))
    return TRUE;
  pDataOut->cbData = pDataIn->cbData;
  pDataOut->pbData = static_cast<BYTE*>(LocalAlloc(LMEM_FIXED, pDataOut->cbData));
  if (!pDataOut->pbData) return FALSE;
  memcpy(pDataOut->pbData, pDataIn->pbData, pDataOut->cbData);
  return TRUE;
}

// ============================================================
// MakeGreen — bundles FakeGetComputerName, FakeGetVolumeInformation,
// MyUpdateProcThreadAttribute, MyCryptProtectData, MyCryptUnprotectData.
//
// Mirrors chrome_plus's green.cc MakeGreen(): this must only ever be
// called for the main browser process (see Loader() below), never
// unconditionally from DllMain. Attaching these hooks in every process
// image loads version.dll into (renderer, GPU, utility, crashpad-handler,
// ...) is NOT what the upstream project does and must be avoided —
// MyUpdateProcThreadAttribute in particular affects every child process
// spawn made by whichever process it runs in, so it must stay scoped to
// the single browser process that actually spawns children on behalf of
// the user.
// ============================================================

// ============================================================
// Portable extension IDs (key injection)
//
// An unpacked extension (loaded via --load-extension) that has no "key"
// field in its manifest.json gets an ID derived from the hash of its
// absolute disk path (crx_file::id_util::GenerateIdForPath). That path
// differs machine to machine (drive letter, parent folder name), so the
// extension's ID, stored data and pinned-to-toolbar state are lost whenever
// the portable folder is moved. Adding a "key" (base64 DER
// SubjectPublicKeyInfo of an RSA public key) makes the ID depend on that
// key instead, which stays constant.
//
// Rather than editing the user's manifest.json on disk (which an extension
// update can silently overwrite, dropping the key again), the key is kept
// in a sidecar file next to the manifest and injected into the content the
// browser reads at startup, via hooks on CreateFileW/GetFileSizeEx/
// ReadFile/CloseHandle. The real manifest.json is never modified.
//
// NOT independently verified on real Windows/Edge: the RSA key generation
// and DER encoding below are expected to match what
// `openssl pkey -pubout -outform DER` produces, and the read-hook trio is
// expected to look consistent to the browser's JSON parser, but neither has
// been exercised on a live build. Verify before relying on it: load a test
// extension, confirm chrome://extensions shows a valid 32-char id, then
// move/rename the portable folder and confirm the id does not change.
// ============================================================

namespace ext_portable {

constexpr const wchar_t* kSidecarName = L".mini-key";
constexpr const wchar_t* kManifestName = L"manifest.json";
constexpr int kMaxScanDepth = 8;
constexpr DWORD kMaxManifestBytes = 4 * 1024 * 1024;  // sanity cap

struct ManagedExtension {
  std::wstring dir_lc;      // normalized (see NormalizeForMatch), ends in '\'
  std::wstring dir_alt_lc;  // same for the fully resolved path (junction /
                            // subst / symlink); empty when identical
  std::wstring dir_short_lc;  // 8.3 form passed to --load-extension when the
                              // path has a ','; empty otherwise
  std::string key_b64;      // base64 DER SubjectPublicKeyInfo
};

static std::vector<ManagedExtension> g_managed;  // built once at startup,
                                                  // read-only afterward

// Every extension directory found under extensions_dir that can safely be
// loaded -- used to build --load-extension: it either ships its own "key",
// or we hold a persisted one for it. An extension without a key that could
// not be persisted is left out, so it never runs with an unstable ID. A
// SUBSET of these (the ones without their own key) also end up in
// g_managed, for the manifest-read hooks.
static std::vector<std::wstring> g_load_dirs;

static std::wstring JoinPath(const std::wstring& dir, const std::wstring& name) {
  if (!dir.empty() && dir.back() == L'\\') return dir + name;
  return dir + L'\\' + name;
}

// Lowercase, '/' -> '\', and no `\\?\` / `\??\` / `\\?\UNC\` prefix, so a
// path as Chromium spells it compares equal to one as we spell it.
static std::wstring NormalizeForMatch(std::wstring p) {
  for (wchar_t& c : p) {
    if (c == L'/') c = L'\\';
    else c = static_cast<wchar_t>(::towlower(c));
  }
  if (p.rfind(L"\\\\?\\unc\\", 0) == 0) {
    p = L"\\\\" + p.substr(8);
  } else if (p.rfind(L"\\\\?\\", 0) == 0 || p.rfind(L"\\??\\", 0) == 0) {
    p.erase(0, 4);
  }
  return p;
}

static std::wstring WithTrailingBackslash(std::wstring p) {
  if (!p.empty() && p.back() != L'\\') p += L'\\';
  return p;
}

// Final path of `dir` after resolving junctions, symlinks and subst drives,
// normalized. Empty on failure.
static std::wstring ResolveFinalPath(const std::wstring& dir) {
  HANDLE h = ::CreateFileW(
      dir.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
      nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
  if (h == INVALID_HANDLE_VALUE) return {};
  std::wstring buf(MAX_PATH, L'\0');
  DWORD n = ::GetFinalPathNameByHandleW(h, buf.data(),
                                        static_cast<DWORD>(buf.size()),
                                        FILE_NAME_NORMALIZED);
  if (n >= buf.size()) {
    buf.resize(static_cast<size_t>(n) + 1);
    n = ::GetFinalPathNameByHandleW(h, buf.data(),
                                    static_cast<DWORD>(buf.size()),
                                    FILE_NAME_NORMALIZED);
  }
  ::CloseHandle(h);
  if (n == 0 || n >= buf.size()) return {};
  buf.resize(n);
  return NormalizeForMatch(std::move(buf));
}

// Reads a whole file via the plain Win32 API (not the hooked one) into a
// byte buffer. Returns false on any failure. Caps size to avoid surprises
// on an unexpectedly huge file. Shares read/write/delete so a file another
// process has open (an editor, an updater) can still be read.
static bool ReadWholeFile(const std::wstring& path, std::vector<uint8_t>* out) {
  HANDLE h = ::CreateFileW(
      path.c_str(), GENERIC_READ,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER size{};
  bool ok = ::GetFileSizeEx(h, &size) && size.QuadPart >= 0 &&
            static_cast<ULONGLONG>(size.QuadPart) <= kMaxManifestBytes;
  if (ok) {
    out->resize(static_cast<size_t>(size.QuadPart));
    DWORD read = 0;
    ok = out->empty() ||
         (::ReadFile(h, out->data(), static_cast<DWORD>(out->size()), &read,
                      nullptr) &&
          read == out->size());
  }
  ::CloseHandle(h);
  return ok;
}

// `disposition` is CREATE_NEW for the sidecar key (must fail, atomically, if
// another process already created it -- a plain check-then-write has a race
// window between the two steps) and CREATE_ALWAYS for anything else that
// just needs "write this, clobbering whatever was there". Note CREATE_ALWAYS
// over an existing HIDDEN file fails unless `attrs` includes HIDDEN too.
static bool WriteWholeFile(const std::wstring& path,
                           const std::string& content,
                           DWORD disposition = CREATE_ALWAYS,
                           DWORD attrs = FILE_ATTRIBUTE_HIDDEN) {
  HANDLE h = ::CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                            disposition, attrs, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  DWORD written = 0;
  bool ok = ::WriteFile(h, content.data(), static_cast<DWORD>(content.size()),
                         &written, nullptr) &&
            written == content.size();
  ::CloseHandle(h);
  // A file this call just created must not be left empty/partial.
  if (!ok && disposition == CREATE_NEW) ::DeleteFileW(path.c_str());
  return ok;
}

static std::string TrimTrailingWhitespace(std::string s) {
  while (!s.empty() &&
         (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' ||
          s.back() == '\t'))
    s.pop_back();
  return s;
}

// ---- manifest.json scanning ------------------------------------------------

struct ManifestInfo {
  bool has_key = false;               // a top-level "key" member exists
  size_t open_brace = std::string::npos;  // offset of the top-level '{'
  bool empty_object = false;          // top-level object has no members
};

// Minimal JSON walker: understands strings (with escapes), // and /* */
// comments (Chromium accepts both in manifests), and nesting depth. Not a
// validator -- just enough to find the top-level '{' and whether a
// top-level member is named "key", without being fooled by a "key" that is
// a string value or sits in a nested object.
static ManifestInfo ScanManifest(const std::vector<uint8_t>& b) {
  ManifestInfo info;
  const size_t n = b.size();
  size_t i = 0;
  if (n >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) i = 3;

  auto skip = [&]() {
    for (;;) {
      while (i < n && (b[i] == ' ' || b[i] == '\t' || b[i] == '\r' ||
                       b[i] == '\n'))
        ++i;
      if (i + 1 < n && b[i] == '/' && b[i + 1] == '/') {
        i += 2;
        while (i < n && b[i] != '\n') ++i;
        continue;
      }
      if (i + 1 < n && b[i] == '/' && b[i + 1] == '*') {
        i += 2;
        while (i + 1 < n && !(b[i] == '*' && b[i + 1] == '/')) ++i;
        i = (i + 1 < n) ? i + 2 : n;
        continue;
      }
      break;
    }
  };

  skip();
  if (i >= n || b[i] != '{') return info;
  info.open_brace = i++;
  {
    const size_t save = i;
    skip();
    info.empty_object = i < n && b[i] == '}';
    i = save;
  }

  int depth = 1;
  while (i < n && depth > 0) {
    skip();
    if (i >= n) break;
    const uint8_t c = b[i];
    if (c == '"') {
      const size_t start = ++i;
      while (i < n && b[i] != '"') {
        if (b[i] == '\\') ++i;
        ++i;
      }
      const size_t end = i < n ? i : n;
      if (i < n) ++i;
      if (depth == 1 && end - start == 3 &&
          std::memcmp(&b[start], "key", 3) == 0) {
        skip();
        if (i < n && b[i] == ':') info.has_key = true;
      }
      continue;
    }
    if (c == '{' || c == '[') ++depth;
    else if (c == '}' || c == ']') --depth;
    ++i;
  }
  return info;
}

// Builds the injected manifest content: the original bytes with
// `"key":"<base64>"` spliced in right after the top-level `{`. Not a full
// JSON rewrite. Returns the original untouched if no top-level `{` exists.
static std::vector<uint8_t> BuildInjected(const std::vector<uint8_t>& original,
                                          const ManifestInfo& info,
                                          const std::string& key_b64) {
  if (info.open_brace == std::string::npos) return original;
  const size_t insert_at = info.open_brace + 1;
  const std::string field =
      "\"key\":\"" + key_b64 + "\"" + (info.empty_object ? "" : ",");
  std::vector<uint8_t> out;
  out.reserve(original.size() + field.size());
  out.insert(out.end(), original.begin(), original.begin() + insert_at);
  out.insert(out.end(), field.begin(), field.end());
  out.insert(out.end(), original.begin() + insert_at, original.end());
  return out;
}

// ---- key generation / persistence -----------------------------------------

// Generates an RSA-2048 key pair with CryptoAPI and returns the base64 of
// the DER-encoded SubjectPublicKeyInfo -- the same format
// `openssl pkey -pubout -outform DER | base64` produces, and what Chromium
// expects in manifest.json's "key" field.
static bool GeneratePublicKeyBase64(std::string* out_b64) {
  HCRYPTPROV prov = 0;
  if (!::CryptAcquireContextW(&prov, nullptr, nullptr, PROV_RSA_AES,
                               CRYPT_VERIFYCONTEXT)) {
    return false;
  }
  HCRYPTKEY key = 0;
  bool ok = ::CryptGenKey(prov, AT_SIGNATURE, (2048 << 16) | CRYPT_EXPORTABLE,
                           &key) != FALSE;
  std::vector<uint8_t> info_buf;
  CERT_PUBLIC_KEY_INFO* info = nullptr;
  if (ok) {
    DWORD info_size = 0;
    ok = ::CryptExportPublicKeyInfo(prov, AT_SIGNATURE, X509_ASN_ENCODING,
                                     nullptr, &info_size) != FALSE;
    if (ok) {
      info_buf.resize(info_size);
      info = reinterpret_cast<CERT_PUBLIC_KEY_INFO*>(info_buf.data());
      ok = ::CryptExportPublicKeyInfo(prov, AT_SIGNATURE, X509_ASN_ENCODING,
                                       info, &info_size) != FALSE;
    }
  }
  std::vector<uint8_t> der_buf;
  if (ok) {
    DWORD der_size = 0;
    ok = ::CryptEncodeObjectEx(X509_ASN_ENCODING, X509_PUBLIC_KEY_INFO, info,
                                0, nullptr, nullptr, &der_size) != FALSE;
    if (ok) {
      der_buf.resize(der_size);
      ok = ::CryptEncodeObjectEx(X509_ASN_ENCODING, X509_PUBLIC_KEY_INFO,
                                  info, 0, nullptr, der_buf.data(),
                                  &der_size) != FALSE;
      der_buf.resize(der_size);
    }
  }
  if (ok) {
    DWORD b64_len = 0;
    ::CryptBinaryToStringA(der_buf.data(), static_cast<DWORD>(der_buf.size()),
                            CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF,
                            nullptr, &b64_len);
    out_b64->resize(b64_len ? b64_len - 1 : 0);  // -1: API counts the NUL
    ok = b64_len == 0 ||
         ::CryptBinaryToStringA(
             der_buf.data(), static_cast<DWORD>(der_buf.size()),
             CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, out_b64->data(),
             &b64_len) != FALSE;
  }
  if (key) ::CryptDestroyKey(key);
  ::CryptReleaseContext(prov, 0);
  return ok && !out_b64->empty();
}

static bool ReadKeyFile(const std::wstring& path, std::string* key_b64) {
  std::vector<uint8_t> bytes;
  if (!ReadWholeFile(path, &bytes) || bytes.empty()) return false;
  std::string s = TrimTrailingWhitespace(
      std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
  if (s.empty()) return false;
  *key_b64 = std::move(s);
  return true;
}

static bool IsEmptyFile(const std::wstring& path) {
  WIN32_FILE_ATTRIBUTE_DATA d{};
  return ::GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &d) &&
         !(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
         d.nFileSizeHigh == 0 && d.nFileSizeLow == 0;
}

// Creates `path` with `content` already in it, or not at all: writes a temp
// file, then renames it without replacing, so a crash or a full disk can
// never leave an empty sidecar behind. `*exists` is set when `path` was
// already there (another process won the race).
static bool CreateKeyFileExclusive(const std::wstring& path,
                                   const std::string& content, bool* exists) {
  *exists = false;
  const std::wstring tmp =
      path + L"." + UIntToWString(::GetCurrentProcessId()) + L".tmp";
  ::DeleteFileW(tmp.c_str());
  if (!WriteWholeFile(tmp, content, CREATE_NEW)) return false;
  if (::MoveFileExW(tmp.c_str(), path.c_str(), 0)) return true;
  const DWORD err = ::GetLastError();
  ::DeleteFileW(tmp.c_str());
  *exists = (err == ERROR_ALREADY_EXISTS || err == ERROR_FILE_EXISTS);
  return false;
}

// Loads the folder's sidecar key, or generates one and stores it there.
// Returns false when the key could not be persisted (read-only location,
// ...). The caller then does not load the extension at all: a throwaway key
// would differ between the launcher and the browser process and on every
// launch, silently resetting the extension's data.
static bool LoadOrCreateKey(const std::wstring& dir, std::string* key_b64) {
  const std::wstring sidecar = JoinPath(dir, kSidecarName);
  if (ReadKeyFile(sidecar, key_b64)) return true;
  // A 0-byte sidecar (left by an older build after a failed write) would
  // block the exclusive create below forever: remove it. Only when it is
  // truly empty -- an unreadable but non-empty file may hold a real key.
  if (IsEmptyFile(sidecar)) ::DeleteFileW(sidecar.c_str());
  if (!GeneratePublicKeyBase64(key_b64)) return false;
  bool exists = false;
  if (CreateKeyFileExclusive(sidecar, *key_b64, &exists)) return true;
  if (exists) {
    // Lost the race: use whatever the winner actually persisted.
    std::string winner;
    if (ReadKeyFile(sidecar, &winner)) {
      *key_b64 = std::move(winner);
      return true;
    }
  }
  return false;  // couldn't persist
}

// ---- directory scan ---------------------------------------------------------

// Depth-first scan of `dir`. In each branch, stops at the first
// manifest.json found.
static void ScanDir(const std::wstring& dir, int depth) {
  if (depth > kMaxScanDepth) return;
  const std::wstring manifest_path = JoinPath(dir, kManifestName);
  const DWORD attrs = ::GetFileAttributesW(manifest_path.c_str());
  if (attrs != INVALID_FILE_ATTRIBUTES &&
      !(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
    std::vector<uint8_t> manifest_bytes;
    if (ReadWholeFile(manifest_path, &manifest_bytes)) {
      // --load-extension splits its value on commas and has no escape, but
      // a comma is a legal character in a folder name. Pass the 8.3 short
      // path instead (comma-free). Whether Chromium then opens manifest.json
      // by the short or the long path, the hook matches both. If the volume
      // has no short names, the extension can't be passed at all.
      std::wstring load_path = dir;
      if (load_path.find(L',') != std::wstring::npos) {
        wchar_t shortbuf[MAX_PATH * 4];
        const DWORD n = ::GetShortPathNameW(
            dir.c_str(), shortbuf, static_cast<DWORD>(std::size(shortbuf)));
        if (n > 0 && n < std::size(shortbuf) &&
            wcschr(shortbuf, L',') == nullptr) {
          load_path.assign(shortbuf, n);
        } else {
          ::OutputDebugStringW(
              L"chrome++ mini: cannot load extension, ',' in path and no 8.3 name\n");
          return;
        }
      }
      const ManifestInfo info = ScanManifest(manifest_bytes);
      if (!info.has_key && info.open_brace != std::string::npos) {
        std::string key_b64;
        // No key could be stored for this extension: do NOT load it. Running
        // it without a stable key would give it a different ID each launch.
        if (!LoadOrCreateKey(dir, &key_b64)) {
          ::OutputDebugStringW(
              L"chrome++ mini: extension not loaded, cannot persist its key\n");
          return;
        }
        g_load_dirs.push_back(load_path);
        {
          ManagedExtension e;
          e.dir_lc = WithTrailingBackslash(NormalizeForMatch(dir));
          const std::wstring resolved = ResolveFinalPath(dir);
          if (!resolved.empty()) {
            std::wstring alt = WithTrailingBackslash(resolved);
            if (alt != e.dir_lc) e.dir_alt_lc = std::move(alt);
          }
          if (load_path != dir)
            e.dir_short_lc = WithTrailingBackslash(NormalizeForMatch(load_path));
          e.key_b64 = std::move(key_b64);
          g_managed.push_back(std::move(e));
        }
      } else {
        g_load_dirs.push_back(load_path);  // ships its own key (or invalid)
      }
    }
    return;  // stop here whether or not it was manageable -- don't descend
  }
  WIN32_FIND_DATAW fd{};
  const std::wstring pattern = JoinPath(dir, L"*");
  HANDLE h = ::FindFirstFileW(pattern.c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return;
  do {
    if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
    const std::wstring name = fd.cFileName;
    if (name == L"." || name == L"..") continue;
    ScanDir(JoinPath(dir, name), depth + 1);
  } while (::FindNextFileW(h, &fd));
  ::FindClose(h);
}

static void InitializeManagedExtensions(
    const std::optional<std::wstring>& extensions_dir) {
  g_managed.clear();
  g_load_dirs.clear();
  if (!extensions_dir || extensions_dir->empty()) return;
  DWORD attrs = ::GetFileAttributesW(extensions_dir->c_str());
  if (attrs == INVALID_FILE_ATTRIBUTES) {
    // First run: create the folder so there's somewhere to drop extensions.
    // Only this one level -- its parent must already exist.
    ::CreateDirectoryW(extensions_dir->c_str(), nullptr);
    attrs = ::GetFileAttributesW(extensions_dir->c_str());
  }
  if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY))
    return;  // couldn't create it (e.g. read-only location) or it's a file

  ScanDir(*extensions_dir, 0);
}

// Finds the managed extension (if any) whose directory is an exact parent of
// the (already normalized) `path`, with manifest.json as the file name.
static const ManagedExtension* FindManagedFor(const std::wstring& path) {
  constexpr std::wstring_view kName = L"manifest.json";
  for (const auto& e : g_managed) {
    for (const std::wstring* dir :
         {&e.dir_lc, &e.dir_alt_lc, &e.dir_short_lc}) {
      if (dir->empty()) continue;
      if (path.size() == dir->size() + kName.size() &&
          path.compare(0, dir->size(), *dir) == 0 &&
          path.compare(dir->size(), std::wstring::npos, kName) == 0) {
        return &e;
      }
    }
  }
  return nullptr;
}

// Cheap pre-filter run on every CreateFileW in the browser process: true
// only if `name` ends in "manifest.json" as a whole path component.
static bool HasManifestSuffix(const wchar_t* name) {
  constexpr size_t kLen = 13;  // wcslen(L"manifest.json")
  const size_t len = wcslen(name);
  if (len < kLen) return false;
  if (len > kLen && name[len - kLen - 1] != L'\\' &&
      name[len - kLen - 1] != L'/')
    return false;
  return _wcsicmp(name + len - kLen, kManifestName) == 0;
}

// Per-handle state for a manifest.json whose content is being faked. The
// real handle stays open (CloseHandle still needs to work on it) but reads,
// seeks and size queries for it are answered from `content` instead.
struct FakedRead {
  std::vector<uint8_t> content;
  size_t position = 0;
};

static SrwMutex g_faked_mutex;
// Only a few manifests are open at once, so a linear search is enough.
static std::vector<std::pair<HANDLE, FakedRead>> g_faked;
// Lets the hot-path hooks skip the mutex entirely while nothing is faked.
static std::atomic<size_t> g_faked_count{0};

// The entry for `h`, or nullptr. Call with g_faked_mutex held.
static FakedRead* FindFaked(HANDLE h) {
  for (auto& [handle, faked] : g_faked)
    if (handle == h) return &faked;
  return nullptr;
}

}  // namespace ext_portable

static auto RawCreateFileW_Ext = CreateFileW;
static auto RawGetFileSizeEx_Ext = GetFileSizeEx;
static auto RawReadFile_Ext = ReadFile;
static auto RawCloseHandle_Ext = CloseHandle;
static auto RawSetFilePointerEx_Ext = SetFilePointerEx;
static auto RawGetFileInformationByHandle_Ext = GetFileInformationByHandle;

static HANDLE WINAPI MyCreateFileW_Ext(
    LPCWSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode,
    LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition,
    DWORD dwFlagsAndAttributes, HANDLE hTemplateFile) {
  HANDLE h = RawCreateFileW_Ext(lpFileName, dwDesiredAccess, dwShareMode,
                                lpSecurityAttributes, dwCreationDisposition,
                                dwFlagsAndAttributes, hTemplateFile);
  if (h == INVALID_HANDLE_VALUE || !lpFileName) return h;
  // Only plain read opens of a file named manifest.json are of interest;
  // reject everything else before allocating anything.
  if (dwDesiredAccess & (GENERIC_WRITE | FILE_WRITE_DATA | FILE_APPEND_DATA |
                         DELETE))
    return h;
  if (!(dwDesiredAccess & (GENERIC_READ | GENERIC_ALL | FILE_READ_DATA)))
    return h;
  if (dwFlagsAndAttributes & FILE_FLAG_OVERLAPPED) return h;
  if (!ext_portable::HasManifestSuffix(lpFileName)) return h;

  const std::wstring path = ext_portable::NormalizeForMatch(lpFileName);
  const ext_portable::ManagedExtension* ext =
      ext_portable::FindManagedFor(path);
  if (!ext) return h;

  // Read the real content through the un-hooked entry points, then rewind
  // so the real handle's position stays consistent with an untouched open.
  LARGE_INTEGER size{};
  if (!RawGetFileSizeEx_Ext(h, &size) || size.QuadPart < 0 ||
      static_cast<ULONGLONG>(size.QuadPart) > ext_portable::kMaxManifestBytes) {
    return h;
  }
  std::vector<uint8_t> original(static_cast<size_t>(size.QuadPart));
  DWORD read = 0;
  if (!original.empty() &&
      (!RawReadFile_Ext(h, original.data(),
                        static_cast<DWORD>(original.size()), &read, nullptr) ||
       read != original.size())) {
    LARGE_INTEGER zero{};
    RawSetFilePointerEx_Ext(h, zero, nullptr, FILE_BEGIN);
    return h;
  }
  LARGE_INTEGER zero{};
  RawSetFilePointerEx_Ext(h, zero, nullptr, FILE_BEGIN);

  const ext_portable::ManifestInfo info = ext_portable::ScanManifest(original);
  if (info.has_key || info.open_brace == std::string::npos) return h;

  ext_portable::FakedRead faked;
  faked.content = ext_portable::BuildInjected(original, info, ext->key_b64);
  std::lock_guard<SrwMutex> lock(ext_portable::g_faked_mutex);
  if (ext_portable::FakedRead* old = ext_portable::FindFaked(h))
    *old = std::move(faked);
  else
    ext_portable::g_faked.emplace_back(h, std::move(faked));
  ext_portable::g_faked_count.store(ext_portable::g_faked.size(),
                                    std::memory_order_relaxed);
  return h;
}

static BOOL WINAPI MyGetFileSizeEx_Ext(HANDLE hFile, PLARGE_INTEGER lpFileSize) {
  if (ext_portable::g_faked_count.load(std::memory_order_relaxed) != 0) {
    std::lock_guard<SrwMutex> lock(ext_portable::g_faked_mutex);
    if (ext_portable::FakedRead* faked = ext_portable::FindFaked(hFile)) {
      if (lpFileSize)
        lpFileSize->QuadPart = static_cast<LONGLONG>(faked->content.size());
      return TRUE;
    }
  }
  return RawGetFileSizeEx_Ext(hFile, lpFileSize);
}

static BOOL WINAPI MyGetFileInformationByHandle_Ext(
    HANDLE hFile, LPBY_HANDLE_FILE_INFORMATION lpFileInformation) {
  const BOOL result = RawGetFileInformationByHandle_Ext(hFile, lpFileInformation);
  if (result && lpFileInformation &&
      ext_portable::g_faked_count.load(std::memory_order_relaxed) != 0) {
    std::lock_guard<SrwMutex> lock(ext_portable::g_faked_mutex);
    if (ext_portable::FakedRead* faked = ext_portable::FindFaked(hFile)) {
      const uint64_t size = faked->content.size();
      lpFileInformation->nFileSizeHigh = static_cast<DWORD>(size >> 32);
      lpFileInformation->nFileSizeLow = static_cast<DWORD>(size & 0xFFFFFFFFu);
    }
  }
  return result;
}

static BOOL WINAPI MySetFilePointerEx_Ext(HANDLE hFile,
                                          LARGE_INTEGER liDistanceToMove,
                                          PLARGE_INTEGER lpNewFilePointer,
                                          DWORD dwMoveMethod) {
  if (ext_portable::g_faked_count.load(std::memory_order_relaxed) != 0) {
    std::lock_guard<SrwMutex> lock(ext_portable::g_faked_mutex);
    if (ext_portable::FakedRead* faked = ext_portable::FindFaked(hFile)) {
      auto& f = *faked;
      LONGLONG base = 0;
      switch (dwMoveMethod) {
        case FILE_BEGIN:   base = 0; break;
        case FILE_CURRENT: base = static_cast<LONGLONG>(f.position); break;
        case FILE_END:     base = static_cast<LONGLONG>(f.content.size()); break;
        default:
          ::SetLastError(ERROR_INVALID_PARAMETER);
          return FALSE;
      }
      const LONGLONG target = base + liDistanceToMove.QuadPart;
      if (target < 0) {
        ::SetLastError(ERROR_NEGATIVE_SEEK);
        return FALSE;
      }
      f.position = static_cast<size_t>(target);
      if (lpNewFilePointer) lpNewFilePointer->QuadPart = target;
      // Keep the real pointer roughly in step for anything that bypasses
      // these hooks (it holds the unmodified file).
      RawSetFilePointerEx_Ext(hFile, liDistanceToMove, nullptr, dwMoveMethod);
      return TRUE;
    }
  }
  return RawSetFilePointerEx_Ext(hFile, liDistanceToMove, lpNewFilePointer,
                                 dwMoveMethod);
}

static BOOL WINAPI MyReadFile_Ext(HANDLE hFile, LPVOID lpBuffer,
                                   DWORD nNumberOfBytesToRead,
                                   LPDWORD lpNumberOfBytesRead,
                                   LPOVERLAPPED lpOverlapped) {
  if (ext_portable::g_faked_count.load(std::memory_order_relaxed) != 0) {
    std::lock_guard<SrwMutex> lock(ext_portable::g_faked_mutex);
    if (ext_portable::FakedRead* faked = ext_portable::FindFaked(hFile)) {
      auto& f = *faked;
      // An OVERLAPPED carries an explicit offset (base::File::Read(offset)
      // reads this way); otherwise read at the handle's current position.
      size_t pos = f.position;
      if (lpOverlapped) {
        pos = static_cast<size_t>(
            (static_cast<uint64_t>(lpOverlapped->OffsetHigh) << 32) |
            lpOverlapped->Offset);
      }
      const size_t size = f.content.size();
      const size_t remaining = pos < size ? size - pos : 0;
      const size_t to_copy = std::min<size_t>(remaining, nNumberOfBytesToRead);
      if (to_copy && lpBuffer)
        std::memcpy(lpBuffer, f.content.data() + pos, to_copy);
      f.position = pos + to_copy;
      if (lpNumberOfBytesRead)
        *lpNumberOfBytesRead = static_cast<DWORD>(to_copy);
      if (lpOverlapped) {
        lpOverlapped->Internal = 0;
        lpOverlapped->InternalHigh = to_copy;
        if (to_copy == 0 && nNumberOfBytesToRead > 0) {
          ::SetLastError(ERROR_HANDLE_EOF);
          return FALSE;
        }
      }
      return TRUE;
    }
  }
  return RawReadFile_Ext(hFile, lpBuffer, nNumberOfBytesToRead,
                          lpNumberOfBytesRead, lpOverlapped);
}

static BOOL WINAPI MyCloseHandle_Ext(HANDLE hObject) {
  if (ext_portable::g_faked_count.load(std::memory_order_relaxed) != 0) {
    std::lock_guard<SrwMutex> lock(ext_portable::g_faked_mutex);
    if (std::erase_if(ext_portable::g_faked, [hObject](const auto& entry) {
          return entry.first == hObject;
        }) != 0) {
      ext_portable::g_faked_count.store(ext_portable::g_faked.size(),
                                        std::memory_order_relaxed);
    }
  }
  return RawCloseHandle_Ext(hObject);
}

// Scans `extensions_dir` (if configured) and attaches the manifest.json
// read hooks. No-op, and attaches nothing, if no extension needs a key --
// so unpacked-extension handling costs nothing for anyone not using it.
static void SetupPortableExtensions(const std::optional<std::wstring>& extensions_dir) {
  ext_portable::InitializeManagedExtensions(extensions_dir);
  if (ext_portable::g_managed.empty()) return;
  DetourTransactionBegin();
  DetourUpdateThread(GetCurrentThread());
  AttachHook(reinterpret_cast<void**>(&RawCreateFileW_Ext),
             reinterpret_cast<void*>(MyCreateFileW_Ext));
  AttachHook(reinterpret_cast<void**>(&RawGetFileSizeEx_Ext),
             reinterpret_cast<void*>(MyGetFileSizeEx_Ext));
  AttachHook(reinterpret_cast<void**>(&RawGetFileInformationByHandle_Ext),
             reinterpret_cast<void*>(MyGetFileInformationByHandle_Ext));
  AttachHook(reinterpret_cast<void**>(&RawSetFilePointerEx_Ext),
             reinterpret_cast<void*>(MySetFilePointerEx_Ext));
  AttachHook(reinterpret_cast<void**>(&RawReadFile_Ext),
             reinterpret_cast<void*>(MyReadFile_Ext));
  AttachHook(reinterpret_cast<void**>(&RawCloseHandle_Ext),
             reinterpret_cast<void*>(MyCloseHandle_Ext));
  LogDetourStatus(L"SetupPortableExtensions", DetourTransactionCommit());
}

// ============================================================
static void MakeGreen() {
  DetourTransactionBegin();
  DetourUpdateThread(GetCurrentThread());
  AttachHook(reinterpret_cast<void**>(&RawGetComputerNameW),
             reinterpret_cast<void*>(FakeGetComputerName));
  AttachHook(reinterpret_cast<void**>(&RawGetVolumeInformationW),
             reinterpret_cast<void*>(FakeGetVolumeInformation));
  AttachHook(reinterpret_cast<void**>(&RawUpdateProcThreadAttribute),
             reinterpret_cast<void*>(MyUpdateProcThreadAttribute));
  AttachHook(reinterpret_cast<void**>(&RawCryptProtectData),
             reinterpret_cast<void*>(MyCryptProtectData));
  AttachHook(reinterpret_cast<void**>(&RawCryptUnprotectData),
             reinterpret_cast<void*>(MyCryptUnprotectData));
  LogDetourStatus(L"MakeGreen", DetourTransactionCommit());
}

// ============================================================
// AppId — unique AppUserModelID per install directory
// Prevents multiple portable instances from merging in taskbar
//
// Chrome derives its AppUserModelIDs in chrome/browser/shell_integration_win.cc.
// For a portable copy they are not unique, and Chrome hands them to Windows
// through the process, each window's property store, the jump list
// (ICustomDestinationList::SetAppID) and .lnk files (taskbar pins; Chrome's own
// pin migration periodically rewrites a pin's ID). Every one of these is hooked
// and mapped with MapAppId(), so pins, windows and the jump list
// (New window, New Incognito window, ...) all land in one taskbar group.
// Ported from upstream chrome_plus commit e6668a0.
// ============================================================
static uint64_t Fnv1aHash(std::wstring_view input) {
  uint64_t hash = 14695981039346656037ULL;
  auto bytes = std::as_bytes(std::span{input});
  for (auto b : bytes) {
    hash ^= static_cast<uint64_t>(b);
    hash *= 1099511628211ULL;
  }
  return hash;
}

static const std::wstring& GetCustomAppUserModelID() {
  static const std::wstring custom_appid = [] {
    constexpr wchar_t hex[] = L"0123456789ABCDEF";
    auto hash = Fnv1aHash(GetAppDir());
    std::wstring result{L"BrowserPortable."};
    result.reserve(result.size() + 16);
    for (int i = 60; i >= 0; i -= 4)
      result += hex[(hash >> i) & 0xF];
    return result;
  }();
  return custom_appid;
}

// Web app IDs ("<base>._crx_<app id>[.<profile>]") keep Chrome's value, so each
// app keeps its own taskbar group and matches the shortcuts Chrome creates for
// it. Everything else (browser windows of every profile, DevTools,
// picture-in-picture, --app=<url> windows) shares this copy's ID.
static bool IsWebAppId(std::wstring_view id) {
  const auto dot = id.find(L'.');
  return dot != std::wstring_view::npos &&
         id.substr(dot + 1).starts_with(L"_crx_");
}

static bool IsWebAppId(const PROPVARIANT& pv) {
  return pv.vt == VT_LPWSTR && pv.pwszVal && IsWebAppId(pv.pwszVal);
}

static LPCWSTR MapAppId(LPCWSTR id) {
  return id && IsWebAppId(id) ? id : GetCustomAppUserModelID().c_str();
}

static bool IsBrowserWindow(HWND hwnd) {
  wchar_t cls[256]{};
  if (GetClassNameW(hwnd, cls, 256) == 0) return false;
  return wcsncmp(cls, L"Chrome_WidgetWin_", 17) == 0;
}

struct PropVariantDeleter {
  void operator()(PROPVARIANT* pv) const { PropVariantClear(pv); delete pv; }
};
using ScopedPropVariant = std::unique_ptr<PROPVARIANT, PropVariantDeleter>;

static ScopedPropVariant MakeAppIdVariant() {
  auto pv = ScopedPropVariant(new PROPVARIANT{});
  pv->vt = VT_EMPTY;
  const auto& id = GetCustomAppUserModelID();
  const size_t char_count = id.size() + 1;
  const size_t byte_len = char_count * sizeof(wchar_t);
  pv->pwszVal = static_cast<LPWSTR>(CoTaskMemAlloc(byte_len));
  if (pv->pwszVal) {
    pv->vt = VT_LPWSTR;
    std::span<wchar_t> dest{pv->pwszVal, char_count};
    auto result = std::ranges::copy(id, dest.begin());
    *result.out = L'\0';
  }
  return pv;
}

// CLSID_ShellLink serves every .lnk the process touches, so only links whose
// target is in this copy's directory (chrome.exe, chrome_proxy.exe) are mapped.
static bool TargetsAppDir(IShellLinkW* link) {
  std::array<wchar_t, MAX_PATH> path{};
  if (link->GetPath(path.data(), static_cast<int>(path.size()), nullptr, 0) !=
      S_OK) {
    return false;
  }
  ::PathRemoveFileSpecW(path.data());
  return ::CompareStringOrdinal(path.data(), -1, GetAppDir().c_str(), -1,
                                TRUE) == CSTR_EQUAL;
}

// Forwards to the wrapped object, which it owns one reference to. A
// QueryInterface for anything but `Interface` reaches the wrapped object.
template <typename Interface>
class Wrapper : public Interface {
 public:
  explicit Wrapper(Interface* real) : real_(real) {}
  virtual ~Wrapper() { real_->Release(); }

  Wrapper(const Wrapper&) = delete;
  Wrapper& operator=(const Wrapper&) = delete;

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
    if (!ppv) return E_POINTER;
    if (riid == IID_IUnknown || riid == __uuidof(Interface)) {
      *ppv = static_cast<Interface*>(this);
      AddRef();
      return S_OK;
    }
    return real_->QueryInterface(riid, ppv);
  }
  ULONG STDMETHODCALLTYPE AddRef() override {
    return ref_count_.fetch_add(1, std::memory_order_relaxed) + 1;
  }
  ULONG STDMETHODCALLTYPE Release() override {
    auto c = ref_count_.fetch_sub(1, std::memory_order_acq_rel) - 1;
    if (c == 0) delete this;
    return c;
  }

 protected:
  Interface* real_;

 private:
  std::atomic<ULONG> ref_count_{1};
};

// Wraps a window's property store, or a .lnk's when `link` is set.
class PropertyStoreWrapper final : public Wrapper<IPropertyStore> {
 public:
  PropertyStoreWrapper(IPropertyStore* real, IShellLinkW* link)
      : Wrapper(real), link_(link) {}
  ~PropertyStoreWrapper() override {
    if (link_) link_->Release();
  }

  HRESULT STDMETHODCALLTYPE GetCount(DWORD* c) override {
    return real_->GetCount(c);
  }
  HRESULT STDMETHODCALLTYPE GetAt(DWORD i, PROPERTYKEY* k) override {
    return real_->GetAt(i, k);
  }
  // A link's mapped value is what lets Chrome's own pin migration repair a pin
  // that an earlier version rewrote to Chrome's ID: the read no longer matches
  // what Chrome expects, so it writes the ID again, through SetValue.
  HRESULT STDMETHODCALLTYPE GetValue(REFPROPERTYKEY key,
                                     PROPVARIANT* pv) override {
    if (!IsEqualPropertyKey(key, PKEY_AppUserModel_ID) || !Maps()) {
      return real_->GetValue(key, pv);
    }
    if (SUCCEEDED(real_->GetValue(key, pv))) {
      if (IsWebAppId(*pv)) return S_OK;
      PropVariantClear(pv);
    }
    auto v = MakeAppIdVariant();
    *pv = *v;
    v->vt = VT_EMPTY;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE SetValue(REFPROPERTYKEY key,
                                     REFPROPVARIANT propvar) override {
    if (IsEqualPropertyKey(key, PKEY_AppUserModel_ID) &&
        !IsWebAppId(propvar) && Maps()) {
      auto v = MakeAppIdVariant();
      return real_->SetValue(key, *v);
    }
    return real_->SetValue(key, propvar);
  }
  HRESULT STDMETHODCALLTYPE Commit() override { return real_->Commit(); }

 private:
  bool Maps() const { return !link_ || TargetsAppDir(link_); }

  IShellLinkW* link_;
};

// Chrome reaches a link's property store through IShellLink::QueryInterface
// (base/win/shortcut.cc), so that is where the store is wrapped.
class ShellLinkWrapper final : public Wrapper<IShellLinkW> {
 public:
  using Wrapper::Wrapper;

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
    if (!ppv || riid != IID_IPropertyStore) {
      return Wrapper::QueryInterface(riid, ppv);
    }
    IPropertyStore* store = nullptr;
    HRESULT hr = real_->QueryInterface(IID_PPV_ARGS(&store));
    if (FAILED(hr)) {
      *ppv = nullptr;
      return hr;
    }
    real_->AddRef();
    auto* wrapper = new (std::nothrow) PropertyStoreWrapper(store, real_);
    if (!wrapper) {
      real_->Release();
      *ppv = store;
      return hr;
    }
    *ppv = static_cast<IPropertyStore*>(wrapper);
    return hr;
  }

  HRESULT STDMETHODCALLTYPE GetPath(LPWSTR pszFile, int cch,
                                    WIN32_FIND_DATAW* pfd,
                                    DWORD fFlags) override {
    return real_->GetPath(pszFile, cch, pfd, fFlags);
  }
  HRESULT STDMETHODCALLTYPE GetIDList(PIDLIST_ABSOLUTE* ppidl) override {
    return real_->GetIDList(ppidl);
  }
  HRESULT STDMETHODCALLTYPE SetIDList(PCIDLIST_ABSOLUTE pidl) override {
    return real_->SetIDList(pidl);
  }
  HRESULT STDMETHODCALLTYPE GetDescription(LPWSTR pszName, int cch) override {
    return real_->GetDescription(pszName, cch);
  }
  HRESULT STDMETHODCALLTYPE SetDescription(LPCWSTR pszName) override {
    return real_->SetDescription(pszName);
  }
  HRESULT STDMETHODCALLTYPE GetWorkingDirectory(LPWSTR pszDir,
                                                int cch) override {
    return real_->GetWorkingDirectory(pszDir, cch);
  }
  HRESULT STDMETHODCALLTYPE SetWorkingDirectory(LPCWSTR pszDir) override {
    return real_->SetWorkingDirectory(pszDir);
  }
  HRESULT STDMETHODCALLTYPE GetArguments(LPWSTR pszArgs, int cch) override {
    return real_->GetArguments(pszArgs, cch);
  }
  HRESULT STDMETHODCALLTYPE SetArguments(LPCWSTR pszArgs) override {
    return real_->SetArguments(pszArgs);
  }
  HRESULT STDMETHODCALLTYPE GetHotkey(WORD* pwHotkey) override {
    return real_->GetHotkey(pwHotkey);
  }
  HRESULT STDMETHODCALLTYPE SetHotkey(WORD wHotkey) override {
    return real_->SetHotkey(wHotkey);
  }
  HRESULT STDMETHODCALLTYPE GetShowCmd(int* piShowCmd) override {
    return real_->GetShowCmd(piShowCmd);
  }
  HRESULT STDMETHODCALLTYPE SetShowCmd(int iShowCmd) override {
    return real_->SetShowCmd(iShowCmd);
  }
  HRESULT STDMETHODCALLTYPE GetIconLocation(LPWSTR pszIconPath, int cch,
                                            int* piIcon) override {
    return real_->GetIconLocation(pszIconPath, cch, piIcon);
  }
  HRESULT STDMETHODCALLTYPE SetIconLocation(LPCWSTR pszIconPath,
                                            int iIcon) override {
    return real_->SetIconLocation(pszIconPath, iIcon);
  }
  HRESULT STDMETHODCALLTYPE SetRelativePath(LPCWSTR pszPathRel,
                                            DWORD dwReserved) override {
    return real_->SetRelativePath(pszPathRel, dwReserved);
  }
  HRESULT STDMETHODCALLTYPE Resolve(HWND hwnd, DWORD fFlags) override {
    return real_->Resolve(hwnd, fFlags);
  }
  HRESULT STDMETHODCALLTYPE SetPath(LPCWSTR pszFile) override {
    return real_->SetPath(pszFile);
  }
};

// DeleteList is not mapped, so deleting one profile's list cannot clear the
// list that all profiles share.
class DestinationListWrapper final : public Wrapper<ICustomDestinationList> {
 public:
  using Wrapper::Wrapper;

  HRESULT STDMETHODCALLTYPE SetAppID(LPCWSTR pszAppID) override {
    return real_->SetAppID(MapAppId(pszAppID));
  }
  HRESULT STDMETHODCALLTYPE BeginList(UINT* pcMinSlots, REFIID riid,
                                      void** ppv) override {
    return real_->BeginList(pcMinSlots, riid, ppv);
  }
  HRESULT STDMETHODCALLTYPE AppendCategory(LPCWSTR pszCategory,
                                           IObjectArray* poa) override {
    return real_->AppendCategory(pszCategory, poa);
  }
  HRESULT STDMETHODCALLTYPE
  AppendKnownCategory(KNOWNDESTCATEGORY category) override {
    return real_->AppendKnownCategory(category);
  }
  HRESULT STDMETHODCALLTYPE AddUserTasks(IObjectArray* poa) override {
    return real_->AddUserTasks(poa);
  }
  HRESULT STDMETHODCALLTYPE CommitList() override {
    return real_->CommitList();
  }
  HRESULT STDMETHODCALLTYPE GetRemovedDestinations(REFIID riid,
                                                   void** ppv) override {
    return real_->GetRemovedDestinations(riid, ppv);
  }
  HRESULT STDMETHODCALLTYPE DeleteList(LPCWSTR pszAppID) override {
    return real_->DeleteList(pszAppID);
  }
  HRESULT STDMETHODCALLTYPE AbortList() override { return real_->AbortList(); }
};

template <typename T, typename Interface>
static void Wrap(void** ppv) {
  if (auto* wrapper = new (std::nothrow) T(static_cast<Interface*>(*ppv))) {
    *ppv = static_cast<Interface*>(wrapper);
  }
}

static auto RawCoCreateInstance = CoCreateInstance;

static HRESULT WINAPI MyCoCreateInstance(REFCLSID rclsid, LPUNKNOWN outer,
                                         DWORD context, REFIID riid,
                                         LPVOID* ppv) {
  HRESULT hr = RawCoCreateInstance(rclsid, outer, context, riid, ppv);
  if (FAILED(hr) || outer || !ppv || !*ppv) return hr;
  if (rclsid == __uuidof(ShellLink) && riid == __uuidof(IShellLinkW)) {
    Wrap<ShellLinkWrapper, IShellLinkW>(ppv);
  } else if (rclsid == __uuidof(DestinationList) &&
             riid == __uuidof(ICustomDestinationList)) {
    Wrap<DestinationListWrapper, ICustomDestinationList>(ppv);
  }
  return hr;
}

static auto RawSetCurrentProcessExplicitAppUserModelID =
    SetCurrentProcessExplicitAppUserModelID;

static HRESULT WINAPI MySetCurrentProcessExplicitAppUserModelID(PCWSTR appid) {
  return RawSetCurrentProcessExplicitAppUserModelID(MapAppId(appid));
}

static auto RawSHGetPropertyStoreForWindow = SHGetPropertyStoreForWindow;

static HRESULT WINAPI MySHGetPropertyStoreForWindow(HWND hwnd, REFIID riid,
                                                     void** ppv) {
  HRESULT hr = RawSHGetPropertyStoreForWindow(hwnd, riid, ppv);
  if (SUCCEEDED(hr) && ppv && *ppv && riid == IID_IPropertyStore) {
    if (IsBrowserWindow(hwnd)) {
      auto* wrapper = new (std::nothrow) PropertyStoreWrapper(
          static_cast<IPropertyStore*>(*ppv), /*link=*/nullptr);
      if (wrapper) *ppv = static_cast<IPropertyStore*>(wrapper);
    }
  }
  return hr;
}

static void SetAppId() {
  DetourTransactionBegin();
  DetourUpdateThread(GetCurrentThread());
  AttachHook(
      reinterpret_cast<void**>(&RawSetCurrentProcessExplicitAppUserModelID),
      reinterpret_cast<void*>(MySetCurrentProcessExplicitAppUserModelID));
  AttachHook(reinterpret_cast<void**>(&RawSHGetPropertyStoreForWindow),
             reinterpret_cast<void*>(MySHGetPropertyStoreForWindow));
  AttachHook(reinterpret_cast<void**>(&RawCoCreateInstance),
             reinterpret_cast<void*>(MyCoCreateInstance));
  LogDetourStatus(L"SetAppId", DetourTransactionCommit());
}

// ============================================================
// Policies — ignore enterprise registry policies
// ============================================================
static auto RawRegOpenKeyExW = RegOpenKeyExW;

// Vendor policy path prefixes we intercept. This is the ONE place to edit to
// support another browser: `policy_key` redirection uses it.
// To find a browser's prefix, run Process Monitor (filter: Process Name is
// <browser>.exe, Path contains \Policies\) and copy the path up to the
// vendor/product name. Prefix matching, so `Policies\Chromium` also covers
// `Policies\Chromium\Recommended`.
static const wchar_t* const kPolicyPatterns[] = {
    L"Policies\\Google\\Chrome",
    L"Policies\\Microsoft\\Edge",
    L"Policies\\Chromium",
    L"Policies\\BraveSoftware\\Brave",
    L"Policies\\CocCoc",
    L"Policies\\CatsxpSoftware\\Catsxp",
    L"Policies\\Helium",
    L"Policies\\Vivaldi",
    L"Policies\\YandexBrowser",
};

// Finds `pattern` in `sub` where it ends at a path-segment boundary, so
// `Policies\Microsoft\Edge` matches `...\Edge` and `...\Edge\Recommended`
// but not `...\EdgeUpdate`.
static LPCWSTR FindPolicyPattern(LPCWSTR sub, const wchar_t* pattern) {
  const size_t len = wcslen(pattern);
  for (LPCWSTR p = StrStrIW(sub, pattern); p; p = StrStrIW(p + 1, pattern)) {
    const wchar_t after = p[len];
    if (after == L'\0' || after == L'\\') return p;
  }
  return nullptr;
}

static bool IsPolicyKey(LPCWSTR lpSubKey) {
  if (!lpSubKey) return false;
  for (const wchar_t* pattern : kPolicyPatterns) {
    if (FindPolicyPattern(lpSubKey, pattern)) return true;
  }
  return false;
}

// ============================================================
// SuppressFalseUpgradeNotification helpers
// ============================================================
// Read the running Chrome version from chrome.dll's embedded VS_FIXEDFILEINFO.
// Used to spoof the "pv" registry value so Chrome's InstalledVersionPoller
// sees installed == running and clears the false "out of date" prompt.
//
// The module holding the version resource is looked up by name: chrome.dll on
// Chrome-family browsers, msedge.dll on Edge (name not verified), and as a
// last resort the running exe itself. A missing module is harmless: the
// lookup returns null, the answer stays empty and `pv` is left untouched.
static HMODULE FindBrowserModule() {
  for (const wchar_t* name : {L"chrome.dll", L"msedge.dll"}) {
    if (HMODULE module = GetModuleHandleW(name)) return module;
  }
  return GetModuleHandleW(nullptr);
}

static std::wstring ComputeRunningChromeVersion() {
  HMODULE chrome_dll = FindBrowserModule();
  if (!chrome_dll) return {};
  HRSRC resource = FindResourceW(chrome_dll, MAKEINTRESOURCEW(VS_VERSION_INFO),
                                 RT_VERSION);
  if (!resource) return {};
  const DWORD resource_size = SizeofResource(chrome_dll, resource);
  HGLOBAL loaded = LoadResource(chrome_dll, resource);
  const auto* data =
      loaded ? static_cast<const BYTE*>(LockResource(loaded)) : nullptr;
  if (!data || resource_size < sizeof(VS_FIXEDFILEINFO)) return {};
  for (DWORD offset = 0;
       offset + sizeof(VS_FIXEDFILEINFO) <= resource_size;
       offset += sizeof(DWORD)) {
    const auto* info =
        reinterpret_cast<const VS_FIXEDFILEINFO*>(data + offset);
    if (info->dwSignature != 0xFEEF04BD) continue;
    if (info->dwFileVersionMS == 0 && info->dwFileVersionLS == 0) return {};
    return UIntToWString(HIWORD(info->dwFileVersionMS)) + L'.' +
           UIntToWString(LOWORD(info->dwFileVersionMS)) + L'.' +
           UIntToWString(HIWORD(info->dwFileVersionLS)) + L'.' +
           UIntToWString(LOWORD(info->dwFileVersionLS));
  }
  return {};
}

// The first `pv` read can arrive before chrome.dll is loaded, so retry until
// it resolves rather than caching an empty result. Locked because registry
// reads arrive from several threads.
static std::wstring RunningChromeVersion() {
  static SrwMutex mutex;
  static std::wstring cached;
  std::lock_guard<SrwMutex> lock(mutex);
  if (cached.empty()) cached = ComputeRunningChromeVersion();
  return cached;
}

static LSTATUS AnswerString(const std::wstring& value, LPDWORD type,
                            LPBYTE data, LPDWORD data_size) {
  const DWORD size = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
  if (type) *type = REG_SZ;
  if (!data) {
    // Size probe: report the bytes needed, including the null terminator.
    if (data_size) *data_size = size;
    return ERROR_SUCCESS;
  }
  if (!data_size) return ERROR_INVALID_PARAMETER;
  if (*data_size < size) {
    *data_size = size;
    return ERROR_MORE_DATA;
  }
  std::memcpy(data, value.c_str(), size);
  *data_size = size;
  return ERROR_SUCCESS;
}

// general.policy_key (cached in Config). When non-empty, policy
// registry reads for THIS portable instance are redirected from the shared
// vendor key (e.g. Policies\Microsoft\Edge) to an isolated sibling key
// (e.g. Policies\Microsoft\Edge_<policy_key>). This lets multiple portable
// installs (different Edge/Chrome versions) each point at their own
// private set of "regedit" policies without colliding on the one shared
// key Windows normally uses.
static const std::wstring& GetPolicyKeySuffix() {
  return GetConfig().policy_key;
}

// Rewrites lpSubKey so the matched vendor policy pattern gets `_<suffix>`
// appended right after it, preserving anything that follows (e.g.
// "...\Edge\Recommended" -> "...\Edge_v139\Recommended").
static std::wstring RedirectPolicySubKey(LPCWSTR lpSubKey,
                                          const std::wstring& suffix) {
  std::wstring sub(lpSubKey ? lpSubKey : L"");
  for (const wchar_t* pattern : kPolicyPatterns) {
    LPCWSTR found = FindPolicyPattern(sub.c_str(), pattern);
    if (!found) continue;
    const size_t pos = found - sub.c_str();
    const size_t pattern_len = wcslen(pattern);
    return sub.substr(0, pos + pattern_len) + L"_" + suffix +
           sub.substr(pos + pattern_len);
  }
  return sub;
}

static LSTATUS APIENTRY MyRegOpenKeyExW(HKEY hKey, LPCWSTR lpSubKey,
                                         DWORD ulOptions, REGSAM samDesired,
                                         PHKEY phkResult) {
  if ((hKey == HKEY_LOCAL_MACHINE || hKey == HKEY_CURRENT_USER) &&
      IsPolicyKey(lpSubKey)) {
    const std::wstring& suffix = GetPolicyKeySuffix();
    if (!suffix.empty()) {
      const std::wstring redirected = RedirectPolicySubKey(lpSubKey, suffix);
      return RawRegOpenKeyExW(hKey, redirected.c_str(), ulOptions,
                               samDesired, phkResult);
    }
  }
  return RawRegOpenKeyExW(hKey, lpSubKey, ulOptions, samDesired, phkResult);
}

static auto RawRegQueryValueExW = RegQueryValueExW;

// Intercept "pv" reads and return the running Chrome version so that
// InstalledVersionPoller computes installed == running → no false prompt.
static LSTATUS APIENTRY MyRegQueryValueExW(HKEY hKey, LPCWSTR lpValueName,
                                            LPDWORD lpReserved, LPDWORD lpType,
                                            LPBYTE lpData, LPDWORD lpcbData) {
  if (lpValueName && lstrcmpiW(lpValueName, L"pv") == 0) {
    const std::wstring version = RunningChromeVersion();
    if (!version.empty())
      return AnswerString(version, lpType, lpData, lpcbData);
  }
  return RawRegQueryValueExW(hKey, lpValueName, lpReserved, lpType, lpData,
                              lpcbData);
}

// Separate raw pointer so this hook is fully independent of RedirectPolicyBranch.
static auto RawRegOpenKeyExW_Upgrade = RegOpenKeyExW;

// The "installed version" probe opens a `Clients` key under the updater's
// registry path before reading `pv`: Google\Update for Chrome, and
// Microsoft\EdgeUpdate for Edge (seen in Process Monitor as an HKLM
// WOW6432Node open of EdgeUpdate\Clients\{GUID} -> NAME NOT FOUND). The GUID
// differs per channel, so match on the updater path only. The trailing
// separator keeps this off the sibling `ClientState` key.
static bool IsUpdateClientsKey(LPCWSTR sub_key) {
  return StrStrIW(sub_key, L"Google\\Update\\Clients\\") ||
         StrStrIW(sub_key, L"EdgeUpdate\\Clients\\");
}

static LSTATUS APIENTRY MyRegOpenKeyExW_Upgrade(HKEY hKey, LPCWSTR lpSubKey,
                                                 DWORD ulOptions,
                                                 REGSAM samDesired,
                                                 PHKEY phkResult) {
  const LSTATUS result =
      RawRegOpenKeyExW_Upgrade(hKey, lpSubKey, ulOptions, samDesired, phkResult);
  if (result != ERROR_SUCCESS && phkResult && lpSubKey &&
      IsUpdateClientsKey(lpSubKey)) {
    if (RawRegOpenKeyExW_Upgrade(hKey, L"", 0, samDesired, phkResult) ==
        ERROR_SUCCESS) {
      return ERROR_SUCCESS;
    }
    // Fallback also failed: fall through and return the original error
    // instead of reporting success with an invalid phkResult.
  }
  return result;
}

static void RedirectPolicyBranch() {
  if (GetPolicyKeySuffix().empty()) return;  // policy_key= (empty): no-op
  DetourTransactionBegin();
  DetourUpdateThread(GetCurrentThread());
  AttachHook(reinterpret_cast<void**>(&RawRegOpenKeyExW),
             reinterpret_cast<void*>(MyRegOpenKeyExW));
  LogDetourStatus(L"RedirectPolicyBranch", DetourTransactionCommit());
}

static void SuppressFalseUpgradeNotification() {
  DetourTransactionBegin();
  DetourUpdateThread(GetCurrentThread());
  AttachHook(reinterpret_cast<void**>(&RawRegOpenKeyExW_Upgrade),
             reinterpret_cast<void*>(MyRegOpenKeyExW_Upgrade));
  AttachHook(reinterpret_cast<void**>(&RawRegQueryValueExW),
             reinterpret_cast<void*>(MyRegQueryValueExW));
  LogDetourStatus(L"SuppressFalseUpgradeNotification",
                  DetourTransactionCommit());
}

// ============================================================
// Command-line builder — mirrors upstream portable.cc
// ============================================================
static bool IsWhitespaceChar(wchar_t ch) {
  return ch == L' ' || ch == L'\t' || ch == L'\n' || ch == L'\r';
}

// Finds `flag` as a whole "word" in `command_line` (bounded by whitespace or
// string edges), so "--foo" doesn't spuriously match inside "--foobar".
static size_t FindStandaloneSwitch(std::wstring_view command_line,
                                   std::wstring_view flag) {
  size_t pos = command_line.find(flag);
  while (pos != std::wstring_view::npos) {
    const bool at_start = pos == 0 || IsWhitespaceChar(command_line[pos - 1]);
    const size_t after = pos + flag.size();
    const bool at_end =
        after >= command_line.size() || IsWhitespaceChar(command_line[after]);
    if (at_start && at_end) return pos;
    pos = command_line.find(flag, pos + flag.size());
  }
  return std::wstring_view::npos;
}

static void TrimTrailingWhitespace(std::wstring& text) {
  while (!text.empty() && IsWhitespaceChar(text.back())) text.pop_back();
}

// Splits the `command_line=` ini value into switches at each " --", so a
// value with spaces (--user-agent=Mozilla/5.0 (Windows NT 10.0)) needs no
// quoting.
static std::vector<std::wstring> ParseConfiguredArgs(std::wstring_view args) {
  std::vector<std::wstring> result;
  while (true) {
    const size_t arg_start = args.find(L"--");
    if (arg_start == std::wstring_view::npos) break;
    args.remove_prefix(arg_start);
    const size_t arg_end = args.find(L" --", 1);
    if (arg_end == std::wstring_view::npos) {
      result.emplace_back(args);
      break;
    }
    result.emplace_back(args.substr(0, arg_end));
    args.remove_prefix(arg_end + 1);
  }
  return result;
}

// The `--single-argument` switch is used by the Windows Shell for file
// associations. CommandLineToArgvW can mis-split the argument that follows
// it (typically a file path with spaces), so split it out here: the part
// before the switch gets parsed/modified as usual, while the switch and its
// entire trailing argument are appended verbatim at the very end.
static std::pair<std::wstring, std::wstring> SplitSingleArgumentSwitch(
    const std::wstring& command_line) {
  constexpr std::wstring_view kSingleArgument = L"--single-argument";
  const size_t pos = FindStandaloneSwitch(command_line, kSingleArgument);
  if (pos == std::wstring_view::npos) return {command_line, L""};

  std::wstring prefix = command_line.substr(0, pos);
  std::wstring suffix = command_line.substr(pos);
  TrimTrailingWhitespace(prefix);
  return {std::move(prefix), std::move(suffix)};
}

// Parses a command line into arguments, skipping the executable name.
static std::vector<std::wstring> ParseCommandLineArgs(
    const std::wstring& command_line) {
  std::vector<std::wstring> args;
  if (command_line.empty()) return args;
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(command_line.c_str(), &argc);
  if (!argv) return args;
  args.reserve(argc > 0 ? static_cast<size_t>(argc) + 15 : 15);
  for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
  LocalFree(argv);
  return args;
}

// Separates arguments before and after a lone "--" sentinel. Everything
// after it is positional (e.g. a URL) and must be preserved verbatim at the
// end of the final command line, not merged with --disable-features / etc.
static std::pair<std::vector<std::wstring>, std::vector<std::wstring>>
SeparateSentinelArgs(std::vector<std::wstring> args) {
  size_t sentinel = args.size();
  for (size_t i = 0; i < args.size(); ++i) {
    if (args[i] == L"--") { sentinel = i; break; }
  }
  if (sentinel == args.size()) return {std::move(args), {}};

  std::vector<std::wstring> trailing(args.begin() + sentinel, args.end());
  args.erase(args.begin() + sentinel, args.end());
  return {std::move(args), std::move(trailing)};
}

// Value of the first switch called `name` in `param`: empty for a switch
// without one, nullopt when absent. A URL or path in `param` can contain any
// text, so only arguments Chrome reads as switches count (mirrors upstream
// GetSwitchValue; replaces the old wcsstr() lookups, which a URL containing
// "-type=" or "--portable" would fool).
static std::optional<std::wstring> GetSwitchValue(LPCWSTR param,
                                                  std::wstring_view name) {
  auto [command_line, suffix] =
      SplitSingleArgumentSwitch(std::wstring(param ? param : L""));
  auto [main_args, trailing_args] =
      SeparateSentinelArgs(ParseCommandLineArgs(command_line));
  for (const std::wstring_view arg : main_args) {
    if (arg == name) return std::wstring();
    if (arg.starts_with(name) && arg[name.size()] == L'=')
      return std::wstring(arg.substr(name.size() + 1));
  }
  return std::nullopt;
}

// ============================================================
// When renderers run outside AppContainer (the browser folder could not be
// granted access), a RendererAppContainerEnabled=1 policy would force it back
// on and blank every page. Report that policy as 0 to this process only; the
// registry itself is never written.
// ============================================================
static void ZeroAppContainerPolicy(LPCWSTR name, const DWORD* type,
                                   BYTE* data, const DWORD* size) {
  if (!name || lstrcmpiW(name, L"RendererAppContainerEnabled") != 0) return;
  if (type && *type != REG_DWORD) return;
  if (!data || !size || *size != sizeof(DWORD)) return;
  std::memset(data, 0, sizeof(DWORD));
}

static auto RawRegQueryValueExW_AC = RegQueryValueExW;
static auto RawRegEnumValueW_AC = RegEnumValueW;

static LSTATUS APIENTRY MyRegQueryValueExW_AC(HKEY key, LPCWSTR name,
                                              LPDWORD reserved, LPDWORD type,
                                              LPBYTE data, LPDWORD size) {
  const LSTATUS status =
      RawRegQueryValueExW_AC(key, name, reserved, type, data, size);
  if (status == ERROR_SUCCESS) ZeroAppContainerPolicy(name, type, data, size);
  return status;
}

// Chromium's policy loader enumerates the values of the policy key.
static LSTATUS APIENTRY MyRegEnumValueW_AC(HKEY key, DWORD index, LPWSTR name,
                                           LPDWORD name_size, LPDWORD reserved,
                                           LPDWORD type, LPBYTE data,
                                           LPDWORD size) {
  const LSTATUS status = RawRegEnumValueW_AC(key, index, name, name_size,
                                             reserved, type, data, size);
  if (status == ERROR_SUCCESS) ZeroAppContainerPolicy(name, type, data, size);
  return status;
}

static void OverrideAppContainerPolicy() {
  DetourTransactionBegin();
  DetourUpdateThread(GetCurrentThread());
  AttachHook(reinterpret_cast<void**>(&RawRegQueryValueExW_AC),
             reinterpret_cast<void*>(MyRegQueryValueExW_AC));
  AttachHook(reinterpret_cast<void**>(&RawRegEnumValueW_AC),
             reinterpret_cast<void*>(MyRegEnumValueW_AC));
  LogDetourStatus(L"OverrideAppContainerPolicy", DetourTransactionCommit());
}

// True when the launcher put RendererAppContainer in --disable-features.
static bool IsRendererAppContainerDisabled(LPCWSTR param) {
  const std::wstring list =
      L"," + GetSwitchValue(param, L"--disable-features").value_or(L"") + L",";
  return list.find(L",RendererAppContainer,") != std::wstring::npos;
}

// Set by EnsureAppContainerAccess(), read by GetCommand().
static bool g_disable_renderer_appcontainer = false;

static std::wstring GetCommand(LPWSTR param) {
  const Config& config = GetConfig();

  // Split off any "--single-argument <path>" tail before touching the rest.
  auto [command_line, single_arg_suffix] =
      SplitSingleArgumentSwitch(std::wstring(param ? param : L""));

  // Split off anything after a lone "--" sentinel; it must stay positional
  // and untouched at the end of the final command line.
  auto [args, trailing_args] =
      SeparateSentinelArgs(ParseCommandLineArgs(command_line));

  // Append args from ini command_line=. Unlike a normal Windows command
  // line, `"` here is never a grouping delimiter to strip during parsing
  // (ParseConfiguredArgs splits purely on " --", matching upstream) -- so a
  // quote typed or pasted out of habit (e.g. copied from another portable
  // browser's config, which may expect OS-standard quoting) would
  // otherwise survive as a literal character and can break a path-like
  // switch value (seen with `--load-extension="..."` once the value also
  // contains a space, see README). Stripped per already-split argument,
  // not from the raw ini string before splitting, so this can't shift
  // where ParseConfiguredArgs finds its " --" boundaries.
  for (auto& extra : ParseConfiguredArgs(config.command_line)) {
    std::erase(extra, L'"');
    args.push_back(std::move(extra));
  }

  args.emplace_back(L"--portable");

  // Merge --disable-features and --enable-features each into one
  std::wstring combined_disable;
  std::wstring combined_enable;
  std::vector<std::wstring> final_args;
  final_args.reserve(args.size() + trailing_args.size() + 4);
  bool has_user_data      = false;
  bool has_disk_cache     = false;
  bool has_load_extension = false;

  for (auto& arg : args) {
    if (arg.starts_with(L"--disable-features=")) {
      if (!combined_disable.empty()) combined_disable += L',';
      combined_disable += arg.substr(wcslen(L"--disable-features="));
    } else if (arg.starts_with(L"--enable-features=")) {
      if (!combined_enable.empty()) combined_enable += L',';
      combined_enable += arg.substr(wcslen(L"--enable-features="));
    } else {
      if (arg.starts_with(L"--user-data-dir="))   has_user_data      = true;
      if (arg.starts_with(L"--disk-cache-dir="))  has_disk_cache     = true;
      if (arg.starts_with(L"--load-extension="))  has_load_extension = true;
      final_args.push_back(arg);
    }
  }

  // OutdatedBuildDetector is disabled by default here (unlike upstream
  // chrome_plus, which leaves it enabled) so the "build is outdated, please
  // relaunch" prompt never shows on portable installs that can't
  // self-update — intentional for this fork, not a bug.
  // WinSboxNoFakeGdiInit is force-disabled so the injected version.dll can
  // load inside sandboxed sub-processes.
  if (!combined_disable.empty()) combined_disable += L',';
  combined_disable += L"OutdatedBuildDetector,WinSboxNoFakeGdiInit";
  if (g_disable_renderer_appcontainer)
    combined_disable += L",RendererAppContainer";
  final_args.emplace_back(L"--disable-features=" + combined_disable);

  if (!combined_enable.empty())
    final_args.emplace_back(L"--enable-features=" + combined_enable);

  if (!has_user_data && config.user_data_dir)
    final_args.emplace_back(L"--user-data-dir=" + *config.user_data_dir);
  if (!has_disk_cache && config.disk_cache_dir)
    final_args.emplace_back(L"--disk-cache-dir=" + *config.disk_cache_dir);

  // Auto-load unpacked extensions from `extensions_dir` -- ABSOLUTE paths,
  // deliberately, not relative ones: this runs once, here, in the
  // relaunching (pre-"--portable") process, so there is exactly one place
  // that resolves `extensions_dir` and no ambiguity for Chromium to
  // resolve a relative --load-extension path against (observed in testing
  // to need a different number of "..\" depending on where msedge.exe
  // sits -- not explained, and absolute paths sidestep the question
  // entirely). Scanning here also means a key is generated/loaded before
  // the switch is built, so the path list is already final.
  if (!has_load_extension) {
    ext_portable::InitializeManagedExtensions(config.extensions_dir);
    // Every extension found gets loaded, regardless of whether it needed a
    // generated key (g_managed is only the subset needing manifest.json
    // read faking -- a narrower list, wrong source for this).
    if (!ext_portable::g_load_dirs.empty()) {
      std::wstring paths;
      for (const auto& dir : ext_portable::g_load_dirs) {
        if (!paths.empty()) paths += L',';
        paths += dir;
      }
      final_args.emplace_back(L"--load-extension=" + paths);
    }
  }

  // Re-attach the "--" sentinel and anything positional after it, verbatim.
  for (auto& t : trailing_args) final_args.push_back(std::move(t));

  std::wstring result;
  for (auto& a : final_args) {
    if (!result.empty()) result += L' ';
    result += QuoteSpaceIfNeeded(a);
  }

  // Re-attach the "--single-argument <path>" tail, verbatim, at the very end.
  if (!single_arg_suffix.empty()) {
    if (!result.empty()) result += L' ';
    result += single_arg_suffix;
  }
  return result;
}

// Relaunches the browser with portable arguments. Exits this process on
// success. On failure it returns, and the caller must run the stock browser
// WITHOUT any hook: attaching the DPAPI hooks to a profile that has no
// --user-data-dir would write that profile's secrets unencrypted.
static void Portable(LPWSTR param) {
  const std::wstring path = GetExePath();
  if (path.empty()) return;

  const std::wstring args = GetCommand(param);
  std::wstring cmdline = QuoteSpaceIfNeeded(path);
  if (!args.empty()) {
    cmdline += L' ';
    cmdline += args;
  }
  std::vector<wchar_t> buf(cmdline.begin(), cmdline.end());
  buf.push_back(L'\0');

  STARTUPINFOW si{ .cb = sizeof(si), .dwFlags = STARTF_USESHOWWINDOW,
                   .wShowWindow = SW_SHOWNORMAL };
  PROCESS_INFORMATION pi{};
  // CreateProcessW rather than ShellExecuteExW: this runs before Chromium's
  // entry point, and loading shell32 into that half-initialised process has
  // crashed upstream (chrome_plus issue #252).
  if (CreateProcessW(path.c_str(), buf.data(), nullptr, nullptr, FALSE, 0,
                     nullptr, GetAppDir().c_str(), &si, &pi)) {
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    ExitProcess(0);
  }
  OutputDebugStringW(L"chrome++ mini: relaunch with portable args failed\n");
}

// ============================================================
// Renderer AppContainer: sandboxed renderers can only load the browser's
// files if the install folder grants read+execute to the two "application
// packages" groups. Program Files has both by default; an unpacked portable
// folder usually has neither, which leaves every page blank.
// ============================================================
static bool HasAllowAce(PACL dacl, PSID sid) {
  constexpr DWORD kNeeded = FILE_GENERIC_READ | FILE_GENERIC_EXECUTE;
  for (DWORD i = 0; i < dacl->AceCount; ++i) {
    void* ace = nullptr;
    if (!GetAce(dacl, i, &ace)) continue;
    auto* allowed = static_cast<ACCESS_ALLOWED_ACE*>(ace);
    if (allowed->Header.AceType != ACCESS_ALLOWED_ACE_TYPE) continue;
    if (allowed->Header.AceFlags & INHERIT_ONLY_ACE) continue;
    if (EqualSid(sid, &allowed->SidStart) &&
        (allowed->Mask & kNeeded) == kNeeded)
      return true;
  }
  return false;
}

// data_dir, cache_dir and extensions_dir must not receive the grant. When one
// of them lies inside the browser folder, stop it inheriting from its parent
// and drop the two groups from it.
static void ExcludeFromAppContainer(const std::optional<std::wstring>& folder,
                                    PSID const (&sids)[2]) {
  if (!folder) return;
  const std::wstring prefix = GetAppDir() + L"\\";
  if (folder->size() <= prefix.size() ||
      _wcsnicmp(folder->c_str(), prefix.c_str(), prefix.size()) != 0)
    return;  // outside the browser folder: nothing is inherited

  // It may not exist yet on first launch; create it so it can be protected
  // before the browser fills it.
  std::wstring path = *folder;
  for (size_t pos = prefix.size();
       (pos = path.find(L'\\', pos)) != std::wstring::npos; ++pos)
    CreateDirectoryW(path.substr(0, pos).c_str(), nullptr);
  CreateDirectoryW(path.c_str(), nullptr);

  PACL dacl = nullptr;
  PSECURITY_DESCRIPTOR sd = nullptr;
  if (GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT,
                            DACL_SECURITY_INFORMATION, nullptr, nullptr, &dacl,
                            nullptr, &sd) != ERROR_SUCCESS)
    return;
  SECURITY_DESCRIPTOR_CONTROL control = 0;
  DWORD revision = 0;
  GetSecurityDescriptorControl(sd, &control, &revision);

  if (dacl) {
    std::vector<DWORD> buffer(dacl->AclSize / sizeof(DWORD) + 1);
    PACL kept = reinterpret_cast<PACL>(buffer.data());
    bool ok = InitializeAcl(
        kept, static_cast<DWORD>(buffer.size() * sizeof(DWORD)),
        dacl->AclRevision);
    bool removed = false;
    for (DWORD i = 0; ok && i < dacl->AceCount; ++i) {
      void* ace = nullptr;
      if (!GetAce(dacl, i, &ace)) {
        ok = false;
        break;
      }
      auto* entry = static_cast<ACCESS_ALLOWED_ACE*>(ace);
      if (entry->Header.AceType == ACCESS_ALLOWED_ACE_TYPE &&
          (EqualSid(sids[0], &entry->SidStart) ||
           EqualSid(sids[1], &entry->SidStart))) {
        removed = true;
        continue;
      }
      entry->Header.AceFlags &= ~INHERITED_ACE;  // becomes an own entry
      ok = AddAce(kept, dacl->AclRevision, MAXDWORD, ace,
                  entry->Header.AceSize);
    }
    // Already protected and clean: write nothing.
    if (ok && (removed || !(control & SE_DACL_PROTECTED))) {
      SetNamedSecurityInfoW(
          path.data(), SE_FILE_OBJECT,
          DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
          nullptr, nullptr, kept, nullptr);
    }
  }
  LocalFree(sd);
}

// True only when "runas" is sure to elevate without any dialog: the user is an
// administrator running with a filtered token, and UAC is set to elevate
// administrators without prompting ("Never notify").
static bool CanElevateSilently() {
  DWORD behavior = 0;
  DWORD size = sizeof(behavior);
  if (RegGetValueW(
          HKEY_LOCAL_MACHINE,
          L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System",
          L"ConsentPromptBehaviorAdmin", RRF_RT_REG_DWORD, nullptr, &behavior,
          &size) != ERROR_SUCCESS ||
      behavior != 0)
    return false;

  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
  TOKEN_ELEVATION_TYPE type = TokenElevationTypeDefault;
  DWORD length = 0;
  const bool limited =
      GetTokenInformation(token, TokenElevationType, &type, sizeof(type),
                          &length) &&
      type == TokenElevationTypeLimited;
  CloseHandle(token);
  return limited;
}

// Changes the ACL through an elevated icacls. Call only after
// CanElevateSilently().
static void GrantElevated(const std::wstring& path, bool inherit) {
  wchar_t sys_dir[MAX_PATH];
  const UINT length = GetSystemDirectoryW(sys_dir, MAX_PATH);
  if (length == 0 || length >= MAX_PATH) return;
  // Full path: never let an elevated launch search the browser folder.
  const std::wstring icacls = std::wstring(sys_dir, length) + L"\\icacls.exe";
  // A trailing backslash (drive root) would escape the closing quote.
  const std::wstring target = path.back() == L'\\' ? path + L"." : path;
  const std::wstring rights = inherit ? L":(OI)(CI)(RX)" : L":(RX)";
  const std::wstring args = L"\"" + target + L"\" /grant *S-1-15-2-1" + rights +
                            L" *S-1-15-2-2" + rights;

  SHELLEXECUTEINFOW info = {};
  info.cbSize = sizeof(info);
  info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
  info.lpVerb = L"runas";
  info.lpFile = icacls.c_str();
  info.lpParameters = args.c_str();
  info.nShow = SW_HIDE;
  if (ShellExecuteExW(&info) && info.hProcess) {
    // The browser must not start before the grant is in place.
    WaitForSingleObject(info.hProcess, INFINITE);
    CloseHandle(info.hProcess);
  }
}

// Browser version folders are named a.b.c.d, e.g. 159.0.4402.78.
static bool IsVersionName(std::wstring_view name) {
  int dots = 0;
  bool digit = false;
  for (const wchar_t c : name) {
    if (c >= L'0' && c <= L'9') {
      digit = true;
    } else if (c == L'.' && digit) {
      ++dots;
      digit = false;
    } else {
      return false;
    }
  }
  return dots == 3 && digit;
}

// True when the path has both groups; grants what is missing otherwise.
// Never shows a UAC prompt.
static bool EnsureGrant(std::wstring path, bool inherit,
                        PSID const (&sids)[2]) {
  const auto granted = [&path, &sids] {
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT,
                              DACL_SECURITY_INFORMATION, nullptr, nullptr,
                              &dacl, nullptr, &sd) != ERROR_SUCCESS)
      return false;
    // A null DACL already allows everyone.
    const bool ok = !dacl || (HasAllowAce(dacl, sids[0]) &&
                              HasAllowAce(dacl, sids[1]));
    LocalFree(sd);
    return ok;
  };
  if (granted()) return true;

  PACL dacl = nullptr;
  PSECURITY_DESCRIPTOR sd = nullptr;
  if (GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT,
                            DACL_SECURITY_INFORMATION, nullptr, nullptr, &dacl,
                            nullptr, &sd) != ERROR_SUCCESS)
    return false;
  EXPLICIT_ACCESSW access[2] = {};
  for (int i = 0; i < 2; ++i) {
    access[i].grfAccessPermissions = FILE_GENERIC_READ | FILE_GENERIC_EXECUTE;
    access[i].grfAccessMode = GRANT_ACCESS;
    access[i].grfInheritance =
        inherit ? SUB_CONTAINERS_AND_OBJECTS_INHERIT : NO_INHERITANCE;
    access[i].Trustee.TrusteeForm = TRUSTEE_IS_SID;
    access[i].Trustee.ptstrName = static_cast<LPWSTR>(sids[i]);
  }
  PACL merged = nullptr;
  DWORD error = SetEntriesInAclW(2, access, dacl, &merged);
  if (error == ERROR_SUCCESS) {
    // Also propagates inheritable entries to existing children.
    error = SetNamedSecurityInfoW(path.data(), SE_FILE_OBJECT,
                                  DACL_SECURITY_INFORMATION, nullptr, nullptr,
                                  merged, nullptr);
    LocalFree(merged);
  }
  LocalFree(sd);
  if (error == ERROR_ACCESS_DENIED && CanElevateSilently())
    GrantElevated(path, inherit);
  return granted();
}

// Grants the browser's own files only. False when anything is still missing.
static bool GrantBrowserFiles(const std::wstring& dir, const std::wstring& exe,
                              PSID const (&sids)[2]) {
  // Default layout: the exe sits inside the version folder, which holds
  // nothing but the browser.
  if (IsVersionName(std::wstring_view(dir).substr(dir.find_last_of(L'\\') + 1)))
    return EnsureGrant(dir, true, sids) && EnsureGrant(exe, false, sids);

  // Exe moved one level up: other files may sit beside it. Grant the folder
  // itself (not inherited), each version folder, and each exe and dll.
  if (!EnsureGrant(dir, false, sids)) return false;
  const std::wstring prefix = dir.back() == L'\\' ? dir : dir + L"\\";
  WIN32_FIND_DATAW data;
  const HANDLE find = FindFirstFileW((prefix + L"*").c_str(), &data);
  if (find == INVALID_HANDLE_VALUE) return false;
  bool ok = true;
  do {
    const std::wstring_view name = data.cFileName;
    if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
      if (IsVersionName(name))
        ok = EnsureGrant(prefix + data.cFileName, true, sids);
    } else if (name.size() > 4) {
      const wchar_t* extension = data.cFileName + name.size() - 4;
      if (lstrcmpiW(extension, L".exe") == 0 ||
          lstrcmpiW(extension, L".dll") == 0)
        ok = EnsureGrant(prefix + data.cFileName, false, sids);
    }
  } while (ok && FindNextFileW(find, &data));
  FindClose(find);
  return ok;
}

// Best-effort: on any failure the browser still starts as before.
static void EnsureAppContainerAccess() {
  const std::wstring exe = GetExePath();
  const std::wstring dir = GetAppDir();
  if (exe.empty() || dir.empty()) return;

  PSID sids[2] = {};
  if (ConvertStringSidToSidW(L"S-1-15-2-1", &sids[0]) &&
      ConvertStringSidToSidW(L"S-1-15-2-2", &sids[1])) {
    // Before the grant, and on every launch: the ini may have changed since.
    const Config& config = GetConfig();
    ExcludeFromAppContainer(config.user_data_dir, sids);
    ExcludeFromAppContainer(config.disk_cache_dir, sids);
    ExcludeFromAppContainer(config.extensions_dir, sids);

    // Still not granted (folder owned by another account, ...): run renderers
    // outside AppContainer this time.
    g_disable_renderer_appcontainer = !GrantBrowserFiles(dir, exe, sids);
  }
  for (PSID sid : sids)
    if (sid) LocalFree(sid);
}

// ============================================================
// Entry point hook — mirrors chrome++.cc / portable.cc
// ============================================================
using Startup = int (*)();
static Startup ExeMain = nullptr;

static int Loader() {
  LPWSTR param = GetCommandLineW();
  // A switch without a value also means the browser (`GetProcessType` in
  // chrome/install_static/install_util.cc).
  const std::wstring process_type =
      GetSwitchValue(param, L"--type").value_or(L"");
  if (process_type.empty()) {
    const bool relaunch = !GetSwitchValue(param, L"--portable").has_value();
    // First launch only: bring chrome++.ini up to date BEFORE it is read --
    // convert it to UTF-16 if it holds non-ASCII text, add keys this build
    // recognizes but the file doesn't have yet, drop keys it no longer
    // recognizes. Best-effort: if it fails, GetConfig() still falls back to
    // the same in-code defaults.
    if (relaunch) SyncIniWithTemplate();
    // Read chrome++.ini once, before any hook is attached.
    GetConfig();
    if (relaunch) EnsureAppContainerAccess();
    if (relaunch) {
      // First launch: relaunch with portable args. Returns only on failure,
      // in which case the stock browser runs with no hooks at all.
      Portable(param);
    } else {
      // Second launch (--portable present): this is the ChromePlus()
      // equivalent — runs once, in the main browser process only, never in a
      // renderer/GPU/utility/crashpad-handler process.
      SetAppId();
      MakeGreen();
      RedirectPolicyBranch();
      if (IsRendererAppContainerDisabled(param)) OverrideAppContainerPolicy();
      SuppressFalseUpgradeNotification();
      SetupPortableExtensions(GetConfig().extensions_dir);
    }
  }
  return ExeMain();
}

static void InstallLoader() {
  MODULEINFO mi{};
  GetModuleInformation(GetCurrentProcess(), GetModuleHandleW(nullptr), &mi,
                       sizeof(mi));
  ExeMain = reinterpret_cast<Startup>(mi.EntryPoint);

  DetourTransactionBegin();
  DetourUpdateThread(GetCurrentThread());
  DetourAttach(reinterpret_cast<LPVOID*>(&ExeMain),
               reinterpret_cast<void*>(Loader));
  LogDetourStatus(L"InstallLoader", DetourTransactionCommit());
}

// ============================================================
// DllMain
// ============================================================
BOOL WINAPI DllMain(HINSTANCE hModule, DWORD dwReason, LPVOID) {
  if (dwReason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(hModule);

    // Detour the exe's entry point. The actual hook set (MakeGreen,
    // SetAppId, RedirectPolicyBranch, SuppressFalseUpgradeNotification) is
    // decided later, inside Loader(), once the command line can be
    // inspected for "-type=" / "--portable" — exactly mirroring
    // chrome++.cc's InstallLoader()/Loader()/ChromePlusCommand() split.
    // No hook other than the entry-point detour may be attached
    // unconditionally here.
    InstallLoader();
  }
  return TRUE;
}