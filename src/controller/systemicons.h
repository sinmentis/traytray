// System tray icons (network, volume, clock, IME, ...) are not in NotifyIconSettings and cannot be
// managed. They are listed best-effort via UI Automation (AutomationId "SystemTrayIcon", S1 4a),
// queried in a short-lived child process so UIA never loads into the resident controller.
#pragma once
#include <string>
#include <vector>

namespace tt {

// Runs "traytray.exe --system-icons" and returns the names (UTF-8). Empty on failure.
std::vector<std::string> QuerySystemIcons(unsigned timeoutMs);
int SystemIconsMain();  // child entry point: prints a JSON array of names to stdout

}  // namespace tt
