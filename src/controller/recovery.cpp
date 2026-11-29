// Ported from tools/recovery/recovery_core.cpp (Phase 0, 35/35 runtime checks); registry snapshots dropped.
#include "recovery.h"

#include <algorithm>

namespace tt {

namespace {

constexpr UINT kExitExplorerMsg = WM_USER + 436;  // what "Exit Explorer" posts to Shell_TrayWnd

bool Responsive(HWND h) {
  DWORD_PTR r = 0;
  return h && SendMessageTimeoutW(h, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 2000, &r) != 0;
}

struct EnumCtx {
  DWORD shellPid;
  std::vector<HWND> secondaries;
};

BOOL CALLBACK EnumSecondary(HWND h, LPARAM lp) {
  auto* ctx = reinterpret_cast<EnumCtx*>(lp);
  wchar_t cls[64];
  if (GetClassNameW(h, cls, ARRAYSIZE(cls)) && wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (!ctx->shellPid || pid == ctx->shellPid) ctx->secondaries.push_back(h);
  }
  return TRUE;
}

int ReadMMTaskbarEnabled() {
  DWORD v = 0, size = sizeof(v);
  if (RegGetValueW(HKEY_CURRENT_USER,
                   L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced",
                   L"MMTaskbarEnabled", RRF_RT_REG_DWORD, nullptr, &v, &size) != ERROR_SUCCESS)
    return -1;
  return (int)v;
}

std::wstring WindowsDir() {
  wchar_t buf[MAX_PATH];
  GetWindowsDirectoryW(buf, MAX_PATH);
  return buf;
}

}  // namespace

bool Health::TaskbarsOk() const {
  if (!primary || !primaryResponsive) return false;
  if (secondaryResponsive != secondary) return false;
  if (expectedSecondary >= 0 && secondary < expectedSecondary) return false;
  return true;
}

std::wstring Health::Describe() const {
  std::wstring s = Format(
      L"shell pid=%u primary(Shell_TrayWnd)=%s responsive=%s monitors=%d secondary taskbars=%d/%s "
      L"responsive=%d injected modules=%d => %s",
      shellPid, primary ? L"yes" : L"NO", primaryResponsive ? L"yes" : L"NO", monitors, secondary,
      expectedSecondary < 0 ? L"?" : std::to_wstring(expectedSecondary).c_str(),
      secondaryResponsive, injectedModules,
      Healthy() ? L"HEALTHY" : TaskbarsOk() && injectedModules ? L"taskbars OK, TrayTray hooks loaded" : L"UNHEALTHY");
  if (!moduleDetails.empty()) s += L"\n" + moduleDetails;
  return s;
}

Health CheckHealth() {
  Health h;
  HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
  h.primary = tray != nullptr;
  if (tray) GetWindowThreadProcessId(tray, &h.shellPid);
  h.primaryResponsive = Responsive(tray);
  h.monitors = GetSystemMetrics(SM_CMONITORS);
  int mm = ReadMMTaskbarEnabled();
  if (mm == 1) h.expectedSecondary = std::max(0, h.monitors - 1);
  else if (mm == 0) h.expectedSecondary = 0;
  EnumCtx ctx{h.shellPid, {}};
  EnumWindows(EnumSecondary, reinterpret_cast<LPARAM>(&ctx));
  h.secondary = (int)ctx.secondaries.size();
  for (HWND w : ctx.secondaries)
    if (Responsive(w)) ++h.secondaryResponsive;
  h.injectedModules = CountInjectedModules(&h.moduleDetails);
  return h;
}

bool WaitHealthy(DWORD timeoutMs, Health* last) {
  ULONGLONG end = GetTickCount64() + timeoutMs;
  for (;;) {
    Health h = CheckHealth();
    if (last) *last = h;
    if (h.TaskbarsOk()) return true;
    if (GetTickCount64() >= end) return false;
    Sleep(500);
  }
}

ShellExit ExitShell(const wchar_t* component) {
  HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
  DWORD pid = 0;
  if (tray) GetWindowThreadProcessId(tray, &pid);
  if (!pid) return ShellExit::NotRunning;
  HANDLE p = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, pid);
  if (!p) {
    Log(component, L"ExitShell: OpenProcess(%u) failed: %u", pid, GetLastError());
    return ShellExit::Failed;
  }
  ShellExit result = ShellExit::Failed;
  if (Responsive(tray) && PostMessageW(tray, kExitExplorerMsg, 0, 0) &&
      WaitForSingleObject(p, 20000) == WAIT_OBJECT_0) {
    result = ShellExit::Graceful;
  } else {
    Log(component, L"ExitShell: graceful exit failed/timed out; terminating pid %u", pid);
    // A shell already mid-way through a graceful exit is not relaunched by winlogon.
    bool wasResponsive = Responsive(tray);
    if (TerminateProcess(p, 1) && WaitForSingleObject(p, 5000) == WAIT_OBJECT_0)
      result = wasResponsive ? ShellExit::GracefulThenTerminated : ShellExit::Terminated;
  }
  Log(component, L"ExitShell: pid %u -> %s", pid,
      result == ShellExit::Graceful                 ? L"graceful"
      : result == ShellExit::GracefulThenTerminated ? L"graceful timed out, terminated"
      : result == ShellExit::Terminated             ? L"terminated (unresponsive)"
                                                    : L"FAILED");
  CloseHandle(p);
  return result;
}

