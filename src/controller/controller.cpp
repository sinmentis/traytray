#include "controller.h"

#include "../common/tt_common.h"

#include <shellapi.h>
#include <shellscalingapi.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <set>
#include <vector>

#include "../common/tt_shell_contract.h"
#include "config.h"
#include "icons.h"
#include "inject.h"
#include "ipc.h"
#include "layout.h"
#include "monitors.h"
#include "overlay.h"
#include "recovery.h"
#include "shellmem.h"
#include "symbols.h"
#include "systemicons.h"
#include "tt_version.h"
#include "update.h"
#include "updater.h"
#include "util.h"

#include <commctrl.h>

namespace tt {

namespace {

const wchar_t* kComp = L"controller";
constexpr char kVersion[] = TT_VERSION_FULL;

constexpr UINT WM_APP_TRAY = WM_APP + 1;
constexpr UINT WM_APP_IPC = WM_APP + 2;
constexpr UINT WM_APP_INJECT_DONE = WM_APP + 3;
constexpr UINT WM_APP_RESTORE_DONE = WM_APP + 4;
constexpr UINT WM_APP_TRIP_DONE = WM_APP + 5;
constexpr UINT WM_APP_UPDATE = WM_APP + 6;  // wParam = UpdateTag, lParam = new std::string (or 0 when a child ends)

enum UpdateTag : WPARAM { U_CHECK = 1, U_DOWNLOAD, U_LAUNCH, U_CHOICE };

constexpr UINT_PTR T_DISPLAY = 1;       // debounce display changes
constexpr UINT_PTR T_POLL = 2;          // ShellHost discovery while hooks are wanted
constexpr UINT_PTR T_EVAL = 3;          // delayed injection (process too young)
constexpr UINT_PTR T_NOTIFY_STATE = 4;  // coalesce stateChanged
constexpr UINT_PTR T_NOTIFY_ICONS = 5;  // coalesce iconsChanged
constexpr UINT_PTR T_TRIM = 6;          // give back pages touched by a burst (IPC payloads, overlays)
constexpr UINT_PTR T_UPDATE_EXIT = 7;   // exit shortly after the updater started, once clients got "installing"
constexpr UINT_PTR T_UPDATE_CLEANUP = 8;

constexpr int kHotkeyId = 1;
constexpr UINT kTrayUid = 1;
constexpr ULONGLONG kQuickDeathMs = 90000;      // a death within 90 s of injection counts
constexpr ULONGLONG kQuickDeathWindowMs = 600000;
constexpr size_t kQuickDeathThreshold = 2;
constexpr ULONGLONG kExplorerMinAgeMs = 6000;   // let the taskbars settle after (re)start
constexpr ULONGLONG kShellHostMinAgeMs = 3000;
// ShellHost discovery needs a process snapshot (~10 ms CPU), so poll fast only right after a shell process
// exited (ShellHost recycles), otherwise rarely; Explorer restarts are caught by TaskbarCreated.
constexpr UINT kPollMs = 30000;
constexpr UINT kFastPollMs = 2000;
constexpr ULONGLONG kFastPollWindowMs = 60000;

enum MenuId : UINT { M_SETTINGS = 100, M_TOGGLE, M_UPDATE, M_EXIT };

// Update state reported to clients as "updateStatus" (docs/architecture.md, "Updates").
struct UpdateInfo {
  std::string state = "idle";  // idle, checking, upToDate, available, downloading, installing, error
  std::string latest, notesUrl, zipUrl, sumsUrl, error, detail;
  int progress = -1;
  bool needsElevation = false;
  bool launching = false;    // the package is staged and the updater is being started
  bool interactive = false;  // started from the tray menu: report through balloons and the dialog
};

struct Target {
  DWORD pid = 0;
  HostKind host = HostKind::None;
  HANDLE proc = nullptr;
  bool attempted = false;     // one injection attempt per process instance (until pause/resume)
  ULONGLONG injectedAt = 0;   // tick of the injection attempt
  std::wstring lastError;
};

struct InjectJob {
  std::vector<std::pair<DWORD, HostKind>> targets;
  std::wstring dll;
  bool allowDownload = false;
  uint64_t injectionGeneration = 0;
  // results
  std::vector<std::pair<DWORD, InjectResult>> results;
  std::vector<std::wstring> details;
  size_t symbolsMissing = 0;
};

struct IpcCall {
  const IpcRequest* req;
  std::string response;
  bool subscribe = false;
};

class Controller {
 public:
  explicit Controller(const ControllerOptions& opt) : opt_(opt) {}
  int Run();

 private:
  static LRESULT CALLBACK WndProcThunk(HWND h, UINT m, WPARAM w, LPARAM l);
  LRESULT WndProc(HWND h, UINT m, WPARAM w, LPARAM l);

  // state
  bool HooksWanted() const;
  ShellMode Mode() const;
  bool PinsWanted() const;
  bool SihostWanted() const;
  void RefreshMonitors();
  void WriteShellState();
  void Evaluate();
  void StartInjectJob(std::vector<std::pair<DWORD, HostKind>> list);
  void OnInjectDone(InjectJob* job);
  void OnTargetExit(size_t i);
  void Trip(const std::wstring& why);
  void Pause(bool persist);
  void Resume();
  void UnloadHooks();
  void RestoreNative();
  void EmergencyRestore();
  void Exit();
  void SaveConfig() { tt::SaveConfig(ConfigPath(), cfg_); }

  // icons
  void OnIconsChanged();
  void ApplyShowAll();
  json::Value IconsPayload();
  void RefreshSystemIcons();

  // ipc / json
  std::string HandleIpcLine(const std::string& line, bool* subscribe);
  json::Value Dispatch(const IpcRequest& r, std::string* errCode, std::string* errMsg);
  json::Value StateJson();
  json::Value SettingsJson();
  void NotifyStateSoon() { SetTimer(wnd_, T_NOTIFY_STATE, 50, nullptr); }
  void NotifyIconsSoon() { SetTimer(wnd_, T_NOTIFY_ICONS, 20, nullptr); }
  void TrimSoon() { SetTimer(wnd_, T_TRIM, 15000, nullptr); }

  // tray icon
  void AddTrayIcon();
  void UpdateTrayIcon();
  void ShowMenu(POINT anchor);
  void Balloon(const std::wstring& title, const std::wstring& text, DWORD flags = NIIF_WARNING);
  void OpenSettings();
  std::wstring StatusText() const;
  const wchar_t* Tr(const wchar_t* en, const wchar_t* zh, const wchar_t* ja, const wchar_t* es,
                    const wchar_t* de) const;
  const wchar_t* NoticeText() const;

  // updates
  json::Value UpdateJson() const;
  void BroadcastUpdate() { ipc_.Broadcast(NotificationLine("updateStatus", UpdateJson())); }
  bool UpdateBusy() const;
  void CheckForUpdates(bool interactive);
  void InstallUpdate(bool interactive);
  void OnUpdateMessage(WPARAM tag, std::string* line);
  void UpdateCheckFailed(const std::string& code, const std::string& detail);
  void UpdateInstallFailed(const std::string& code, const std::string& detail);
  void StartUpdater(UpdaterLaunch launch);
  void ShowUpdateDialog();
  void ReportUpdateResult(const json::Value& r);

  ControllerOptions opt_;
  HWND wnd_ = nullptr;
  UINT taskbarCreated_ = 0;
  Config cfg_;
  Ledger ledger_;
  std::set<std::string> acted_;
  std::vector<Monitor> monitors_;
  LayoutResult layout_;
  IconStore icons_;
  ShellMem mem_;
  IpcServer ipc_;
  HANDLE killSwitch_ = nullptr;
  HANDLE injectionActive_ = nullptr;
  std::shared_ptr<InjectionGate> injectionGate_ = std::make_shared<InjectionGate>();
  std::vector<Target> targets_;
  std::deque<ULONGLONG> quickDeaths_;
  bool tripped_ = false;
  bool injectBusy_ = false;
  std::atomic<bool> restoreBusy_{false};
  bool exiting_ = false;
  std::wstring shellDll_;
  HICON trayIcon_ = nullptr;
  bool trayAdded_ = false;
  enum class Notice { None, CrashProtection, EmergencyRestore, HotkeyUnavailable };
  Notice notice_ = Notice::None;
  ULONGLONG fastPollUntil_ = 0;
  UpdateInfo upd_;

