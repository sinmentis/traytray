// Controller config (%APPDATA%\TrayTray\config.json) and show-all ledger
// (%LOCALAPPDATA%\TrayTray\iconledger.json). See docs/architecture.md.
#pragma once
#include "json.h"

#include <string>
#include <utility>
#include <vector>

namespace tt {

struct Config {
  int version = 1;
  bool enabled = true;
  std::vector<std::string> trayMonitors;  // DisplayConfig target device paths
  bool hidePrimaryTray = false;
  bool showAll = false;                   // "icons": {"showAll": ...}
  bool winAFollowsCursor = true;
  std::string taskbarPins = "separate";   // pinned apps on other taskbars: "off" | "shared" | "separate"
  bool symbolsAllowDownload = true;
  std::string uiLanguage = "system";
  bool autostart = false;
  // Last known name/rect per monitor id, so configured-but-disconnected monitors can be shown.
  struct KnownMonitor {
    std::string id;
    std::string name;
    bool hasRect = false;
    int rect[4] = {0, 0, 0, 0};  // left, top, right, bottom
    bool operator==(const KnownMonitor&) const = default;
  };
  std::vector<KnownMonitor> knownMonitors;

  bool operator==(const Config&) const = default;
};

json::Value ConfigToJson(const Config& c);
// Tolerant: missing or mistyped fields keep their defaults.
Config ConfigFromJson(const json::Value& v);
bool IsTaskbarPinsMode(const std::string& s);  // "off" | "shared" | "separate"
bool IsUiLanguage(const std::string& s);      // "system" or a shipped language tag

bool LoadConfig(const std::wstring& path, Config* out);  // false if absent/unreadable (defaults kept)
bool SaveConfig(const std::wstring& path, const Config& c);
std::wstring ConfigPath();

// Ids of NotifyIconSettings entries promoted by show-all (for restoreIconPreferences).
struct Ledger {
  std::vector<std::string> promoted;
  bool Contains(const std::string& id) const;
  void Add(const std::string& id);
  void Remove(const std::string& id);
};
json::Value LedgerToJson(const Ledger& l);
Ledger LedgerFromJson(const json::Value& v);
bool LoadLedger(const std::wstring& path, Ledger* out);
bool SaveLedger(const std::wstring& path, const Ledger& l);
std::wstring LedgerPath();

}  // namespace tt
