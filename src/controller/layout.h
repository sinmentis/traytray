// Effective tray layout (pure; unit-tested). docs/architecture.md "Config":
//   effective = connected ∩ configured; if no secondary tray is effective, the primary tray is shown
//   regardless of hidePrimaryTray (PRD: always >= 1 tray entry).
#pragma once
#include <string>
#include <vector>

namespace tt {

struct LayoutMonitor {
  std::string id;
  bool primary = false;
};

struct MonitorDecision {
  std::string id;
  bool primary = false;
  bool configuredTray = false;  // what the user asked for
  bool effectiveTray = false;   // what the controller requests from the shell
};

struct LayoutResult {
  std::vector<MonitorDecision> monitors;  // same order as the input
  bool primaryHidden = false;
  int traysShown = 0;
  bool native = true;  // equals the stock Windows layout (only the primary shows a tray)
  std::vector<std::string> notes;
};

// A monitor's tray is configured when its id is in trayMonitors; the primary's tray is configured
// unless hidePrimaryTray is set (its membership in trayMonitors is irrelevant).
LayoutResult ComputeLayout(const std::vector<LayoutMonitor>& connected,
                           const std::vector<std::string>& trayMonitors, bool hidePrimaryTray);

}  // namespace tt
