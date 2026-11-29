// traytray.exe resident controller (docs/architecture.md).
#pragma once
#include <string>

namespace tt {

constexpr wchar_t kControllerWindowClass[] = L"TrayTray.Controller";
constexpr unsigned kMsgClearSentinel = 0x8000 + 0x40;  // WM_APP + 0x40, posted by --clear-sentinel
constexpr unsigned kMsgSentinelSet = 0x8000 + 0x41;    // posted by --restore
constexpr unsigned kMsgOpenSettings = 0x8000 + 0x42;   // posted by a second instance

struct ControllerOptions {
  std::wstring shellDll;  // default: <exe dir>\traytray_shell.dll
};

int RunController(const ControllerOptions& opt);

}  // namespace tt
