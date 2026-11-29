#include "icons.h"

#include <shlobj.h>

#include <algorithm>
#include <map>

#include "util.h"

namespace tt {

bool IconEntry::SameContent(const IconEntry& o) const {
  return exeRaw == o.exeRaw && iconGuid == o.iconGuid && hasUid == o.hasUid && uid == o.uid &&
         tooltip == o.tooltip && publisher == o.publisher && promoted == o.promoted &&
         snapshotSize == o.snapshotSize && exeExists == o.exeExists;
}

std::vector<std::string> ShowAllCandidates(const std::vector<IconEntry>& entries,
                                           const std::set<std::string>& acted) {
  std::vector<std::string> out;
  for (const auto& e : entries)
    if (e.promoted == -1 && e.exeExists && !acted.count(e.id)) out.push_back(e.id);
  return out;
}

RestorePlan PlanRestore(const Ledger& ledger, const std::vector<IconEntry>& entries) {
  RestorePlan p;
  for (const auto& id : ledger.promoted) {
    auto it = std::find_if(entries.begin(), entries.end(), [&](const IconEntry& e) { return e.id == id; });
    if (it == entries.end()) p.gone.push_back(id);
    else if (it->promoted == 1) p.unpromote.push_back(id);
    else p.skipped.push_back(id);
  }
  return p;
}

std::wstring ResolveKnownFolderPath(const std::wstring& raw) {
  if (raw.size() < 38 || raw[0] != L'{') return raw;
  size_t end = raw.find(L'}');
  if (end == std::wstring::npos) return raw;
  static std::map<std::wstring, std::wstring> cache;
  std::wstring key = raw.substr(0, end + 1);
  auto it = cache.find(key);
  if (it == cache.end()) {
    std::wstring base;
    GUID g;
    PWSTR p = nullptr;
    if (SUCCEEDED(CLSIDFromString(key.c_str(), &g)) && SUCCEEDED(SHGetKnownFolderPath(g, KF_FLAG_DEFAULT, nullptr, &p)))
      base = p;
    CoTaskMemFree(p);
    it = cache.emplace(key, base).first;
  }
  if (it->second.empty()) return raw;
  return it->second + raw.substr(end + 1);
}

IconStore::~IconStore() {
  if (root_) RegCloseKey(root_);
  if (event_) CloseHandle(event_);
}

bool IconStore::Open() {
  event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  if (RegCreateKeyExW(HKEY_CURRENT_USER, kNotifyIconSettingsKey, 0, nullptr, 0,
                      KEY_READ | KEY_NOTIFY | KEY_SET_VALUE, nullptr, &root_, nullptr) != ERROR_SUCCESS)
    return false;
  Rearm();
  return event_ != nullptr;
}

void IconStore::Rearm() {
  // REG_NOTIFY_THREAD_AGNOSTIC: the registration survives the calling thread.
  RegNotifyChangeKeyValue(root_, TRUE,
                          REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET | REG_NOTIFY_THREAD_AGNOSTIC,
                          event_, TRUE);
}

static std::wstring RegString(HKEY k, const wchar_t* name) {
  wchar_t buf[2048];
  DWORD size = sizeof(buf);
  if (RegGetValueW(k, nullptr, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, nullptr, buf, &size) !=
      ERROR_SUCCESS)
    return L"";
  return buf;
}

static bool RegDword(HKEY k, const wchar_t* name, DWORD* v) {
  DWORD size = sizeof(*v);
  return RegGetValueW(k, nullptr, name, RRF_RT_REG_DWORD, nullptr, v, &size) == ERROR_SUCCESS;
}

std::wstring IconStore::DisplayName(const std::wstring& exe) {
  std::wstring key = Lower(exe);
  for (const auto& [p, n] : nameCache_)
    if (p == key) return n;
  std::wstring name;
  DWORD dummy = 0;
  DWORD size = GetFileVersionInfoSizeW(exe.c_str(), &dummy);
  if (size) {
    std::vector<BYTE> data(size);
    if (GetFileVersionInfoW(exe.c_str(), 0, size, data.data())) {
      struct Lang { WORD lang, cp; }* langs = nullptr;
      UINT len = 0;
      std::vector<std::wstring> queries;
      if (VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", (void**)&langs, &len))
        for (UINT i = 0; i < len / sizeof(Lang); ++i)
          queries.push_back(Format(L"\\StringFileInfo\\%04x%04x\\FileDescription", langs[i].lang, langs[i].cp));
      queries.push_back(L"\\StringFileInfo\\040904b0\\FileDescription");
      for (const auto& q : queries) {
        wchar_t* s = nullptr;
        if (VerQueryValueW(data.data(), q.c_str(), (void**)&s, &len) && s && len > 1 && *s) {
          name = s;
          break;
        }
      }
    }
  }
  while (!name.empty() && iswspace(name.back())) name.pop_back();
  if (name.empty()) {
    size_t slash = exe.find_last_of(L'\\');
    name = slash == std::wstring::npos ? exe : exe.substr(slash + 1);
  }
  nameCache_.emplace_back(key, name);
  return name;
}

bool IconStore::ReadEntry(const std::wstring& id, IconEntry* e) {
  HKEY k = nullptr;
  if (RegOpenKeyExW(root_, id.c_str(), 0, KEY_READ, &k) != ERROR_SUCCESS) return false;
  e->id = Utf8(id);
  e->exeRaw = RegString(k, L"ExecutablePath");
  e->exe = ResolveKnownFolderPath(e->exeRaw);
  e->iconGuid = RegString(k, L"IconGuid");
  e->hasUid = RegDword(k, L"UID", &e->uid);
  e->tooltip = RegString(k, L"InitialTooltip");
  e->publisher = RegString(k, L"Publisher");
  DWORD p = 0;
  e->promoted = RegDword(k, L"IsPromoted", &p) ? (int)p : -1;
  DWORD size = 0;
  e->snapshotSize = RegQueryValueExW(k, L"IconSnapshot", nullptr, nullptr, nullptr, &size) == ERROR_SUCCESS ? size : 0;
  e->exeExists = !e->exe.empty() && GetFileAttributesW(e->exe.c_str()) != INVALID_FILE_ATTRIBUTES;
  e->name = e->exe.empty() ? std::wstring(id) : DisplayName(e->exe);
  RegCloseKey(k);
  return true;
}

IconStore::Diff IconStore::Refresh() {
  Diff diff;
  std::vector<IconEntry> next;
  wchar_t name[256];
  for (DWORD i = 0;; ++i) {
    DWORD len = ARRAYSIZE(name);
    FILETIME ft{};
    LSTATUS st = RegEnumKeyExW(root_, i, name, &len, nullptr, nullptr, nullptr, &ft);
    if (st == ERROR_MORE_DATA) continue;  // name longer than any real subkey id; skip
    if (st != ERROR_SUCCESS) break;
    std::string id = Utf8(name);
    const IconEntry* old = Find(id);
    if (old && CompareFileTime(&old->lastWrite, &ft) == 0) {
      next.push_back(*old);
      continue;
    }
    IconEntry e;
    if (!ReadEntry(name, &e)) continue;
    e.lastWrite = ft;
    if (!old || !old->SameContent(e)) diff.changed.push_back(id);
    next.push_back(std::move(e));
  }
  for (const auto& o : entries_) {
    bool still = std::any_of(next.begin(), next.end(), [&](const IconEntry& n) { return n.id == o.id; });
    if (!still) diff.removed.push_back(o.id);
  }
  entries_ = std::move(next);
  return diff;
}

void IconStore::RecheckExists() {
  for (auto& e : entries_)
    e.exeExists = !e.exe.empty() && GetFileAttributesW(e.exe.c_str()) != INVALID_FILE_ATTRIBUTES;
}

const IconEntry* IconStore::Find(const std::string& id) const {
  for (const auto& e : entries_)
    if (e.id == id) return &e;
  return nullptr;
}

bool IconStore::ReadSnapshot(const std::string& id, std::string* png) const {
  HKEY k = nullptr;
  if (RegOpenKeyExW(root_, Wide(id).c_str(), 0, KEY_READ, &k) != ERROR_SUCCESS) return false;
  DWORD size = 0;
  bool ok = RegQueryValueExW(k, L"IconSnapshot", nullptr, nullptr, nullptr, &size) == ERROR_SUCCESS && size &&
            size < (4u << 20);
  if (ok) {
    png->resize(size);
    ok = RegQueryValueExW(k, L"IconSnapshot", nullptr, nullptr, (BYTE*)png->data(), &size) == ERROR_SUCCESS;
    png->resize(size);
  }
  RegCloseKey(k);
  return ok;
}

bool IconStore::SetPromoted(const std::string& id, int value) {
  HKEY k = nullptr;
  // Only ever write existing entries; never create keys Windows does not know about.
  if (RegOpenKeyExW(root_, Wide(id).c_str(), 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return false;
  LSTATUS st;
  if (value < 0) {
    st = RegDeleteValueW(k, L"IsPromoted");
    if (st == ERROR_FILE_NOT_FOUND) st = ERROR_SUCCESS;
  } else {
    DWORD v = (DWORD)value;
    st = RegSetValueExW(k, L"IsPromoted", 0, REG_DWORD, (const BYTE*)&v, sizeof(v));
  }
  RegCloseKey(k);
  return st == ERROR_SUCCESS;
}

}  // namespace tt
