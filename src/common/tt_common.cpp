#include "tt_common.h"

#include <sddl.h>
#include <tlhelp32.h>
#include <cstdarg>
#include <cwchar>

namespace tt {

namespace {

std::wstring EnvVar(const wchar_t* name) {
  wchar_t buf[MAX_PATH * 2];
  DWORD n = GetEnvironmentVariableW(name, buf, ARRAYSIZE(buf));
  if (n == 0 || n >= ARRAYSIZE(buf)) return L"";
  return buf;
}

std::wstring VFormat(const wchar_t* fmt, va_list ap) {
  wchar_t buf[4096];
  int n = _vsnwprintf_s(buf, ARRAYSIZE(buf), _TRUNCATE, fmt, ap);
  if (n < 0) buf[ARRAYSIZE(buf) - 1] = 0;
  return buf;
}

std::string ToUtf8(const std::wstring& s) {
  if (s.empty()) return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
  std::string out(n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), out.data(), n, nullptr, nullptr);
  return out;
}

std::wstring Lower(std::wstring s) {
  for (auto& c : s) c = (wchar_t)towlower(c);
  return s;
}

std::wstring CurrentUserSidString() {
  HANDLE tok = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return L"";
  BYTE buf[256];
  DWORD len = 0;
  std::wstring out;
  if (GetTokenInformation(tok, TokenUser, buf, sizeof(buf), &len)) {
    LPWSTR s = nullptr;
    if (ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buf)->User.Sid, &s)) {
      out = s;
      LocalFree(s);
    }
  }
  CloseHandle(tok);
  return out;
}

}  // namespace

std::wstring Format(const wchar_t* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  std::wstring s = VFormat(fmt, ap);
  va_end(ap);
  return s;
}

std::wstring DataDir() {
  std::wstring dir = EnvVar(L"LOCALAPPDATA");
  if (dir.empty()) dir = EnvVar(L"TEMP");
  dir += L"\\TrayTray";
  CreateDirectoryW(dir.c_str(), nullptr);
  return dir;
}

std::wstring SubDir(const wchar_t* name) {
  std::wstring dir = DataDir() + L"\\" + name;
  CreateDirectoryW(dir.c_str(), nullptr);
  return dir;
}

std::wstring SentinelPath() { return DataDir() + L"\\disable"; }
std::wstring InjectDir() { return SubDir(L"inject"); }

bool SentinelExists() {
  // Avoid creating directories here: this runs inside DllMain of injected code.
  std::wstring p = EnvVar(L"LOCALAPPDATA");
  if (p.empty()) p = EnvVar(L"TEMP");
  p += L"\\TrayTray\\disable";
  return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES;
}

bool CreateSentinel(const wchar_t* reason) {
  HANDLE h = CreateFileW(SentinelPath().c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                         CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  std::string body = ToUtf8(Now() + L" " + (reason ? reason : L"") + L"\r\n");
  DWORD w = 0;
  WriteFile(h, body.data(), (DWORD)body.size(), &w, nullptr);
  CloseHandle(h);
  return true;
}

bool DeleteSentinel() {
  return DeleteFileW(SentinelPath().c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND;
}

std::wstring Now() {
  SYSTEMTIME st;
  GetLocalTime(&st);
  return Format(L"%04u-%02u-%02u %02u:%02u:%02u.%03u", st.wYear, st.wMonth, st.wDay, st.wHour,
                st.wMinute, st.wSecond, st.wMilliseconds);
}

std::wstring Stamp() {
  SYSTEMTIME st;
  GetLocalTime(&st);
  return Format(L"%04u%02u%02u-%02u%02u%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
                st.wSecond);
}

void Log(const wchar_t* component, const wchar_t* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  std::wstring msg = VFormat(fmt, ap);
  va_end(ap);
  std::wstring line = Now() + Format(L" [%u] ", GetCurrentProcessId()) + msg + L"\r\n";

  std::wstring path = SubDir(L"logs") + L"\\" + component + L".log";
  HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                         nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h != INVALID_HANDLE_VALUE) {
    std::string u = ToUtf8(line);
    DWORD w = 0;
    WriteFile(h, u.data(), (DWORD)u.size(), &w, nullptr);
    CloseHandle(h);
  }

  HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
  if (out && out != INVALID_HANDLE_VALUE && GetFileType(out) != FILE_TYPE_UNKNOWN) {
    std::wstring con = msg + L"\n";
    DWORD mode = 0, w = 0;
    if (GetConsoleMode(out, &mode)) {
      WriteConsoleW(out, con.c_str(), (DWORD)con.size(), &w, nullptr);
    } else {
      std::string u = ToUtf8(con);
      WriteFile(out, u.data(), (DWORD)u.size(), &w, nullptr);
    }
  }
}

HANDLE CreateSharedEvent(const wchar_t* name, bool manualReset) {
  // Owner user + SYSTEM + Administrators full access; explicit medium integrity label so an
  // elevated creator does not lock out medium-IL explorer.exe.
  std::wstring sddl = L"D:(A;;GA;;;SY)(A;;GA;;;BA)";
  std::wstring sid = CurrentUserSidString();
  if (!sid.empty()) sddl += L"(A;;GA;;;" + sid + L")";
  sddl += L"S:(ML;;NW;;;ME)";
  PSECURITY_DESCRIPTOR sd = nullptr;
  SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, FALSE};
  if (ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd,
                                                           nullptr))
    sa.lpSecurityDescriptor = sd;
  HANDLE h = CreateEventW(sa.lpSecurityDescriptor ? &sa : nullptr, manualReset, FALSE, name);
  if (!h) h = OpenEventW(EVENT_MODIFY_STATE | SYNCHRONIZE, FALSE, name);
  if (sd) LocalFree(sd);
  return h;
}

