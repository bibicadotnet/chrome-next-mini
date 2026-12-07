#include <windows.h>
#include <wincrypt.h>
#include <psapi.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <propkey.h>
#include <shobjidl.h>
#include <intrin.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <cwctype>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <ranges>
#include <sstream>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "detours.h"

// ============================================================
// Forward exports of the real version.dll
// NOP_FUNC provides enough bytes for Detours to patch the stub
// ============================================================
#define NOP_FUNC      \
  {                   \
    __nop();          \
    __nop();          \
    __nop();          \
    __nop();          \
    __nop();          \
    __nop();          \
    __nop();          \
    __nop();          \
    __nop();          \
    __nop();          \
    __nop();          \
    __nop();          \
    return __COUNTER__; \
  }

#define EXPORT(name) \
  extern "C" __declspec(dllexport) int __cdecl name() NOP_FUNC

#pragma comment(linker, "/export:GetFileVersionInfoA=_GetFileVersionInfoA_fw,@1")
#pragma comment(linker, "/export:GetFileVersionInfoByHandle=_GetFileVersionInfoByHandle_fw,@2")
#pragma comment(linker, "/export:GetFileVersionInfoExA=_GetFileVersionInfoExA_fw,@3")
#pragma comment(linker, "/export:GetFileVersionInfoExW=_GetFileVersionInfoExW_fw,@4")
#pragma comment(linker, "/export:GetFileVersionInfoSizeA=_GetFileVersionInfoSizeA_fw,@5")
#pragma comment(linker, "/export:GetFileVersionInfoSizeExA=_GetFileVersionInfoSizeExA_fw,@6")
#pragma comment(linker, "/export:GetFileVersionInfoSizeExW=_GetFileVersionInfoSizeExW_fw,@7")
#pragma comment(linker, "/export:GetFileVersionInfoSizeW=_GetFileVersionInfoSizeW_fw,@8")
#pragma comment(linker, "/export:GetFileVersionInfoW=_GetFileVersionInfoW_fw,@9")
#pragma comment(linker, "/export:VerFindFileA=_VerFindFileA_fw,@10")
#pragma comment(linker, "/export:VerFindFileW=_VerFindFileW_fw,@11")
#pragma comment(linker, "/export:VerInstallFileA=_VerInstallFileA_fw,@12")
#pragma comment(linker, "/export:VerInstallFileW=_VerInstallFileW_fw,@13")
#pragma comment(linker, "/export:VerLanguageNameA=_VerLanguageNameA_fw,@14")
#pragma comment(linker, "/export:VerLanguageNameW=_VerLanguageNameW_fw,@15")
#pragma comment(linker, "/export:VerQueryValueA=_VerQueryValueA_fw,@16")
#pragma comment(linker, "/export:VerQueryValueW=_VerQueryValueW_fw,@17")