  std::mutex sysMu_;
  std::vector<std::string> sysIcons_;
  ULONGLONG sysIconsAt_ = 0;
};

Controller* g_ctl;

void Spawn(LPTHREAD_START_ROUTINE fn, void* arg) {
  HANDLE h = CreateThread(nullptr, 0, fn, arg, 0, nullptr);
  if (h) CloseHandle(h);
}

// ---------------------------------------------------------------- tray icon drawing

HICON MakeIcon(int size, COLORREF color) {
  BITMAPV5HEADER bi{};
  bi.bV5Size = sizeof(bi);
  bi.bV5Width = size;
  bi.bV5Height = -size;
  bi.bV5Planes = 1;
  bi.bV5BitCount = 32;
  bi.bV5Compression = BI_BITFIELDS;
  bi.bV5RedMask = 0x00FF0000;
  bi.bV5GreenMask = 0x0000FF00;
  bi.bV5BlueMask = 0x000000FF;
  bi.bV5AlphaMask = 0xFF000000;
  void* bits = nullptr;
  HDC dc = GetDC(nullptr);
  HBITMAP color32 = CreateDIBSection(dc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
  ReleaseDC(nullptr, dc);
  if (!color32) return nullptr;
  auto* px = static_cast<uint32_t*>(bits);
  uint32_t fill = 0xFF000000 | (GetRValue(color) << 16) | (GetGValue(color) << 8) | GetBValue(color);
  const uint32_t white = 0xFFFFFFFF;
  int r = size / 5;
  for (int y = 0; y < size; ++y)
    for (int x = 0; x < size; ++x) {
      // rounded square
      int cx = x < r ? r - x : x >= size - r ? x - (size - r - 1) : 0;
      int cy = y < r ? r - y : y >= size - r ? y - (size - r - 1) : 0;
      bool in = cx * cx + cy * cy <= r * r;
      uint32_t c = in ? fill : 0;
      // two "monitors" with a taskbar strip each (white)
      int m = size / 6, gap = size / 12, half = (size - 2 * m - gap) / 2;
      int top = size * 3 / 10, bottom = size * 7 / 10, strip = (size + 15) / 16 + 1;
      bool inLeft = x >= m && x < m + half && y >= top && y < bottom;
      bool inRight = x >= m + half + gap && x < size - m && y >= top && y < bottom;
      if (in && (inLeft || inRight)) {
        bool frame = y < top + strip / 2 + 1 || x == m || x == m + half - 1 || x == m + half + gap ||
                     x == size - m - 1 || y >= bottom - strip;
        if (frame) c = white;
      }
      px[y * size + x] = c;
    }
  HBITMAP mask = CreateBitmap(size, size, 1, 1, nullptr);
  ICONINFO ii{TRUE, 0, 0, mask, color32};
  HICON icon = CreateIconIndirect(&ii);
  DeleteObject(mask);
  DeleteObject(color32);
  return icon;
}

const char* HookStateName(HookState s) {
  switch (s) {
    case HookState::Ok: return "ok";
    case HookState::Degraded: return "degraded";
    case HookState::Refused: return "refused";
    case HookState::Starting: return "starting";
    case HookState::Unloading: return "unloading";
    default: return "absent";
  }
}

const wchar_t* HostLabel(HostKind h) {
  return h == HostKind::Explorer ? L"explorer" : h == HostKind::Sihost ? L"sihost" : L"ShellHost";
}

json::Value FeatureNames(uint32_t mask) {
  static const std::pair<uint32_t, const char*> kNames[] = {
      {FeatTrayCopy, "trayCopy"}, {FeatHidePrimary, "hidePrimary"}, {FeatOverflow, "overflow"},
      {FeatQuickSettings, "quickSettings"}, {FeatWinA, "winA"}, {FeatIme, "ime"}, {FeatPinsAllTaskbars, "pinsAllTaskbars"},
      {FeatPinsSeparate, "pinsSeparate"}, {FeatPinList, "pinList"}};
  json::Value a = json::Value::MakeArray();
  for (const auto& [bit, name] : kNames)
    if (mask & bit) a.Push(name);
  return a;
}

json::Value RectJson(const RECT& r) {
  json::Value a = json::Value::MakeArray();
  a.Push((int)r.left);
  a.Push((int)r.top);
  a.Push((int)r.right);
  a.Push((int)r.bottom);
  return a;
}

// Without an override, controller text follows the Windows display language
// (English, Simplified Chinese, Japanese, Spanish, German; fallback English).
enum class UiLang { En = 0, Zh = 1, Ja = 2, Es = 3, De = 4 };

UiLang CurrentUiLang() {
  static const UiLang lang = [] {
    switch (PRIMARYLANGID(GetUserDefaultUILanguage())) {
      case LANG_CHINESE: return UiLang::Zh;
      case LANG_JAPANESE: return UiLang::Ja;
      case LANG_SPANISH: return UiLang::Es;
      case LANG_GERMAN: return UiLang::De;
      default: return UiLang::En;
    }
  }();
  return lang;
}

const wchar_t* Controller::Tr(const wchar_t* en, const wchar_t* zh, const wchar_t* ja, const wchar_t* es,
                              const wchar_t* de) const {
  if (cfg_.uiLanguage != "system") {
    if (cfg_.uiLanguage == "zh-CN") return zh;
    if (cfg_.uiLanguage == "ja-JP") return ja;
    if (cfg_.uiLanguage == "es-ES") return es;
    if (cfg_.uiLanguage == "de-DE") return de;
    return en;
  }
  switch (CurrentUiLang()) {
    case UiLang::Zh: return zh;
    case UiLang::Ja: return ja;
    case UiLang::Es: return es;
    case UiLang::De: return de;
    default: return en;
  }
}

constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

bool AutostartEnabled() {
  wchar_t buf[MAX_PATH * 2];
  DWORD size = sizeof(buf);
  if (RegGetValueW(HKEY_CURRENT_USER, kRunKey, L"TrayTray", RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS)
    return false;
  return Lower(buf).find(Lower(ExePath())) != std::wstring::npos;
}

bool SetAutostart(bool on) {
  HKEY k = nullptr;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS)
    return false;
  LSTATUS st;
  if (on) {
    std::wstring v = L"\"" + ExePath() + L"\"";
    st = RegSetValueExW(k, L"TrayTray", 0, REG_SZ, (const BYTE*)v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
  } else {
    st = RegDeleteValueW(k, L"TrayTray");
    if (st == ERROR_FILE_NOT_FOUND) st = ERROR_SUCCESS;
  }
  RegCloseKey(k);
  return st == ERROR_SUCCESS;
}

}  // namespace

// ---------------------------------------------------------------- state

bool Controller::HooksWanted() const {
  return cfg_.enabled && !tripped_ && (!layout_.native || cfg_.taskbarPins != "off") && !SentinelExists() &&
         GetFileAttributesW(shellDll_.c_str()) != INVALID_FILE_ATTRIBUTES;
}

// Pinned apps on other taskbars do not depend on the tray layout (mode Native still allows them).
bool Controller::PinsWanted() const {
  return cfg_.enabled && !tripped_ && cfg_.taskbarPins != "off" && !SentinelExists();
}

// Separate pins need the pin-list hooks in sihost.exe (unpin from one taskbar only).
bool Controller::SihostWanted() const { return PinsWanted() && cfg_.taskbarPins == "separate"; }

ShellMode Controller::Mode() const {
  return cfg_.enabled && !tripped_ && !layout_.native && !SentinelExists() ? ShellMode::Active : ShellMode::Native;
}

void Controller::RefreshMonitors() {
  monitors_ = EnumerateMonitors();
  bool dirty = false;
  for (const auto& m : monitors_) {
    std::string name = Utf8(m.name);
    auto it = std::find_if(cfg_.knownMonitors.begin(), cfg_.knownMonitors.end(),
                           [&](const Config::KnownMonitor& k) { return k.id == m.id; });
    Config::KnownMonitor k;
    k.id = m.id;
    k.name = name;
    k.hasRect = true;
    k.rect[0] = m.rect.left, k.rect[1] = m.rect.top, k.rect[2] = m.rect.right, k.rect[3] = m.rect.bottom;
    if (it == cfg_.knownMonitors.end()) {
      cfg_.knownMonitors.push_back(k);
      dirty = true;
    } else if (!(*it == k)) {
      *it = k;
      dirty = true;
    }
  }
  if (dirty) SaveConfig();
  std::vector<LayoutMonitor> in;
  for (const auto& m : monitors_) in.push_back({m.id, m.primary});
  layout_ = ComputeLayout(in, cfg_.trayMonitors, cfg_.hidePrimaryTray);
  std::wstring desc;
  for (size_t i = 0; i < monitors_.size(); ++i)
    desc += Format(L" [%d %s%s tray=%d]", monitors_[i].index, monitors_[i].name.c_str(),
                   monitors_[i].primary ? L" primary" : L"", layout_.monitors[i].effectiveTray ? 1 : 0);
  Log(kComp, L"monitors:%s native=%d", desc.c_str(), layout_.native);
  WriteShellState();
  Evaluate();
  NotifyStateSoon();
}

void Controller::WriteShellState() {
  ShellState s{};
  s.controllerPid = GetCurrentProcessId();
  s.mode = Mode();
  s.hidePrimaryTray = cfg_.hidePrimaryTray ? 1 : 0;
  s.winAFollowsCursor = cfg_.winAFollowsCursor ? 1 : 0;
  s.taskbarPins = (uint32_t)(!PinsWanted()                 ? TaskbarPins::Off
                             : cfg_.taskbarPins == "shared" ? TaskbarPins::Shared
                                                            : TaskbarPins::Separate);
  for (size_t i = 0; i < monitors_.size() && i < kMaxMonitors; ++i) {
    ShellMonitor& m = s.monitors[s.monitorCount++];
    m.rect = monitors_[i].rect;
    m.dpi = monitors_[i].dpi;
    m.flags = (monitors_[i].primary ? MonPrimary : 0) | (layout_.monitors[i].effectiveTray ? MonShowTray : 0);
  }
  wcsncpy_s(s.symbolCacheDir, SymbolCacheDir().c_str(), _TRUNCATE);
  mem_.Write(s);
  mem_.SignalReaders();
}

void Controller::Evaluate() {
  if (exiting_) return;
  // Discover targets: the shell explorer + every ShellHost.exe in the session, and sihost.exe (pin list) while
  // separate pins per taskbar are wanted.
  std::vector<std::pair<DWORD, HostKind>> live;
  if (DWORD e = ShellPid()) live.push_back({e, HostKind::Explorer});
  for (DWORD p : FindProcessesInSession(L"ShellHost.exe")) live.push_back({p, HostKind::ShellHost});
  if (SihostWanted())
    for (DWORD p : FindProcessesInSession(L"sihost.exe")) live.push_back({p, HostKind::Sihost});
  for (const auto& [pid, host] : live) {
    if (std::any_of(targets_.begin(), targets_.end(), [&](const Target& t) { return t.pid == pid; })) continue;
    if (targets_.size() >= MAXIMUM_WAIT_OBJECTS - 4) break;
    Target t;
    t.pid = pid;
    t.host = host;
    t.proc = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!t.proc) continue;
    Log(kComp, L"tracking %s pid %u", HostLabel(host), pid);
    targets_.push_back(t);
  }

  bool want = HooksWanted();
  if (want) SetTimer(wnd_, T_POLL, GetTickCount64() < fastPollUntil_ ? kFastPollMs : kPollMs, nullptr);
  else KillTimer(wnd_, T_POLL);
  if (!want || injectBusy_) return;

  std::vector<std::pair<DWORD, HostKind>> jobs;
  ULONGLONG wait = 0;
  for (auto& t : targets_) {
    if (t.attempted || (t.host == HostKind::Sihost && !SihostWanted())) continue;
    ULONGLONG minAge = t.host == HostKind::Explorer ? kExplorerMinAgeMs : kShellHostMinAgeMs;
    ULONGLONG age = ProcessAgeMs(t.pid);
    if (t.host == HostKind::Explorer && !FindWindowW(L"Shell_TrayWnd", nullptr)) age = 0;
    if (age < minAge) {
      ULONGLONG left = minAge - age + 100;
      if (!wait || left < wait) wait = left;
      continue;
    }
    jobs.push_back({t.pid, t.host});
  }
  if (wait) SetTimer(wnd_, T_EVAL, (UINT)wait, nullptr);
  if (!jobs.empty()) StartInjectJob(std::move(jobs));
}

void Controller::StartInjectJob(std::vector<std::pair<DWORD, HostKind>> list) {
  auto* job = new InjectJob;
  job->targets = std::move(list);
  job->dll = shellDll_;
  job->allowDownload = cfg_.symbolsAllowDownload;
  job->injectionGeneration = injectionGate_->Generation();
  ULONGLONG now = GetTickCount64();
  for (auto& t : targets_)
    for (const auto& [pid, host] : job->targets)
      if (t.pid == pid) {
        t.attempted = true;
        t.injectedAt = now;  // counts for the crash-loop breaker from the moment we start
      }
  injectBusy_ = true;
  HWND wnd = wnd_;
  struct Ctx {
    InjectJob* job;
    HWND wnd;
    std::shared_ptr<InjectionGate> gate;
  };
  auto* ctx = new Ctx{job, wnd, injectionGate_};
  HANDLE th = CreateThread(
      nullptr, 0,
      [](LPVOID p) -> DWORD {
        auto* c = static_cast<Ctx*>(p);
        InjectJob* j = c->job;
        auto gate = c->gate;
        auto missing = MissingSymbolCaches();
        if (!missing.empty()) {
          Log(kComp, L"%zu symbol cache(s) missing; resolving (download %s)", missing.size(),
              j->allowDownload ? L"allowed" : L"disabled");
          j->symbolsMissing = ResolveSymbolsOutOfProcess(missing, j->allowDownload, 10 * 60 * 1000);
        }
        for (const auto& [pid, host] : j->targets) {
          std::wstring detail;
          RemoteThreadStarter starter = [gate, generation = j->injectionGeneration](
                                            HANDLE proc, LPTHREAD_START_ROUTINE loadLib, void* remote) {
            for (;;) {
              if (gate->Generation() != generation || SentinelExists()) return RemoteThreadStart{true};
              if (IsKillSwitchSignaled() && CountInjectedModules() > 0) {
                Sleep(100);
                continue;
              }

              RemoteThreadStart start;
              bool waitForUnload = false;
              bool current = gate->WithCurrentGeneration(generation, [&] {
                if (SentinelExists()) {
                  start.cancelled = true;
                  return;
                }
                if (IsKillSwitchSignaled()) {
                  if (CountInjectedModules() > 0) {
                    waitForUnload = true;
                    return;
                  }
                  if (!ResetKillSwitch()) {
                    start.error = ERROR_GEN_FAILURE;
                    return;
                  }
                }
                SetInjectionActive(true);
                start.thread = CreateRemoteThread(proc, nullptr, 0, loadLib, remote, 0, nullptr);
                if (!start.thread) start.error = GetLastError();
              });
              if (!current) return RemoteThreadStart{true};
              if (waitForUnload) {
                Sleep(100);
                continue;
              }
              return start;
            }
          };
          InjectResult r =
              SentinelExists() ? InjectResult::Refused : InjectDll(pid, j->dll, &detail, starter);
          j->results.push_back({pid, r});
          j->details.push_back(detail);
        }
        if (!PostMessageW(c->wnd, WM_APP_INJECT_DONE, 0, (LPARAM)j)) delete j;
        delete c;
        return 0;
      },
      ctx, 0, nullptr);
  if (th) {
    CloseHandle(th);
  } else {
    delete ctx;
    delete job;
    injectBusy_ = false;
  }
}

void Controller::OnInjectDone(InjectJob* job) {
  injectBusy_ = false;
  if (job->symbolsMissing) Log(kComp, L"%zu symbol cache(s) still missing; the hook DLL will self-test", job->symbolsMissing);
  bool any = false;
  for (size_t i = 0; i < job->results.size(); ++i) {
    auto [pid, r] = job->results[i];
    const wchar_t* rs = r == InjectResult::Ok ? L"OK" : r == InjectResult::AlreadyLoaded ? L"already loaded"
                      : r == InjectResult::Refused ? L"refused" : r == InjectResult::AccessDenied ? L"skipped (access denied, protected host)" : L"FAILED";
    Log(kComp, L"inject pid %u (%s): %s %s", pid, ProcessName(pid).c_str(), rs, job->details[i].c_str());
    for (auto& t : targets_)
      if (t.pid == pid) {
        t.lastError = r == InjectResult::Ok ? L"" : job->details[i];
        // AlreadyLoaded only happens while a previous copy is still unloading (pause/resume): retry
        // on the next poll. Refused = gate closed (sentinel/DLL missing): retry once it reopens.
        if (r == InjectResult::AlreadyLoaded || r == InjectResult::Refused) t.attempted = false, t.injectedAt = 0;
        // Never touched: does not count toward the crash-loop breaker; not retried for this instance.
        if (r == InjectResult::AccessDenied) t.injectedAt = 0, t.lastError = L"protected process; not injected";
      }
    any = any || r == InjectResult::Ok;
  }
  delete job;
  if (any) SetInjectionActive(true);
  if (!HooksWanted()) {
    // Paused/tripped while the job ran: make sure nothing stays loaded.
    if (Mode() == ShellMode::Native && (!cfg_.enabled || tripped_)) UnloadHooks();
  }
  WriteShellState();
  Evaluate();
  NotifyStateSoon();
}

void Controller::OnTargetExit(size_t i) {
  Target t = targets_[i];
  targets_.erase(targets_.begin() + i);
  DWORD code = 0;
  GetExitCodeProcess(t.proc, &code);
  CloseHandle(t.proc);
  mem_.ClearSlot(t.pid);
  ULONGLONG now = GetTickCount64();
  bool quick = t.injectedAt && now - t.injectedAt < kQuickDeathMs;
  Log(kComp, L"%s pid %u exited (code 0x%08X)%s", HostLabel(t.host), t.pid,
      code, quick ? L" within 90 s of injection" : L"");
  if (quick) {
    quickDeaths_.push_back(now);
    while (!quickDeaths_.empty() && now - quickDeaths_.front() > kQuickDeathWindowMs) quickDeaths_.pop_front();
    if (quickDeaths_.size() >= kQuickDeathThreshold) {
      Trip(Format(L"%zu shell process exits within 90 s of injection", quickDeaths_.size()));
      return;
    }
  }
  fastPollUntil_ = now + kFastPollWindowMs;
  SetTimer(wnd_, T_EVAL, 1000, nullptr);
  NotifyStateSoon();
}

void Controller::Trip(const std::wstring& why) {
  if (tripped_) return;
  tripped_ = true;
  Log(kComp, L"CRASH-LOOP BREAKER TRIPPED: %s", why.c_str());
  bool s = CreateSentinel((L"crash-loop breaker: " + why).c_str());
  UnloadHooks();
  bool k = IsKillSwitchSignaled();
  Log(kComp, L"sentinel written=%d kill switch signaled=%d; controller stays running in native mode", s, k);
  WriteShellState();
  KillTimer(wnd_, T_POLL);
  notice_ = Notice::CrashProtection;
  Spawn(
      [](LPVOID p) -> DWORD {
        HWND wnd = (HWND)p;
        ULONGLONG end = GetTickCount64() + 10000;
        while (!FindWindowW(L"Shell_TrayWnd", nullptr) && GetTickCount64() < end) Sleep(250);
        if (!FindWindowW(L"Shell_TrayWnd", nullptr)) StartShell(kComp);
        Health h;
        WaitHealthy(30000, &h);
        Log(kComp, L"post-trip health: %s", h.Describe().c_str());
        PostMessageW(wnd, WM_APP_TRIP_DONE, 0, 0);
        return 0;
      },
      wnd_);
  UpdateTrayIcon();
  NotifyStateSoon();
}

void Controller::UnloadHooks() {
  injectionGate_->Cancel();
  SignalKillSwitch();
  SetInjectionActive(false);
  for (auto& t : targets_) t.attempted = false, t.injectedAt = 0;
}

void Controller::Pause(bool persist) {
  if (persist && cfg_.enabled) {
    cfg_.enabled = false;
    SaveConfig();
  }
  Log(kComp, L"pause: native layout, unloading hooks");
  WriteShellState();
  UnloadHooks();
  KillTimer(wnd_, T_POLL);
  UpdateTrayIcon();
  NotifyStateSoon();
}

void Controller::Resume() {
  cfg_.enabled = true;
  SaveConfig();
  if (SentinelExists()) {
    DeleteSentinel();
    Log(kComp, L"resume: sentinel cleared by user");
  }
  tripped_ = false;
  quickDeaths_.clear();
  notice_ = Notice::None;
  for (auto& t : targets_) t.attempted = false;
  injectionGate_->Cancel();
  // Hooks from before the pause are gone: re-arm the kill switch now so status tools show "clear".
  if (CountInjectedModules() == 0) ResetKillSwitch();
  Log(kComp, L"resume");
  WriteShellState();
  Evaluate();
  UpdateTrayIcon();
  NotifyStateSoon();
}

void Controller::RestoreNative() {
  Pause(true);
  if (restoreBusy_.exchange(true)) return;
  Spawn(
      [](LPVOID p) -> DWORD {
        ULONGLONG end = GetTickCount64() + 5000;
        while (CountInjectedModules() > 0 && GetTickCount64() < end) Sleep(100);
        Health h = CheckHealth();
        Log(kComp, L"restoreNative: %s", h.Describe().c_str());
        if (!h.TaskbarsOk() || h.injectedModules) RestartExplorer(kComp);
        PostMessageW((HWND)p, WM_APP_RESTORE_DONE, 0, 0);
        return 0;
      },
      wnd_);
}

void Controller::EmergencyRestore() {
  if (restoreBusy_.exchange(true)) {
    Log(kComp, L"hotkey ignored: restore already in progress");
    return;
  }
  Log(kComp, L"HOTKEY Ctrl+Alt+Shift+F12 -> emergency restore");
  notice_ = Notice::EmergencyRestore;
  UnloadHooks();
  WriteShellState();  // mode stays as configured; the sentinel + kill switch stop the hooks
  Spawn(
      [](LPVOID p) -> DWORD {
        Beep(1000, 120);
        RestoreResult r = DoRestore(kComp, true, false);
        Beep(r.ok ? 1400 : 400, 200);
        PostMessageW((HWND)p, WM_APP_RESTORE_DONE, 1, 0);
        return 0;
      },
      wnd_);
  for (auto& t : targets_) t.attempted = false, t.injectedAt = 0;
  UpdateTrayIcon();
  NotifyStateSoon();
}

void Controller::Exit() {
  if (exiting_) return;
  exiting_ = true;
  Log(kComp, L"exit: restoring native layout");
  bool wasEnabled = cfg_.enabled;
  cfg_.enabled = false;  // not persisted
  WriteShellState();
  cfg_.enabled = wasEnabled;
  UnloadHooks();
  ULONGLONG end = GetTickCount64() + 3000;
  while (CountInjectedModules() > 0 && GetTickCount64() < end) Sleep(100);
  int left = CountInjectedModules();
  Log(kComp, L"exit: %d TrayTray module(s) still loaded", left);
  if (trayAdded_) {
    NOTIFYICONDATAW nid{sizeof(nid)};
    nid.hWnd = wnd_;
    nid.uID = kTrayUid;
    Shell_NotifyIconW(NIM_DELETE, &nid);
  }
  DestroyWindow(wnd_);
}

// ---------------------------------------------------------------- icons

void Controller::OnIconsChanged() {
  icons_.Rearm();
  auto diff = icons_.Refresh();
  if (cfg_.showAll) ApplyShowAll();
  if (diff.Any()) {
    Log(kComp, L"icons: %zu changed, %zu removed", diff.changed.size(), diff.removed.size());
    NotifyIconsSoon();
  }
}

void Controller::ApplyShowAll() {
  std::set<std::string> skip = acted_;
  for (const auto& id : ledger_.promoted) skip.insert(id);
  auto ids = ShowAllCandidates(icons_.Entries(), skip);
  // Dev/test only: restrict show-all to entries whose exe path contains this text, so runtime tests
  // on the shared machine never touch real icons.
  wchar_t only[MAX_PATH];
  if (GetEnvironmentVariableW(L"TRAYTRAY_SHOWALL_ONLY", only, MAX_PATH) - 1u < MAX_PATH - 1u) {
    std::wstring o = Lower(only);
    std::erase_if(ids, [&](const std::string& id) {
      const IconEntry* e = icons_.Find(id);
      return !e || Lower(e->exe).find(o) == std::wstring::npos;
    });
  }
  if (ids.empty()) return;
  for (const auto& id : ids) {
    acted_.insert(id);
    bool ok = icons_.SetPromoted(id, 1);
    if (ok) ledger_.Add(id);
    const IconEntry* e = icons_.Find(id);
    Log(kComp, L"show-all: promote %S (%s) -> %s", id.c_str(), e ? e->name.c_str() : L"?", ok ? L"ok" : L"FAILED");
  }
  SaveLedger(LedgerPath(), ledger_);
}

void Controller::RefreshSystemIcons() {
  {
    std::lock_guard<std::mutex> lock(sysMu_);
    if (sysIconsAt_ && GetTickCount64() - sysIconsAt_ < 30000) return;
  }
  auto names = QuerySystemIcons(3000);
  std::lock_guard<std::mutex> lock(sysMu_);
  sysIcons_ = std::move(names);
  sysIconsAt_ = GetTickCount64();
}

json::Value Controller::IconsPayload() {
  icons_.RecheckExists();
  std::vector<const IconEntry*> list;
  for (const auto& e : icons_.Entries())
    if (!e.Stale()) list.push_back(&e);
  std::sort(list.begin(), list.end(),
            [](const IconEntry* a, const IconEntry* b) { return _wcsicmp(a->name.c_str(), b->name.c_str()) < 0; });
  json::Value items = json::Value::MakeArray();
  int promoted = 0, hidden = 0, unmanaged = 0;
  for (const IconEntry* e : list) {
    json::Value i = json::Value::MakeObject();
    i["id"] = e->id;
    i["name"] = Utf8(e->name);
    i["exe"] = Utf8(e->exe);
    i["publisher"] = Utf8(e->publisher);
    i["tooltip"] = Utf8(e->tooltip);
    std::string png;
    i["iconPng"] = icons_.ReadSnapshot(e->id, &png) ? Base64(png) : std::string();
    i["state"] = e->State();
    i["manageable"] = true;
    i["reason"] = "";
    (e->promoted == 1 ? promoted : hidden)++;
    items.Push(std::move(i));
  }
  std::vector<std::string> sys;
  {
    std::lock_guard<std::mutex> lock(sysMu_);
    sys = sysIcons_;
  }
  for (size_t n = 0; n < sys.size(); ++n) {
    json::Value i = json::Value::MakeObject();
    std::string first = sys[n].substr(0, sys[n].find_first_of("\r\n"));
    i["id"] = "system:" + std::to_string(n);
    i["name"] = first;
    i["exe"] = "";
    i["publisher"] = "Microsoft Windows";
    i["tooltip"] = sys[n];
    i["iconPng"] = "";
    i["state"] = "promoted";
    i["manageable"] = false;
    i["reason"] = "System icon, managed by Windows";
    ++unmanaged;
    items.Push(std::move(i));
  }
  json::Value v = json::Value::MakeObject();
  v["showAll"] = cfg_.showAll;
  v["counts"]["total"] = (int)items.Size();
  v["counts"]["promoted"] = promoted;
  v["counts"]["hidden"] = hidden;
  v["counts"]["unmanaged"] = unmanaged;
  v["items"] = std::move(items);
  return v;
}

// ---------------------------------------------------------------- IPC

json::Value Controller::SettingsJson() {
  json::Value s = json::Value::MakeObject();
  s["autostart"] = AutostartEnabled();
  s["winAFollowsCursor"] = cfg_.winAFollowsCursor;
  s["taskbarPins"] = cfg_.taskbarPins;
  s["symbolsAllowDownload"] = cfg_.symbolsAllowDownload;
  s["uiLanguage"] = cfg_.uiLanguage;
  return s;
}

json::Value Controller::StateJson() {
  json::Value st = json::Value::MakeObject();
  st["enabled"] = cfg_.enabled;
  // Observed state comes from the explorer hook's status slot (PRD: report actual state). Without a
  // live hook applying the TrayTray layout, Windows shows its native layout: primary tray only.
  auto slots = mem_.ReadSlots();
  DWORD explorer = ShellPid();
  const ShellStatusSlot* ex = nullptr;
  for (const auto& s : slots)
    if ((DWORD)s.pid == explorer && s.host == HostKind::Explorer) ex = &s;
  bool hookLive = ex && (ex->state == HookState::Ok || ex->state == HookState::Degraded);
  bool applied = hookLive && Mode() == ShellMode::Active;
  json::Value mons = json::Value::MakeArray();
  for (size_t i = 0; i < monitors_.size(); ++i) {
    const Monitor& m = monitors_[i];
    bool requested = layout_.monitors[i].effectiveTray;
    bool actual = m.primary ? (applied ? ex->primaryHidden == 0 : explorer != 0)
                            : applied && requested && (ex->featureMask & FeatTrayCopy);
    json::Value o = json::Value::MakeObject();
    o["id"] = m.id;
    o["index"] = m.index;
    o["name"] = Utf8(m.name);
    o["connected"] = true;
    o["primary"] = m.primary;
    o["rect"] = RectJson(m.rect);
    o["dpi"] = (int)m.dpi;
    o["configuredTray"] = layout_.monitors[i].configuredTray;
    o["requestedTray"] = requested;  // what the controller asks the shell for (connected ∩ configured + fallback)
    o["effectiveTray"] = actual;     // what is actually shown
    mons.Push(std::move(o));
  }
  int next = (int)monitors_.size() + 1;
  for (const auto& id : cfg_.trayMonitors) {
    if (std::any_of(monitors_.begin(), monitors_.end(), [&](const Monitor& m) { return m.id == id; })) continue;
    json::Value o = json::Value::MakeObject();
    o["id"] = id;
    o["index"] = next++;
    auto k = std::find_if(cfg_.knownMonitors.begin(), cfg_.knownMonitors.end(),
                          [&](const Config::KnownMonitor& x) { return x.id == id; });
    o["name"] = k != cfg_.knownMonitors.end() ? k->name : std::string();
    o["connected"] = false;
    o["primary"] = false;
    if (k != cfg_.knownMonitors.end() && k->hasRect) o["rect"] = RectJson(RECT{k->rect[0], k->rect[1], k->rect[2], k->rect[3]});
    else o["rect"] = json::Value();
    o["dpi"] = json::Value();
    o["configuredTray"] = true;
    o["requestedTray"] = false;
    o["effectiveTray"] = false;
    mons.Push(std::move(o));
  }
  st["monitors"] = std::move(mons);
  st["hidePrimaryTray"] = cfg_.hidePrimaryTray;

  json::Value eff = json::Value::MakeObject();
  json::Value notes = json::Value::MakeArray();
  if (applied) {
    eff["primaryHidden"] = ex->primaryHidden != 0;
    eff["traysShown"] = (int)ex->traysShown;
    if ((LONG)ex->appliedGeneration != mem_.Current().generation) notes.Push("Shell is applying the latest layout.");
  } else {
    eff["primaryHidden"] = false;
    eff["traysShown"] = explorer ? 1 : 0;
  }
  for (const auto& n : layout_.notes) notes.Push(n);
  if (tripped_) notes.Push("Crash protection is active; the native layout is shown.");
  else if (SentinelExists()) notes.Push("Emergency restore is active; the native layout is shown. Resume to re-enable.");
  else if (!cfg_.enabled) notes.Push("TrayTray is paused; the native layout is shown.");
  else if (!layout_.native && GetFileAttributesW(shellDll_.c_str()) == INVALID_FILE_ATTRIBUTES)
    notes.Push("Shell component (traytray_shell.dll) is missing; the native layout is shown.");
  else if (!layout_.native && !hookLive) notes.Push("Waiting for the shell component to load.");
  eff["notes"] = std::move(notes);
  st["effective"] = std::move(eff);

  json::Value shell = json::Value::MakeArray();
  for (const auto& t : targets_) {
    json::Value o = json::Value::MakeObject();
    o["host"] = t.host == HostKind::Explorer ? "explorer" : t.host == HostKind::Sihost ? "sihost" : "shellhost";
    o["pid"] = (int)t.pid;
    const ShellStatusSlot* slot = nullptr;
    for (const auto& s : slots)
      if ((DWORD)s.pid == t.pid) slot = &s;
    if (slot) {
      const char* name = HookStateName(slot->state);
      o["state"] = !strcmp(name, "starting") ? "degraded" : !strcmp(name, "unloading") ? "absent" : name;
      o["features"] = FeatureNames(slot->featureMask);
      o["reason"] = Utf8(slot->reason);
      o["appliedGeneration"] = (int)slot->appliedGeneration;
    } else {
      o["state"] = "absent";
      o["features"] = json::Value::MakeArray();
      o["reason"] = Utf8(t.lastError);
    }
    shell.Push(std::move(o));
  }
  st["shell"] = std::move(shell);
  st["safety"]["sentinel"] = SentinelExists();
  st["safety"]["breakerTripped"] = tripped_;
  st["mode"] = Mode() == ShellMode::Active ? "active" : "native";
  st["version"] = kVersion;
  return st;
}

std::string Controller::HandleIpcLine(const std::string& line, bool* subscribe) {
  IpcRequest req;
  std::string err;
  if (!ParseRequest(line, &req, &err)) return err;
  if (req.method == "getIcons" || req.method == "subscribe") RefreshSystemIcons();  // child process, off main thread
  IpcCall call{&req};
  SendMessageW(wnd_, WM_APP_IPC, 0, (LPARAM)&call);
  *subscribe = call.subscribe;
  return call.response;
}

json::Value Controller::Dispatch(const IpcRequest& r, std::string* code, std::string* msg) {
  const json::Value& p = r.params;
  auto bad = [&](const char* m) {
    *code = kErrInvalidParams;
    *msg = m;
    return json::Value();
  };
  if (r.method == "getState") return StateJson();
  if (r.method == "subscribe") return json::Value(true);
  if (r.method == "setLayout") {
    const json::Value* mons = p.Find("trayMonitors");
    const json::Value* hide = p.Find("hidePrimaryTray");
    if ((mons && !mons->IsArray()) || (hide && !hide->IsBool()) || (!mons && !hide))
      return bad("expected {trayMonitors: [id], hidePrimaryTray: bool}");
    if (mons) {
      std::vector<std::string> ids;
      for (const auto& v : mons->Items()) {
        if (!v.IsString()) return bad("trayMonitors must contain strings");
        if (std::find(ids.begin(), ids.end(), v.AsString()) == ids.end()) ids.push_back(v.AsString());
      }
      // The current primary is governed only by hidePrimaryTray (contract v1.1).
      for (const auto& m : monitors_)
        if (m.primary) ids.erase(std::remove(ids.begin(), ids.end(), m.id), ids.end());
      cfg_.trayMonitors = ids;
    }
    if (hide) cfg_.hidePrimaryTray = hide->AsBool();
    SaveConfig();
    Log(kComp, L"setLayout: %zu tray monitor(s), hidePrimaryTray=%d", cfg_.trayMonitors.size(), cfg_.hidePrimaryTray);
    RefreshMonitors();
    return StateJson();
  }
  if (r.method == "identifyMonitors") {
    int64_t ms = p.Get("ms").AsInt(3000);
    ShowIdentifyOverlays(monitors_, (unsigned)std::clamp<int64_t>(ms, 500, 30000));
    return json::Value(true);
  }
  if (r.method == "getIcons") return IconsPayload();
  if (r.method == "setIconPromoted") {
    const json::Value& id = p.Get("id");
    const json::Value& pr = p.Get("promoted");
    if (!id.IsString() || !pr.IsBool()) return bad("expected {id: string, promoted: bool}");
    const IconEntry* e = icons_.Find(id.AsString());
    if (!e) return bad("unknown or unmanageable icon id");
    if (!icons_.SetPromoted(id.AsString(), pr.AsBool() ? 1 : 0)) {
      *code = kErrFailed;
      *msg = "registry write failed";
      return json::Value();
    }
    // An explicit user choice: show-all must never revisit it, and restore must not undo it.
    acted_.insert(id.AsString());
    if (ledger_.Contains(id.AsString())) {
      ledger_.Remove(id.AsString());
      SaveLedger(LedgerPath(), ledger_);
    }
    Log(kComp, L"setIconPromoted %S -> %d", id.AsString().c_str(), pr.AsBool());
    icons_.Refresh();
    return IconsPayload();
  }
  if (r.method == "setShowAll") {
    const json::Value& en = p.Get("enabled");
    if (!en.IsBool()) return bad("expected {enabled: bool}");
    cfg_.showAll = en.AsBool();
    SaveConfig();
    Log(kComp, L"setShowAll %d", cfg_.showAll);
    if (cfg_.showAll) ApplyShowAll();
    icons_.Refresh();
    return IconsPayload();
  }
  if (r.method == "restoreIconPreferences") {
    cfg_.showAll = false;
    SaveConfig();
    icons_.Refresh();
    RestorePlan plan = PlanRestore(ledger_, icons_.Entries());
    int restored = 0;
    for (const auto& id : plan.unpromote)
      if (icons_.SetPromoted(id, -1)) ++restored;
    Log(kComp, L"restoreIconPreferences: restored %d, skipped %zu (user changed), gone %zu", restored,
        plan.skipped.size(), plan.gone.size());
    ledger_.promoted.clear();
    acted_.clear();
    SaveLedger(LedgerPath(), ledger_);
    icons_.Refresh();
    json::Value v = IconsPayload();
    v["restored"] = restored;
    v["skipped"] = (int)plan.skipped.size();
    return v;
  }
  if (r.method == "setEnabled") {
    const json::Value& en = p.Get("enabled");
    if (!en.IsBool()) return bad("expected {enabled: bool}");
    if (en.AsBool()) Resume();
    else Pause(true);
    return StateJson();
  }
  if (r.method == "restoreNative") {
    RestoreNative();
    return StateJson();
  }
  if (r.method == "getSettings") return SettingsJson();
  if (r.method == "setSettings") {
    const json::Value* a = p.Find("autostart");
    const json::Value* w = p.Find("winAFollowsCursor");
    const json::Value* pins = p.Find("taskbarPins");
    const json::Value* d = p.Find("symbolsAllowDownload");
    const json::Value* lang = p.Find("uiLanguage");
    if ((a && !a->IsBool()) || (w && !w->IsBool()) || (pins && !(pins->IsString() && IsTaskbarPinsMode(pins->AsString()))) || (d && !d->IsBool()))
      return bad("expected booleans {autostart, winAFollowsCursor, symbolsAllowDownload} and taskbarPins \"off\"|\"shared\"|\"separate\"");
    if (lang && (!lang->IsString() || !IsUiLanguage(lang->AsString())))
      return bad("expected uiLanguage \"system\" or a supported language tag");
    Config next = cfg_;
    if (a) next.autostart = a->AsBool();
    if (w) next.winAFollowsCursor = w->AsBool();
    if (pins) next.taskbarPins = pins->AsString();
    if (d) next.symbolsAllowDownload = d->AsBool();
    if (lang) next.uiLanguage = lang->AsString();
    if (!tt::SaveConfig(ConfigPath(), next)) {
      Log(kComp, L"setSettings: failed to save configuration");
      *code = kErrFailed;
      *msg = "could not save settings";
      return json::Value();
    }
    bool languageChanged = next.uiLanguage != cfg_.uiLanguage;
    cfg_ = std::move(next);
    if (a) SetAutostart(cfg_.autostart);
    WriteShellState();
    if (pins) Evaluate();  // pins may now need (or no longer need) the shell component / sihost.exe
    if (languageChanged) UpdateTrayIcon();
    json::Value s = SettingsJson();
    ipc_.Broadcast(NotificationLine("settingsChanged", s));
    return s;
  }
  if (r.method == "getUpdateStatus") return UpdateJson();
  if (r.method == "checkUpdate") {
    CheckForUpdates(false);
    return UpdateJson();
  }
  if (r.method == "installUpdate") {
    if (upd_.state != "available") {
      *code = kErrFailed;
      *msg = "no update is ready to install; check for updates first";
      return json::Value();
    }
    InstallUpdate(false);
    return UpdateJson();
  }
  *code = kErrMethodNotFound;
  *msg = "unknown method: " + r.method;
  return json::Value();
}

// ---------------------------------------------------------------- updates

json::Value Controller::UpdateJson() const {
  json::Value v = json::Value::MakeObject();
  v["state"] = upd_.state;
  v["current"] = TT_VERSION;
  v["latest"] = upd_.latest;
  v["notesUrl"] = upd_.notesUrl;
  v["progress"] = upd_.progress;
  v["error"] = upd_.error;
  v["detail"] = upd_.detail;
  v["needsElevation"] = upd_.needsElevation;
  return v;
}

bool Controller::UpdateBusy() const {
  return upd_.state == "checking" || upd_.state == "downloading" || upd_.state == "installing";
}

void Controller::CheckForUpdates(bool interactive) {
  if (UpdateBusy()) {
    upd_.interactive |= interactive && upd_.state == "checking";
    return;
  }
  upd_ = UpdateInfo{};
  upd_.state = "checking";
  upd_.interactive = interactive;
  Log(kComp, L"checking for updates (%s)", interactive ? L"tray menu" : L"settings");
  RunUpdateChild(wnd_, WM_APP_UPDATE, U_CHECK, L"--update-check");
  BroadcastUpdate();
}

void Controller::InstallUpdate(bool interactive) {
  if (upd_.state != "available") return;
  upd_.error.clear();
  upd_.detail.clear();
  upd_.interactive = interactive;
  upd_.state = "downloading";
  upd_.progress = 0;
  Log(kComp, L"installing update %S", upd_.latest.c_str());
  RunUpdateChild(wnd_, WM_APP_UPDATE, U_DOWNLOAD,
                 Format(L"--update-download %s \"%s\" \"%s\"", Wide(upd_.latest).c_str(), Wide(upd_.zipUrl).c_str(),
                        Wide(upd_.sumsUrl).c_str()));
  BroadcastUpdate();
}

void Controller::UpdateCheckFailed(const std::string& code, const std::string& detail) {
  Log(kComp, L"update check failed: %S %s", code.c_str(), Wide(detail).c_str());
  bool interactive = upd_.interactive;
  upd_ = UpdateInfo{};
  upd_.state = "error";
  upd_.error = code;
  upd_.detail = detail;
  BroadcastUpdate();
  if (interactive)
    Balloon(L"TrayTray",
            Format(Tr(L"Could not check for updates: %s", L"无法检查更新：%s", L"更新を確認できませんでした：%s",
                      L"No se pudieron buscar actualizaciones: %s", L"Suche nach Updates fehlgeschlagen: %s"),
                   Wide(detail).c_str()));
}

// The update stays offered so the user can retry.
void Controller::UpdateInstallFailed(const std::string& code, const std::string& detail) {
  Log(kComp, L"update install failed: %S %s", code.c_str(), Wide(detail).c_str());
  upd_.state = "available";
  upd_.progress = -1;
  upd_.launching = false;
  upd_.error = code;
  upd_.detail = detail;
  BroadcastUpdate();
  if (upd_.interactive && code != "elevationCancelled")
    Balloon(L"TrayTray",
            Format(Tr(L"The update could not be installed: %s", L"无法安装更新：%s", L"更新をインストールできませんでした：%s",
                      L"No se pudo instalar la actualización: %s", L"Das Update konnte nicht installiert werden: %s"),
                   Wide(detail).c_str()));
}

void Controller::OnUpdateMessage(WPARAM tag, std::string* raw) {
  std::unique_ptr<std::string> line(raw);
  json::Value v;
  bool parsed = line && json::Parse(*line, &v) && v.IsObject();
  if (line && !parsed) return;
  switch (tag) {
    case U_CHECK:
      if (upd_.state != "checking") return;
      if (!line) return UpdateCheckFailed("failed", "the update check ended unexpectedly");
      if (!v.Get("ok").AsBool()) return UpdateCheckFailed(v.Get("error").AsString(), v.Get("detail").AsString());
      upd_.latest = v.Get("latest").AsString();
      upd_.notesUrl = v.Get("notesUrl").AsString();
      upd_.zipUrl = v.Get("zipUrl").AsString();
      upd_.sumsUrl = v.Get("sumsUrl").AsString();
      upd_.state = v.Get("available").AsBool() ? "available" : "upToDate";
      upd_.needsElevation = upd_.state == "available" && !InstallDirWritable();
      Log(kComp, L"update check: latest %S, %S", upd_.latest.c_str(), upd_.state.c_str());
      BroadcastUpdate();
      if (upd_.interactive) {
        upd_.interactive = false;
        if (upd_.state == "available") ShowUpdateDialog();
        else
          Balloon(L"TrayTray",
                  Format(Tr(L"You have the latest version (%S).", L"已是最新版本（%S）。", L"最新バージョンです（%S）。",
                            L"Tienes la versión más reciente (%S).", L"Sie haben die neueste Version (%S)."),
                         TT_VERSION),
                  NIIF_INFO);
      }
      return;
    case U_DOWNLOAD:
      if (upd_.state != "downloading" || upd_.launching) return;
      if (!line) return UpdateInstallFailed("failed", "the download ended unexpectedly");
      if (const json::Value* p = v.Find("progress")) {
        upd_.progress = (int)p->AsInt();
        BroadcastUpdate();
        return;
      }
      if (!v.Get("ok").AsBool()) return UpdateInstallFailed(v.Get("error").AsString(), v.Get("detail").AsString());
      upd_.progress = 100;
      StartUpdater(UpdaterLaunch{upd_.latest, Wide(v.Get("staging").AsString()), Wide(v.Get("zip").AsString()),
                                 v.Get("sha256").AsString()});
      return;
    case U_LAUNCH:
      if (!line || upd_.state != "downloading" || !upd_.launching) return;
      upd_.launching = false;
      if (!v.Get("ok").AsBool()) return UpdateInstallFailed(v.Get("error").AsString(), v.Get("detail").AsString());
      Log(kComp, L"updater started; exiting so it can replace TrayTray");
      upd_.state = "installing";
      BroadcastUpdate();
      SetTimer(wnd_, T_UPDATE_EXIT, 750, nullptr);
      return;
    case U_CHOICE:
      if (v.Get("choice").AsString() == "install") InstallUpdate(true);
      return;
  }
}

// LaunchUpdater may wait on the UAC prompt, so it runs off the UI thread.
void Controller::StartUpdater(UpdaterLaunch launch) {
  upd_.launching = true;
  struct Job {
    HWND wnd;
    UpdaterLaunch launch;
  };
  Spawn(
      [](LPVOID p) -> DWORD {
        std::unique_ptr<Job> job(static_cast<Job*>(p));
        std::string code, detail;
        json::Value r = json::Value::MakeObject();
        r["ok"] = LaunchUpdater(job->launch, &code, &detail);
        r["error"] = code;
        r["detail"] = detail;
        PostMessageW(job->wnd, WM_APP_UPDATE, U_LAUNCH, (LPARAM)new std::string(r.Dump()));
        return 0;
      },
      new Job{wnd_, std::move(launch)});
}

namespace {

std::atomic<bool> g_updateDialogOpen{false};

struct UpdateDialog {
  HWND wnd;
  std::wstring main, content, install, later;
  bool shield;
};

HRESULT CALLBACK UpdateDialogCallback(HWND h, UINT n, WPARAM, LPARAM l, LONG_PTR data) {
  auto* d = reinterpret_cast<UpdateDialog*>(data);
  if (n == TDN_CREATED) {
    if (d->shield) SendMessageW(h, TDM_SET_BUTTON_ELEVATION_REQUIRED_STATE, IDOK, TRUE);
    SetForegroundWindow(h);
  } else if (n == TDN_HYPERLINK_CLICKED) {
    auto url = reinterpret_cast<const wchar_t*>(l);
    if (url && _wcsnicmp(url, L"https://", 8) == 0) ShellExecuteW(h, L"open", url, nullptr, nullptr, SW_SHOWNORMAL);
  }
  return S_OK;
}

}  // namespace

void Controller::ShowUpdateDialog() {
  if (g_updateDialogOpen.exchange(true)) return;
  auto* d = new UpdateDialog{wnd_};
  d->main = Format(Tr(L"TrayTray %S is available", L"TrayTray %S 可用", L"TrayTray %S を利用できます",
                      L"TrayTray %S está disponible", L"TrayTray %S ist verfügbar"),
                   upd_.latest.c_str());
  d->content = Format(Tr(L"You have %S. TrayTray will close, install the update and start again; the taskbar briefly "
                         L"shows its native layout.",
                         L"当前版本为 %S。TrayTray 将关闭、安装更新并重新启动；任务栏会短暂显示原生布局。",
                         L"現在のバージョンは %S です。TrayTray を終了して更新をインストールし、再起動します。その間、タスクバーは一時的に標準の配置になります。",
                         L"Tienes la %S. TrayTray se cerrará, instalará la actualización y se volverá a iniciar; la barra "
                         L"de tareas mostrará brevemente su diseño nativo.",
                         L"Sie haben %S. TrayTray wird beendet, installiert das Update und startet neu; die Taskleiste "
                         L"zeigt kurz ihr natives Layout."),
                      TT_VERSION);
  if (upd_.notesUrl.rfind("https://", 0) == 0)
    d->content += L"\n\n<a href=\"" + Wide(upd_.notesUrl) + L"\">" +
                  Tr(L"Release notes", L"发行说明", L"リリース ノート", L"Notas de la versión", L"Versionshinweise") + L"</a>";
  d->install = Tr(L"Update now", L"立即更新", L"今すぐ更新", L"Actualizar ahora", L"Jetzt aktualisieren");
  d->later = Tr(L"Later", L"稍后", L"後で", L"Más tarde", L"Später");
  d->shield = upd_.needsElevation;
  Spawn(
      [](LPVOID p) -> DWORD {
        std::unique_ptr<UpdateDialog> d(static_cast<UpdateDialog*>(p));
        TASKDIALOG_BUTTON buttons[] = {{IDOK, d->install.c_str()}, {IDCANCEL, d->later.c_str()}};
        TASKDIALOGCONFIG c{sizeof(c)};
        c.dwFlags = TDF_ENABLE_HYPERLINKS | TDF_ALLOW_DIALOG_CANCELLATION;
        c.pszWindowTitle = L"TrayTray";
        c.pszMainIcon = TD_INFORMATION_ICON;
        c.pszMainInstruction = d->main.c_str();
        c.pszContent = d->content.c_str();
        c.pButtons = buttons;
        c.cButtons = ARRAYSIZE(buttons);
        c.nDefaultButton = IDOK;
        c.pfCallback = UpdateDialogCallback;
        c.lpCallbackData = reinterpret_cast<LONG_PTR>(d.get());
        int button = 0;
        HRESULT hr = TaskDialogIndirect(&c, &button, nullptr, nullptr);
        g_updateDialogOpen = false;
        if (SUCCEEDED(hr) && button == IDOK)
          PostMessageW(d->wnd, WM_APP_UPDATE, U_CHOICE, (LPARAM)new std::string("{\"choice\":\"install\"}"));
        return 0;
      },
      d);
}

void Controller::ReportUpdateResult(const json::Value& r) {
  const std::string& result = r.Get("result").AsString();
  std::wstring to = Wide(r.Get("to").AsString()), from = Wide(r.Get("from").AsString());
  std::wstring detail = Wide(r.Get("detail").AsString());
  Log(kComp, L"last update: %S (%s -> %s) %s", result.c_str(), from.c_str(), to.c_str(), detail.c_str());
  if (result == "updated" && to == Wide(TT_VERSION)) {
    Balloon(L"TrayTray",
            Format(Tr(L"TrayTray was updated to %s.", L"TrayTray 已更新到 %s。", L"TrayTray を %s に更新しました。",
                      L"TrayTray se actualizó a la versión %s.", L"TrayTray wurde auf %s aktualisiert."),
                   to.c_str()),
            NIIF_INFO);
  } else if (result == "rolledBack") {
    Balloon(L"TrayTray",
            Format(Tr(L"The update to %s did not start (%s). TrayTray %s was restored.",
                      L"更新到 %s 后无法启动（%s）。已恢复 TrayTray %s。",
                      L"%s への更新後に起動できませんでした（%s）。TrayTray %s に戻しました。",
                      L"La actualización a %s no se inició (%s). Se restauró TrayTray %s.",
                      L"Das Update auf %s ist nicht gestartet (%s). TrayTray %s wurde wiederhergestellt."),
                   to.c_str(), detail.c_str(), from.c_str()));
  } else if (result != "updated") {
    Balloon(L"TrayTray",
            Format(Tr(L"The update to %s failed: %s", L"更新到 %s 失败：%s", L"%s への更新に失敗しました：%s",
                      L"La actualización a %s falló: %s", L"Das Update auf %s ist fehlgeschlagen: %s"),
                   to.c_str(), detail.c_str()));
  }
}

// ---------------------------------------------------------------- tray icon

std::wstring Controller::StatusText() const {
  if (tripped_)
    return Tr(L"TrayTray - stopped by crash protection", L"TrayTray - 已被崩溃保护停止",
              L"TrayTray - クラッシュ保護で停止中", L"TrayTray - detenido por protección",
              L"TrayTray - durch Absturzschutz gestoppt");
  if (SentinelExists())
    return Tr(L"TrayTray - emergency restore active", L"TrayTray - 紧急恢复中",
              L"TrayTray - 緊急復元が有効", L"TrayTray - restauración de emergencia",
              L"TrayTray - Notfallwiederherstellung aktiv");
  if (!cfg_.enabled)
    return Tr(L"TrayTray - paused", L"TrayTray - 已暂停",
              L"TrayTray - 一時停止中", L"TrayTray - en pausa", L"TrayTray - pausiert");
  if (layout_.native)
    return Tr(L"TrayTray - native layout", L"TrayTray - 原生布局",
              L"TrayTray - 標準の配置", L"TrayTray - diseño nativo", L"TrayTray - natives Layout");
  return Tr(L"TrayTray - active", L"TrayTray - 运行中",
            L"TrayTray - 有効", L"TrayTray - activo", L"TrayTray - aktiv");
}

const wchar_t* Controller::NoticeText() const {
  switch (notice_) {
    case Notice::CrashProtection:
      return Tr(L"Crash protection stopped TrayTray: Explorer restarted repeatedly after injection. Native taskbar "
                L"restored. Choose Resume TrayTray to try again.",
                L"崩溃保护已停止 TrayTray：注入后资源管理器反复重启。已回到原生任务栏。选择“继续运行”可重试。",
                L"クラッシュ保護により TrayTray を停止しました：適用後にエクスプローラーが繰り返し再起動されました。標準のタスクバーに戻しました。「TrayTray を再開」で再試行できます。",
                L"La protección contra fallos detuvo TrayTray: el Explorador se reinició repetidamente. Se restauró la barra de tareas nativa. Elige Reanudar TrayTray para reintentar.",
                L"Absturzschutz hat TrayTray gestoppt: Der Explorer wurde wiederholt neu gestartet. Die native Taskleiste wurde wiederhergestellt. Wählen Sie „TrayTray fortsetzen“, um es erneut zu versuchen.");
    case Notice::EmergencyRestore:
      return Tr(L"Emergency restore (Ctrl+Alt+Shift+F12): native taskbar restored. Choose Resume TrayTray to re-enable.",
                L"紧急恢复（Ctrl+Alt+Shift+F12）：已回到原生任务栏。选择“继续运行”可重新启用。",
                L"緊急復元（Ctrl+Alt+Shift+F12）：標準のタスクバーに戻しました。「TrayTray を再開」で再度有効にできます。",
                L"Restauración de emergencia (Ctrl+Alt+Shift+F12): barra de tareas nativa restaurada. Elige Reanudar TrayTray para reactivar.",
                L"Notfallwiederherstellung (Strg+Alt+Umschalt+F12): Native Taskleiste wiederhergestellt. Wählen Sie „TrayTray fortsetzen“ zum Reaktivieren.");
    case Notice::HotkeyUnavailable:
      return Tr(L"The emergency hotkey Ctrl+Alt+Shift+F12 is taken by another app. Use 'traytray.exe --restore'.",
                L"紧急热键 Ctrl+Alt+Shift+F12 已被其他应用占用。请使用“traytray.exe --restore”。",
                L"緊急ホットキー Ctrl+Alt+Shift+F12 は別のアプリが使用中です。'traytray.exe --restore' を使用してください。",
                L"La tecla de emergencia Ctrl+Alt+Shift+F12 está en uso por otra aplicación. Usa 'traytray.exe --restore'.",
                L"Der Notfall-Hotkey Strg+Alt+Umschalt+F12 wird von einer anderen App verwendet. Nutzen Sie 'traytray.exe --restore'.");
    case Notice::None:
      return L"";
  }
  return L"";
}

void Controller::AddTrayIcon() {
  NOTIFYICONDATAW nid{sizeof(nid)};
  nid.hWnd = wnd_;
  nid.uID = kTrayUid;
  nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE | NIF_SHOWTIP;
  nid.uCallbackMessage = WM_APP_TRAY;
  if (!trayIcon_) UpdateTrayIcon();
  nid.hIcon = trayIcon_;
  wcsncpy_s(nid.szTip, StatusText().c_str(), _TRUNCATE);
  Shell_NotifyIconW(NIM_DELETE, &nid);
  trayAdded_ = Shell_NotifyIconW(NIM_ADD, &nid) != FALSE;
  nid.uVersion = NOTIFYICON_VERSION_4;
  Shell_NotifyIconW(NIM_SETVERSION, &nid);
  Log(kComp, L"tray icon %s", trayAdded_ ? L"added" : L"NOT added (no taskbar yet)");
}

void Controller::UpdateTrayIcon() {
  bool healthy = !tripped_ && !SentinelExists() && cfg_.enabled;
  COLORREF color = tripped_ || SentinelExists() ? RGB(214, 110, 0) : !cfg_.enabled ? RGB(120, 120, 120) : RGB(0, 103, 192);
  HMONITOR prim = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
  UINT dpi = 96, dy = 96;
  GetDpiForMonitor(prim, MDT_EFFECTIVE_DPI, &dpi, &dy);
  int size = GetSystemMetricsForDpi(SM_CXSMICON, dpi);
  HICON old = trayIcon_;
  trayIcon_ = healthy ? static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, size, size, LR_DEFAULTCOLOR))
                      : nullptr;
  if (!trayIcon_) trayIcon_ = MakeIcon(size, color);
  if (trayAdded_) {
    NOTIFYICONDATAW nid{sizeof(nid)};
    nid.hWnd = wnd_;
    nid.uID = kTrayUid;
    nid.uFlags = NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.hIcon = trayIcon_;
    wcsncpy_s(nid.szTip, StatusText().c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
  }
  if (old) DestroyIcon(old);
}

void Controller::Balloon(const std::wstring& title, const std::wstring& text, DWORD flags) {
  if (!trayAdded_) return;
  NOTIFYICONDATAW nid{sizeof(nid)};
  nid.hWnd = wnd_;
  nid.uID = kTrayUid;
  nid.uFlags = NIF_INFO;
  nid.dwInfoFlags = flags;
  wcsncpy_s(nid.szInfoTitle, title.c_str(), _TRUNCATE);
  wcsncpy_s(nid.szInfo, text.c_str(), _TRUNCATE);
  Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void Controller::OpenSettings() {
  std::wstring dir = ExeDir();
  for (const wchar_t* rel : {L"\\TrayTray.Settings.exe", L"\\settings\\TrayTray.Settings.exe"}) {
    std::wstring path = dir + rel;
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
    HINSTANCE r = ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    Log(kComp, L"open settings %s -> %s", path.c_str(), (INT_PTR)r > 32 ? L"ok" : L"FAILED");
    return;
  }
  Balloon(L"TrayTray", Tr(L"The settings app (TrayTray.Settings.exe) is not installed next to traytray.exe.",
                          L"traytray.exe 旁边没有安装设置应用（TrayTray.Settings.exe）。",
                          L"設定アプリ（TrayTray.Settings.exe）が traytray.exe の近くにありません。",
                          L"La aplicación de configuración (TrayTray.Settings.exe) no se encuentra junto a traytray.exe.",
                          L"Die Einstellungs-App (TrayTray.Settings.exe) befindet sich nicht neben traytray.exe."));
}

void Controller::ShowMenu(POINT pt) {
  HMENU m = CreatePopupMenu();
  AppendMenuW(m, MF_STRING | MF_GRAYED, 0, StatusText().c_str());
  AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(m, MF_STRING, M_SETTINGS,
              Tr(L"Open settings", L"打开设置", L"設定を開く", L"Abrir configuración", L"Einstellungen öffnen"));
  bool paused = !cfg_.enabled || tripped_ || SentinelExists();
  AppendMenuW(m, MF_STRING, M_TOGGLE,
              paused ? Tr(L"Resume TrayTray", L"继续运行", L"TrayTray を再開", L"Reanudar TrayTray",
                          L"TrayTray fortsetzen")
                     : Tr(L"Pause TrayTray", L"暂停 TrayTray", L"TrayTray を一時停止", L"Pausar TrayTray",
                          L"TrayTray pausieren"));
  AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
  if (upd_.state == "downloading" || upd_.state == "installing") {
    AppendMenuW(m, MF_STRING | MF_GRAYED, M_UPDATE,
                Tr(L"Installing update...", L"正在安装更新...", L"更新をインストールしています...",
                   L"Instalando actualización...", L"Update wird installiert..."));
  } else if (upd_.state == "available") {
    AppendMenuW(m, MF_STRING, M_UPDATE,
                Format(Tr(L"Update to %S...", L"更新到 %S...", L"%S に更新...", L"Actualizar a %S...",
                          L"Auf %S aktualisieren..."),
                       upd_.latest.c_str())
                    .c_str());
  }
  AppendMenuW(m, MF_STRING, M_EXIT, Tr(L"Exit", L"退出", L"終了", L"Salir", L"Beenden"));
  SetMenuDefaultItem(m, M_SETTINGS, FALSE);
  SetForegroundWindow(wnd_);
  UINT cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, 0, wnd_, nullptr);
  DestroyMenu(m);
  PostMessageW(wnd_, WM_NULL, 0, 0);
  switch (cmd) {
    case M_SETTINGS: OpenSettings(); break;
    case M_TOGGLE: paused ? Resume() : Pause(true); break;
    case M_UPDATE:
      if (upd_.state == "available") ShowUpdateDialog();
      break;
    case M_EXIT: Exit(); break;
  }
}

// ---------------------------------------------------------------- window / loop

LRESULT CALLBACK Controller::WndProcThunk(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (g_ctl && g_ctl->wnd_ == h) return g_ctl->WndProc(h, m, w, l);
  return DefWindowProcW(h, m, w, l);
}

LRESULT Controller::WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == taskbarCreated_ && taskbarCreated_) {
    Log(kComp, L"TaskbarCreated");
    AddTrayIcon();
    if (notice_ != Notice::None) Balloon(L"TrayTray", NoticeText());
    Evaluate();
    return 0;
  }
  switch (msg) {
    case WM_APP_TRAY:
      switch (LOWORD(lp)) {
        case WM_CONTEXTMENU: ShowMenu(POINT{GET_X_LPARAM(wp), GET_Y_LPARAM(wp)}); break;  // v4 anchor
        case NIN_SELECT:
        case NIN_KEYSELECT: OpenSettings(); break;
      }
      return 0;
    case WM_APP_IPC: {
      auto* call = reinterpret_cast<IpcCall*>(lp);
      std::string code, m;
      json::Value result = Dispatch(*call->req, &code, &m);
      call->subscribe = call->req->method == "subscribe";
      call->response = code.empty() ? ResultLine(call->req->id, result) : ErrorLine(call->req->id, code, m);
      TrimSoon();
      return 0;
    }
    case WM_APP_INJECT_DONE:
      OnInjectDone(reinterpret_cast<InjectJob*>(lp));
      return 0;
    case WM_APP_RESTORE_DONE:
      restoreBusy_ = false;
      if (wp == 1) Balloon(L"TrayTray", NoticeText());
      UpdateTrayIcon();
      NotifyStateSoon();
      return 0;
    case WM_APP_TRIP_DONE:
      Balloon(Tr(L"TrayTray crash protection", L"TrayTray 崩溃保护", L"TrayTray クラッシュ保護",
                 L"Protección contra fallos de TrayTray", L"TrayTray-Absturzschutz"),
              NoticeText());
      NotifyStateSoon();
      return 0;
    case WM_APP_UPDATE:
      OnUpdateMessage(wp, reinterpret_cast<std::string*>(lp));
      return 0;
    case kMsgClearSentinel:
      Log(kComp, L"--clear-sentinel received: breaker reset, injection re-enabled");
      injectionGate_->Cancel();
      tripped_ = false;
      quickDeaths_.clear();
      notice_ = Notice::None;
      for (auto& t : targets_) t.attempted = false;
      WriteShellState();
      Evaluate();
      UpdateTrayIcon();
      NotifyStateSoon();
      return 0;
    case kMsgSentinelSet:
      UnloadHooks();
      for (auto& t : targets_) t.attempted = false, t.injectedAt = 0;
      UpdateTrayIcon();
      NotifyStateSoon();
      return 0;
    case kMsgOpenSettings:
      OpenSettings();
      return 0;
    case WM_HOTKEY:
      if (wp == kHotkeyId) EmergencyRestore();
      return 0;
    case WM_DISPLAYCHANGE:
    case WM_DEVICECHANGE:
    case WM_DPICHANGED:
      SetTimer(h, T_DISPLAY, 250, nullptr);
      break;
    case WM_SETTINGCHANGE:
      if (wp == SPI_SETWORKAREA) SetTimer(h, T_DISPLAY, 250, nullptr);
      break;
    case WM_TIMER:
      switch (wp) {
        case T_DISPLAY:
          KillTimer(h, T_DISPLAY);
          RefreshMonitors();
          UpdateTrayIcon();
          break;
        case T_POLL: Evaluate(); break;
        case T_EVAL:
          KillTimer(h, T_EVAL);
          Evaluate();
          break;
        case T_NOTIFY_STATE:
          KillTimer(h, T_NOTIFY_STATE);
          ipc_.Broadcast(NotificationLine("stateChanged", StateJson()));
          break;
        case T_NOTIFY_ICONS:
          KillTimer(h, T_NOTIFY_ICONS);
          ipc_.Broadcast(NotificationLine("iconsChanged", IconsPayload()));
          TrimSoon();
          break;
        case T_TRIM:
          KillTimer(h, T_TRIM);
          SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
          break;
        case T_UPDATE_EXIT:
          KillTimer(h, T_UPDATE_EXIT);
          Exit();
          break;
        case T_UPDATE_CLEANUP:
          KillTimer(h, T_UPDATE_CLEANUP);
          if (!UpdateBusy()) CleanupUpdateFiles();
          break;
      }
      return 0;
    case WM_QUERYENDSESSION:
      return TRUE;
    case WM_ENDSESSION:
      if (wp) Exit();
      return 0;
    case WM_CLOSE:
      Exit();
      return 0;
    case WM_DESTROY:
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(h, msg, wp, lp);
}

