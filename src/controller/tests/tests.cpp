// Unit tests for the controller's pure logic. Plain asserts, no framework.
//   build\bin\traytray-tests.exe   (exit code 0 = all passed)
#include <cstdio>

#include "../config.h"
#include "../icons.h"
#include "../inject.h"
#include "../ipc.h"
#include "../json.h"
#include "../layout.h"
#include "../update.h"
#include "../../shellhook/pins_roles.h"

using namespace tt;

static int g_failed, g_checks;
#define CHECK(c)                                          \
  do {                                                    \
    ++g_checks;                                           \
    if (!(c)) {                                           \
      ++g_failed;                                         \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
    }                                                     \
  } while (0)

static const MonitorDecision& Dec(const LayoutResult& r, const char* id) {
  for (const auto& m : r.monitors)
    if (m.id == id) return m;
  static MonitorDecision none;
  return none;
}

static void TestLayout() {
  std::vector<LayoutMonitor> two = {{"A", true}, {"B", false}};
  // Default config: native layout.
  auto r = ComputeLayout(two, {}, false);
  CHECK(r.native && !r.primaryHidden && r.traysShown == 1);
  CHECK(Dec(r, "A").effectiveTray && !Dec(r, "B").effectiveTray);
  // Tray on secondary, keep primary.
  r = ComputeLayout(two, {"B"}, false);
  CHECK(!r.native && r.traysShown == 2 && !r.primaryHidden);
  // Tray on secondary only.
  r = ComputeLayout(two, {"B"}, true);
  CHECK(r.primaryHidden && r.traysShown == 1 && Dec(r, "B").effectiveTray && !Dec(r, "A").effectiveTray);
  CHECK(!Dec(r, "A").configuredTray && Dec(r, "B").configuredTray);
  // Hide primary with no other tray configured -> primary stays (>= 1 tray entry).
  r = ComputeLayout(two, {}, true);
  CHECK(!r.primaryHidden && r.traysShown == 1 && Dec(r, "A").effectiveTray && r.native);
  CHECK(!r.notes.empty());
  // Configured monitor unplugged -> fallback to primary; replug -> restored.
  std::vector<LayoutMonitor> one = {{"A", true}};
  r = ComputeLayout(one, {"B"}, true);
  CHECK(!r.primaryHidden && r.traysShown == 1 && Dec(r, "A").effectiveTray);
  CHECK(r.notes.size() == 2);  // fallback + disconnected note
  r = ComputeLayout(two, {"B"}, true);
  CHECK(r.primaryHidden && Dec(r, "B").effectiveTray);
  // Primary id inside trayMonitors is irrelevant; hidePrimaryTray governs it.
  r = ComputeLayout(two, {"A", "B"}, true);
  CHECK(r.primaryHidden && r.traysShown == 1);
  // Primary switched to B: A (configured) now secondary and shows a tray.
  std::vector<LayoutMonitor> swapped = {{"A", false}, {"B", true}};
  r = ComputeLayout(swapped, {"A"}, true);
  CHECK(r.primaryHidden && Dec(r, "A").effectiveTray && !Dec(r, "B").effectiveTray);
  // Three monitors, two trays.
  std::vector<LayoutMonitor> three = {{"A", false}, {"P", true}, {"C", false}};
  r = ComputeLayout(three, {"A", "C"}, true);
  CHECK(r.traysShown == 2 && r.primaryHidden);
  // No monitors at all.
  r = ComputeLayout({}, {"B"}, true);
  CHECK(r.monitors.empty() && r.traysShown == 0);
}

static IconEntry Icon(const char* id, int promoted, bool exe = true) {
  IconEntry e;
  e.id = id;
  e.promoted = promoted;
  e.exeExists = exe;
  e.snapshotSize = 100;
  return e;
}

