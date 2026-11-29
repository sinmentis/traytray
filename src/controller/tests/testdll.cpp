// traytray-testdll.dll (from tools/recovery, Phase 0) — harmless test payload honoring the TrayTray recovery contract.
//  * Refuses to load if the sentinel exists (DllMain returns FALSE).
//  * Installs a counting WH_GETMESSAGE hook on the taskbar (Shell_TrayWnd) thread and shows a
//    small click-through marker window so injection is visible.
//  * Watches Local\TrayTray.KillSwitch; when signaled: unhook, destroy marker, unload itself.
#include "../../common/tt_common.h"

using namespace tt;

namespace {

const wchar_t* kComp = L"testdll";
const wchar_t* kMarkerClass = L"TrayTray.TestDllMarker";
HMODULE g_self;
volatile LONG g_hookCalls;
std::wstring g_label;

LRESULT CALLBACK GetMsgProc(int code, WPARAM wp, LPARAM lp) {
  InterlockedIncrement(&g_hookCalls);
  return CallNextHookEx(nullptr, code, wp, lp);
}

LRESULT CALLBACK MarkerProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_PAINT) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    RECT rc;
    GetClientRect(h, &rc);
    HBRUSH bg = CreateSolidBrush(RGB(200, 30, 120));
    FillRect(dc, &rc, bg);
    DeleteObject(bg);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    DrawTextW(dc, g_label.c_str(), -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    EndPaint(h, &ps);
    return 0;
  }
  return DefWindowProcW(h, msg, wp, lp);
}

DWORD WINAPI Worker(LPVOID) {
  DWORD pid = GetCurrentProcessId();
  wchar_t exe[MAX_PATH];
  GetModuleFileNameW(nullptr, exe, MAX_PATH);
  const wchar_t* exeName = wcsrchr(exe, L'\\') ? wcsrchr(exe, L'\\') + 1 : exe;
  Log(kComp, L"attached to %s pid %u", exeName, pid);

  HANDLE ks = CreateSharedEvent(kKillSwitchName, true);
  if (!ks || WaitForSingleObject(ks, 0) == WAIT_OBJECT_0) {
    Log(kComp, L"kill switch %s at start; unloading immediately", ks ? L"already signaled" : L"unavailable");
    if (ks) CloseHandle(ks);
    FreeLibraryAndExitThread(g_self, 1);
  }

  HHOOK hook = nullptr;
  if (HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr)) {
    DWORD trayPid = 0;
    DWORD tid = GetWindowThreadProcessId(tray, &trayPid);
    // In-process thread hook: hMod must be NULL so win32k takes no module reference.
    if (trayPid == pid) hook = SetWindowsHookExW(WH_GETMESSAGE, GetMsgProc, nullptr, tid);
    if (hook) PostMessageW(tray, WM_NULL, 0, 0);  // guarantees at least one hook call
  }
  Log(kComp, L"taskbar-thread hook %s", hook ? L"installed" : L"not installed (no taskbar in this process)");

  g_label = Format(L"TrayTray test DLL active in %s (pid %u)", exeName, pid);
  WNDCLASSW wc{};
  wc.lpfnWndProc = MarkerProc;
  wc.hInstance = g_self;
  wc.lpszClassName = kMarkerClass;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  RegisterClassW(&wc);
  HWND marker = CreateWindowExW(
      WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT,
      kMarkerClass, L"TrayTray test marker", WS_POPUP, 8, 8, 420, 28, nullptr, nullptr, g_self,
      nullptr);
  if (marker) {
    SetLayeredWindowAttributes(marker, 0, 230, LWA_ALPHA);
    ShowWindow(marker, SW_SHOWNOACTIVATE);
  }
  Log(kComp, L"marker window %s; waiting for kill switch", marker ? L"shown" : L"FAILED");

  for (;;) {
    DWORD r = MsgWaitForMultipleObjects(1, &ks, FALSE, INFINITE, QS_ALLINPUT);
    if (r == WAIT_OBJECT_0) break;
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&m);
      DispatchMessageW(&m);
    }
  }

  Log(kComp, L"kill switch signaled: unhooking (hook saw %ld calls), removing marker, unloading",
      g_hookCalls);
  if (hook) UnhookWindowsHookEx(hook);
  if (marker) DestroyWindow(marker);
  UnregisterClassW(kMarkerClass, g_self);
  CloseHandle(ks);
  Sleep(100);  // let any in-flight hook callback on the taskbar thread return before unmapping
  Log(kComp, L"unloaded cleanly from pid %u", pid);
  FreeLibraryAndExitThread(g_self, 0);
}

}  // namespace

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved) {
  if (reason == DLL_PROCESS_ATTACH) {
    g_self = inst;
    DisableThreadLibraryCalls(inst);
    if (SentinelExists()) {
      Log(kComp, L"sentinel present: refusing to load into pid %u", GetCurrentProcessId());
      return FALSE;
    }
    HANDLE t = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
    if (!t) return FALSE;
    CloseHandle(t);
  }
  (void)reserved;
  return TRUE;
}
