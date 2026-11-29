#include "util.h"

#include <shlobj.h>

namespace tt {

std::string Utf8(std::wstring_view w) {
  if (w.empty()) return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
  std::string out(n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), out.data(), n, nullptr, nullptr);
  return out;
}

std::wstring Wide(std::string_view s) {
  if (s.empty()) return {};
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
  std::wstring out(n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n);
  return out;
}

std::wstring Lower(std::wstring s) {
  for (auto& c : s) c = (wchar_t)towlower(c);
  return s;
}

bool ReadFileBytes(const std::wstring& path, std::string* out, size_t maxBytes) {
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_EXISTING, 0, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER size{};
  bool ok = GetFileSizeEx(h, &size) && (size_t)size.QuadPart <= maxBytes;
  if (ok) {
    out->resize((size_t)size.QuadPart);
    DWORD read = 0;
    ok = out->empty() || (ReadFile(h, out->data(), (DWORD)out->size(), &read, nullptr) && read == out->size());
  }
  CloseHandle(h);
  return ok;
}

bool WriteFileAtomic(const std::wstring& path, const std::string& data) {
  std::wstring tmp = path + L".tmp";
  HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  DWORD w = 0;
  bool ok = WriteFile(h, data.data(), (DWORD)data.size(), &w, nullptr) && w == data.size();
  ok = FlushFileBuffers(h) && ok;
  CloseHandle(h);
  if (!ok || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    DeleteFileW(tmp.c_str());
    return false;
  }
  return true;
}

std::string Base64(const std::string& in) {
  static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve((in.size() + 2) / 3 * 4);
  size_t i = 0;
  for (; i + 2 < in.size(); i += 3) {
    uint32_t v = ((uint8_t)in[i] << 16) | ((uint8_t)in[i + 1] << 8) | (uint8_t)in[i + 2];
    out += t[v >> 18];
    out += t[(v >> 12) & 63];
    out += t[(v >> 6) & 63];
    out += t[v & 63];
  }
  if (i + 1 == in.size()) {
    uint32_t v = (uint8_t)in[i] << 16;
    out += t[v >> 18];
    out += t[(v >> 12) & 63];
    out += "==";
  } else if (i + 2 == in.size()) {
    uint32_t v = ((uint8_t)in[i] << 16) | ((uint8_t)in[i + 1] << 8);
    out += t[v >> 18];
    out += t[(v >> 12) & 63];
    out += t[(v >> 6) & 63];
    out += '=';
  }
  return out;
}

std::wstring ExePath() {
  wchar_t buf[MAX_PATH * 2];
  DWORD n = GetModuleFileNameW(nullptr, buf, ARRAYSIZE(buf));
  std::wstring raw(buf, n);
  // Resolve symlinks (e.g. WinGet's Links\traytray.exe) so sibling DLLs, settings and symbols are found.
  HANDLE h = CreateFileW(raw.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h != INVALID_HANDLE_VALUE) {
    wchar_t finalBuf[MAX_PATH * 2];
    DWORD fn = GetFinalPathNameByHandleW(h, finalBuf, ARRAYSIZE(finalBuf), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    CloseHandle(h);
    if (fn > 0 && fn < ARRAYSIZE(finalBuf)) {
      std::wstring resolved(finalBuf, fn);
      if (resolved.rfind(L"\\\\?\\UNC\\", 0) == 0)
        resolved = L"\\\\" + resolved.substr(8);
      else if (resolved.rfind(L"\\\\?\\", 0) == 0)
        resolved = resolved.substr(4);
      return resolved;
    }
  }
  return raw;
}

std::wstring ExeDir() {
  std::wstring p = ExePath();
  return p.substr(0, p.find_last_of(L'\\'));
}

std::wstring RoamingDir() {
  PWSTR p = nullptr;
  std::wstring dir;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p))) dir = p;
  CoTaskMemFree(p);
  if (dir.empty()) dir = DataDir();
  dir += L"\\TrayTray";
  CreateDirectoryW(dir.c_str(), nullptr);
  return dir;
}

ULONGLONG ProcessAgeMs(DWORD pid) {
  HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!h) return 0;
  FILETIME c{}, e{}, k{}, u{}, now{};
  BOOL ok = GetProcessTimes(h, &c, &e, &k, &u);
  CloseHandle(h);
  if (!ok) return 0;
  GetSystemTimeAsFileTime(&now);
  ULONGLONG a = ((ULONGLONG)c.dwHighDateTime << 32) | c.dwLowDateTime;
  ULONGLONG b = ((ULONGLONG)now.dwHighDateTime << 32) | now.dwLowDateTime;
  return b > a ? (b - a) / 10000 : 0;
}

}  // namespace tt