static void TestShowAllAndRestore() {
  std::vector<IconEntry> reg = {Icon("undecided", -1), Icon("userHidden", 0), Icon("shown", 1),
                                Icon("staleUndecided", -1, false)};
  auto c = ShowAllCandidates(reg, {});
  CHECK(c.size() == 1 && c[0] == "undecided");           // never 0, never 1, never stale
  CHECK(ShowAllCandidates(reg, {"undecided"}).empty());  // already handled once

  // Show-all promoted "undecided" and "later"; user then hid "later" in Settings; "gone" uninstalled.
  Ledger ledger;
  ledger.Add("undecided");
  ledger.Add("later");
  ledger.Add("gone");
  ledger.Add("undecided");
  CHECK(ledger.promoted.size() == 3);
  std::vector<IconEntry> now = {Icon("undecided", 1), Icon("later", 0), Icon("userHidden", 0)};
  RestorePlan p = PlanRestore(ledger, now);
  CHECK(p.unpromote.size() == 1 && p.unpromote[0] == "undecided");
  CHECK(p.skipped.size() == 1 && p.skipped[0] == "later");
  CHECK(p.gone.size() == 1 && p.gone[0] == "gone");
  ledger.Remove("undecided");
  CHECK(!ledger.Contains("undecided") && ledger.Contains("later"));
  json::Value lj;
  CHECK(json::Parse(LedgerToJson(ledger).Dump(), &lj));
  CHECK(LedgerFromJson(lj).promoted == ledger.promoted);
  CHECK(std::string(Icon("x", -1).State()) == "undecided");
  CHECK(std::string(Icon("x", 0).State()) == "hidden");
  CHECK(std::string(Icon("x", 1).State()) == "promoted");
  IconEntry noSnap = Icon("x", -1);
  noSnap.snapshotSize = 0;
  CHECK(noSnap.Stale() && Icon("x", -1, false).Stale() && !Icon("x", -1).Stale());
}

static void TestConfig() {
  Config c;
  c.enabled = false;
  c.trayMonitors = {"\\\\?\\DISPLAY#DEL4123#5&1a2b&0&UID4352#{e6f07b5f-ee97-4a90-b076-33f57bf4eaa7}", "x\"y"};
  c.hidePrimaryTray = true;
  c.showAll = true;
  c.winAFollowsCursor = false;
  c.taskbarPins = "shared";
  c.symbolsAllowDownload = false;
  c.uiLanguage = "zh-CN";
  c.autostart = true;
  Config::KnownMonitor k;
  k.id = "m1";
  k.name = "DELL U2720Q \xe6\x98\xbe\xe7\xa4\xba";
  k.hasRect = true;
  k.rect[0] = -1920, k.rect[2] = 0, k.rect[3] = 1080;
  c.knownMonitors.push_back(k);
  json::Value v;
  std::string text = ConfigToJson(c).Dump();
  CHECK(json::Parse(text, &v));
  CHECK(ConfigFromJson(v) == c);
  CHECK(v.Get("icons").Get("showAll").AsBool() == true);  // contract shape
  json::Value empty;
  CHECK(json::Parse("{}", &empty));
  Config d = ConfigFromJson(empty);
  CHECK(d == Config());
  CHECK(d.enabled && !d.hidePrimaryTray && !d.showAll && d.winAFollowsCursor && d.taskbarPins == "separate" &&
        d.symbolsAllowDownload && d.uiLanguage == "system");
  json::Value bad;
  CHECK(json::Parse("{\"enabled\":\"yes\",\"trayMonitors\":[1,\"a\",\"a\"],\"icons\":5}", &bad));
  Config b = ConfigFromJson(bad);
  CHECK(b.enabled && b.trayMonitors.size() == 1 && b.trayMonitors[0] == "a" && !b.showAll);
  json::Value pins;
  CHECK(json::Parse("{\"taskbarPins\":\"everywhere\"}", &pins));
  CHECK(ConfigFromJson(pins).taskbarPins == "separate");  // unknown mode keeps the default
  for (const char* invalid : {R"({"uiLanguage":"fr-FR"})", R"({"uiLanguage":42})"}) {
    json::Value language;
    CHECK(json::Parse(invalid, &language));
    CHECK(ConfigFromJson(language).uiLanguage == "system");
  }
  wchar_t tmp[MAX_PATH];
  GetTempPathW(MAX_PATH, tmp);
  std::wstring path = std::wstring(tmp) + L"traytray-test-config.json";
  CHECK(SaveConfig(path, c));
  Config loaded;
  CHECK(LoadConfig(path, &loaded) && loaded == c);
  DeleteFileW(path.c_str());
}