int Controller::Run() {
  g_ctl = this;
  shellDll_ = opt_.shellDll.empty() ? ExeDir() + L"\\traytray_shell.dll" : opt_.shellDll;

  killSwitch_ = CreateSharedEvent(kKillSwitchName, true);
  injectionActive_ = CreateSharedEvent(kInjectionActiveName, true);
  ResetEvent(injectionActive_);
  if (!mem_.Create()) {
    Log(kComp, L"ERROR: shared memory setup failed: %u", GetLastError());
    return 1;
  }
  StartImeServer();
  if (!LoadConfig(ConfigPath(), &cfg_)) Log(kComp, L"no config at %s; defaults (native layout)", ConfigPath().c_str());
  LoadLedger(LedgerPath(), &ledger_);
  for (const auto& id : ledger_.promoted) acted_.insert(id);

  HINSTANCE inst = GetModuleHandleW(nullptr);
  WNDCLASSW wc{};
  wc.lpfnWndProc = WndProcThunk;
  wc.hInstance = inst;
  wc.lpszClassName = kControllerWindowClass;
  RegisterClassW(&wc);
  // Hidden top-level (not message-only) window: receives TaskbarCreated and display broadcasts.
  wnd_ = CreateWindowExW(WS_EX_TOOLWINDOW, kControllerWindowClass, L"TrayTray", WS_POPUP, 0, 0, 0, 0, nullptr,
                         nullptr, inst, nullptr);
  if (!wnd_) return 1;
  taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
  ChangeWindowMessageFilterEx(wnd_, taskbarCreated_, MSGFLT_ALLOW, nullptr);
  ChangeWindowMessageFilterEx(wnd_, kMsgClearSentinel, MSGFLT_ALLOW, nullptr);
  ChangeWindowMessageFilterEx(wnd_, kMsgSentinelSet, MSGFLT_ALLOW, nullptr);
  ChangeWindowMessageFilterEx(wnd_, kMsgOpenSettings, MSGFLT_ALLOW, nullptr);

  if (!RegisterHotKey(wnd_, kHotkeyId, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, VK_F12)) {
    Log(kComp, L"WARNING: RegisterHotKey(Ctrl+Alt+Shift+F12) failed: %u; use traytray.exe --restore", GetLastError());
    notice_ = Notice::HotkeyUnavailable;
  }

  if (!icons_.Open()) Log(kComp, L"WARNING: cannot open HKCU\\%s", kNotifyIconSettingsKey);
  icons_.Refresh();
  if (cfg_.showAll) ApplyShowAll();

  Log(kComp, L"controller %S started (pid %u, elevated=%d, sentinel=%s, enabled=%d, shell dll=%s%s)", kVersion,
      GetCurrentProcessId(), IsElevated(), SentinelExists() ? L"present" : L"absent", cfg_.enabled, shellDll_.c_str(),
      GetFileAttributesW(shellDll_.c_str()) == INVALID_FILE_ATTRIBUTES ? L" [missing]" : L"");

  RefreshMonitors();  // writes ShellState + Evaluate()
  AddTrayIcon();
  if (notice_ != Notice::None) Balloon(L"TrayTray", NoticeText());
  json::Value lastUpdate;
  if (TakeUpdateResult(&lastUpdate)) ReportUpdateResult(lastUpdate);
  SetTimer(wnd_, T_UPDATE_CLEANUP, 60000, nullptr);  // the updater copy that started us has exited by then
  ipc_.Start([this](const std::string& line, bool* sub) { return HandleIpcLine(line, sub); });
  TrimSoon();

  MSG m;
  for (;;) {
    std::vector<HANDLE> waits = {icons_.Event(), mem_.StatusEvent()};
    for (const auto& t : targets_) waits.push_back(t.proc);
    DWORD r = MsgWaitForMultipleObjectsEx((DWORD)waits.size(), waits.data(), INFINITE, QS_ALLINPUT,
                                          MWMO_INPUTAVAILABLE);
    if (r == WAIT_OBJECT_0) {
      OnIconsChanged();
    } else if (r == WAIT_OBJECT_0 + 1) {
      NotifyStateSoon();
    } else if (r > WAIT_OBJECT_0 + 1 && r < WAIT_OBJECT_0 + waits.size()) {
      OnTargetExit(r - WAIT_OBJECT_0 - 2);
    } else if (r == WAIT_OBJECT_0 + waits.size()) {
      bool quit = false;
      while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
        if (m.message == WM_QUIT) quit = true;
        TranslateMessage(&m);
        DispatchMessageW(&m);
      }
      if (quit) break;
    } else if (r == WAIT_FAILED) {
      Log(kComp, L"wait failed: %u", GetLastError());
      Sleep(100);
    }
  }
  ipc_.Stop();
  for (auto& t : targets_) CloseHandle(t.proc);
  if (trayIcon_) DestroyIcon(trayIcon_);
  Log(kComp, L"controller exited");
  return 0;
}

int RunController(const ControllerOptions& opt) {
  Controller c(opt);
  return c.Run();
}

}  // namespace tt