EXPORT(_GetFileVersionInfoA_fw)
EXPORT(_GetFileVersionInfoByHandle_fw)
EXPORT(_GetFileVersionInfoExA_fw)
EXPORT(_GetFileVersionInfoExW_fw)
EXPORT(_GetFileVersionInfoSizeA_fw)
EXPORT(_GetFileVersionInfoSizeExA_fw)
EXPORT(_GetFileVersionInfoSizeExW_fw)
EXPORT(_GetFileVersionInfoSizeW_fw)
EXPORT(_GetFileVersionInfoW_fw)
EXPORT(_VerFindFileA_fw)
EXPORT(_VerFindFileW_fw)
EXPORT(_VerInstallFileA_fw)
EXPORT(_VerInstallFileW_fw)
EXPORT(_VerLanguageNameA_fw)
EXPORT(_VerLanguageNameW_fw)
EXPORT(_VerQueryValueA_fw)
EXPORT(_VerQueryValueW_fw)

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
  std::wstringstream stream{std::wstring(kIniTemplate)};
  std::wstring line;
  while (std::getline(stream, line)) {
    while (!line.empty() && (line.back() == L'\r' || line.back() == L'\n'))
      line.pop_back();
    const size_t first = line.find_first_not_of(L" \t");
    if (first == std::wstring::npos || line[first] == L';') continue;  // blank or comment
    const size_t eq = line.find(L'=');
    if (eq == std::wstring::npos) continue;
    out.emplace_back(line.substr(0, eq), line.substr(eq + 1));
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

static void SyncIniWithTemplate() {
  // Read whatever [general] currently has (empty/absent if the file
  // doesn't exist yet -- WritePrivateProfileSectionW below creates it), as key (lowercased) -> value,
  // so an existing value is carried over as-is rather than reset to the
  // template's default.
  std::unordered_map<std::wstring, std::wstring> existing;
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
      const size_t eq = entry.find(L'=');
      if (eq == std::wstring::npos) continue;
      existing[ToLowerCopy(entry.substr(0, eq))] = entry.substr(eq + 1);
    }
  }

  // Rebuild [general] from scratch, in template order: each recognized
  // key keeps its existing value if the file had one, otherwise gets the
  // template's default. Anything not in the template (an obsolete key
  // like the old `win32k`, a typo, a key from some other tool) is simply
  // left out -- WritePrivateProfileSectionW replaces the WHOLE section
  // with exactly what's passed here, nothing carries over implicitly.
  // This also fixes key ORDER to always match the template, which
  // appending/removing key by key (the previous approach here) could not
  // do: an upgraded file would get new keys tacked onto the end instead
  // of sitting in their template position. The trade-off is that a
  // comment a user hand-added to the file won't survive this rewrite.
  std::wstring section;
  for (const auto& [key, default_value] : ParseIniTemplate()) {
    const auto it = existing.find(ToLowerCopy(key));
    section += key;
    section += L'=';
    section += (it != existing.end()) ? it->second : default_value;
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
static std::optional<std::wstring> LoadDirPath(const wchar_t* key) {
  const std::wstring template_default = TemplateDefault(key);
  std::wstring value = GetIniString(L"general", key, template_default.c_str());
  if (lstrcmpiW(value.c_str(), L"none") == 0) return std::nullopt;
  if (value.empty()) value = template_default;
  std::wstring expanded = ExpandEnvironmentPath(value);
  ReplaceStringInPlace(expanded, L"%app%", GetAppDir());
  return GetAbsolutePath(expanded);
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
  std::wstring dir;    // absolute, backslash-terminated, lowercase for
                        // comparison purposes only (kept separately)
  std::wstring dir_lc;  // lowercased copy used for matching
  std::string key_b64;  // base64 DER SubjectPublicKeyInfo
};

static std::vector<ManagedExtension> g_managed;  // built once at startup,
                                                  // read-only afterward

// Every extension directory found under extensions_dir, whether or not it
// already has its own "key" -- used to build --load-extension. A SUBSET of
// these (the ones without a key) also end up in g_managed, for the
// manifest-read hooks. An extension that already ships its own key still
// needs to be auto-loaded; it just doesn't need its manifest.json faked.
static std::vector<std::wstring> g_load_dirs;

static std::wstring ToLowerCopy(const std::wstring& s) {
  std::wstring out = s;
  for (wchar_t& c : out) c = static_cast<wchar_t>(::towlower(c));
  return out;
}

// Reads a whole file via the plain Win32 API (not the hooked one) into a
// byte buffer. Returns false on any failure. Caps size to avoid surprises
// on an unexpectedly huge file.
static bool ReadWholeFile(const std::wstring& path, std::vector<uint8_t>* out) {
  HANDLE h = ::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                            nullptr);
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

// `disposition` is CREATE_NEW for the sidecar key (see LoadOrCreateKey: must
// fail, atomically, if another process already created it -- a plain
// check-then-write has a race window between the two steps) and
// CREATE_ALWAYS for anything else that just needs "write this, clobbering
// whatever was there".
static bool WriteWholeFile(const std::wstring& path,
                           const std::string& content,
                           DWORD disposition = CREATE_ALWAYS) {
  HANDLE h = ::CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                            disposition, FILE_ATTRIBUTE_HIDDEN, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  DWORD written = 0;
  bool ok = ::WriteFile(h, content.data(), static_cast<DWORD>(content.size()),
                         &written, nullptr) &&
            written == content.size();
  ::CloseHandle(h);
  return ok;
}

// True if the raw manifest bytes already contain a "key" field. A plain
// substring search is enough here: we only need to avoid clobbering an
// extension that ships its own key, not fully parse the JSON.
static bool ManifestHasKey(const std::vector<uint8_t>& bytes) {
  std::string_view sv(reinterpret_cast<const char*>(bytes.data()),
                       bytes.size());
  return sv.find("\"key\"") != std::string_view::npos;
}

// Generates an RSA-2048 key pair with CNG/CryptoAPI and returns the base64
// of the DER-encoded SubjectPublicKeyInfo -- the same format
// `openssl pkey -pubout -outform DER | base64` produces, and what
// Chromium expects in manifest.json's "key" field.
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
  return ok;
}