bool StartShell(const wchar_t* component) {
  if (IsElevated())
    Log(component, L"WARNING: starting explorer.exe from an elevated process; it will run elevated. "
                   L"Sign out/in or restart Explorer from a non-elevated context afterwards.");
  std::wstring cmd = L"\"" + WindowsDir() + L"\\explorer.exe\"";
  STARTUPINFOW si{sizeof(si)};
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
    Log(component, L"StartShell: CreateProcess failed: %u", GetLastError());
    return false;
  }
  Log(component, L"StartShell: started explorer.exe pid %u", pi.dwProcessId);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return true;
}

static bool WaitForShellWindow(DWORD timeoutMs) {
  ULONGLONG end = GetTickCount64() + timeoutMs;
  while (GetTickCount64() < end) {
    if (FindWindowW(L"Shell_TrayWnd", nullptr)) return true;
    Sleep(250);
  }
  return FindWindowW(L"Shell_TrayWnd", nullptr) != nullptr;
}

bool RestartExplorer(const wchar_t* component) {
  Log(component, L"Restarting Explorer");
  ShellExit ex = ExitShell(component);
  if (ex == ShellExit::Failed) return false;
  // Winlogon (AutoRestartShell) relaunches a crashed/killed shell but not one that began a
  // graceful exit. Wait briefly anyway so we never start a second explorer.exe.
  bool up = WaitForShellWindow(ex == ShellExit::Terminated ? 8000 : 2000);
  if (!up && !StartShell(component)) return false;
  Health h;
  bool ok = WaitHealthy(30000, &h);
  Log(component, L"RestartExplorer: %s", h.Describe().c_str());
  return ok;
}

RestoreResult DoRestore(const wchar_t* component, bool allowRestart, bool forceRestart) {
  RestoreResult r;
  Log(component, L"RESTORE begin (allowRestart=%d forceRestart=%d)", allowRestart, forceRestart);
  bool ks = SignalKillSwitch();
  bool sentinel = CreateSentinel(Format(L"restore by %s", component).c_str());
  SetInjectionActive(false);
  Log(component, L"kill switch signaled=%d sentinel written=%d (%s)", ks, sentinel,
      SentinelPath().c_str());

  ULONGLONG end = GetTickCount64() + 3000;
  while (CountInjectedModules() > 0 && GetTickCount64() < end) Sleep(100);

  r.health = CheckHealth();
  Log(component, L"health after kill switch: %s", r.health.Describe().c_str());
  if (forceRestart || (!r.health.Healthy() && allowRestart)) {
    r.restarted = true;
    RestartExplorer(component);
    r.health = CheckHealth();
  }
  r.ok = r.health.Healthy();
  Log(component, L"RESTORE end: %s%s", r.ok ? L"OK" : L"FAILED",
      r.restarted ? L" (Explorer restarted)" : L"");
  return r;
}

}  // namespace tt
