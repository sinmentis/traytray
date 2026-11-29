// Tray icon model backed by HKCU\Control Panel\NotifyIconSettings (Windows = source of truth).
// Rules verified in Phase 0 S1 (spikes/s1-icons/RESULTS.md):
//   IsPromoted absent = never decided (shown as hidden), 0 = user hid it, 1 = shown.
//   Show-all only ever writes 1 to "absent" entries and records them in the ledger.
#pragma once
#include <set>
#include <string>
#include <vector>

#include "../common/tt_common.h"
#include "config.h"

namespace tt {

constexpr wchar_t kNotifyIconSettingsKey[] = L"Control Panel\\NotifyIconSettings";

struct IconEntry {
  std::string id;      // subkey name
  std::wstring exeRaw;  // ExecutablePath as stored (may start with a known-folder GUID)
  std::wstring exe;     // resolved path
  std::wstring iconGuid;
  bool hasUid = false;
  DWORD uid = 0;
  std::wstring tooltip;
  std::wstring publisher;
  int promoted = -1;  // -1 = value absent
  DWORD snapshotSize = 0;
  bool exeExists = false;
  std::wstring name;  // exe FileDescription, else exe file name
  FILETIME lastWrite{};

  // Windows Settings hides entries whose exe is gone or that never got an icon snapshot.
  bool Stale() const { return !exeExists || snapshotSize == 0; }
  const char* State() const { return promoted == 1 ? "promoted" : promoted == 0 ? "hidden" : "undecided"; }
  bool SameContent(const IconEntry& o) const;
};

// Entries show-all should promote now: IsPromoted absent, exe present, not already handled.
std::vector<std::string> ShowAllCandidates(const std::vector<IconEntry>& entries,
                                           const std::set<std::string>& acted);

struct RestorePlan {
  std::vector<std::string> unpromote;  // still IsPromoted=1 -> delete the value (Windows default)
  std::vector<std::string> skipped;    // user changed it since (0 or absent)
  std::vector<std::string> gone;       // entry no longer exists
};
RestorePlan PlanRestore(const Ledger& ledger, const std::vector<IconEntry>& entries);

class IconStore {
 public:
  struct Diff {
    std::vector<std::string> changed;  // added or changed
    std::vector<std::string> removed;
    bool Any() const { return !changed.empty() || !removed.empty(); }
  };

  ~IconStore();
  bool Open();             // opens the key and arms the change notification
  HANDLE Event() const { return event_; }
  void Rearm();            // call after Event() is signaled, before Refresh()
  Diff Refresh();
  void RecheckExists();    // exe files can disappear without a registry change

  const std::vector<IconEntry>& Entries() const { return entries_; }
  const IconEntry* Find(const std::string& id) const;
  bool ReadSnapshot(const std::string& id, std::string* png) const;
  bool SetPromoted(const std::string& id, int value);  // -1 deletes the value

 private:
  bool ReadEntry(const std::wstring& id, IconEntry* e);
  std::wstring DisplayName(const std::wstring& exe);

  HKEY root_ = nullptr;
  HANDLE event_ = nullptr;
  std::vector<IconEntry> entries_;
  std::vector<std::pair<std::wstring, std::wstring>> nameCache_;
};

std::wstring ResolveKnownFolderPath(const std::wstring& raw);

}  // namespace tt