// Loads or creates the sidecar key for one extension directory. Returns
// false (and leaves the extension unmanaged) if neither a usable sidecar
// nor a freshly generated key could be produced.
static std::string TrimTrailingWhitespace(std::string s) {
  while (!s.empty() &&
         (s.back() == '\n' || s.back() == '\r' || s.back() == ' '))
    s.pop_back();
  return s;
}

static bool LoadOrCreateKey(const std::wstring& dir, std::string* key_b64) {
  const std::wstring sidecar = dir + L"\\" + kSidecarName;
  std::vector<uint8_t> existing;
  if (ReadWholeFile(sidecar, &existing) && !existing.empty()) {
    std::string s = TrimTrailingWhitespace(std::string(
        reinterpret_cast<const char*>(existing.data()), existing.size()));
    if (!s.empty()) {
      *key_b64 = std::move(s);
      return true;
    }
  }
  if (!GeneratePublicKeyBase64(key_b64)) return false;
  // CREATE_NEW: atomically fails if another process (a second browser
  // instance launched at nearly the same moment, before either has written
  // the sidecar yet) won this race first. A plain exists-check beforehand
  // can't catch that -- the check and the write are two separate calls,
  // and nothing stops another process from writing in between them.
  if (WriteWholeFile(sidecar, *key_b64, CREATE_NEW)) return true;
  if (::GetLastError() == ERROR_FILE_EXISTS) {
    // Lost the race: fall back to whatever the winner actually persisted,
    // so this process ends up using the same key as every future launch
    // will load from disk, instead of a different one that only this one
    // session generated and never got to keep.
    std::vector<uint8_t> winner;
    if (ReadWholeFile(sidecar, &winner) && !winner.empty()) {
      std::string s = TrimTrailingWhitespace(std::string(
          reinterpret_cast<const char*>(winner.data()), winner.size()));
      if (!s.empty()) {
        *key_b64 = std::move(s);
        return true;
      }
    }
  }
  // Couldn't persist for any other reason (read-only location, etc.) --
  // still usable for this one session with the freshly generated key.
  return true;
}