static void TestJson() {
  json::Value v;
  CHECK(json::Parse(" {\"a\":[1,2.5,-3e2,true,false,null],\"s\":\"\\u00e9\\ud83d\\ude00\\n\\\"\"} ", &v));
  CHECK(v.Get("a").Size() == 6 && v.Get("a").Items()[1].AsNumber() == 2.5 && v.Get("a").Items()[2].AsInt() == -300);
  CHECK(v.Get("s").AsString() == "\xc3\xa9\xf0\x9f\x98\x80\n\"");
  json::Value back;
  CHECK(json::Parse(v.Dump(), &back) && back == v);
  CHECK(!json::Parse("{\"a\":}", &v));
  CHECK(!json::Parse("[1,2", &v));
  CHECK(!json::Parse("{} x", &v));
  CHECK(!json::Parse(std::string(100, '['), &v));  // depth limit
  CHECK(json::Parse("\xef\xbb\xbf{}", &v));         // BOM
  CHECK(json::Value(3).Dump() == "3" && json::Value(0.5).Dump() == "0.5");
}

static void TestIpcParsing() {
  IpcRequest r;
  std::string err;
  CHECK(ParseRequest("{\"id\":1,\"method\":\"getState\",\"params\":{}}\r\n", &r, &err));
  CHECK(r.method == "getState" && r.id.AsInt() == 1 && r.params.IsObject());
  CHECK(ParseRequest("{\"id\":\"abc\",\"method\":\"setShowAll\",\"params\":{\"enabled\":true}}", &r, &err));
  CHECK(r.id.AsString() == "abc" && r.params.Get("enabled").AsBool());
  CHECK(ParseRequest("{\"method\":\"getIcons\",\"id\":7}", &r, &err) && r.params.IsObject());
  CHECK(!ParseRequest("not json", &r, &err) && err.find("parse_error") != std::string::npos);
  CHECK(!ParseRequest("[1]", &r, &err) && err.find("invalid_request") != std::string::npos);
  CHECK(!ParseRequest("{\"method\":\"getState\"}", &r, &err) && err.find("\"id\":null") != std::string::npos);
  CHECK(!ParseRequest("{\"id\":2}", &r, &err) && err.find("\"id\":2") != std::string::npos);
  CHECK(!ParseRequest("{\"id\":3,\"method\":\"x\",\"params\":[1]}", &r, &err));
  json::Value res = json::Value::MakeObject();
  res["ok"] = true;
  CHECK(ResultLine(json::Value(5), res) == "{\"id\":5,\"result\":{\"ok\":true}}");
  CHECK(ErrorLine(json::Value("q"), "method_not_found", "nope") ==
        "{\"id\":\"q\",\"error\":{\"code\":\"method_not_found\",\"message\":\"nope\"}}");
  CHECK(NotificationLine("stateChanged", json::Value::MakeObject()) == "{\"method\":\"stateChanged\",\"params\":{}}");
  CHECK(PipeName().rfind(L"\\\\.\\pipe\\TrayTray.Control.", 0) == 0);
}

static void TestInjectionGate() {
  InjectionGate gate;
  uint64_t generation = gate.Generation();
  int starts = 0;
  CHECK(gate.WithCurrentGeneration(generation, [&] { ++starts; }));
  gate.Cancel();
  CHECK(!gate.WithCurrentGeneration(generation, [&] { ++starts; }));
  CHECK(starts == 1);
}

static int Cmp(const char* a, const char* b) {
  update::Version va, vb;
  if (!update::ParseVersion(a, &va) || !update::ParseVersion(b, &vb)) return 99;
  return update::Compare(va, vb);
}

