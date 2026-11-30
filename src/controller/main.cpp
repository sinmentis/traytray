// traytray.exe — TrayTray resident controller + recovery CLI.
//   traytray.exe                         run (single instance; a second launch opens Settings)
//   traytray.exe --restore [--no-restart|--force-restart]
//                                        kill switch + sentinel + verify taskbars, restart Explorer if unhealthy
//   traytray.exe --clear-sentinel        re-enable injection (tells a running controller to reset its breaker)
//   traytray.exe --status                sentinel / controller / kill switch / modules / taskbar health
//   traytray.exe --quit                  ask the running controller to exit (restores native first)
//   traytray.exe --prepare-symbols [--download]   fill the symbol cache now (no injection)
//   traytray.exe --shell-dll <path>      dev: inject this DLL instead of <exe dir>\traytray_shell.dll
// Internal child modes: --resolve-symbols, --system-icons, --update-check, --update-download, --apply-update,
// --update-swap.
#include "../common/tt_common.h"

#include <shellapi.h>

#include <cstdio>

#include "../common/tt_shell_contract.h"
#include "controller.h"
#include "recovery.h"
#include "symbols.h"
#include "systemicons.h"
#include "updater.h"
#include "util.h"

using namespace tt;

namespace {

const wchar_t* kComp = L"cli";

void AttachParentConsole() {
  HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
  if (out && out != INVALID_HANDLE_VALUE && GetFileType(out) != FILE_TYPE_UNKNOWN) return;  // redirected
  if (!AttachConsole(ATTACH_PARENT_PROCESS)) return;
  HANDLE con = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
  if (con != INVALID_HANDLE_VALUE) {
    SetStdHandle(STD_OUTPUT_HANDLE, con);
    SetStdHandle(STD_ERROR_HANDLE, con);
  }
}

void Print(const wchar_t* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  wchar_t buf[8192];
  _vsnwprintf_s(buf, _TRUNCATE, fmt, ap);
  va_end(ap);
  HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
  if (!out || out == INVALID_HANDLE_VALUE) return;
  DWORD mode = 0, w = 0;
  if (GetConsoleMode(out, &mode)) {
    WriteConsoleW(out, buf, (DWORD)wcslen(buf), &w, nullptr);
  } else {
    std::string u = Utf8(buf);
    WriteFile(out, u.data(), (DWORD)u.size(), &w, nullptr);
  }
}

bool EventSignaled(const wchar_t* name, bool* exists) {
  HANDLE h = OpenEventW(SYNCHRONIZE, FALSE, name);
  *exists = h != nullptr;
  if (!h) return false;
  bool on = WaitForSingleObject(h, 0) == WAIT_OBJECT_0;
  CloseHandle(h);
  return on;
}

bool ControllerRunning() {
  HANDLE h = OpenMutexW(SYNCHRONIZE, FALSE, kControllerMutexName);
  if (!h) return false;
  CloseHandle(h);
  return true;
}

void PostToController(UINT msg) {
  if (HWND w = FindWindowW(kControllerWindowClass, nullptr)) PostMessageW(w, msg, 0, 0);
}

int Status() {
  bool ksExists = false, iaExists = false;
  bool ks = EventSignaled(kKillSwitchName, &ksExists);
  bool ia = EventSignaled(kInjectionActiveName, &iaExists);
  HWND w = FindWindowW(kControllerWindowClass, nullptr);
  DWORD pid = 0;
  if (w) GetWindowThreadProcessId(w, &pid);
  Print(L"controller:       %s", ControllerRunning() ? L"running" : L"NOT running");
  if (pid) Print(L" (pid %u)", pid);
  Print(L"\nsentinel:         %s (%s)\n", SentinelExists() ? L"PRESENT (injection disabled)" : L"absent",
        SentinelPath().c_str());
  Print(L"kill switch:      %s\n", !ksExists ? L"(no holders)" : ks ? L"SIGNALED" : L"clear");
  Print(L"injection active: %s\n", !iaExists ? L"(no controller)" : ia ? L"yes" : L"no");
  HANDLE smap = OpenFileMappingW(FILE_MAP_READ, FALSE, kShellStateName);
  if (smap) {
    if (auto* s = static_cast<const ShellState*>(MapViewOfFile(smap, FILE_MAP_READ, 0, 0, sizeof(ShellState)))) {
      Print(L"shell state:      v%u gen=%ld mode=%s controllerPid=%u hidePrimaryTray=%u winAFollowsCursor=%u "
            L"pinsOnAllTaskbars=%u\n",
            s->version, s->generation, s->mode == ShellMode::Active ? L"active" : L"native", s->controllerPid,
            s->hidePrimaryTray, s->winAFollowsCursor, s->pinsOnAllTaskbars);
      for (uint32_t i = 0; i < s->monitorCount && i < kMaxMonitors; ++i) {
        const auto& m = s->monitors[i];
        Print(L"  monitor %u:      [%ld,%ld,%ld,%ld] dpi=%u%s%s\n", i, m.rect.left, m.rect.top, m.rect.right,
              m.rect.bottom, m.dpi, (m.flags & MonPrimary) ? L" primary" : L"", (m.flags & MonShowTray) ? L" showTray" : L"");
      }
      Print(L"  symbolCacheDir: %s\n", s->symbolCacheDir);
      UnmapViewOfFile(s);
    }
    CloseHandle(smap);
  }
  HANDLE map = OpenFileMappingW(FILE_MAP_READ, FALSE, kShellStatusName);
  if (map) {
    if (auto* st = static_cast<const ShellStatus*>(MapViewOfFile(map, FILE_MAP_READ, 0, 0, sizeof(ShellStatus)))) {
      for (const auto& s : st->slots)
        if (s.pid)
          Print(L"hook slot:        pid %ld host=%u state=%u features=0x%X gen=%u trays=%u primaryHidden=%u %s\n",
                s.pid, (unsigned)s.host, (unsigned)s.state, s.featureMask, s.appliedGeneration, s.traysShown,
                s.primaryHidden, s.reason);
      UnmapViewOfFile(st);
    }
    CloseHandle(map);
  }
  Health h = CheckHealth();
  Print(L"health:           %s\n", h.Describe().c_str());
  return h.TaskbarsOk() ? 0 : 1;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  int argc = 0;
  wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  auto has = [&](const wchar_t* flag) {
    for (int i = 1; i < argc; ++i)
      if (_wcsicmp(argv[i], flag) == 0) return true;
    return false;
  };
  auto after = [&](const wchar_t* flag) -> std::wstring {
    for (int i = 1; i < argc - 1; ++i)
      if (_wcsicmp(argv[i], flag) == 0) return argv[i + 1];
    return L"";
  };
  std::wstring cmd = argc > 1 ? argv[1] : L"";

  if (cmd == L"--resolve-symbols") return ResolveSymbolsMain(argc, argv);
  if (cmd == L"--system-icons") return SystemIconsMain();
  if (cmd == L"--update-check") {
    AttachParentConsole();
    return UpdateCheckMain();
  }
  if (cmd == L"--update-download") {
    AttachParentConsole();
    return UpdateDownloadMain(argc, argv);
  }
  if (cmd == L"--apply-update") return ApplyUpdateMain(argc, argv);
  if (cmd == L"--update-swap") return UpdateSwapMain(argc, argv);

  if (cmd == L"--restore") {
    AttachParentConsole();
    RestoreResult r = DoRestore(kComp, !has(L"--no-restart"), has(L"--force-restart"));
    PostToController(kMsgSentinelSet);
    Print(L"%s\n", r.health.Describe().c_str());
    return r.ok ? 0 : 1;
  }
  if (cmd == L"--clear-sentinel") {
    AttachParentConsole();
    bool ok = DeleteSentinel();
    bool running = ControllerRunning();
    if (!running) ResetKillSwitch();
    PostToController(kMsgClearSentinel);
    Log(kComp, L"clear-sentinel: %s; controller %s", ok ? L"sentinel removed" : L"FAILED",
        running ? L"notified (breaker reset)" : L"not running");
    return ok ? 0 : 1;
  }
  if (cmd == L"--status") {
    AttachParentConsole();
    return Status();
  }
  if (cmd == L"--quit") {
    HWND w = FindWindowW(kControllerWindowClass, nullptr);
    if (!w) return 1;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid);
    PostMessageW(w, WM_CLOSE, 0, 0);
    DWORD r = p ? WaitForSingleObject(p, 15000) : WAIT_FAILED;
    if (p) CloseHandle(p);
    return r == WAIT_OBJECT_0 ? 0 : 1;
  }
  if (cmd == L"--prepare-symbols") {
    AttachParentConsole();
    auto missing = MissingSymbolCaches();
    size_t left = ResolveSymbolsOutOfProcess(missing, has(L"--download"), 10 * 60 * 1000);
    for (const auto& img : SymbolImages())
      Print(L"%-60s %s\n", img.c_str(),
            GetFileAttributesW((SymbolCacheDir() + L"\\" + SymbolCacheName(img)).c_str()) != INVALID_FILE_ATTRIBUTES
                ? SymbolCacheName(img).c_str()
                : L"MISSING");
    return left ? 1 : 0;
  }
  if (!cmd.empty() && cmd != L"--shell-dll") {
    AttachParentConsole();
    Print(L"unknown option %s\nusage: traytray.exe [--restore|--clear-sentinel|--status|--quit|--prepare-symbols "
          L"[--download]|--shell-dll <dll>]\n",
          cmd.c_str());
    return 2;
  }

  HANDLE mutex = CreateMutexW(nullptr, TRUE, kControllerMutexName);
  if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
    PostToController(kMsgOpenSettings);
    return 0;
  }
  HANDLE watchdog = CreateMutexW(nullptr, TRUE, kWatchdogMutexName);
  if (!watchdog || GetLastError() == ERROR_ALREADY_EXISTS) {
    Log(L"controller", L"another TrayTray watchdog is running; exiting");
    MessageBoxW(nullptr, L"Another TrayTray watchdog is already running. Close it first.", L"TrayTray",
                MB_OK | MB_ICONWARNING);
    return 1;
  }
  ControllerOptions opt;
  opt.shellDll = after(L"--shell-dll");
  int rc = RunController(opt);
  ReleaseMutex(watchdog);
  ReleaseMutex(mutex);
  LocalFree(argv);
  return rc;
}