// Depth-first scan of `root`. In each branch, stops at the first
// manifest.json found (does not look for others further down that branch,
// and two manifest.json files can't coexist in one folder on any real
// filesystem). Anything beyond that -- a manifest.json nested deeper in an
// already-matched branch, multiple candidates in one folder -- is simply
// never visited, by construction, rather than detected and special-cased.
static void ScanDir(const std::wstring& dir, int depth) {
  if (depth > kMaxScanDepth) return;
  const std::wstring manifest_path = dir + L"\\" + kManifestName;
  const DWORD attrs = ::GetFileAttributesW(manifest_path.c_str());
  if (attrs != INVALID_FILE_ATTRIBUTES &&
      !(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
    std::vector<uint8_t> manifest_bytes;
    if (ReadWholeFile(manifest_path, &manifest_bytes)) {
      g_load_dirs.push_back(dir);  // load it regardless of key presence
      if (!ManifestHasKey(manifest_bytes)) {
        std::string key_b64;
        if (LoadOrCreateKey(dir, &key_b64)) {
          ManagedExtension e;
          e.dir = dir + L"\\";
          e.dir_lc = ToLowerCopy(e.dir);
          e.key_b64 = std::move(key_b64);
          g_managed.push_back(std::move(e));
        }
      }
    }
    return;  // stop here whether or not it was manageable -- don't descend
  }
  WIN32_FIND_DATAW fd{};
  const std::wstring pattern = dir + L"\\*";
  HANDLE h = ::FindFirstFileW(pattern.c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return;
  do {
    if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
    const std::wstring name = fd.cFileName;
    if (name == L"." || name == L"..") continue;
    ScanDir(dir + L"\\" + name, depth + 1);
  } while (::FindNextFileW(h, &fd));
  ::FindClose(h);
}

static void InitializeManagedExtensions(const std::optional<std::wstring>& extensions_dir) {
  if (!extensions_dir || extensions_dir->empty()) return;
  DWORD attrs = ::GetFileAttributesW(extensions_dir->c_str());
  if (attrs == INVALID_FILE_ATTRIBUTES) {
    // First run (or "extensions_dir" points somewhere not created yet):
    // create it so the folder is there for the user to drop extensions
    // into, without having to make it by hand first. Only creates this one
    // folder -- its parent (the portable root) must already exist, which it
    // does whenever the browser itself is running from inside it.
    ::CreateDirectoryW(extensions_dir->c_str(), nullptr);
    attrs = ::GetFileAttributesW(extensions_dir->c_str());
  }
  if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY))
    return;  // couldn't create it (e.g. read-only location) or it's a file
  ScanDir(*extensions_dir, 0);
}

// Finds the managed extension (if any) whose directory is an exact,
// case-insensitive parent of `manifest_path`. Linear scan: the number of
// portable extensions is expected to be small (a handful), so this is not
// worth a map.
static const ManagedExtension* FindManagedFor(const std::wstring& path_lc) {
  for (const auto& e : g_managed) {
    if (path_lc.size() > e.dir_lc.size() &&
        path_lc.compare(0, e.dir_lc.size(), e.dir_lc) == 0 &&
        path_lc.compare(e.dir_lc.size(), std::wstring::npos,
                         ToLowerCopy(kManifestName)) == 0) {
      return &e;
    }
  }
  return nullptr;
}

// Per-handle state for a manifest.json whose content is being faked. The
// real handle stays open (CloseHandle still needs to work on it) but
// CreateFileW/GetFileSizeEx/ReadFile for it are answered from `content`
// instead of touching the file again.
struct FakedRead {
  std::vector<uint8_t> content;
  size_t position = 0;
};

static std::mutex g_faked_mutex;
static std::unordered_map<HANDLE, FakedRead> g_faked;

// Builds the injected manifest content: the original bytes with
// `"key":"<base64>",` spliced in right after the first `{`. Not a full JSON
// rewrite -- relies on manifest.json starting with `{` the way every valid
// one does.
static std::vector<uint8_t> BuildInjected(const std::vector<uint8_t>& original,
                                           const std::string& key_b64) {
  std::vector<uint8_t> out;
  auto brace = std::find(original.begin(), original.end(),
                          static_cast<uint8_t>('{'));
  const size_t insert_at = (brace == original.end())
                                ? 0
                                : static_cast<size_t>(brace - original.begin()) + 1;
  out.reserve(original.size() + key_b64.size() + 16);
  out.insert(out.end(), original.begin(), original.begin() + insert_at);
  const std::string field = "\"key\":\"" + key_b64 + "\",";
  out.insert(out.end(), field.begin(), field.end());
  out.insert(out.end(), original.begin() + insert_at, original.end());
  return out;
}

}  // namespace ext_portable

