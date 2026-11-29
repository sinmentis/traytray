#include "layout.h"

#include <algorithm>

namespace tt {

LayoutResult ComputeLayout(const std::vector<LayoutMonitor>& connected,
                           const std::vector<std::string>& trayMonitors, bool hidePrimaryTray) {
  LayoutResult r;
  if (connected.empty()) {
    r.notes.push_back("No monitors reported by Windows.");
    return r;
  }
  size_t primary = 0;
  for (size_t i = 0; i < connected.size(); ++i)
    if (connected[i].primary) {
      primary = i;
      break;
    }
  auto configured = [&](const std::string& id) {
    return std::find(trayMonitors.begin(), trayMonitors.end(), id) != trayMonitors.end();
  };

  int secondaryTrays = 0;
  for (size_t i = 0; i < connected.size(); ++i) {
    MonitorDecision d;
    d.id = connected[i].id;
    d.primary = i == primary;
    if (d.primary) {
      d.configuredTray = !hidePrimaryTray;
    } else {
      d.configuredTray = configured(d.id);
      d.effectiveTray = d.configuredTray;
      if (d.effectiveTray) ++secondaryTrays;
    }
    r.monitors.push_back(d);
  }

  bool showPrimary = !hidePrimaryTray || secondaryTrays == 0;
  r.monitors[primary].effectiveTray = showPrimary;
  if (hidePrimaryTray && secondaryTrays == 0) {
    bool anyConfigured = false;
    for (const auto& id : trayMonitors)
      if (id != connected[primary].id) anyConfigured = true;
    r.notes.push_back(anyConfigured
                          ? "No configured tray monitor is connected; the primary tray is shown."
                          : "No other tray monitor is configured; the primary tray stays visible.");
  }
  size_t disconnected = 0;
  for (const auto& id : trayMonitors) {
    bool found = false;
    for (const auto& m : connected) found = found || m.id == id;
    if (!found) ++disconnected;
  }
  if (disconnected)
    r.notes.push_back(std::to_string(disconnected) +
                      " configured tray monitor(s) not connected; restored when reconnected.");

  r.primaryHidden = !showPrimary;
  r.traysShown = secondaryTrays + (showPrimary ? 1 : 0);
  r.native = showPrimary && secondaryTrays == 0;
  return r;
}

}  // namespace tt