bool SignalKillSwitch() {
  HANDLE h = CreateSharedEvent(kKillSwitchName, true);
  if (!h) return false;
  BOOL ok = SetEvent(h);
  CloseHandle(h);
  return ok != FALSE;
}

bool ResetKillSwitch() {
  HANDLE h = CreateSharedEvent(kKillSwitchName, true);
  if (!h) return false;
  BOOL ok = ResetEvent(h);
  CloseHandle(h);
  return ok != FALSE;
}

bool IsKillSwitchSignaled() {
  HANDLE h = OpenEventW(SYNCHRONIZE, FALSE, kKillSwitchName);
  if (!h) return false;
  bool signaled = WaitForSingleObject(h, 0) == WAIT_OBJECT_0;
  CloseHandle(h);
  return signaled;
}

bool IsWatchdogRunning() {
  HANDLE h = OpenMutexW(SYNCHRONIZE, FALSE, kWatchdogMutexName);
  if (!h) return false;
  CloseHandle(h);
  return true;
}

bool SetInjectionActive(bool active) {
  HANDLE h = OpenEventW(EVENT_MODIFY_STATE, FALSE, kInjectionActiveName);
  if (!h) return false;
  BOOL ok = active ? SetEvent(h) : ResetEvent(h);
  CloseHandle(h);
  return ok != FALSE;
}

bool IsInjectionActive() {
  HANDLE h = OpenEventW(SYNCHRONIZE, FALSE, kInjectionActiveName);
  if (!h) return false;
  bool on = WaitForSingleObject(h, 0) == WAIT_OBJECT_0;
  CloseHandle(h);
  return on;
}

bool IsElevated() {
  HANDLE tok = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return false;
  TOKEN_ELEVATION e{};
  DWORD len = 0;
  bool elevated = GetTokenInformation(tok, TokenElevation, &e, sizeof(e), &len) && e.TokenIsElevated;
  CloseHandle(tok);
  return elevated;
}

std::vector<DWORD> FindProcessesInSession(const wchar_t* exeName) {
  std::vector<DWORD> out;
  DWORD mySession = 0;
  ProcessIdToSessionId(GetCurrentProcessId(), &mySession);
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap == INVALID_HANDLE_VALUE) return out;
  PROCESSENTRY32W pe{sizeof(pe)};
  for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
    if (_wcsicmp(pe.szExeFile, exeName) != 0) continue;
    DWORD s = 0;
    if (ProcessIdToSessionId(pe.th32ProcessID, &s) && s == mySession)
      out.push_back(pe.th32ProcessID);
  }
  CloseHandle(snap);
  return out;
}

std::wstring ProcessName(DWORD pid) {
  HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!p) return L"";
  wchar_t buf[MAX_PATH];
  DWORD n = ARRAYSIZE(buf);
  std::wstring out;
  if (QueryFullProcessImageNameW(p, 0, buf, &n)) {
    out = buf;
    size_t slash = out.find_last_of(L'\\');
    if (slash != std::wstring::npos) out = out.substr(slash + 1);
  }
  CloseHandle(p);
  return out;
}

DWORD ShellPid() {
  HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
  if (!tray) return 0;
  DWORD pid = 0;
  GetWindowThreadProcessId(tray, &pid);
  return pid;
}

std::vector<std::wstring> ListModulesUnder(DWORD pid, const std::wstring& dirPrefix) {
  std::vector<std::wstring> out;
  std::wstring prefix = Lower(dirPrefix);
  HANDLE snap = INVALID_HANDLE_VALUE;
  for (int i = 0; i < 5; ++i) {  // ERROR_BAD_LENGTH can occur while modules are loading
    snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid);
    if (snap != INVALID_HANDLE_VALUE || GetLastError() != ERROR_BAD_LENGTH) break;
    Sleep(20);
  }
  if (snap == INVALID_HANDLE_VALUE) return out;
  MODULEENTRY32W me{sizeof(me)};
  for (BOOL ok = Module32FirstW(snap, &me); ok; ok = Module32NextW(snap, &me)) {
    std::wstring path = me.szExePath;
    if (Lower(path).rfind(prefix, 0) == 0) out.push_back(path);
  }
  CloseHandle(snap);
  return out;
}

std::vector<DWORD> InjectionTargets() {
  std::vector<DWORD> out;
  if (DWORD shell = ShellPid()) out.push_back(shell);
  for (DWORD pid : FindProcessesInSession(L"ShellHost.exe")) out.push_back(pid);
  for (DWORD pid : FindProcessesInSession(L"sihost.exe")) out.push_back(pid);
  return out;
}

int CountInjectedModules(std::wstring* details) {
  std::wstring dir = InjectDir() + L"\\";
  int total = 0;
  for (DWORD pid : InjectionTargets()) {
    for (const auto& m : ListModulesUnder(pid, dir)) {
      ++total;
      if (details) *details += Format(L"  pid %u: %s\n", pid, m.c_str());
    }
  }
  return total;
}

}  // namespace tt