static auto RawCreateFileW_Ext = CreateFileW;
static auto RawGetFileSizeEx_Ext = GetFileSizeEx;
static auto RawReadFile_Ext = ReadFile;
static auto RawCloseHandle_Ext = CloseHandle;

static HANDLE WINAPI MyCreateFileW_Ext(
    LPCWSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode,
    LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition,
    DWORD dwFlagsAndAttributes, HANDLE hTemplateFile) {
  HANDLE h = RawCreateFileW_Ext(lpFileName, dwDesiredAccess, dwShareMode,
                                lpSecurityAttributes, dwCreationDisposition,
                                dwFlagsAndAttributes, hTemplateFile);
  if (h == INVALID_HANDLE_VALUE || !lpFileName || ext_portable::g_managed.empty())
    return h;
  std::wstring path_lc(lpFileName);
  for (wchar_t& c : path_lc) c = static_cast<wchar_t>(::towlower(c));
  const ext_portable::ManagedExtension* ext =
      ext_portable::FindManagedFor(path_lc);
  if (!ext) return h;
  std::vector<uint8_t> original;
  LARGE_INTEGER size{};
  if (!::GetFileSizeEx(h, &size) || size.QuadPart < 0 ||
      static_cast<ULONGLONG>(size.QuadPart) > ext_portable::kMaxManifestBytes) {
    return h;
  }
  original.resize(static_cast<size_t>(size.QuadPart));
  DWORD read = 0;
  if (!original.empty() &&
      (!::ReadFile(h, original.data(), static_cast<DWORD>(original.size()),
                    &read, nullptr) ||
       read != original.size())) {
    return h;
  }
  ext_portable::FakedRead faked;
  faked.content = ext_portable::BuildInjected(original, ext->key_b64);
  std::lock_guard<std::mutex> lock(ext_portable::g_faked_mutex);
  ext_portable::g_faked[h] = std::move(faked);
  return h;
}

static BOOL WINAPI MyGetFileSizeEx_Ext(HANDLE hFile, PLARGE_INTEGER lpFileSize) {
  {
    std::lock_guard<std::mutex> lock(ext_portable::g_faked_mutex);
    auto it = ext_portable::g_faked.find(hFile);
    if (it != ext_portable::g_faked.end()) {
      if (lpFileSize)
        lpFileSize->QuadPart = static_cast<LONGLONG>(it->second.content.size());
      return TRUE;
    }
  }
  return RawGetFileSizeEx_Ext(hFile, lpFileSize);
}

static BOOL WINAPI MyReadFile_Ext(HANDLE hFile, LPVOID lpBuffer,
                                   DWORD nNumberOfBytesToRead,
                                   LPDWORD lpNumberOfBytesRead,
                                   LPOVERLAPPED lpOverlapped) {
  {
    std::lock_guard<std::mutex> lock(ext_portable::g_faked_mutex);
    auto it = ext_portable::g_faked.find(hFile);
    if (it != ext_portable::g_faked.end()) {
      auto& f = it->second;
      const size_t remaining = f.content.size() - f.position;
      const size_t to_copy = std::min<size_t>(remaining, nNumberOfBytesToRead);
      if (to_copy && lpBuffer)
        std::memcpy(lpBuffer, f.content.data() + f.position, to_copy);
      f.position += to_copy;
      if (lpNumberOfBytesRead) *lpNumberOfBytesRead = static_cast<DWORD>(to_copy);
      return TRUE;
    }
  }
  return RawReadFile_Ext(hFile, lpBuffer, nNumberOfBytesToRead,
                          lpNumberOfBytesRead, lpOverlapped);
}

static BOOL WINAPI MyCloseHandle_Ext(HANDLE hObject) {
  {
    std::lock_guard<std::mutex> lock(ext_portable::g_faked_mutex);
    ext_portable::g_faked.erase(hObject);
  }
  return RawCloseHandle_Ext(hObject);
}

