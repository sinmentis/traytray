#include "config.h"

#include <algorithm>

#include "util.h"

namespace tt {

bool IsTaskbarPinsMode(const std::string& s) { return s == "off" || s == "shared" || s == "separate"; }

bool IsUiLanguage(const std::string& s) {
  return s == "system" || s == "en-US" || s == "zh-CN" || s == "ja-JP" || s == "es-ES" || s == "de-DE";
}

json::Value ConfigToJson(const Config& c) {
  json::Value v = json::Value::MakeObject();
  v["version"] = c.version;
  v["enabled"] = c.enabled;
  json::Value mons = json::Value::MakeArray();
  for (const auto& m : c.trayMonitors) mons.Push(m);
  v["trayMonitors"] = std::move(mons);
  v["hidePrimaryTray"] = c.hidePrimaryTray;
  v["icons"]["showAll"] = c.showAll;
  v["winAFollowsCursor"] = c.winAFollowsCursor;
  v["taskbarPins"] = c.taskbarPins;
  v["symbolsAllowDownload"] = c.symbolsAllowDownload;
  v["uiLanguage"] = c.uiLanguage;
  v["autostart"] = c.autostart;
  json::Value known = json::Value::MakeObject();
  for (const auto& k : c.knownMonitors) {
    json::Value& e = known[k.id];
    e["name"] = k.name;
    if (k.hasRect) {
      json::Value r = json::Value::MakeArray();
      for (int x : k.rect) r.Push(x);
      e["rect"] = std::move(r);
    }
  }
  v["knownMonitors"] = std::move(known);
  return v;
}

Config ConfigFromJson(const json::Value& v) {
  Config c;
  if (!v.IsObject()) return c;
  c.version = (int)v.Get("version").AsInt(1);
  c.enabled = v.Get("enabled").AsBool(c.enabled);
  for (const auto& m : v.Get("trayMonitors").Items())
    if (m.IsString() && !m.AsString().empty() &&
        std::find(c.trayMonitors.begin(), c.trayMonitors.end(), m.AsString()) == c.trayMonitors.end())
      c.trayMonitors.push_back(m.AsString());
  c.hidePrimaryTray = v.Get("hidePrimaryTray").AsBool(c.hidePrimaryTray);
  c.showAll = v.Get("icons").Get("showAll").AsBool(c.showAll);
  c.winAFollowsCursor = v.Get("winAFollowsCursor").AsBool(c.winAFollowsCursor);
  if (const json::Value& pins = v.Get("taskbarPins"); pins.IsString() && IsTaskbarPinsMode(pins.AsString()))
    c.taskbarPins = pins.AsString();
  c.symbolsAllowDownload = v.Get("symbolsAllowDownload").AsBool(c.symbolsAllowDownload);
  if (const json::Value& lang = v.Get("uiLanguage"); lang.IsString() && IsUiLanguage(lang.AsString()))
    c.uiLanguage = lang.AsString();
  c.autostart = v.Get("autostart").AsBool(c.autostart);
  for (const auto& [id, e] : v.Get("knownMonitors").Members()) {
    Config::KnownMonitor k;
    k.id = id;
    k.name = e.Get("name").AsString();
    const auto& r = e.Get("rect").Items();
    if (r.size() == 4) {
      k.hasRect = true;
      for (int i = 0; i < 4; ++i) k.rect[i] = (int)r[i].AsInt();
    }
    c.knownMonitors.push_back(std::move(k));
  }
  return c;
}

bool LoadConfig(const std::wstring& path, Config* out) {
  std::string text;
  if (!ReadFileBytes(path, &text, 1 << 20)) return false;
  json::Value v;
  std::string err;
  if (!json::Parse(text, &v, &err)) {
    Log(L"controller", L"config %s is invalid JSON (%S); using defaults", path.c_str(), err.c_str());
    return false;
  }
  *out = ConfigFromJson(v);
  return true;
}

bool SaveConfig(const std::wstring& path, const Config& c) {
  return WriteFileAtomic(path, ConfigToJson(c).Dump() + "\n");
}

std::wstring ConfigPath() { return RoamingDir() + L"\\config.json"; }

bool Ledger::Contains(const std::string& id) const {
  return std::find(promoted.begin(), promoted.end(), id) != promoted.end();
}
void Ledger::Add(const std::string& id) {
  if (!Contains(id)) promoted.push_back(id);
}
void Ledger::Remove(const std::string& id) {
  promoted.erase(std::remove(promoted.begin(), promoted.end(), id), promoted.end());
}

json::Value LedgerToJson(const Ledger& l) {
  json::Value v = json::Value::MakeObject();
  v["version"] = 1;
  json::Value ids = json::Value::MakeArray();
  for (const auto& id : l.promoted) ids.Push(id);
  v["promoted"] = std::move(ids);
  return v;
}

Ledger LedgerFromJson(const json::Value& v) {
  Ledger l;
  for (const auto& id : v.Get("promoted").Items())
    if (id.IsString()) l.Add(id.AsString());
  return l;
}

bool LoadLedger(const std::wstring& path, Ledger* out) {
  std::string text;
  json::Value v;
  if (!ReadFileBytes(path, &text, 4 << 20) || !json::Parse(text, &v)) return false;
  *out = LedgerFromJson(v);
  return true;
}

bool SaveLedger(const std::wstring& path, const Ledger& l) {
  return WriteFileAtomic(path, LedgerToJson(l).Dump() + "\n");
}

std::wstring LedgerPath() { return DataDir() + L"\\iconledger.json"; }

}  // namespace tt
