#include "overlay.h"

#include "../common/tt_common.h"
#include <string>

namespace tt {

namespace {

const wchar_t* kOverlayClass = L"TrayTray.IdentifyOverlay";
constexpr UINT_PTR kCloseTimer = 1;

struct OverlayData {
  std::wstring number;
  std::wstring caption;
};

LRESULT CALLBACK OverlayProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  auto* d = reinterpret_cast<OverlayData*>(GetWindowLongPtrW(h, GWLP_USERDATA));
  switch (msg) {
    case WM_NCCREATE:
      SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
      break;
    case WM_PAINT: {
      PAINTSTRUCT ps;
      HDC dc = BeginPaint(h, &ps);
      RECT rc;
      GetClientRect(h, &rc);
      HBRUSH bg = CreateSolidBrush(RGB(24, 24, 28));
      FillRect(dc, &rc, bg);
      DeleteObject(bg);
      SetBkMode(dc, TRANSPARENT);
      SetTextColor(dc, RGB(255, 255, 255));
      int hgt = rc.bottom - rc.top;
      HFONT big = CreateFontW(-hgt * 6 / 10, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0,
                              L"Segoe UI");
      HFONT small = CreateFontW(-hgt / 14, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0,
                                L"Segoe UI");
      if (d) {
        RECT top = rc;
        top.bottom = rc.top + hgt * 8 / 10;
        HGDIOBJ old = SelectObject(dc, big);
        DrawTextW(dc, d->number.c_str(), -1, &top, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        RECT bottom = rc;
        bottom.top = top.bottom - hgt / 20;
        bottom.left += hgt / 20;
        bottom.right -= hgt / 20;
        SelectObject(dc, small);
        DrawTextW(dc, d->caption.c_str(), -1, &bottom, DT_CENTER | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
        SelectObject(dc, old);
      }
      DeleteObject(big);
      DeleteObject(small);
      EndPaint(h, &ps);
      return 0;
    }
    case WM_TIMER:
      DestroyWindow(h);
      return 0;
    case WM_LBUTTONUP:
      DestroyWindow(h);
      return 0;
    case WM_NCDESTROY:
      delete d;
      SetWindowLongPtrW(h, GWLP_USERDATA, 0);
      break;
  }
  return DefWindowProcW(h, msg, wp, lp);
}

}  // namespace

void ShowIdentifyOverlays(const std::vector<Monitor>& monitors, unsigned ms) {
  static bool registered = false;
  HINSTANCE inst = GetModuleHandleW(nullptr);
  if (!registered) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = OverlayProc;
    wc.hInstance = inst;
    wc.lpszClassName = kOverlayClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
    registered = RegisterClassW(&wc) != 0;
  }
  // Replace overlays from a previous request.
  for (HWND w; (w = FindWindowExW(nullptr, nullptr, kOverlayClass, nullptr)) != nullptr;) DestroyWindow(w);
  if (ms < 500) ms = 500;
  if (ms > 30000) ms = 30000;
  for (const auto& m : monitors) {
    int mw = m.rect.right - m.rect.left, mh = m.rect.bottom - m.rect.top;
    int size = (mw < mh ? mw : mh) * 4 / 10;
    auto* d = new OverlayData{std::to_wstring(m.index), m.name + (m.primary ? L" (primary)" : L"")};
    HWND h = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED, kOverlayClass,
                             L"TrayTray monitor", WS_POPUP, m.rect.left + (mw - size) / 2, m.rect.top + (mh - size) / 2,
                             size, size, nullptr, nullptr, inst, d);
    if (!h) {
      Log(L"controller", L"identify overlay for monitor %d failed: %u", m.index, GetLastError());
      delete d;
      continue;
    }
    SetLayeredWindowAttributes(h, 0, 225, LWA_ALPHA);
    HRGN rgn = CreateRoundRectRgn(0, 0, size + 1, size + 1, size / 8, size / 8);
    SetWindowRgn(h, rgn, FALSE);
    ShowWindow(h, SW_SHOWNOACTIVATE);
    SetTimer(h, kCloseTimer, ms, nullptr);
    Log(L"controller", L"identify overlay %d at %ld,%ld size %d", m.index, m.rect.left + (mw - size) / 2, m.rect.top + (mh - size) / 2, size);
  }
}

}  // namespace tt