// Scans `extensions_dir` (if configured) and attaches the manifest.json
// read hooks. No-op, and attaches nothing, if no extensions were found --
// so unpacked-extension handling costs nothing for anyone not using it.
static void SetupPortableExtensions(const std::optional<std::wstring>& extensions_dir) {
  ext_portable::InitializeManagedExtensions(extensions_dir);
  if (ext_portable::g_managed.empty()) return;
  DetourTransactionBegin();
  DetourUpdateThread(GetCurrentThread());
  DetourAttach(reinterpret_cast<LPVOID*>(&RawCreateFileW_Ext),
               reinterpret_cast<void*>(MyCreateFileW_Ext));
  DetourAttach(reinterpret_cast<LPVOID*>(&RawGetFileSizeEx_Ext),
               reinterpret_cast<void*>(MyGetFileSizeEx_Ext));
  DetourAttach(reinterpret_cast<LPVOID*>(&RawReadFile_Ext),
               reinterpret_cast<void*>(MyReadFile_Ext));
  DetourAttach(reinterpret_cast<LPVOID*>(&RawCloseHandle_Ext),
               reinterpret_cast<void*>(MyCloseHandle_Ext));
  DetourTransactionCommit();
}

// ============================================================
static void MakeGreen() {
  DetourTransactionBegin();
  DetourUpdateThread(GetCurrentThread());
  DetourAttach(reinterpret_cast<LPVOID*>(&RawGetComputerNameW),
               reinterpret_cast<void*>(FakeGetComputerName));
  DetourAttach(reinterpret_cast<LPVOID*>(&RawGetVolumeInformationW),
               reinterpret_cast<void*>(FakeGetVolumeInformation));
  DetourAttach(reinterpret_cast<LPVOID*>(&RawUpdateProcThreadAttribute),
               reinterpret_cast<void*>(MyUpdateProcThreadAttribute));
  DetourAttach(reinterpret_cast<LPVOID*>(&RawCryptProtectData),
               reinterpret_cast<void*>(MyCryptProtectData));
  DetourAttach(reinterpret_cast<LPVOID*>(&RawCryptUnprotectData),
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
  wchar_t cls[256];
  GetClassNameW(hwnd, cls, 256);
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
  DetourAttach(
      reinterpret_cast<LPVOID*>(&RawSetCurrentProcessExplicitAppUserModelID),
      reinterpret_cast<void*>(MySetCurrentProcessExplicitAppUserModelID));
  DetourAttach(reinterpret_cast<LPVOID*>(&RawSHGetPropertyStoreForWindow),
               reinterpret_cast<void*>(MySHGetPropertyStoreForWindow));
  DetourAttach(reinterpret_cast<LPVOID*>(&RawCoCreateInstance),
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

static bool IsPolicyKey(LPCWSTR lpSubKey) {
  if (!lpSubKey) return false;
  for (const wchar_t* pattern : kPolicyPatterns) {
    if (StrStrIW(lpSubKey, pattern)) return true;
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
    return std::to_wstring(HIWORD(info->dwFileVersionMS)) + L'.' +
           std::to_wstring(LOWORD(info->dwFileVersionMS)) + L'.' +
           std::to_wstring(HIWORD(info->dwFileVersionLS)) + L'.' +
           std::to_wstring(LOWORD(info->dwFileVersionLS));
  }
  return {};
}

// The first `pv` read can arrive before chrome.dll is loaded, so retry until
// it resolves rather than caching an empty result. Locked because registry
// reads arrive from several threads.
static std::wstring RunningChromeVersion() {
  static std::mutex mutex;
  static std::wstring cached;
  std::lock_guard<std::mutex> lock(mutex);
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
    LPCWSTR found = StrStrIW(sub.c_str(), pattern);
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
  DetourAttach(reinterpret_cast<LPVOID*>(&RawRegOpenKeyExW),
               reinterpret_cast<void*>(MyRegOpenKeyExW));
  LogDetourStatus(L"RedirectPolicyBranch", DetourTransactionCommit());
}

static void SuppressFalseUpgradeNotification() {
  DetourTransactionBegin();
  DetourUpdateThread(GetCurrentThread());
  DetourAttach(reinterpret_cast<LPVOID*>(&RawRegOpenKeyExW_Upgrade),
               reinterpret_cast<void*>(MyRegOpenKeyExW_Upgrade));
  DetourAttach(reinterpret_cast<LPVOID*>(&RawRegQueryValueExW),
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
    // Read chrome++.ini once, before any hook is attached.
    GetConfig();
    if (!GetSwitchValue(param, L"--portable").has_value()) {
      // Keep chrome++.ini in sync with this build before anything reads
      // it: add keys this build recognizes but the file doesn't have yet,
      // drop keys it no longer recognizes. Best-effort and side-effect
      // only -- GetConfig() above already fell back to the same in-code
      // defaults for this session regardless of whether this succeeds.
      SyncIniWithTemplate();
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
// Forward real version.dll — mirrors hijack.cc LoadVersion()
// ============================================================
static void LoadSysDll(HINSTANCE hModule) {
  wchar_t sys_dir[MAX_PATH];
  const UINT sys_dir_length = GetSystemDirectoryW(sys_dir, MAX_PATH);
  if (sys_dir_length == 0 || sys_dir_length >= MAX_PATH) return;
  const std::wstring dll_path =
      std::wstring(sys_dir, sys_dir_length) + L"\\version.dll";

  HINSTANCE real = LoadLibraryW(dll_path.c_str());
  if (!real) return;

  auto image_base = reinterpret_cast<PBYTE>(hModule);
  auto dos = reinterpret_cast<PIMAGE_DOS_HEADER>(image_base);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
  auto nt = reinterpret_cast<PIMAGE_NT_HEADERS>(image_base + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE) return;
  auto exp = reinterpret_cast<PIMAGE_EXPORT_DIRECTORY>(
      image_base + nt->OptionalHeader
          .DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress);
  auto names    = reinterpret_cast<DWORD*>(image_base + exp->AddressOfNames);
  auto funcs    = reinterpret_cast<DWORD*>(image_base + exp->AddressOfFunctions);
  auto ordinals = reinterpret_cast<WORD*>(image_base + exp->AddressOfNameOrdinals);

  for (DWORD i = 0; i < exp->NumberOfNames; ++i) {
    auto fn_name  = reinterpret_cast<char*>(image_base + names[i]);
    auto real_fn  = reinterpret_cast<PBYTE>(GetProcAddress(real, fn_name));
    auto stub     = reinterpret_cast<PBYTE>(image_base + funcs[ordinals[i]]);
    if (!real_fn) continue;
    DetourTransactionBegin();
    DetourUpdateThread(GetCurrentThread());
    DetourAttach(reinterpret_cast<LPVOID*>(&stub), real_fn);
    DetourTransactionCommit();
  }
}

// ============================================================
// DllMain
// ============================================================
BOOL WINAPI DllMain(HINSTANCE hModule, DWORD dwReason, LPVOID) {
  if (dwReason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(hModule);

    // Maintain the original function of version.dll. This runs in every
    // process the DLL is loaded into (browser, renderer, GPU, utility,
    // crashpad-handler, ...) because every one of them still needs the
    // real GetFileVersionInfo*/Ver* exports to keep working — same as
    // chrome++.cc's DllMain.
    LoadSysDll(hModule);

    // Detour the exe's entry point. The actual hook set (MakeGreen,
    // SetAppId, RedirectPolicyBranch, SuppressFalseUpgradeNotification) is
    // decided later, inside Loader(), once the command line can be
    // inspected for "-type=" / "--portable" — exactly mirroring
    // chrome++.cc's InstallLoader()/Loader()/ChromePlusCommand() split.
    // No hook other than the entry-point detour and the version.dll
    // passthrough may be attached unconditionally here.
    InstallLoader();
  }
  return TRUE;
}