static void TestUpdate() {
  update::Version v;
  CHECK(update::ParseVersion("v2.3.0+20261130.abc", &v) && v.major == 2 && v.minor == 3 && v.patch == 0 && v.pre.empty());
  CHECK(!update::ParseVersion("2.3", &v) && !update::ParseVersion("2.3.0.1", &v) && !update::ParseVersion("2.03.0", &v));
  CHECK(!update::ParseVersion("2.3.0-", &v) && !update::ParseVersion("", &v));
  CHECK(Cmp("2.10.0", "2.9.9") > 0);
  CHECK(Cmp("2.3.0", "v2.3.0+build") == 0);
  CHECK(Cmp("2.4.0-beta.1", "2.4.0") < 0);
  CHECK(Cmp("2.4.0-beta.2", "2.4.0-beta.10") < 0);
  CHECK(Cmp("2.4.0-alpha", "2.4.0-alpha.1") < 0);
  CHECK(Cmp("2.4.0-1", "2.4.0-alpha") < 0);

  const char* prefix = update::kAssetUrlPrefix;
  std::string ok =
      R"({"tag_name":"v2.4.0","html_url":"https://github.com/sinmentis/traytray/releases/tag/v2.4.0","draft":false,
          "prerelease":false,"assets":[
          {"name":"TrayTray-2.4.0-win-x64-symbols.zip","browser_download_url":"https://github.com/sinmentis/traytray/releases/download/v2.4.0/TrayTray-2.4.0-win-x64-symbols.zip"},
          {"name":"TrayTray-2.4.0-win-x64.zip","browser_download_url":"https://github.com/sinmentis/traytray/releases/download/v2.4.0/TrayTray-2.4.0-win-x64.zip"},
          {"name":"SHA256SUMS.txt","browser_download_url":"https://github.com/sinmentis/traytray/releases/download/v2.4.0/SHA256SUMS.txt"}]})";
  update::Release r;
  std::string err;
  CHECK(update::ParseRelease(ok, prefix, &r, &err));
  CHECK(r.version == "2.4.0" && r.zipName == "TrayTray-2.4.0-win-x64.zip");
  CHECK(r.zipUrl.find("TrayTray-2.4.0-win-x64.zip") != std::string::npos && r.sumsUrl.find("SHA256SUMS") != std::string::npos);
  CHECK(r.notesUrl.find("/tag/v2.4.0") != std::string::npos);
  // Assets hosted anywhere else are ignored.
  std::string foreign = ok;
  for (size_t p; (p = foreign.find("github.com/sinmentis")) != std::string::npos;) foreign.replace(p, 20, "evil.example/sinmen");
  CHECK(!update::ParseRelease(foreign, prefix, &r, &err));
  std::string pre = ok;
  pre.replace(pre.find("\"prerelease\":false"), 18, "\"prerelease\":true ");
  CHECK(!update::ParseRelease(pre, prefix, &r, &err));
  CHECK(!update::ParseRelease("not json", prefix, &r, &err) && !err.empty());

  std::string sums =
      "0123456789abcdef0123456789ABCDEF0123456789abcdef0123456789abcdef  TrayTray-2.4.0-win-x64.zip\r\n"
      "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210  TrayTray-2.4.0-win-x64-symbols.zip\n";
  std::string hex;
  CHECK(update::FindChecksum(sums, "TrayTray-2.4.0-win-x64.zip", &hex) &&
        hex == "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
  CHECK(update::FindChecksum(sums, "TrayTray-2.4.0-win-x64-symbols.zip", &hex) && hex[0] == 'f');
  CHECK(!update::FindChecksum(sums, "TrayTray-2.4.0-win-x64", &hex));
}

static void TestPinRoles() {
  using tt::pins::MonitorPlace;
  // Primary is 1 whatever its position or device ID; the others go left to right.
  auto n = tt::pins::RoleNumbers({{false, 1903, -1080}, {true, 0, 0}, {false, -1920, 0}});
  CHECK(n[1] == 1 && n[2] == 2 && n[0] == 3);
  // 2.6.0 numbered physical monitors: Dell = 1 (was primary, now reported under another ID), secondary = 2,
  // the primary's new ID = 3. After migration, rules for the gone Dell land on the primary.
  std::map<int, int> oldToRole{{2, 2}, {3, 1}};
  CHECK(tt::pins::MigrateMask(0x3, oldToRole) == 0x3);  // Dell + secondary -> primary + secondary
  CHECK(tt::pins::MigrateMask(0x6, oldToRole) == 0x3);  // secondary + new primary ID
  CHECK(tt::pins::MigrateMask(0x2, oldToRole) == 0x2);  // secondary only stays secondary only
  CHECK(tt::pins::MigrateMask(0x1, oldToRole) == 0x1);  // gone monitor -> primary
}

int main() {
  TestLayout();
  TestShowAllAndRestore();
  TestConfig();
  TestJson();
  TestIpcParsing();
  TestInjectionGate();
  TestUpdate();
  TestPinRoles();
  printf("%d/%d checks passed\n", g_checks - g_failed, g_checks);
  return g_failed ? 1 : 0;
}
