// Connected monitors via DisplayConfig. Id = target monitorDevicePath (stable across GDI renames).
#pragma once
#include <string>
#include <vector>

#include "../common/tt_common.h"

namespace tt {

struct Monitor {
  std::string id;      // UTF-8 device path
  std::wstring name;   // friendly name (EDID), else GDI device name
  std::wstring gdiName;
  bool primary = false;
  RECT rect{};         // physical pixels (process is per-monitor DPI aware)
  UINT dpi = 96;
  HMONITOR hmon = nullptr;
  int index = 0;       // 1-based, left-to-right then top-to-bottom
};

std::vector<Monitor> EnumerateMonitors();

}  // namespace tt
