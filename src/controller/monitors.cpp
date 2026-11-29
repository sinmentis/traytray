#include "monitors.h"

#include "../common/tt_common.h"
#include <shellscalingapi.h>

#include <algorithm>

#include "util.h"

namespace tt {

namespace {

struct GdiMon {
  HMONITOR h;
  MONITORINFOEXW mi;
};

BOOL CALLBACK EnumMon(HMONITOR h, HDC, LPRECT, LPARAM lp) {
  GdiMon m{h, {}};
  m.mi.cbSize = sizeof(m.mi);
  if (GetMonitorInfoW(h, &m.mi)) reinterpret_cast<std::vector<GdiMon>*>(lp)->push_back(m);
  return TRUE;
}

}  // namespace

std::vector<Monitor> EnumerateMonitors() {
  std::vector<GdiMon> gdi;
  EnumDisplayMonitors(nullptr, nullptr, EnumMon, reinterpret_cast<LPARAM>(&gdi));

  std::vector<DISPLAYCONFIG_PATH_INFO> paths;
  std::vector<DISPLAYCONFIG_MODE_INFO> modes;
  for (int attempt = 0; attempt < 3; ++attempt) {
    UINT32 np = 0, nm = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) != ERROR_SUCCESS) break;
    paths.resize(np);
    modes.resize(nm);
    LONG r = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, paths.data(), &nm, modes.data(), nullptr);
    if (r == ERROR_INSUFFICIENT_BUFFER) continue;
    if (r != ERROR_SUCCESS) np = 0;
    paths.resize(np);
    break;
  }

  std::vector<Monitor> out;
  for (const auto& p : paths) {
    DISPLAYCONFIG_SOURCE_DEVICE_NAME src{};
    src.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(src), p.sourceInfo.adapterId, p.sourceInfo.id};
    if (DisplayConfigGetDeviceInfo(&src.header) != ERROR_SUCCESS) continue;
    DISPLAYCONFIG_TARGET_DEVICE_NAME tgt{};
    tgt.header = {DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof(tgt), p.targetInfo.adapterId, p.targetInfo.id};
    if (DisplayConfigGetDeviceInfo(&tgt.header) != ERROR_SUCCESS) continue;
    auto g = std::find_if(gdi.begin(), gdi.end(),
                          [&](const GdiMon& m) { return _wcsicmp(m.mi.szDevice, src.viewGdiDeviceName) == 0; });
    if (g == gdi.end()) continue;
    // Clone mode: several targets share one source/HMONITOR; they show the same taskbar, keep one.
    if (std::any_of(out.begin(), out.end(), [&](const Monitor& m) { return m.hmon == g->h; })) continue;
    Monitor m;
    m.id = Utf8(tgt.monitorDevicePath);
    if (m.id.empty()) m.id = Utf8(src.viewGdiDeviceName);
    m.name = tgt.monitorFriendlyDeviceName;
    m.gdiName = src.viewGdiDeviceName;
    if (m.name.empty()) m.name = m.gdiName;
    m.primary = (g->mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
    m.rect = g->mi.rcMonitor;
    m.hmon = g->h;
    UINT dx = 96, dy = 96;
    if (SUCCEEDED(GetDpiForMonitor(g->h, MDT_EFFECTIVE_DPI, &dx, &dy))) m.dpi = dx;
    out.push_back(std::move(m));
  }
  // DisplayConfig unavailable (e.g. remote session): fall back to GDI names.
  if (out.empty()) {
    for (const auto& g : gdi) {
      Monitor m;
      m.id = Utf8(g.mi.szDevice);
      m.name = m.gdiName = g.mi.szDevice;
      m.primary = (g.mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
      m.rect = g.mi.rcMonitor;
      m.hmon = g.h;
      out.push_back(std::move(m));
    }
  }
  std::sort(out.begin(), out.end(), [](const Monitor& a, const Monitor& b) {
    return a.rect.left != b.rect.left ? a.rect.left < b.rect.left : a.rect.top < b.rect.top;
  });
  for (size_t i = 0; i < out.size(); ++i) out[i].index = (int)i + 1;
  return out;
}

}  // namespace tt
