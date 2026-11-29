// Dev/test tray icon (v4): tooltip, left-click and context-menu events logged with their anchor coordinates.
//   traytray-testicon.exe [--guid new|{GUID}] [--tip TEXT] [--secs N] [--log PATH]
// Lines: "<time> add ok=1 guid=...", "<time> select x y", "<time> menu x y", "<time> menuShown l t r b".
#include <windows.h>
#include <shellapi.h>
#include <objbase.h>
#include <windowsx.h>

#include <cstdio>
#include <share.h>
#include <string>

namespace {

constexpr UINT WM_TRAY = WM_APP + 1;
NOTIFYICONDATAW g_nid{};
UINT g_taskbarCreated = 0;
FILE* g_log = nullptr;

void Out(const wchar_t* fmt, ...) {
  SYSTEMTIME t;
  GetLocalTime(&t);
  wchar_t buf[512];
  int n = swprintf_s(buf, L"%02u:%02u:%02u.%03u ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
  va_list ap;
  va_start(ap, fmt);
  _vsnwprintf_s(buf + n, _countof(buf) - n, _TRUNCATE, fmt, ap);
  va_end(ap);
  wprintf(L"%s\n", buf);
  fflush(stdout);
  if (g_log) {
    fwprintf(g_log, L"%s\n", buf);
    fflush(g_log);
  }
}

void CALLBACK LogMenu(HWND h, UINT, UINT_PTR id, DWORD) {
  KillTimer(h, id);
  if (HWND mw = FindWindowW(L"#32768", nullptr)) {
    RECT r;
    GetWindowRect(mw, &r);
    Out(L"menuShown %ld %ld %ld %ld", r.left, r.top, r.right, r.bottom);
  }
}

LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (m == g_taskbarCreated && m) {
    Shell_NotifyIconW(NIM_ADD, &g_nid);
    Shell_NotifyIconW(NIM_SETVERSION, &g_nid);
    Out(L"re-added after TaskbarCreated");
    return 0;
  }
  if (m == WM_TIMER && w == 1) {
    PostQuitMessage(0);
    return 0;
  }
  if (m == WM_TRAY) {
    // NOTIFYICON_VERSION_4: LOWORD(l) = event, wParam = anchor x/y in screen coordinates.
    int x = GET_X_LPARAM(w), y = GET_Y_LPARAM(w);
    switch (LOWORD(l)) {
      case NIN_SELECT:
      case NIN_KEYSELECT:
        Out(L"select %d %d", x, y);
        break;
      case WM_CONTEXTMENU: {
        Out(L"menu %d %d", x, y);
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, 1, L"TrayTray test item");
        SetForegroundWindow(h);
        SetTimer(h, 2, 300, LogMenu);
        TrackPopupMenu(menu, TPM_RIGHTBUTTON, x, y, 0, h, nullptr);
        DestroyMenu(menu);
        break;
      }
    }
    return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

std::wstring Arg(int argc, wchar_t** argv, const wchar_t* name, const wchar_t* def) {
  for (int i = 1; i + 1 < argc; ++i)
    if (!_wcsicmp(argv[i], name)) return argv[i + 1];
  return def;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  std::wstring guid = Arg(argc, argv, L"--guid", L"new");
  std::wstring tip = Arg(argc, argv, L"--tip", L"TrayTray test icon");
  int secs = _wtoi(Arg(argc, argv, L"--secs", L"3600").c_str());
  std::wstring log = Arg(argc, argv, L"--log", L"");
  if (!log.empty()) g_log = _wfsopen(log.c_str(), L"a, ccs=UTF-8", _SH_DENYNO);

  HINSTANCE inst = GetModuleHandleW(nullptr);
  g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
  WNDCLASSW wc{};
  wc.lpfnWndProc = WndProc;
  wc.hInstance = inst;
  wc.lpszClassName = L"TrayTray.TestIcon";
  RegisterClassW(&wc);
  HWND wnd = CreateWindowExW(0, wc.lpszClassName, L"TrayTray test icon", WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr,
                             inst, nullptr);
  g_nid.cbSize = sizeof(g_nid);
  g_nid.hWnd = wnd;
  g_nid.uID = 1;
  g_nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE | NIF_SHOWTIP | NIF_GUID;
  g_nid.uCallbackMessage = WM_TRAY;
  g_nid.hIcon = LoadIconW(nullptr, IDI_INFORMATION);
  if (guid == L"new") CoCreateGuid(&g_nid.guidItem);
  else CLSIDFromString(guid.c_str(), &g_nid.guidItem);
  wcsncpy_s(g_nid.szTip, tip.c_str(), _TRUNCATE);
  BOOL ok = Shell_NotifyIconW(NIM_ADD, &g_nid);
  g_nid.uVersion = NOTIFYICON_VERSION_4;
  Shell_NotifyIconW(NIM_SETVERSION, &g_nid);
  wchar_t gs[64];
  StringFromGUID2(g_nid.guidItem, gs, 64);
  Out(L"add ok=%d pid=%lu guid=%s tip=\"%s\"", ok, GetCurrentProcessId(), gs, tip.c_str());
  SetTimer(wnd, 1, secs * 1000, nullptr);
  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) DispatchMessageW(&msg);
  Shell_NotifyIconW(NIM_DELETE, &g_nid);
  Out(L"deleted");
  if (g_log) fclose(g_log);
  return 0;
}
