// TrayTray: pinned apps on secondary taskbars. Port of the Windhawk mod "Independent taskbar per monitor" v1.7.2 by
// 2ndSky95 (MIT, pristine copy in third_party/taskbar-independent-per-monitor). Local changes are marked TRAYTRAY;
// everything else keeps upstream's logic and comments.
//
// Windows 11 shows pinned apps on secondary taskbars only in the "All taskbars" mode (MMTaskbarMode = 0), which also
// repeats every window button on every taskbar. While the feature is on, taskbar.dll is told that the value is 0
// (RegGetValueW, reads from taskbar.dll only, nothing is written), so Windows creates every button on every taskbar,
// and the mod filters them:
//   window buttons follow the user's real MMTaskbarMode (2: own monitor only, 1: the primary shows all, 0: all)
//   pins: TaskbarPins::Shared = every pin on every taskbar; TaskbarPins::Separate = each taskbar has its own pins
//   (pinning applies to the taskbar it was done on, pins without an assigned taskbar stay on the primary).
//
// TRAYTRAY: kept from upstream: the window filter, per-taskbar pins (jump list, pin events, pin-list hooks in
// sihost.exe and Explorer), the button order per taskbar, dragging a pin to another taskbar, the label fix and
// "clicking the pin of a running app brings it to the front". Removed: Windows 10, animations, per-taskbar shortcut
// copies ("Properties"), moving launched windows to the clicked monitor, the "always on all taskbars" list and the
// workarounds for the "Disable grouping on the taskbar" mod. Settings come from Local\TrayTray.ShellState
// (shell.cpp calls PinsSetMode / PinListSetMode); mod storage is HKCU\Software\TrayTray\TaskbarPins.
#include "windhawk_utils.h"
#include "symbol_list.h"
#include "tt_shell.h"

#include <windows.h>
#include <intrin.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <propsys.h>
#include <appmodel.h>
#include <uiautomation.h>

#include <algorithm>
#include <atomic>
#include <climits>
#include <cwchar>
#include <cwctype>
#include <list>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#undef GetCurrentTime  // macro from windows.h collides with WinRT
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/base.h>

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace {

using tt::shell::LastSymbolProblem;
using tt::shell::NoteSymbolProblem;

// ---------- TRAYTRAY: feature state
// g_unloading is upstream's teardown flag; here it is also "feature off": every hook passes straight through then.
std::atomic<bool> g_unloading{true};
std::atomic<bool> g_available{false};          // explorer hooks resolved and queued
std::atomic<bool> g_separateAvailable{false};  // the pin-event / jump list hooks too
std::atomic<bool> g_pinListHooked{false};      // twinui.pcshell.dll pin list (this process)
std::atomic<bool> g_taskbarViewHooked{false};  // Taskbar.View.dll (drag, label fix)
std::atomic<uint32_t> g_mode{0};               // requested tt::TaskbarPins
std::atomic<DWORD> g_realMode{0};              // the user's real MMTaskbarMode, as last read by taskbar.dll
std::atomic<int> g_reportedAppsMode{-1};       // -1: report 0 while on. Otherwise the value to report (turning off)
std::atomic<bool> g_stopping{false};           // DLL shutdown: worker threads end
bool g_isExplorer = false;
std::mutex g_problemMx;
std::wstring g_problem;  // why the feature is unavailable

void SetProblem(const std::wstring& text) {
    std::lock_guard<std::mutex> l(g_problemMx);
    g_problem = text;
}

// ---------- TRAYTRAY: mod storage (Windhawk's Wh_Get/Set/DeleteValue) in HKCU\Software\TrayTray\TaskbarPins

const wchar_t kStoreKey[] = L"Software\\TrayTray\\TaskbarPins";

void Wh_GetStringValue(const wchar_t* name, wchar_t* buf, size_t len) {
    if (!len) return;
    buf[0] = 0;
    DWORD cb = (DWORD)(len * sizeof(wchar_t));
    if (RegGetValueW(HKEY_CURRENT_USER, kStoreKey, name, RRF_RT_REG_SZ, nullptr, buf, &cb) != ERROR_SUCCESS) buf[0] = 0;
}

void Wh_SetStringValue(const wchar_t* name, const wchar_t* value) {
    HKEY k = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kStoreKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS) return;
    RegSetValueExW(k, name, 0, REG_SZ, (const BYTE*)value, (DWORD)((wcslen(value) + 1) * sizeof(wchar_t)));
    RegCloseKey(k);
}

void Wh_DeleteValue(const wchar_t* name) { RegDeleteKeyValueW(HKEY_CURRENT_USER, kStoreKey, name); }

struct PinRule {
    std::wstring app;  // lowercase
    unsigned mask;     // Bit 0 = Monitor 1, Bit 1 = Monitor 2, ...
};

// TRAYTRAY: upstream's settings. Fixed: pins without a rule on the primary taskbar only, bring running apps to the
// front (any monitor), no animation. pinsEverywhere follows the mode, windowMode the real MMTaskbarMode.
struct {
    std::atomic<bool> pinsEverywhere{true};  // every pin on every taskbar (no per-taskbar pins)
    std::vector<PinRule> rules;
} g_s;
constexpr bool kPinsOnAll = false;  // unassigned pins: primary taskbar only

static std::mutex g_rulesMx;

// 0 = own monitor only, 1 = primary shows all, 2 = all taskbars
static int WindowMode() {
    DWORD m = g_realMode.load();
    return m == 2 ? 0 : m == 1 ? 1 : 2;
}

// ---------- Callable taskbar functions (resolved only, not hooked)

static PCWSTR (*pGroupGetAppID)(void*);
static DWORD (*pGroupGetFlags)(void*);
static PCIDLIST_ABSOLUTE (*pGroupGetShortcutIDList)(void*);
static HRESULT (*pGroupUpdateFlags)(void*, DWORD, DWORD);
static HWND (*pItemGetWindow)(void*);   // CWindowTaskItem::GetWindow (resolved only)
static void* pWindowItemVft = nullptr;  // class identity of CWindowTaskItem
static HWND (*pImmersiveItemGetWindow)(void*);  // CImmersiveTaskItem::GetWindow (resolved only)
static void* pImmersiveItemVft = nullptr;       // class identity of CImmersiveTaskItem
static HRESULT (*pGroupItemFromWindow)(void*, HWND, void**) = nullptr;  // CTaskGroup::GetItemFromWindow

// ---------- Helpers

static std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

// ---------- Monitor numbers

static BOOL CALLBACK MonEnum(HMONITOR m, HDC, LPRECT r, LPARAM lp) {
    auto* v = (std::vector<std::pair<LONG, HMONITOR>>*)lp;
    v->push_back({r->left, m});
    return TRUE;
}

// Taskbar number (1..kMaxMon) per physical monitor, kept in "monitorSlots" so that pins stay on
// their monitor when the layout changes. First run: numbered from left to right. When all
// numbers are taken, the monitor that has been disconnected longest gives up its number.
constexpr int kMaxMon = 32;
struct MonSlot {
    int n;
    unsigned seq;  // last seen (higher = more recent)
};
static std::mutex g_slotMx;
static std::map<std::wstring, MonSlot> g_slots;
static std::set<std::wstring> g_connected;  // monitors connected at the last check
static unsigned g_slotSeq = 0;
static bool g_slotsLoaded = false;
static std::map<HMONITOR, std::pair<RECT, int>> g_slotCache;
static DWORD g_slotCacheTick = 0;

static std::wstring MonitorId(HMONITOR m) {
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(m, &mi)) return L"";
    DISPLAY_DEVICEW dd{.cb = sizeof(dd)};
    if (EnumDisplayDevicesW(mi.szDevice, 0, &dd, EDD_GET_DEVICE_INTERFACE_NAME) && dd.DeviceID[0]) return Lower(dd.DeviceID);
    return Lower(mi.szDevice);
}

// "id|number|seq;..."
static void LoadSlots() {
    std::vector<wchar_t> buf(16384);
    Wh_GetStringValue(L"monitorSlots", buf.data(), buf.size());
    std::wstring s = buf.data();
    for (size_t pos = 0; pos < s.size();) {
        size_t end = s.find(L';', pos);
        if (end == std::wstring::npos) end = s.size();
        std::wstring e = s.substr(pos, end - pos);
        pos = end + 1;
        size_t b2 = e.rfind(L'|');
        if (b2 == std::wstring::npos || b2 == 0) continue;
        size_t b1 = e.rfind(L'|', b2 - 1);
        if (b1 == std::wstring::npos) continue;
        int n = _wtoi(e.c_str() + b1 + 1);
        unsigned seq = wcstoul(e.c_str() + b2 + 1, nullptr, 10);
        if (n < 1 || n > kMaxMon) continue;
        g_slots[e.substr(0, b1)] = {n, seq};
        g_slotSeq = std::max(g_slotSeq, seq + 1);
    }
}

static std::set<std::wstring> ConnectedIds() {
    std::vector<std::pair<LONG, HMONITOR>> v;
    EnumDisplayMonitors(nullptr, nullptr, MonEnum, (LPARAM)&v);
    std::set<std::wstring> r;
    for (auto& [x, hm] : v) r.insert(MonitorId(hm));
    return r;
}

static void TouchSlots(const std::set<std::wstring>& connected) {
    for (auto& id : connected) {
        auto i = g_slots.find(id);
        if (i != g_slots.end()) i->second.seq = g_slotSeq++;
    }
}

static void SaveSlots() {
    std::wstring out;
    for (auto& [id, s] : g_slots) out += id + L"|" + std::to_wstring(s.n) + L"|" + std::to_wstring(s.seq) + L";";
    Wh_SetStringValue(L"monitorSlots", out.c_str());
}

// Monitors connected or disconnected since the last check: both count as seen now
static void UpdateConnected() {
    std::set<std::wstring> cur = ConnectedIds();
    if (cur == g_connected) return;
    TouchSlots(g_connected);
    TouchSlots(cur);
    g_connected = std::move(cur);
    SaveSlots();
}

static void ForgetMonitor(int n);
static void ForgetMonitorLater(int n);

static int MonNumberLocked(HMONITOR m, const MONITORINFO& mi, std::vector<int>& freed) {
    DWORD now = GetTickCount();
    if (!g_slotsLoaded) {
        g_slotsLoaded = true;
        LoadSlots();
    }
    if (now - g_slotCacheTick > 2000) {
        g_slotCache.clear();
        g_slotCacheTick = now;
        UpdateConnected();
    }
    auto c = g_slotCache.find(m);
    if (c != g_slotCache.end() && EqualRect(&c->second.first, &mi.rcMonitor)) return c->second.second;

    std::wstring id = MonitorId(m);
    auto it = id.empty() ? g_slots.end() : g_slots.find(id);
    if (!id.empty() && it == g_slots.end()) {
        std::vector<std::pair<LONG, HMONITOR>> v;
        EnumDisplayMonitors(nullptr, nullptr, MonEnum, (LPARAM)&v);
        std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first < b.first; });
        UpdateConnected();
        for (auto& [x, hm] : v) {  // new monitors get the lowest free numbers, left to right
            std::wstring vid = MonitorId(hm);
            if (vid.empty() || g_slots.count(vid)) continue;
            std::set<int> used;
            for (auto& [k, s] : g_slots) used.insert(s.n);
            int n = 1;
            while (n <= kMaxMon && used.count(n)) n++;
            if (n > kMaxMon) {
                auto old = g_slots.end();
                for (auto i = g_slots.begin(); i != g_slots.end(); ++i) {
                    if (!g_connected.count(i->first) && (old == g_slots.end() || i->second.seq < old->second.seq)) old = i;
                }
                if (old == g_slots.end()) break;
                n = old->second.n;
                g_slots.erase(old);
                freed.push_back(n);
            }
            g_slots[vid] = {n, g_slotSeq++};
        }
        SaveSlots();
        it = g_slots.find(id);
    }
    int n = it != g_slots.end() ? it->second.n : 0;
    g_slotCache[m] = {mi.rcMonitor, n};  // also a miss, so it isn't retried on every call
    return n;
}

static int MonNumber(HMONITOR m) {
    if (!m) return 0;
    MONITORINFO mi{.cbSize = sizeof(mi)};
    if (!GetMonitorInfoW(m, &mi)) return 0;
    std::vector<int> freed;
    int n;
    {
        std::lock_guard<std::mutex> l(g_slotMx);
        n = MonNumberLocked(m, mi, freed);
    }
    // Callers may hold locks (e.g. the button order): forget the freed numbers later on the taskbar thread
    for (int f : freed) ForgetMonitorLater(f);
    return n;
}

static bool MonIsPrimary(HMONITOR m) {
    MONITORINFO mi{.cbSize = sizeof(mi)};
    return m && GetMonitorInfoW(m, &mi) && (mi.dwFlags & MONITORINFOF_PRIMARY);
}

static bool InMask(unsigned mask, int mon) { return mon >= 1 && mon <= kMaxMon && (mask & (1u << (mon - 1))); }

// "Disable grouping on the taskbar" (taskbar-grouping) gives window groups their own app ID:
// the original app ID + "~Wh~" + type letter + 8 hex digits. Length of the app ID without it.
static size_t BaseAppIdLen(PCWSTR id) {
    size_t n = wcslen(id);
    if (n <= 13) return n;
    PCWSTR s = id + n - 13;
    if (s[0] != L'~' || s[1] != L'W' || s[2] != L'h' || s[3] != L'~') return n;
    for (int i = 5; i < 13; i++) {
        wchar_t c = s[i];
        if (!((c >= L'0' && c <= L'9') || (c >= L'A' && c <= L'F'))) return n;
    }
    return n - 13;
}

// 0 = no rule (default Windows behavior), otherwise a monitor bit mask
static unsigned AssignedMonitor(void* g) {
    if (!g || !pGroupGetFlags || !pGroupGetAppID) return 0;
    if (!(pGroupGetFlags(g) & 0x1)) return 0;  // not pinned
    PCWSTR id = pGroupGetAppID(g);
    if (!id) return 0;
    std::wstring lid = Lower(std::wstring(id, BaseAppIdLen(id)));
    std::lock_guard<std::mutex> l(g_rulesMx);
    for (auto& r : g_s.rules) {
        if (r.app == lid) return r.mask;
    }
    return 0;
}

static std::wstring ProcPath(DWORD pid) {
    std::wstring r;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (h) {
        wchar_t p[MAX_PATH * 2];
        DWORD len = ARRAYSIZE(p);
        if (QueryFullProcessImageNameW(h, 0, p, &len)) r.assign(p, len);
        CloseHandle(h);
    }
    return Lower(r);
}

static const PROPERTYKEY kAumid = {{0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}}, 5};

// App ID (System.AppUserModel.ID) from a property store
static std::wstring StoreAppId(IPropertyStore* ps) {
    std::wstring r;
    PROPVARIANT pv;
    PropVariantInit(&pv);
    if (ps && SUCCEEDED(ps->GetValue(kAumid, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) r = pv.pwszVal;
    PropVariantClear(&pv);
    return r;
}

static std::wstring WindowAppId(HWND h) {
    winrt::com_ptr<IPropertyStore> ps;
    if (FAILED(SHGetPropertyStoreForWindow(h, IID_PPV_ARGS(ps.put())))) return L"";
    return StoreAppId(ps.get());
}

static std::wstring PidlAppId(PCIDLIST_ABSOLUTE pidl) {
    winrt::com_ptr<IPropertyStore> ps;
    if (!pidl || FAILED(SHGetPropertyStoreFromIDList(pidl, GPS_DEFAULT, IID_PPV_ARGS(ps.put())))) return L"";
    return StoreAppId(ps.get());
}

// Shortcut file, loaded read-only (nullptr if that fails)
static winrt::com_ptr<IShellLinkW> LoadLink(const std::wstring& path) {
    winrt::com_ptr<IShellLinkW> sl;
    winrt::com_ptr<IPersistFile> pf;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(sl.put()))) ||
        FAILED(sl->QueryInterface(IID_PPV_ARGS(pf.put()))) || FAILED(pf->Load(path.c_str(), STGM_READ))) {
        return nullptr;
    }
    return sl;
}

// App ID of a packaged app (e.g. Windows Notepad) via its process
static std::wstring PackageAppId(HWND h) {
    std::wstring r;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (!pid) return r;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return r;
    wchar_t buf[512];
    UINT32 len = ARRAYSIZE(buf);
    if (GetApplicationUserModelId(p, &len, buf) == ERROR_SUCCESS) r = buf;
    CloseHandle(p);
    return r;
}

struct Target {
    std::wstring exactPath;  // lowercase, full path
    std::wstring name;       // file name only (Squirrel/Update.exe cases)
    std::wstring dirPrefix;  // folder the EXE must be located in
    bool hasArgs = false;    // shortcut with its own launch arguments (e.g. steam://open/friends)
};

static std::wstring FileName(const std::wstring& p) {
    size_t i = p.find_last_of(L"\\/");
    return i == std::wstring::npos ? p : p.substr(i + 1);
}

static std::wstring DirOf(const std::wstring& p) {
    size_t i = p.find_last_of(L"\\/");
    return i == std::wstring::npos ? L"" : p.substr(0, i + 1);
}

static void ResolveTarget(const std::wstring& path, Target& t) {
    std::wstring lp = Lower(path);
    if (lp.size() < 4 || lp.substr(lp.size() - 4) != L".lnk") {
        t.exactPath = lp;
        return;
    }
    auto sl = LoadLink(path);
    if (!sl) return;
    wchar_t raw[MAX_PATH] = {}, exp[MAX_PATH * 2] = {}, args[1024] = {};
    sl->GetPath(raw, MAX_PATH, nullptr, SLGP_RAWPATH);
    ExpandEnvironmentStringsW(raw, exp, ARRAYSIZE(exp));
    sl->GetArguments(args, ARRAYSIZE(args));
    std::wstring target = Lower(exp);
    std::wstring a = args;
    size_t k = a.find(L"--processStart ");
    if (FileName(target) == L"update.exe" && k != std::wstring::npos) {
        std::wstring rest = a.substr(k + 15);
        if (!rest.empty() && rest[0] == L'"') {
            rest = rest.substr(1);
            rest = rest.substr(0, rest.find(L'"'));
        } else {
            rest = rest.substr(0, rest.find(L' '));
        }
        t.name = Lower(rest);
        t.dirPrefix = DirOf(target);
    } else {
        t.exactPath = target;
        t.hasArgs = args[0] != 0;
    }
}

struct FindCtx {
    void* group = nullptr;  // taskbar group: knows its own windows
    std::wstring appId;
    Target tgt;
    std::map<DWORD, std::wstring> pidPath;
    HWND visible = nullptr;
};

static bool PathMatches(FindCtx* c, DWORD pid) {
    auto it = c->pidPath.find(pid);
    if (it == c->pidPath.end()) it = c->pidPath.emplace(pid, ProcPath(pid)).first;
    const std::wstring& p = it->second;
    if (p.empty()) return false;
    if (!c->tgt.exactPath.empty() && p == c->tgt.exactPath) return true;
    if (!c->tgt.name.empty() && FileName(p) == c->tgt.name && p.compare(0, c->tgt.dirPrefix.size(), c->tgt.dirPrefix) == 0) {
        return true;
    }
    return false;
}

// Monitor of a window. Windows parks minimized windows (and apps park hidden ones) at -32000,-32000:
// "nearest" would then be the leftmost monitor, so a parked window keeps the monitor it was last seen on.
// Only tracked windows (those with a taskbar button) are remembered; they are forgotten once the window
// is destroyed (UntrackWindow/ReleaseWindows). The cache is a LRU list: above kLastMonMax the entries of windows that no
// longer exist go first, then the least recently used ones. The mutex is a leaf lock: no other lock is
// taken while it is held (IsWindow doesn't block), so it's safe to call with g_mx held or not.
static const size_t kLastMonMax = 2000, kLastMonKeep = 1800;
static std::mutex g_lastMonMx;
static std::list<HWND> g_lastMonLru;  // most recently used first
static std::map<HWND, std::pair<HMONITOR, std::list<HWND>::iterator>> g_lastMon;

static void LastMonSet(HWND h, HMONITOR m) {
    std::lock_guard<std::mutex> l(g_lastMonMx);
    auto it = g_lastMon.find(h);
    if (it != g_lastMon.end()) {
        it->second.first = m;
        g_lastMonLru.splice(g_lastMonLru.begin(), g_lastMonLru, it->second.second);
        return;
    }
    g_lastMonLru.push_front(h);
    g_lastMon.emplace(h, std::make_pair(m, g_lastMonLru.begin()));
    if (g_lastMon.size() <= kLastMonMax) return;
    for (auto e = g_lastMon.begin(); e != g_lastMon.end();) {
        if (IsWindow(e->first)) {
            ++e;
        } else {
            g_lastMonLru.erase(e->second.second);
            e = g_lastMon.erase(e);
        }
    }
    if (g_lastMon.size() <= kLastMonMax) return;
    while (g_lastMon.size() > kLastMonKeep) {  // all alive: drop the least recently used
        g_lastMon.erase(g_lastMonLru.back());
        g_lastMonLru.pop_back();
    }
}

static HMONITOR LastMonGet(HWND h) {
    std::lock_guard<std::mutex> l(g_lastMonMx);
    auto it = g_lastMon.find(h);
    if (it == g_lastMon.end()) return nullptr;
    g_lastMonLru.splice(g_lastMonLru.begin(), g_lastMonLru, it->second.second);
    return it->second.first;
}

static void LastMonForget(HWND h) {
    std::lock_guard<std::mutex> l(g_lastMonMx);
    auto it = g_lastMon.find(h);
    if (it == g_lastMon.end()) return;
    g_lastMonLru.erase(it->second.second);
    g_lastMon.erase(it);
}

static void LastMonClear() {
    std::lock_guard<std::mutex> l(g_lastMonMx);
    g_lastMon.clear();
    g_lastMonLru.clear();
}

// remember: the window is tracked, so its monitor is stored for later (see above)
static HMONITOR WinMonitor(HWND h, bool remember = false) {
    if (!h) return nullptr;
    // Touches a monitor, or minimized (then its restore rectangle counts)
    HMONITOR m = MonitorFromWindow(h, MONITOR_DEFAULTTONULL);
    if (m) {
        if (remember) LastMonSet(h, m);
        return m;
    }
    RECT r;
    if (GetWindowRect(h, &r) && (r.left <= -30000 || r.top <= -30000)) {
        HMONITOR last = LastMonGet(h);
        MONITORINFO mi{.cbSize = sizeof(mi)};
        if (last && GetMonitorInfoW(last, &mi)) return last;  // still connected
        return MonitorFromWindow(h, MONITOR_DEFAULTTOPRIMARY);
    }
    return MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
}

static BOOL CALLBACK EnumProc(HWND h, LPARAM lp) {
    auto* c = (FindCtx*)lp;
    // Only visible windows: hidden ones (e.g. of tray apps) are left to the app itself, a normal
    // launch of a single-instance app shows them
    if (c->visible || !IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
    LONG ex = GetWindowLongW(h, GWL_EXSTYLE);
    LONG st = GetWindowLongW(h, GWL_STYLE);
    if (ex & WS_EX_TOOLWINDOW) return TRUE;
    if ((st & WS_CAPTION) != WS_CAPTION) return TRUE;
    if (GetWindowTextLengthW(h) == 0) return TRUE;

    bool match = false;
    // 1. ask the group itself (reliable, also for packaged apps such as Notepad)
    if (c->group && pGroupItemFromWindow) {
        void* item = nullptr;
        if (SUCCEEDED(pGroupItemFromWindow(c->group, h, &item)) && item) {
            ((IUnknown*)item)->Release();
            match = true;
        }
    }
    // 2. app ID of the window or of the packaged app
    if (!match && !c->appId.empty()) {
        std::wstring w = WindowAppId(h);
        if (w.empty()) w = PackageAppId(h);
        if (!w.empty() && _wcsicmp(w.c_str(), c->appId.c_str()) == 0) match = true;
    }
    if (!match && (!c->tgt.exactPath.empty() || !c->tgt.name.empty())) {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        match = PathMatches(c, pid);
    }
    if (match) c->visible = h;
    return TRUE;
}

static bool TryActivateExisting(void* g) {
    FindCtx ctx;
    ctx.group = g;
    PCWSTR id = pGroupGetAppID ? pGroupGetAppID(g) : nullptr;
    if (id) ctx.appId = id;

    PCIDLIST_ABSOLUTE pidl = pGroupGetShortcutIDList ? pGroupGetShortcutIDList(g) : nullptr;
    wchar_t path[MAX_PATH] = {};
    if (pidl && SHGetPathFromIDListW(pidl, path)) ResolveTarget(path, ctx.tgt);

    // Pin with its own launch command: always launch normally (the command should run)
    if (ctx.tgt.hasArgs) {
        Wh_Log(L"  Pin has launch arguments - launching normally");
        return false;
    }
    EnumWindows(EnumProc, (LPARAM)&ctx);
    HWND h = ctx.visible;
    Wh_Log(L"  Search: app=%ls lnk=%ls exe=%ls name=%ls -> window=%p", ctx.appId.c_str(), path, ctx.tgt.exactPath.c_str(),
           ctx.tgt.name.c_str(), (void*)h);
    if (!h) return false;

    if (IsIconic(h)) ShowWindowAsync(h, SW_RESTORE);
    if (!SetForegroundWindow(h)) SwitchToThisWindow(h, TRUE);
    Wh_Log(L"  -> brought existing window %p to the front", (void*)h);
    return true;
}

// ---------- Hooks
// Windows runs in the "All taskbars" mode (MMTaskbarMode=0) and creates every button on
// every taskbar. The mod only filters:
//  - window buttons: only on the taskbar of the monitor the window is on
//  - pins with a rule: only on the chosen monitors; pins without a rule: primary taskbar only

using TaskCreated_t = HRESULT (*)(void*, void*, void*);
static TaskCreated_t TaskCreated_orig;
using MonSelf_t = HMONITOR (*)(void*);
static MonSelf_t GetMonitor_orig;
using TaskCreatedInt_t = HRESULT (*)(void*, void*, void*, int);
static TaskCreatedInt_t TaskCreatedInt_orig;
static TaskCreated_t TaskIncl_orig;
static TaskCreated_t TaskDestroyed_orig;  // TRAYTRAY: Windows 11 signature (no flags parameter)

static std::mutex g_mx;
static std::set<void*> g_bars;  // tl pointers of all taskbars
// Windows with a taskbar button, by window handle. The group is held with a reference so it
// stays valid; the task item itself is fetched from the group when it's needed (GroupItem).
struct WinInfo {
    void* g = nullptr;
    HMONITOR mon = nullptr;   // last known monitor
    std::set<HMONITOR> bars;  // taskbars (by monitor) the button is on
    bool frame = false;       // UWP frame window (ApplicationFrameWindow)
};
static std::map<HWND, WinInfo> g_wins;
// Message window on the taskbar thread. The timers belong to this thread and must be removed
// there too - otherwise Windows calls the timer procedures in the unloaded DLL (crash).
static HWND g_msgWnd = nullptr;
static bool g_msgWndFailed = false;  // creating it failed, don't retry on every call
static bool g_msgClassRegistered = false;
static DWORD g_initTick = 0;  // when the feature was turned on
// TRAYTRAY: fixed name: sihost.exe finds Explorer's window by it (FindWindowEx(HWND_MESSAGE)).
static const wchar_t kMsgClass[] = L"TrayTrayTaskbarPinsMsg";
static const UINT kMsgCleanup = WM_APP + 0x51;
static const UINT kMsgSync = WM_APP + 0x52;    // posted: re-apply all pins on the taskbar thread
static const UINT kMsgForget = WM_APP + 0x53;  // posted: a monitor number was handed to another monitor
// In Explorer always on the taskbar thread: kept until the message window exists
static std::mutex g_forgetMx;
static std::vector<int> g_pendingForget;
static void ForgetMonitorLater(int n) {
    if (g_msgWnd && PostMessageW(g_msgWnd, kMsgForget, n, 0)) return;
    if (!g_isExplorer) {  // the button order isn't used there
        ForgetMonitor(n);
        return;
    }
    std::lock_guard<std::mutex> l(g_forgetMx);
    g_pendingForget.push_back(n);
}
static const UINT_PTR kReevalTimerId = 1;
static const UINT_PTR kApplyTimerId = 2;
static const UINT_PTR kSyncTimerId = 3;
static const UINT_PTR kOrderTimerId = 7;      // re-apply the pin order of each taskbar
static const UINT_PTR kDragImageTimerId = 8;  // drag image follows the mouse
static const UINT_PTR kOrderSaveTimerId = 9;  // save changed places of window buttons (5 s after the last change)
static void DragImageTimerProc();
static void DestroyDragImage();
static void CreateDragImage(void* g, HMONITOR from);
static void NoteDragInput();
static void OrderTimerProc();
static void OrderSaveTimerProc();
static void SaveOrderOnUnload();
static void SyncTimerProc();
static void SyncAll();
static const ULONG_PTR kCopyUnpinOne = 0x534B5031;  // WM_COPYDATA from the jump list ("SKP1")
static void ApplyTimerProc();
static void ReleasePending();
static void SetFakeGroup(void* g);
static void SetJumpGroup(void* g);
static LRESULT HandleUnpinOne(const wchar_t* app);
static bool HandleExtraPin(const wchar_t* app, const wchar_t* path);
static DWORD g_jumpTick = 0;
static void* g_fakeGroup = nullptr;  // jump list showed "Pin" although pinned globally (AddRef)
static std::wstring g_swallowAddKey;
static std::wstring KeyOf(void* g);
static std::wstring BaseKeyOf(void* g);
static DWORD g_swallowAddTick = 0;

// Window handle of a button even if the window is already destroyed (for cleanup) - only if it
// is definitely a CWindowTaskItem or a CImmersiveTaskItem (UWP apps such as Settings)
static HWND ItemWindowRaw(void* item) {
    if (!item) return nullptr;
    void* vft = *(void**)item;
    if (vft && vft == pWindowItemVft && pItemGetWindow) return pItemGetWindow(item);
    if (vft && vft == pImmersiveItemVft && pImmersiveItemGetWindow) return pImmersiveItemGetWindow(item);
    return nullptr;
}

// Window of a button
static HWND ItemWindow(void* item) {
    HWND h = ItemWindowRaw(item);
    return (h && IsWindow(h)) ? h : nullptr;
}

static HMONITOR ItemMonitor(void* item) { return WinMonitor(ItemWindow(item)); }

// Windows doesn't report monitor changes of UWP frame windows to the taskbar: while one is
// tracked, a timer checks their monitor
static const UINT_PTR kFrameTimerId = 6;
static bool g_frameTimer = false;

static bool IsFrameWindow(HWND h) {
    wchar_t cls[32];
    return GetClassNameW(h, cls, ARRAYSIZE(cls)) && !wcscmp(cls, L"ApplicationFrameWindow");
}

static void TrackWindow(HWND h, void* g) {
    bool frame = IsFrameWindow(h);
    void* old = nullptr;
    {
        std::lock_guard<std::mutex> l(g_mx);
        WinInfo& w = g_wins[h];
        if (w.g != g) {
            old = w.g;
            w.g = g;
            ((IUnknown*)g)->AddRef();
        }
        w.mon = WinMonitor(h, true);
        w.frame = frame;
    }
    if (old) ((IUnknown*)old)->Release();
    // SetTimer only succeeds on the taskbar thread, which owns the message window
    if (frame && g_msgWnd && !g_frameTimer && !g_unloading) g_frameTimer = SetTimer(g_msgWnd, kFrameTimerId, 500, nullptr) != 0;
}

static void UntrackWindow(HWND h) {
    void* old = nullptr;
    {
        std::lock_guard<std::mutex> l(g_mx);
        auto it = g_wins.find(h);
        if (it == g_wins.end()) return;
        old = it->second.g;
        g_wins.erase(it);
        // A hidden window (e.g. an app closed to the tray) loses its button but may come back parked
        // at -32000: keep its monitor until the window is destroyed (the LRU limit covers the rest)
        if (!IsWindow(h)) LastMonForget(h);
    }
    if (old) ((IUnknown*)old)->Release();
}

// Drop windows that no longer exist (all = drop everything, on unload)
static void ReleaseWindows(bool all) {
    std::vector<void*> groups;
    {
        std::lock_guard<std::mutex> l(g_mx);
        for (auto it = g_wins.begin(); it != g_wins.end();) {
            if (!all && IsWindow(it->first)) {
                ++it;
                continue;
            }
            groups.push_back(it->second.g);
            LastMonForget(it->first);
            it = g_wins.erase(it);
        }
        if (all) LastMonClear();
    }
    for (void* g : groups) ((IUnknown*)g)->Release();
}

static bool IsNewPin(void* g);
static bool Pinned(void* g);

// May the window h (on monitor wm) be shown on the taskbar of monitor bar?
static bool WinAllowed(HWND, HMONITOR wm, HMONITOR bar) {
    if (!wm || wm == bar) return true;  // monitor unknown -> don't filter
    int mode = WindowMode();
    if (mode == 2) return true;
    return mode == 1 && MonIsPrimary(bar);
}

// true = show on this taskbar
static bool ShouldShow(void* tl, void* g, void* item) {
    if (!g || !GetMonitor_orig) return true;
    HMONITOR bar = GetMonitor_orig(tl);
    if (item) {
        HWND h = ItemWindow(item);
        return WinAllowed(h, WinMonitor(h), bar);
    }
    if (!(pGroupGetFlags && (pGroupGetFlags(g) & 0x1))) return true;  // not a pin
    if (g_s.pinsEverywhere) return true;
    unsigned mask = AssignedMonitor(g);
    if (!mask) return kPinsOnAll || MonIsPrimary(bar);
    // freshly pinned: the primary taskbar must play along briefly, otherwise Windows unpins it again
    if (IsNewPin(g) && MonIsPrimary(bar)) return true;
    return InMask(mask, MonNumber(bar));
}

static void QueueReeval(HWND h);
static void EnsureMsgWnd();
static bool OnTrayThread();

static bool AddBar(void* tl);

static HRESULT TaskCreated_hook(void* self, void* g, void* item) {
    TT_HOOK_GUARD();
    if (g_unloading) return TaskCreated_orig(self, g, item);
    if (!g_msgWnd && !g_msgWndFailed && OnTrayThread()) EnsureMsgWnd();  // taskbar thread only
    if (!AddBar(self)) return TaskCreated_orig(self, g, item);  // unknown layout: don't filter
    if (item && g) {
        if (HWND h = ItemWindow(item)) TrackWindow(h, g);
    }
    // Don't pass on a pin without a window that isn't allowed here at all.
    // Otherwise TaskCreated creates a button group itself and reports it to the XAML taskbar
    // (ghost pin on the primary taskbar), even if _TaskCreated is filtered.
    if (!item && g && pGroupGetFlags && (pGroupGetFlags(g) & 0x1) && !ShouldShow(self, g, nullptr)) {
        PCWSTR id = pGroupGetAppID ? pGroupGetAppID(g) : nullptr;
        Wh_Log(L"-> Pin skipped (monitor %d): %.40ls", MonNumber(GetMonitor_orig ? GetMonitor_orig(self) : nullptr),
               id ? id : L"?");
        return S_OK;
    }
    return TaskCreated_orig(self, g, item);
}

// ---------- Restrict the windows of a group to one taskbar
// When an app gets a button group on a taskbar for the first time, Windows puts ALL
// windows of this app into it (e.g. the Steam main window next to the friends list,
// WhatsApp next to a call, windows next to the replacement pin). Right after that -
// before drawing - take out all windows that are on another monitor again.

static void* (*pGetTBGroup)(void*, void*, int*);  // CTaskListWnd::_GetTBGroupFromGroup
// Window button of a group for a window (or nullptr). CTaskGroup::GetItemFromWindow returns
// the item with a reference (COM out parameter), free it with ReleaseItem.
static void* GroupItem(void* g, HWND h) {
    void* item = nullptr;
    if (!pGroupItemFromWindow || FAILED(pGroupItemFromWindow(g, h, &item))) return nullptr;
    return item;
}
static void ReleaseItem(void* item) {
    if (item) ((IUnknown*)item)->Release();
}

static const wchar_t* AppOf(void* g);
static BOOL CALLBACK CollectWnd(HWND h, LPARAM lp) {
    if (IsWindowVisible(h) || IsIconic(h)) ((std::vector<HWND>*)lp)->push_back(h);
    return TRUE;
}

// Walk the entries of g's button group on the taskbar and remove windows that are on another
// monitor. Directly via the taskbar's button group - GetItemFromWindow doesn't always
// return the same object that is on the taskbar.
static bool Readable(const void* p, size_t n);
static int (*pBtnGetNumItems)(void*) = nullptr;         // CTaskBtnGroup::GetNumItems
static void* (*pBtnGetTaskItem)(void*, int) = nullptr;  // CTaskBtnGroup::GetTaskItem

// All button groups of a taskbar: CDPA<ITaskBtnGroup> in CTaskListWnd. The offset is taken
// from the code of GetButtonGroupCount ("mov rdx,[rcx+disp32]") at runtime.
// With "never combine" every window has its own group - _GetTBGroupFromGroup only finds
// the first one.
static void* pGetButtonGroupCount = nullptr;
static int g_dpaOffset = -1;  // from tl; -1 = unknown/disabled

static void InitDpaOffset() {
    const unsigned char* p = (const unsigned char*)pGetButtonGroupCount;
    if (p && Readable(p, 8) && p[0] == 0x48 && p[1] == 0x8B && p[2] == 0x91) {
        int d = *(const int*)(p + 3);
        if (d > 0 && d < 0x1000) g_dpaOffset = d;
    }
    TT_LOG(L"pins: button group list %s (0x%X)", g_dpaOffset > 0 ? L"found" : L"NOT found", g_dpaOffset);
}

static void* pGroupVft = nullptr;  // CTaskGroup identity (ITaskGroup)

// The image of taskbar.dll, set at init: the button groups' vtables must be inside it
static char* g_tbLo = nullptr;
static char* g_tbHi = nullptr;

// The button groups of a taskbar in their order, each with its group (ITaskBtnGroup::GetGroup =
// vtable[6], as Windows itself calls it; nullptr for an entry that doesn't look like a button group).
// The list is the CDPA at tl + g_dpaOffset: { int cp; void** pp; ... }, as in _GetTBGroupFromGroup
// ("mov rcx,[rax+8]"). No references.
struct BtnGroup {
    void* tbg;
    void* g;
};
static std::vector<BtnGroup> BtnGroupList(void* tl) {
    std::vector<BtnGroup> r;
    if (!tl || g_dpaOffset <= 0 || !g_tbLo || !Readable((char*)tl + g_dpaOffset, sizeof(void*))) return r;
    char* dpa = *(char**)((char*)tl + g_dpaOffset);
    if (!dpa || !Readable(dpa, 0x10)) return r;
    int cnt = *(int*)dpa;
    void** pp = *(void***)(dpa + 0x08);
    if (cnt <= 0 || cnt > 2000 || !pp || !Readable(pp, cnt * sizeof(void*))) return r;
    for (int k = 0; k < cnt; k++) {
        void* tbg = pp[k];
        void* g = nullptr;
        void** vt = tbg && Readable(tbg, 8) ? *(void***)tbg : nullptr;
        if ((char*)vt >= g_tbLo && (char*)vt < g_tbHi && Readable(vt, 7 * sizeof(void*))) {
            auto getGroup = (void* (*)(void*))vt[6];
            if ((char*)getGroup >= g_tbLo && (char*)getGroup < g_tbHi) g = getGroup(tbg);
        }
        r.push_back({tbg, g});
    }
    return r;
}

// A CTaskGroup (checked by its vtable)
static bool IsGroup(void* g) { return g && pGroupVft && Readable(g, sizeof(void*)) && *(void**)g == pGroupVft; }

static std::vector<void*> BtnGroupsOf(void* tl, void* g) {
    std::vector<void*> r;
    for (auto& e : BtnGroupList(tl))
        if (g && e.g == g) r.push_back(e.tbg);
    return r;
}

// The items of window h that are on the taskbar (from its button groups, no reference)
static std::vector<void*> ItemsOfWindowOnBar(void* tl, void* g, HWND h) {
    std::vector<void*> r;
    if (!pBtnGetNumItems || !pBtnGetTaskItem) return r;
    for (void* tbg : BtnGroupsOf(tl, g)) {
        int c = pBtnGetNumItems(tbg);
        for (int k = 0; k < c; k++) {
            void* it = pBtnGetTaskItem(tbg, k);
            if (it && ItemWindow(it) == h) r.push_back(it);
        }
    }
    return r;
}

// Does the taskbar already have a button for window h of group g?
static bool ItemOnBar(void* tl, void* g, HWND h) {
    if (!pBtnGetNumItems || !pBtnGetTaskItem || g_dpaOffset <= 0) {
        int i = -1;
        return pGetTBGroup && pGetTBGroup((char*)tl - 0x28, g, &i);  // fallback: group exists
    }
    for (void* tbg : BtnGroupsOf(tl, g)) {
        int c = pBtnGetNumItems(tbg);
        for (int k = 0; k < c; k++) {
            if (ItemWindow(pBtnGetTaskItem(tbg, k)) == h) return true;
        }
    }
    return false;
}

static void QueueApply(void* g);
static int PruneForeignItems(void* tl, void* g) {
    if (!pBtnGetNumItems || !pBtnGetTaskItem) return 0;
    HMONITOR bar = GetMonitor_orig(tl);
    std::vector<std::pair<void*, HWND>> foreign;
    int cnt = 0;
    for (void* tbg : BtnGroupsOf(tl, g)) {
        int c = pBtnGetNumItems(tbg);
        cnt += c;
        for (int k = 0; k < c; k++) {
            void* it = pBtnGetTaskItem(tbg, k);
            HWND h = ItemWindow(it);
            HMONITOR m = WinMonitor(h);
            if (it && m && !WinAllowed(h, m, bar)) foreign.push_back({it, h});
        }
    }
    for (auto& [it, h] : foreign) {
        TaskDestroyed_orig(tl, g, it);
        std::lock_guard<std::mutex> l(g_mx);
        auto f = g_wins.find(h);
        if (f != g_wins.end()) f->second.bars.erase(bar);
    }
    if (!foreign.empty())
        Wh_Log(L"-> Monitor %d: removed %d foreign window(s) (of %d) %.40ls", MonNumber(bar), (int)foreign.size(), cnt,
               AppOf(g));
    return (int)foreign.size();
}
// Check deferred: the visible taskbar (XAML) processes the insertion a bit later - removing
// it immediately would have no effect there and leave ghost buttons behind.
static const UINT_PTR kPruneTimerId = 5;
static std::set<std::pair<void*, void*>> g_prune;  // (tl, group) with AddRef on the group

static void QueuePrune(void* tl, void* g) {
    if (!g_msgWnd || !g) return;
    if (g_prune.insert({tl, g}).second) ((IUnknown*)g)->AddRef();
    SetTimer(g_msgWnd, kPruneTimerId, 60, nullptr);
}

static void RefreshBars();
static void PruneTimerProc() {
    KillTimer(g_msgWnd, kPruneTimerId);
    RefreshBars();  // drops requests for taskbars that no longer exist
    auto v = std::move(g_prune);
    g_prune.clear();
    for (auto& p : v) {
        PruneForeignItems(p.first, p.second);
        ((IUnknown*)p.second)->Release();
    }
}

static void ReleasePrune() {
    for (auto& p : g_prune) ((IUnknown*)p.second)->Release();
    g_prune.clear();
}
static void ReleasePruneFor(const std::set<void*>& live) {
    for (auto it = g_prune.begin(); it != g_prune.end();) {
        if (live.count(it->first)) {
            ++it;
            continue;
        }
        ((IUnknown*)it->second)->Release();
        it = g_prune.erase(it);
    }
}

// Create a button (window or pin); if the group is newly created on this taskbar,
// take foreign windows out again
static HRESULT CreateOnBar(void* self, void* g, void* item, int a) {
    HRESULT hr = TaskCreatedInt_orig(self, g, item, a);
    QueuePrune((char*)self + 0x28, g);  // remove windows of other monitors that slipped in (deferred)
    return hr;
}

static void* BarOf(void* self);

// The visible taskbar (XAML) builds its buttons from the WHOLE app group and asks
// CTaskListWnd::IsTaskAllowed for each window - this is how Windows filters in the "taskbar
// where the window is open" mode. Here: only windows on this taskbar's monitor are allowed.
using IsAllowed_t = bool (*)(void*, void*);
static IsAllowed_t IsAllowed_orig;
static bool IsAllowed_hook(void* self, void* item) {
    TT_HOOK_GUARD();
    bool r = IsAllowed_orig(self, item);
    if (g_unloading || !r || !item || !GetMonitor_orig) return r;
    HMONITOR im = ItemMonitor(item);
    if (!im) return r;
    void* tl = BarOf(self);
    if (!tl) return r;
    return WinAllowed(ItemWindow(item), im, GetMonitor_orig(tl));
}

static HRESULT TaskCreatedInt_hook(void* self, void* g, void* item, int a) {
    TT_HOOK_GUARD();
    if (g_unloading) return TaskCreatedInt_orig(self, g, item, a);
    void* tl = BarOf(self);
    if (!tl) return TaskCreatedInt_orig(self, g, item, a);  // taskbar not known (yet): don't filter
    if (!ShouldShow(tl, g, item)) {
        // window is elsewhere: show the pin if it's allowed on this taskbar
        if (item && pGroupGetFlags && (pGroupGetFlags(g) & 0x1) && ShouldShow(tl, g, nullptr))
            return CreateOnBar(self, g, nullptr, a);
        return S_OK;
    }
    if (HWND h = item ? ItemWindow(item) : nullptr) {
        HMONITOR bar = GetMonitor_orig(tl);
        std::lock_guard<std::mutex> l(g_mx);
        auto it = g_wins.find(h);
        if (it != g_wins.end()) it->second.bars.insert(bar);
    }
    return CreateOnBar(self, g, item, a);
}

static HRESULT TaskIncl_hook(void* self, void* g, void* item) {
    TT_HOOK_GUARD();
    if (g_unloading) return TaskIncl_orig(self, g, item);
    // Pins are rebuilt (pin/unpin) through here - skip pins that aren't allowed
    if (!item && g && pGroupGetFlags && (pGroupGetFlags(g) & 0x1) && !ShouldShow(self, g, nullptr)) return S_OK;
    HRESULT hr = TaskIncl_orig(self, g, item);
    // UWP frame windows get their buttons through here, bypassing IsTaskAllowed on other taskbars
    HWND h = ItemWindow(item);
    if (h && g && IsFrameWindow(h)) {
        TrackWindow(h, g);
        QueuePrune(self, g);
    }
    return hr;
}

static void RemovePinButton(void* tl, void* g);
static bool OtherWindowOnBar(void* tl, void* g, HWND exclude);

static HRESULT TaskDestroyed_hook(void* self, void* g, void* item) {
    TT_HOOK_GUARD();
    if (g_unloading) return TaskDestroyed_orig(self, g, item);
    HWND h = ItemWindowRaw(item);  // the window may already be destroyed
    if (h) UntrackWindow(h);
    HRESULT hr = TaskDestroyed_orig(self, g, item);
    // Last window of a pinned app closed -> Windows turns it into a pin.
    // Remove it again on taskbars where the pin isn't allowed.
    if (item && g && Pinned(g) && !ShouldShow(self, g, nullptr) && !OtherWindowOnBar(self, g, h)) RemovePinButton(self, g);
    return hr;
}

// On startup the primary taskbar restores the pin order via SetRelativeTaskOrder - and
// creates missing button groups itself while doing so (bypassing the filter, ghost pin).
// If the group is missing here and the pin isn't allowed: don't pass it on.
// Exception: a freshly pinned app on the primary taskbar - Windows must be allowed to
// create the group there while reading the pins, otherwise it unpins it immediately
// (_EnumPinnedItems). The follow-up (ApplyPinRule) removes the button afterwards.
static int OrderedPos(void* tl, void* g, int pos);
using SetOrder_t = void (*)(void*, void*, int);
static SetOrder_t SetOrder_orig;
static void SetOrder_hook(void* self, void* g, int pos) {
    TT_HOOK_GUARD();
    if (!g_unloading && g && pGetTBGroup && pGroupGetFlags && (pGroupGetFlags(g) & 0x1)) {
        void* tl = BarOf(self);
        if (tl && !ShouldShow(tl, g, nullptr)) {
            int i = -1;
            if (!pGetTBGroup((char*)tl - 0x28, g, &i)) return;
        }
        // Windows 11 moves the button right away (after every change of the pin list, on every
        // taskbar): put it at its place in this taskbar's own order instead of the global one.
        if (tl && !g_s.pinsEverywhere) pos = OrderedPos(tl, g, pos);
    }
    SetOrder_orig(self, g, pos);
}

// ---------- Redistribute (window moved / host seen for the first time)

static std::set<HWND> g_dirty;
static bool g_reevalTimer = false;
static bool g_reevalAll = false;

// Remove the pin button of a pinned group from ONE taskbar.
// Secondary taskbars ignore TaskDestroyed(g, nullptr) as long as the group counts as
// pinned; the primary taskbar clears the pin flag of the whole group while doing so.
// Therefore: clear the flag briefly, remove the button, restore the flag right away.
static bool Pinned(void* g) { return pGroupGetFlags && (pGroupGetFlags(g) & 0x1); }

static bool g_selfFlag = false;  // own flag toggle in progress -> ignore pin events

static void RemovePinButton(void* tl, void* g) {
    int i = -1;
    if (pGetTBGroup && !pGetTBGroup((char*)tl - 0x28, g, &i)) return;  // nothing there
    struct Guard {
        Guard() { g_selfFlag = true; }
        ~Guard() { g_selfFlag = false; }
    } guard;
    bool was = Pinned(g);
    if (was && pGroupUpdateFlags) pGroupUpdateFlags(g, 0x1, 0);  // UpdateFlags(mask, value)
    TaskDestroyed_orig(tl, g, nullptr);
    if (was && !Pinned(g) && pGroupUpdateFlags) pGroupUpdateFlags(g, 0x1, 0x1);
}

// Is another window of the same group shown on this taskbar?
static bool OtherWindowOnBar(void* tl, void* g, HWND exclude) {
    HMONITOR bar = GetMonitor_orig(tl);
    std::vector<HWND> wins;
    {
        std::lock_guard<std::mutex> l(g_mx);
        for (auto& [h, w] : g_wins)
            if (w.g == g && h != exclude) wins.push_back(h);
    }
    for (HWND h : wins) {
        if (IsWindow(h) && WinAllowed(h, WinMonitor(h), bar)) return true;
    }
    return false;
}

// Only touch affected taskbars (touching everything everywhere caused flicker).
// Windows usually creates the window button on the new taskbar itself. The mod only
// removes it from the old taskbars - a pinned group stays there as a pin;
// only where the pin isn't allowed, it is removed as well.
static void ReevalWindow(HWND h, void* g, const std::set<void*>& bars) {
    void* item = GroupItem(g, h);
    if (!item) return;
    bool pinned = Pinned(g);
    HMONITOR now = WinMonitor(h);
    std::set<HMONITOR> on, allowed;
    bool known = false;
    {
        std::lock_guard<std::mutex> l(g_mx);
        auto it = g_wins.find(h);
        if (it != g_wins.end()) {
            on = it->second.bars;
            known = true;
        }
    }
    int removed = 0, added = 0;
    for (void* tl : bars) {
        HMONITOR bm = GetMonitor_orig(tl);
        bool has = on.count(bm) != 0;
        if (WinAllowed(h, now, bm)) {
            allowed.insert(bm);
            if (!has) {
                CreateOnBar((char*)tl - 0x28, g, item, 1);
                added++;
            }
        } else if (!known || has) {
            // remove the item that's actually on this taskbar (GetItemFromWindow may return
            // another object); without the button group list, fall back to the group's item
            std::vector<void*> onBar = ItemsOfWindowOnBar(tl, g, h);
            if (onBar.empty() && (g_dpaOffset <= 0 || !pBtnGetNumItems)) onBar.push_back(item);
            for (void* it : onBar) TaskDestroyed_orig(tl, g, it);
            if (pinned && !ShouldShow(tl, g, nullptr) && !OtherWindowOnBar(tl, g, h)) RemovePinButton(tl, g);
            removed++;
        }
    }
    ReleaseItem(item);
    Wh_Log(L"-> Window on monitor %d: removed from %d taskbar(s), created on %d", MonNumber(now), removed, added);
    std::lock_guard<std::mutex> l(g_mx);
    auto it = g_wins.find(h);
    if (it != g_wins.end()) it->second.bars = allowed;
}

static void ReevalTimerProc() {
    KillTimer(g_msgWnd, kReevalTimerId);
    g_reevalTimer = false;
    RefreshBars();
    ReleaseWindows(false);  // windows that no longer exist
    std::set<void*> bars;
    std::vector<std::pair<HWND, void*>> todo;  // with a reference on the group
    {
        std::lock_guard<std::mutex> l(g_mx);
        bars = g_bars;
        for (auto& [h, w] : g_wins) {
            if (g_reevalAll || g_dirty.count(h)) {
                ((IUnknown*)w.g)->AddRef();
                todo.push_back({h, w.g});
            }
        }
        g_dirty.clear();
        g_reevalAll = false;
    }
    for (auto& [h, g] : todo) {
        ReevalWindow(h, g, bars);
        ((IUnknown*)g)->Release();
    }
    Wh_Log(L"-> Redistributed %d window(s)", (int)todo.size());
}

static void QueueReeval(HWND h) {
    {
        std::lock_guard<std::mutex> l(g_mx);
        if (h) g_dirty.insert(h);
        else g_reevalAll = true;
    }
    if (!g_reevalTimer && g_msgWnd) g_reevalTimer = SetTimer(g_msgWnd, kReevalTimerId, 150, nullptr) != 0;
}

static void FrameTimerProc() {
    std::vector<HWND> moved;
    bool any = false;
    {
        std::lock_guard<std::mutex> l(g_mx);
        for (auto& [h, w] : g_wins) {
            if (!w.frame) continue;
            any = true;
            HMONITOR now = WinMonitor(h, true);
            if (now == w.mon) continue;
            w.mon = now;
            moved.push_back(h);
        }
    }
    if (!any) {
        KillTimer(g_msgWnd, kFrameTimerId);
        g_frameTimer = false;
    }
    for (HWND h : moved) QueueReeval(h);
}

// Windows reports a monitor change itself before it shows the button on the new taskbar:
// re-evaluate the window. Before the original: remember the new monitor. true = the window moved.
static bool NoteMove(HWND h, HMONITOR& now) {
    bool tracked;
    {
        std::lock_guard<std::mutex> l(g_mx);
        tracked = g_wins.count(h) != 0;
    }
    now = WinMonitor(h, tracked);
    bool moved = false;
    if (now) {
        std::lock_guard<std::mutex> l(g_mx);
        auto it = g_wins.find(h);
        if (it != g_wins.end() && it->second.mon != now) {
            it->second.mon = now;
            moved = true;
        }
    }
    return moved;
}

using MonChanged_t = void (*)(void*, HWND);
static MonChanged_t MonChanged_orig;
static void MonChanged_hook(void* self, HWND h) {
    TT_HOOK_GUARD();
    if (g_unloading) return MonChanged_orig(self, h);
    HMONITOR now;
    bool moved = NoteMove(h, now);
    MonChanged_orig(self, h);
    if (moved && !g_unloading) {
        QueueReeval(h);
        Wh_Log(L"-> Window %p moved to monitor %d", (void*)h, MonNumber(now));
    }
}

static int g_syncRuns = 0;
static void* g_dragGroup = nullptr;  // pinned group being dragged to another taskbar (AddRef)
static const UINT kMsgResync = WM_APP + 0x54;  // TRAYTRAY: the real MMTaskbarMode changed under the override
static LRESULT CALLBACK MsgWndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    TT_HOOK_GUARD();
    if (msg == WM_TIMER && wp == kReevalTimerId) {
        ReevalTimerProc();
        return 0;
    }
    if (msg == WM_TIMER && wp == kPruneTimerId) {
        PruneTimerProc();
        return 0;
    }
    if (msg == WM_TIMER && wp == kFrameTimerId) {
        FrameTimerProc();
        return 0;
    }
    if (msg == WM_TIMER && wp == kSyncTimerId) {
        SyncTimerProc();
        return 0;
    }
    if (msg == WM_TIMER && wp == kDragImageTimerId) {
        DragImageTimerProc();
        return 0;
    }
    if (msg == WM_TIMER && wp == kOrderSaveTimerId) {
        OrderSaveTimerProc();
        return 0;
    }
    if (msg == WM_TIMER && wp == kOrderTimerId) {
        OrderTimerProc();
        return 0;
    }
    if (msg == WM_TIMER && wp == kApplyTimerId) {
        ApplyTimerProc();
        return 0;
    }
    if (msg == WM_COPYDATA) {  // the pin list hooks (explorer.exe, sihost.exe) ask before changing
        auto* cd = (COPYDATASTRUCT*)lp;
        if (!cd || g_unloading) return 0;
        // The app ID is read only within the sent size (the sender isn't trusted to terminate it)
        std::wstring app;
        if (cd->lpData && cd->cbData >= sizeof(wchar_t)) {
            app.assign((const wchar_t*)cd->lpData, cd->cbData / sizeof(wchar_t));
            app.resize(wcsnlen(app.c_str(), app.size()));
        }
        Wh_Log(L"-> Request from the pin list: %lX", (unsigned long)cd->dwData);
        if (cd->dwData == 0x534B5032) {  // "SKP2": PinManager wants to pin ("path|aumid")
            size_t sep = app.find(L'|');
            std::wstring path = app.substr(0, sep);
            std::wstring aumid = sep == std::wstring::npos ? L"" : app.substr(sep + 1);
            return (g_fakeGroup && GetTickCount() - g_jumpTick < 10000 && HandleExtraPin(aumid.c_str(), path.c_str())) ? 1 : 0;
        }
        if (cd->dwData == 0x534B4131) {  // "SKA1": re-append after HandleExtraPin?
            if (g_fakeGroup && Lower(app) != BaseKeyOf(g_fakeGroup)) SetFakeGroup(nullptr);  // another app was pinned
            return !g_swallowAddKey.empty() && GetTickCount() - g_swallowAddTick < 3000 && Lower(app) == g_swallowAddKey
                       ? (g_swallowAddKey.clear(), 1)
                       : 0;
        }
        if (cd->dwData == kCopyUnpinOne) return HandleUnpinOne(app.c_str());
        return 0;
    }
    if (msg == kMsgForget) {
        if (!g_unloading && wp >= 1 && wp <= kMaxMon) ForgetMonitor((int)wp);
        return 0;
    }
    if (msg == kMsgSync) {
        if (!g_unloading) SyncAll();
        return 0;
    }
    if (msg == kMsgResync) {
        if (!g_unloading) {
            g_syncRuns = 1;  // a single pass
            SetTimer(h, kSyncTimerId, 500, nullptr);
        }
        return 0;
    }
    if (msg == kMsgCleanup) {  // runs on the taskbar thread
        KillTimer(h, kReevalTimerId);
        KillTimer(h, kApplyTimerId);
        KillTimer(h, kSyncTimerId);
        KillTimer(h, kPruneTimerId);
        KillTimer(h, kFrameTimerId);
        KillTimer(h, kOrderTimerId);
        if (KillTimer(h, kOrderSaveTimerId)) SaveOrderOnUnload();  // changes that were still waiting
        DestroyDragImage();
        if (g_dragGroup) {
            ((IUnknown*)g_dragGroup)->Release();
            g_dragGroup = nullptr;
        }
        g_frameTimer = false;
        ReleasePrune();
        ReleasePending();
        SetFakeGroup(nullptr);
        SetJumpGroup(nullptr);
        ReleaseWindows(true);
        {
            std::lock_guard<std::mutex> l(g_mx);
            g_bars.clear();
            g_dirty.clear();
            g_reevalAll = false;
        }
        g_reevalTimer = false;
        DestroyWindow(h);
        g_msgWnd = nullptr;
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static HINSTANCE ModInstance() { return reinterpret_cast<HINSTANCE>(&__ImageBase); }

static void EnsureMsgWnd() {
    if (g_msgWnd || g_msgWndFailed || g_unloading) return;
    if (!g_msgClassRegistered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = MsgWndProc;
        wc.hInstance = ModInstance();
        wc.lpszClassName = kMsgClass;
        if (!RegisterClassW(&wc)) {
            g_msgWndFailed = true;
            TT_LOG(L"pins: message window class FAILED (%lu)", GetLastError());
            return;
        }
        g_msgClassRegistered = true;
    }
    g_msgWnd = CreateWindowExW(0, kMsgClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, ModInstance(), nullptr);
    if (!g_msgWnd) {
        g_msgWndFailed = true;  // don't retry on every call
        TT_LOG(L"pins: message window FAILED (%lu)", GetLastError());
        return;
    }
    g_syncRuns = 0;
    SetTimer(g_msgWnd, kSyncTimerId, 3000, nullptr);  // sync once the taskbar rebuilt its buttons
    std::lock_guard<std::mutex> l(g_forgetMx);         // monitor numbers handed over before it existed
    for (int n : g_pendingForget) PostMessageW(g_msgWnd, kMsgForget, n, 0);
    g_pendingForget.clear();
}

// Run a function on the taskbar thread: a short WH_CALLWNDPROC hook on the thread, then a message to the taskbar
static UINT g_runMsg = 0;
static LRESULT CALLBACK RunProc(int code, WPARAM wp, LPARAM lp) {
    TT_HOOK_GUARD();
    if (code == HC_ACTION) {
        auto* c = (CWPSTRUCT*)lp;
        if (c->message == g_runMsg && c->lParam == 0x534B) ((void (*)())c->wParam)();
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}
static bool RunOnTrayThread(void (*fn)()) {
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    DWORD pid = 0;
    DWORD tid = tray ? GetWindowThreadProcessId(tray, &pid) : 0;
    if (!tid || pid != GetCurrentProcessId()) return false;
    if (tid == GetCurrentThreadId()) {
        fn();
        return true;
    }
    if (!g_runMsg) g_runMsg = RegisterWindowMessageW(L"TrayTrayTaskbarPinsRun");
    HHOOK hk = SetWindowsHookExW(WH_CALLWNDPROC, RunProc, ModInstance(), tid);
    if (!hk) return false;
    SendMessageW(tray, g_runMsg, (WPARAM)fn, 0x534B);
    UnhookWindowsHookEx(hk);
    return true;
}

// Is this call running on the taskbar thread?
static bool OnTrayThread() {
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    DWORD pid = 0;
    return tray && GetWindowThreadProcessId(tray, &pid) == GetCurrentThreadId() && pid == GetCurrentProcessId();
}

static HMONITOR GetMonitor_hook(void* self) {
    TT_HOOK_GUARD();
    if (!g_unloading) {
        AddBar(self);
        // Turned on while the taskbar was already up: start even without new buttons
        if (!g_msgWnd && !g_msgWndFailed && OnTrayThread()) EnsureMsgWnd();
    }
    return GetMonitor_orig(self);
}

// ---------- Pin rules (set via the jump list, stored in the mod storage)
// Format: "appid|mask;appid|mask;" - appid in lowercase, mask bit 0 = monitor 1

static std::map<std::wstring, unsigned> LoadPinRules() {
    std::map<std::wstring, unsigned> r;
    std::vector<wchar_t> buf(32768);
    Wh_GetStringValue(L"pinRules", buf.data(), buf.size());
    std::wstring all = buf.data(), part;
    size_t pos = 0;
    while (pos < all.size()) {
        size_t e = all.find(L';', pos);
        if (e == std::wstring::npos) e = all.size();
        part = all.substr(pos, e - pos);
        size_t bar = part.find(L'|');
        if (bar != std::wstring::npos) {
            unsigned m = wcstoul(part.c_str() + bar + 1, nullptr, 16);
            if (m) r[part.substr(0, bar)] = m;
        }
        pos = e + 1;
    }
    return r;
}

static void SavePinRules(const std::map<std::wstring, unsigned>& r) {
    std::wstring out;
    wchar_t hex[16];
    for (auto& kv : r) {
        swprintf(hex, 16, L"%X", kv.second);
        out += kv.first + L"|" + hex + L";";
    }
    Wh_SetStringValue(L"pinRules", out.c_str());
}

// Pin assignments (pin/unpin via the jump list), exact app ID
static void LoadRules() {
    std::vector<PinRule> rules;
    for (auto& kv : LoadPinRules()) rules.push_back({kv.first, kv.second});
    std::lock_guard<std::mutex> l(g_rulesMx);
    g_s.rules = rules;
}

// ---------- Apply rules live - no Explorer restart

static void SetRule(const std::wstring& key, unsigned m) {
    auto rules = LoadPinRules();
    auto it = rules.find(key);
    if (m ? (it == rules.end() || it->second != m) : it != rules.end()) {  // only write a change
        if (m) rules[key] = m;
        else rules.erase(key);
        SavePinRules(rules);
    }
    LoadRules();
}

// Align the pin buttons of a group on all taskbars with its rule
static void ApplyPinRule(void* g) {
    if (!Pinned(g)) return;
    std::set<void*> bars;
    {
        std::lock_guard<std::mutex> l(g_mx);
        bars = g_bars;
    }
    for (void* tl : bars) {
        int i = -1;
        bool has = pGetTBGroup && pGetTBGroup((char*)tl - 0x28, g, &i);
        if (ShouldShow(tl, g, nullptr)) {
            if (!has) CreateOnBar((char*)tl - 0x28, g, nullptr, 1);
        } else if (has && !OtherWindowOnBar(tl, g, nullptr)) {
            RemovePinButton(tl, g);
        }
    }
}

// Follow-up: Windows still builds buttons itself after pinning - align again afterwards
static std::vector<void*> g_pendingApply;  // held with AddRef

static void QueueApply(void* g) {
    if (!g_msgWnd) return;
    ((IUnknown*)g)->AddRef();
    g_pendingApply.push_back(g);
    SetTimer(g_msgWnd, kApplyTimerId, 400, nullptr);
}

static std::wstring g_newPinKey;
static bool g_orderAfterApply = false;  // a pin got a place: sort the taskbars once its button is there

static void ApplyTimerProc() {
    KillTimer(g_msgWnd, kApplyTimerId);
    RefreshBars();
    g_newPinKey.clear();  // exception for the fresh pin ends - clean up now
    std::vector<void*> v;
    v.swap(g_pendingApply);
    for (void* g : v) {
        ApplyPinRule(g);
        ((IUnknown*)g)->Release();
    }
    if (g_orderAfterApply) {
        g_orderAfterApply = false;
        SetTimer(g_msgWnd, kOrderTimerId, 100, nullptr);
    }
}

static void ReleasePending() {
    for (void* g : g_pendingApply) ((IUnknown*)g)->Release();
    g_pendingApply.clear();
}

// ---------- Sync after startup (and after the feature is turned on)
// On startup Windows partly builds the taskbars in ways the filter doesn't see, or the
// feature is turned on when everything is already in place. The sync walks all groups of all
// taskbars: window buttons only on their monitor, pins only where allowed.

// Find the taskbars ourselves: every MSTaskListWClass window stores its CImpWndProc part in window
// data 0; the ITaskListUI part (= tl) is nearby, recognizable by its vtable.
static void* pTlVftUI = nullptr;
static void* pTlVftWnd = nullptr;

static bool Readable(const void* p, size_t n) {
    MEMORY_BASIC_INFORMATION mi;
    if (!VirtualQuery(p, &mi, sizeof(mi)) || mi.State != MEM_COMMIT) return false;
    if (mi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
    return (char*)p + n <= (char*)mi.BaseAddress + mi.RegionSize;
}

// The mod converts between the ITaskListUI part of CTaskListWnd (tl, the "this" of the virtual
// ITaskListUI methods) and the object itself (tl - 0x28, the "this" of _TaskCreated and
// _GetTBGroupFromGroup). Before a taskbar is used, both are checked against the CTaskListWnd
// vtables from the symbols, so a changed class layout disables the mod for that taskbar
// instead of crashing Explorer.
static void* pTlVftOther[5];

static bool ValidBar(void* tl) {
    if (!tl || !pTlVftUI || !Readable((char*)tl - 0x28, 0x28 + sizeof(void*)) || *(void**)tl != pTlVftUI) return false;
    void* first = *(void**)((char*)tl - 0x28);
    bool ok = pTlVftWnd && first == pTlVftWnd;
    for (void* v : pTlVftOther) {
        if (v && v == first) ok = true;
    }
    if (!ok) {
        static bool logged = false;
        if (!logged) TT_LOG(L"pins: unexpected CTaskListWnd layout - taskbar ignored");
        logged = true;
    }
    return ok;
}

static bool AddBar(void* tl) {
    {
        std::lock_guard<std::mutex> l(g_mx);
        if (g_bars.count(tl)) return true;
    }
    if (!ValidBar(tl)) return false;
    std::lock_guard<std::mutex> l(g_mx);
    g_bars.insert(tl);
    return true;
}

static BOOL CALLBACK FindListWnd(HWND h, LPARAM lp) {
    auto* found = (std::set<void*>*)lp;
    wchar_t cls[64];
    if (!GetClassNameW(h, cls, 64) || wcscmp(cls, L"MSTaskListWClass") != 0) return TRUE;
    char* p = (char*)GetWindowLongPtrW(h, 0);
    if (!p || !Readable(p, 8) || *(void**)p != pTlVftWnd) {
        Wh_Log(L"-> Taskbar search: window %p without a matching vtable", h);
        return TRUE;
    }
    // take the nearest match - the taskbar objects are located close to each other
    for (int d = 0; d <= 0x400; d += 8) {
        for (int sgn = 0; sgn < 2; sgn++) {
            int off = sgn ? -d : d;
            char* q = p + off;
            if (Readable(q, 8) && *(void**)q == pTlVftUI) {
                if (ValidBar(q)) found->insert(q);
                return TRUE;
            }
        }
    }
    Wh_Log(L"-> Taskbar search: window %p - tl not found", h);
    return TRUE;
}

// The taskbar windows of this process (primary and secondary)
static BOOL CALLBACK TrayWindowsProc(HWND h, LPARAM lp) {
    wchar_t cls[64];
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId() && GetClassNameW(h, cls, ARRAYSIZE(cls)) &&
        (!wcscmp(cls, L"Shell_TrayWnd") || !wcscmp(cls, L"Shell_SecondaryTrayWnd")))
        ((std::vector<HWND>*)lp)->push_back(h);
    return TRUE;
}
static std::vector<HWND> TrayWindows() {
    std::vector<HWND> r;
    EnumWindows(TrayWindowsProc, (LPARAM)&r);
    return r;
}

// Taskbars come and go with monitors. Before the list is used outside of a taskbar call, it's
// rebuilt from the taskbar windows that currently exist, so the object of a removed taskbar is
// never touched. Pending prune requests for removed taskbars are dropped.
static void RefreshBars() {
    if (!pTlVftUI || !pTlVftWnd) return;
    std::set<void*> live;
    for (HWND t : TrayWindows()) EnumChildWindows(t, FindListWnd, (LPARAM)&live);
    {
        std::lock_guard<std::mutex> l(g_mx);
        g_bars = live;
    }
    ReleasePruneFor(live);
}

// All groups that have a button on the taskbar, with a reference each (release with Release).
// ITaskBtnGroup::GetGroup returns the group without a reference.
static void GroupsOfBar(void* tl, std::set<void*>& groups) {
    for (auto& e : BtnGroupList(tl))
        if (IsGroup(e.g) && groups.insert(e.g).second) ((IUnknown*)e.g)->AddRef();
}

// ---------- Button order per taskbar
// Windows keeps ONE order for all apps: sorting on one taskbar changes it on all of them, after a
// restart every taskbar shows the global order again, and an app that had a button before shows up
// at its old place. The mod remembers the order of each taskbar (pins and window buttons) and sorts the
// taskbar by it. New buttons go to the end.

static std::mutex g_orderMx;
static std::map<int, std::vector<std::wstring>> g_pinOrder;
static bool g_orderLoaded = false;

// One value per monitor number ("pinOrder<n>" = "entry>entry>..."): at most kMaxOrder entries, so a
// value always fits the read buffer
static const size_t kMaxOrder = 100;

static std::wstring OrderValueName(int n) { return L"pinOrder" + std::to_wstring(n); }

static std::vector<std::wstring> ParseOrder(const std::wstring& s) {
    std::vector<std::wstring> keys;
    for (size_t p = 0; p < s.size();) {
        size_t q = s.find(L'>', p);
        if (q == std::wstring::npos) q = s.size();
        if (q > p) keys.push_back(s.substr(p, q - p));
        p = q + 1;
    }
    return keys;
}

static void SaveOrderLocked(int n) {
    auto it = g_pinOrder.find(n);
    if (it == g_pinOrder.end() || it->second.empty()) {
        Wh_DeleteValue(OrderValueName(n).c_str());
        return;
    }
    std::wstring out;
    for (size_t i = 0; i < it->second.size() && i < kMaxOrder; i++) out += (i ? L">" : L"") + it->second[i];
    Wh_SetStringValue(OrderValueName(n).c_str(), out.c_str());
}

static void SavePinOrderLocked() {
    for (auto& [n, keys] : g_pinOrder) SaveOrderLocked(n);
}

static void LoadPinOrderLocked() {
    if (g_orderLoaded) return;
    g_orderLoaded = true;
    std::vector<wchar_t> buf(32768);
    for (int n = 1; n <= kMaxMon; n++) {
        buf[0] = 0;
        Wh_GetStringValue(OrderValueName(n).c_str(), buf.data(), buf.size());
        if (buf[0]) g_pinOrder[n] = ParseOrder(buf.data());
    }
}

// Groups of a taskbar in their visual order (the button group list as Windows keeps it), without a
// reference
static std::vector<void*> BarGroups(void* tl) {
    std::vector<void*> r;
    for (auto& e : BtnGroupList(tl))
        if (IsGroup(e.g) && std::find(r.begin(), r.end(), e.g) == r.end()) r.push_back(e.g);
    return r;
}

// Entry of a group in the order of a taskbar: the app, "~app" for a window button of an app that
// isn't pinned on this taskbar (opened again later, it goes to the end)
static bool PinnedOn(void* tl, void* g) { return Pinned(g) && ShouldShow(tl, g, nullptr); }
static std::wstring EntryOf(void* tl, void* g) { return (PinnedOn(tl, g) ? L"" : L"~") + KeyOf(g); }

static std::vector<std::wstring> BarEntries(void* tl) {
    std::vector<std::wstring> r;
    for (void* g : BarGroups(tl)) r.push_back(EntryOf(tl, g));
    return r;
}

// Place of a group in the order of taskbar tl (an app pinned or unpinned there while it has a window
// keeps its place)
static int RankIn(const std::vector<std::wstring>& v, void* g) {
    std::wstring k = KeyOf(g);
    for (size_t i = 0; i < v.size(); i++)
        if (v[i] == k || (v[i].size() == k.size() + 1 && v[i][0] == L'~' && v[i].compare(1, k.size(), k) == 0)) return (int)i;
    return -1;
}

// Bring the order of a taskbar up to date: buttons without a place follow at the end (in their
// current order). Returns whether it changed.
static bool SyncOrderLocked(void* tl, std::vector<std::wstring>& v) {
    std::vector<void*> groups = BarGroups(tl);
    std::set<std::wstring> here;
    bool changed = false;
    for (void* g : groups) {
        std::wstring e = EntryOf(tl, g);
        here.insert(e);
        int r = RankIn(v, g);
        if (r < 0) {
            v.push_back(e);
            changed = true;
        } else if (v[r] != e) {
            v[r] = e;  // pinned or unpinned in the meantime
            changed = true;
        }
    }
    // Buttons that are gone keep their place (e.g. while the taskbar is rebuilt after a restart). A long
    // list forgets window buttons first, then apps that left this taskbar, the oldest first.
    for (int pass = 0; pass < 2 && v.size() > kMaxOrder; pass++) {
        for (auto it = v.begin(); it != v.end() && v.size() > kMaxOrder;) {
            if (!here.count(*it) && (pass == 1 || (*it)[0] == L'~')) {
                it = v.erase(it);
                changed = true;
            } else {
                ++it;
            }
        }
    }
    if (v.size() > kMaxOrder) {
        v.resize(kMaxOrder);
        changed = true;
    }
    return changed;
}

// Remember a pin at a place of a taskbar (index = place in its button list, e.g. where it was
// dropped): it follows the buttons in front of that place
static void PlacePin(void* tl, const std::wstring& key, int index) {
    int mon = tl ? MonNumber(GetMonitor_orig(tl)) : 0;
    if (mon < 1 || key.empty() || index < 0 || g_s.pinsEverywhere) return;
    std::vector<std::wstring> front;
    auto list = BtnGroupList(tl);
    for (int i = 0; i < std::min(index, (int)list.size()); i++) {
        void* g = list[i].g;
        if (IsGroup(g) && KeyOf(g) != key) front.push_back(EntryOf(tl, g));
    }
    std::lock_guard<std::mutex> l(g_orderMx);
    LoadPinOrderLocked();
    auto& v = g_pinOrder[mon];
    SyncOrderLocked(tl, v);
    std::erase(v, key);
    std::erase(v, L"~" + key);
    size_t at = 0;
    for (auto& k : front) {
        auto f = std::find(v.begin(), v.end(), k);
        if (f != v.end()) at = std::max(at, (size_t)(f - v.begin()) + 1);
    }
    v.insert(v.begin() + at, key);
    SaveOrderLocked(mon);
    g_orderAfterApply = true;
    Wh_Log(L"-> Pin placed at position %d on monitor %d: %ls", (int)at + 1, mon, key.c_str());
}

static int OrderedPos(void* tl, void* g, int pos) {
    int mon = MonNumber(GetMonitor_orig(tl));
    std::lock_guard<std::mutex> l(g_orderMx);
    LoadPinOrderLocked();
    auto it = g_pinOrder.find(mon);
    if (it == g_pinOrder.end() || it->second.empty()) return pos;
    int r = RankIn(it->second, g);
    return r >= 0 ? r : (int)it->second.size() + pos;
}

// A taskbar sorts its buttons by CTaskGroup::GetVisualOrder - one value per app, the same on every
// taskbar. While a taskbar sorts (UpdateVisualTaskOrder), its buttons get values that follow the order
// remembered for this taskbar: pins and window buttons keep their places, new ones go to the end.
using GetVisualOrder_t = int (*)(void*);
static GetVisualOrder_t GetVisualOrder_orig;
// TRAYTRAY: upstream's thread_local, as a pointer owned by the one thread that sorts (no implicit TLS in the DLL)
static std::map<void*, int>* g_visualMap = nullptr;
static DWORD g_visualMapThread = 0;
static int GetVisualOrder_hook(void* g) {
    TT_HOOK_GUARD();
    if (g_visualMap && g_visualMapThread == GetCurrentThreadId()) {
        auto it = g_visualMap->find(g);
        if (it != g_visualMap->end()) return it->second;
    }
    return GetVisualOrder_orig(g);
}

static void* g_sortingBar = nullptr;  // taskbar on which the user drags a button right now
static DWORD g_sortingTick = 0;

// Values for the buttons of a taskbar while it sorts. They swap the values Windows gave them, so that
// they follow the order remembered for this taskbar - values from outside that set would confuse
// Windows 11, which keeps one list of all apps for all taskbars. Windows 11 gives values only to the
// buttons of the primary taskbar (-1 elsewhere): without distinct values the buttons get their own, in
// a range of their taskbar's own that doesn't overlap with the other taskbars.
static void BuildVisualMap(void* tl, std::map<void*, int>& m) {
    int mon = tl ? MonNumber(GetMonitor_orig(tl)) : 0;
    if (mon < 1 || !GetVisualOrder_orig || g_s.pinsEverywhere || g_visualMap) return;
    std::vector<void*> groups = BarGroups(tl);
    std::vector<int> slots;
    for (void* g : groups) slots.push_back(GetVisualOrder_orig(g));
    std::sort(slots.begin(), slots.end());
    bool own = std::adjacent_find(slots.begin(), slots.end()) != slots.end();
    if (own) {
        slots.clear();
        for (size_t k = 0; k < groups.size(); k++) slots.push_back(-1000000 + mon * 10000 + (int)k);
    }
    // The user drags a button there: Windows moves it itself, the order stays as it is meanwhile
    // (saved when the drag ends)
    if (!(tl == g_sortingBar && GetTickCount() - g_sortingTick < 60000)) {
        std::lock_guard<std::mutex> l(g_orderMx);
        LoadPinOrderLocked();
        auto& v = g_pinOrder[mon];
        if (SyncOrderLocked(tl, v) && g_msgWnd) SetTimer(g_msgWnd, kOrderSaveTimerId, 5000, nullptr);
        std::stable_sort(groups.begin(), groups.end(), [&](void* a, void* b) { return RankIn(v, a) < RankIn(v, b); });
    }
    for (size_t k = 0; k < groups.size(); k++) m[groups[k]] = slots[k];
}

// Windows 11: UpdateVisualTaskOrder(group, order) sorts and moves the group in the XAML taskbar
using UpdateVisual11_t = void (*)(void*, void*, int);
static UpdateVisual11_t UpdateVisual11_orig;
static void UpdateVisual11_hook(void* self, void* g, int order) {
    TT_HOOK_GUARD();
    std::map<void*, int> m;
    if (!g_unloading) BuildVisualMap(BarOf(self), m);
    bool own = !m.empty();
    if (own) {
        g_visualMapThread = GetCurrentThreadId();
        g_visualMap = &m;
    }
    UpdateVisual11_orig(self, g, order);
    if (own) g_visualMap = nullptr;
}

// A new button on a taskbar: Windows inserts it at the place of its app in the global order (an app
// that had a button before can show up in front). It's put at its place in this taskbar's order right
// away instead - a new window button at the end - so nothing has to be sorted afterwards.
// The visible taskbar follows the same index. While many buttons are created at once (after a start,
// when the taskbars are rebuilt) moved insertions let it get out of step: then only the order is kept
// up to date, the taskbar is sorted afterwards.
using CreateTBGroup_t = void* (*)(void*, void*, int);
static CreateTBGroup_t CreateTBGroup_orig;
static void* g_lastCreateBar = nullptr;
static DWORD g_lastCreateTick = 0;
static void* CreateTBGroup_hook(void* self, void* g, int index) {
    TT_HOOK_GUARD();
    if (g_unloading) return CreateTBGroup_orig(self, g, index);
    void* tl = BarOf(self);
    int mon = tl ? MonNumber(GetMonitor_orig(tl)) : 0;
    DWORD now = GetTickCount();
    bool rebuild = now - g_initTick < 10000 || (tl == g_lastCreateBar && now - g_lastCreateTick < 1000);
    g_lastCreateBar = tl;
    g_lastCreateTick = now;
    if (mon >= 1 && g && index >= 0 && !g_s.pinsEverywhere) {
        std::vector<void*> groups = BarGroups(tl);
        std::lock_guard<std::mutex> l(g_orderMx);
        LoadPinOrderLocked();
        auto& v = g_pinOrder[mon];
        bool pinned = PinnedOn(tl, g);
        // A window opened (or moved here) goes to the end - not one that's only rebuilt
        if (!pinned && !rebuild) {
            std::erase(v, KeyOf(g));
            std::erase(v, L"~" + KeyOf(g));
        }
        SyncOrderLocked(tl, v);
        int r = RankIn(v, g);
        if (r < 0) {
            v.push_back(EntryOf(tl, g));
            r = (int)v.size() - 1;
        }
        // Windows appends a new window button anyway
        if (!rebuild && (pinned || index != INT_MAX)) {
            int at = 0;
            for (void* x : groups) at += x != g && RankIn(v, x) < r;
            index = at;
        }
        if (g_msgWnd) SetTimer(g_msgWnd, kOrderSaveTimerId, 5000, nullptr);
    }
    return CreateTBGroup_orig(self, g, index);
}

// Put the buttons of a taskbar into its remembered order (after the startup sync)
static void ApplyPinOrder(void* tl) {
    if (!GetVisualOrder_orig || !UpdateVisual11_orig || g_s.pinsEverywhere) return;
    // Each call moves buttons of the visible taskbar: only the pins (window buttons follow when
    // Windows sorts the taskbar itself), so that it doesn't get out of step while it's built
    for (void* g : BarGroups(tl))
        if (PinnedOn(tl, g)) UpdateVisual11_hook(tl, g, GetVisualOrder_orig(g));
}

// The user sorted the buttons of a taskbar: remember its order. The other taskbars keep theirs
// (without a remembered order they get a snapshot first).
static void SaveBarOrder(void* tl) {
    int n = tl ? MonNumber(GetMonitor_orig(tl)) : 0;
    if (n < 1 || g_s.pinsEverywhere) return;
    std::set<void*> bars;
    {
        std::lock_guard<std::mutex> l(g_mx);
        bars = g_bars;
    }
    std::lock_guard<std::mutex> l(g_orderMx);
    LoadPinOrderLocked();
    for (void* b : bars) {
        int bn = b != tl ? MonNumber(GetMonitor_orig(b)) : 0;
        if (bn >= 1 && !g_pinOrder.count(bn)) g_pinOrder[bn] = BarEntries(b);
    }
    g_pinOrder[n] = BarEntries(tl);
    SavePinOrderLocked();
    Wh_Log(L"-> Order of monitor %d saved (%d buttons)", n, (int)g_pinOrder[n].size());
}

// ---------- Move a pin to another taskbar by dragging it there

// Group of the button group at index i of a taskbar (no reference)
static void* GroupAtIndex(void* tl, int i) {
    auto list = BtnGroupList(tl);
    return i >= 0 && i < (int)list.size() && IsGroup(list[i].g) ? list[i].g : nullptr;
}

// Taskbar window at the point and its monitor (nullptr if there's none). By the window's rectangle:
// with styled (shortened) taskbars the window under the point can be the desktop.
static HWND TrayAt(POINT pt, HMONITOR* mon) {
    for (HWND h : TrayWindows()) {
        RECT r;
        if (IsWindowVisible(h) && GetWindowRect(h, &r) && PtInRect(&r, pt)) {
            if (mon) *mon = WinMonitor(h);
            return h;
        }
    }
    if (mon) *mon = nullptr;
    return nullptr;
}
static void ReadButtonsAsync(HWND tray);
static int ButtonIndexAt(HWND tray, POINT pt);

static void* g_dragFrom = nullptr;  // its taskbar

static unsigned MaskOf(void* g);

// ---------- Drag image: while a pin is dragged outside of its taskbar, its icon follows the mouse
// (the taskbar only draws the drag within itself)
static std::wstring GroupLinkPath(void* g);
static HWND g_dragImg = nullptr;
static HMONITOR g_dragImgFrom = nullptr;
static const int kDragImgSize = 48;  // at 100 % scaling
struct DragTray {
    HWND h;
    RECT r;
    HMONITOR mon;
};
static std::vector<DragTray> g_dragTrays;  // the taskbars while a pin is dragged (they don't move meanwhile)
static bool g_dragByMouse = true;          // the drag was started with the mouse (not touch or pen)
static bool g_dragImgRegistered = false;

// The primary mouse button (the right one if the buttons are swapped) is down
static bool PrimaryButtonDown() {
    return GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON) & 0x8000;
}

// Remember whether the current input comes from the mouse (touch and pen drags don't press it)
static void NoteDragInput() {
    INPUT_MESSAGE_SOURCE src{};
    g_dragByMouse = !GetCurrentInputMessageSource(&src) || src.deviceType == IMDT_MOUSE || src.deviceType == IMDT_UNAVAILABLE;
}
static const wchar_t kDragImgClass[] = L"TrayTrayTaskbarPinsDragImage";

// Icon of a pinned app: from its shortcut, or from the Apps folder by app ID (packaged apps)
static HBITMAP GroupIcon(void* g, int size) {
    winrt::com_ptr<IShellItemImageFactory> f;
    std::wstring lnk = GroupLinkPath(g);
    if (!lnk.empty()) SHCreateItemFromParsingName(lnk.c_str(), nullptr, IID_PPV_ARGS(f.put()));
    PCWSTR id = pGroupGetAppID ? pGroupGetAppID(g) : nullptr;
    if (!f && id) {
        std::wstring p = std::wstring(L"shell:AppsFolder\\") + id;
        SHCreateItemFromParsingName(p.c_str(), nullptr, IID_PPV_ARGS(f.put()));
    }
    HBITMAP bmp = nullptr;
    if (f) f->GetImage(SIZE{size, size}, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &bmp);
    return bmp;
}

static void DestroyDragImage() {
    if (g_msgWnd) KillTimer(g_msgWnd, kDragImageTimerId);
    if (g_dragImg) DestroyWindow(g_dragImg);
    g_dragImg = nullptr;
}

static void CreateDragImage(void* g, HMONITOR from) {
    DestroyDragImage();
    if (!g_msgWnd || g_unloading) return;
    if (!g_dragImgRegistered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = ModInstance();
        wc.lpszClassName = kDragImgClass;
        g_dragImgRegistered = RegisterClassW(&wc) != 0;
        if (!g_dragImgRegistered) return;
    }
    g_dragTrays.clear();
    UINT dpi = 96;
    for (HWND h : TrayWindows()) {
        DragTray t{h, {}, WinMonitor(h)};
        if (IsWindowVisible(h) && GetWindowRect(h, &t.r)) g_dragTrays.push_back(t);
        if (t.mon == from) dpi = GetDpiForWindow(h);
    }
    HBITMAP bmp = GroupIcon(g, MulDiv(kDragImgSize, dpi ? dpi : 96, 96));
    if (!bmp) return;
    BITMAP bm{};
    GetObjectW(bmp, sizeof(bm), &bm);
    g_dragImg = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
                                kDragImgClass, L"", WS_POPUP, 0, 0, bm.bmWidth, bm.bmHeight, nullptr, nullptr, ModInstance(),
                                nullptr);
    if (g_dragImg) {
        HDC screen = GetDC(nullptr);
        HDC mem = CreateCompatibleDC(screen);
        HGDIOBJ old = SelectObject(mem, bmp);
        POINT src{0, 0};
        SIZE sz{bm.bmWidth, bm.bmHeight};
        BLENDFUNCTION bf{AC_SRC_OVER, 0, 190, AC_SRC_ALPHA};  // slightly transparent, like Explorer's drag image
        UpdateLayeredWindow(g_dragImg, screen, nullptr, &sz, mem, &src, 0, &bf, ULW_ALPHA);
        SelectObject(mem, old);
        DeleteDC(mem);
        ReleaseDC(nullptr, screen);
        g_dragImgFrom = from;
        SetTimer(g_msgWnd, kDragImageTimerId, 15, nullptr);
    }
    DeleteObject(bmp);
}

// Follow the mouse; hidden while it's over the pin's own taskbar
static void DragImageTimerProc() {
    // also gone once the mouse button is released, in case a drag ended without being reported
    if (!g_dragImg || (g_dragByMouse && !PrimaryButtonDown())) {
        DestroyDragImage();
        return;
    }
    POINT pt;
    GetCursorPos(&pt);
    const DragTray* over = nullptr;
    for (auto& t : g_dragTrays)
        if (PtInRect(&t.r, pt)) over = &t;
    bool show = !over || over->mon != g_dragImgFrom;
    if (over && show) ReadButtonsAsync(over->h);  // the place where it's dropped
    RECT r;
    GetWindowRect(g_dragImg, &r);
    SetWindowPos(g_dragImg, HWND_TOPMOST, pt.x - (r.right - r.left) / 2, pt.y - (r.bottom - r.top) / 2, 0, 0,
                 SWP_NOSIZE | SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
}

// Pin g was dragged from the taskbar on monitor from and released over the taskbar on monitor target:
// it moves there (another taskbar only, pinned apps only), to the place index of its button list (-1: at the end)
static void* BarOnMonitor(HMONITOR m);
static bool MovePinTo(void* g, HMONITOR from, HMONITOR target, int index) {
    if (!g || !from || !target || target == from || g_s.pinsEverywhere || !Pinned(g)) return false;
    int a = MonNumber(from), b = MonNumber(target);
    if (a < 1 || b < 1) return false;
    unsigned m = (MaskOf(g) & ~(1u << (a - 1))) | (1u << (b - 1));
    if (index >= 0) PlacePin(BarOnMonitor(target), KeyOf(g), index);
    SetRule(BaseKeyOf(g), m);
    Wh_Log(L"-> Pin moved from monitor %d to %d (mask 0x%X): %ls", a, b, m, AppOf(g));
    QueueApply(g);
    return true;
}

// Taskbar (tl) on a monitor, or nullptr
static void* BarOnMonitor(HMONITOR m) {
    std::lock_guard<std::mutex> l(g_mx);
    for (void* tl : g_bars)
        if (GetMonitor_orig(tl) == m) return tl;
    return nullptr;
}

struct Float2 {  // same layout as winrt::Windows::Foundation::Point
    float x, y;
};
using DragStarted11_t = void (*)(void*, Float2);
static DragStarted11_t DragStarted11_orig;
// TaskListButton::GetPositionInSet: 1-based place of the button on its taskbar (the XAML taskbar keeps
// its buttons in the order of the taskbar's button group list)
static int (*pPositionInSet)(void*) = nullptr;
static void DragStarted11_hook(void* self, Float2 pt) {
    TT_HOOK_GUARD();
    if (g_unloading) return DragStarted11_orig(self, pt);
    if (g_dragGroup) ((IUnknown*)g_dragGroup)->Release();
    g_dragGroup = nullptr;
    POINT p{};
    GetCursorPos(&p);
    void* tl = BarOnMonitor(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST));
    g_dragFrom = tl;
    g_sortingBar = tl;
    g_sortingTick = GetTickCount();
    int pos = tl && pPositionInSet ? pPositionInSet(self) : 0;
    void* g = pos >= 1 ? GroupAtIndex(tl, pos - 1) : nullptr;
    if (g && PinnedOn(tl, g) && !g_s.pinsEverywhere) {
        ((IUnknown*)g)->AddRef();
        NoteDragInput();
        g_dragGroup = g;
        CreateDragImage(g, g_dragFrom ? GetMonitor_orig(g_dragFrom) : nullptr);
    }
    DragStarted11_orig(self, pt);
}

// Worker threads of the mod: PinsShutdown waits for them (they end quickly once g_stopping is set)
static std::mutex g_threadsMx;
static std::vector<HANDLE> g_threads;

static bool StartWorker(LPTHREAD_START_ROUTINE proc, void* param) {
    HANDLE t = CreateThread(nullptr, 0, proc, param, 0, nullptr);
    if (!t) return false;
    std::lock_guard<std::mutex> l(g_threadsMx);
    std::erase_if(g_threads, [](HANDLE h) {  // drop finished ones
        if (WaitForSingleObject(h, 0) != WAIT_OBJECT_0) return false;
        CloseHandle(h);
        return true;
    });
    g_threads.push_back(t);
    return true;
}

// The place of a drop among the buttons of a taskbar, from their positions as UI Automation reports them
// (in the order of the taskbar's button list). They are read while a pin is dragged over another taskbar,
// on a worker thread - the taskbar thread answers UI Automation itself - so that the place is known right
// away when it's dropped.
static std::mutex g_btnMx;
static HWND g_btnTray = nullptr;       // taskbar of the last reading
static std::vector<int> g_btnCenters;  // its buttons' centers (screen x)
static DWORD g_btnTick = 0;
static HANDLE g_btnEvent = nullptr;  // wakes the reader (also when the DLL stops)
static std::atomic<HWND> g_btnRequest{nullptr};
static std::atomic<bool> g_btnStarted{false};

// The centers of the task buttons of a taskbar window (false if they can't be read)
static bool ReadButtons(IUIAutomation* uia, HWND tray, std::vector<int>& centers) {
    winrt::com_ptr<IUIAutomationElement> bar;
    winrt::com_ptr<IUIAutomationCondition> cond;
    winrt::com_ptr<IUIAutomationElementArray> all;
    VARIANT cls;
    VariantInit(&cls);
    cls.vt = VT_BSTR;
    cls.bstrVal = SysAllocString(L"Taskbar.TaskListButtonAutomationPeer");
    int n = 0;
    bool ok = cls.bstrVal && SUCCEEDED(uia->ElementFromHandle(tray, bar.put())) && bar &&
              SUCCEEDED(uia->CreatePropertyCondition(UIA_ClassNamePropertyId, cls, cond.put())) &&
              SUCCEEDED(bar->FindAll(TreeScope_Descendants, cond.get(), all.put())) && all && SUCCEEDED(all->get_Length(&n));
    for (int i = 0; ok && i < n; i++) {
        winrt::com_ptr<IUIAutomationElement> e;
        RECT r{};
        if (SUCCEEDED(all->GetElement(i, e.put())) && e && SUCCEEDED(e->get_CurrentBoundingRectangle(&r)))
            centers.push_back((r.left + r.right) / 2);
    }
    VariantClear(&cls);
    return ok;
}

// One reader for the whole load, waiting for requests
static DWORD WINAPI ReadButtonsThread(LPVOID) {
    TT_HOOK_GUARD();
    bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    {
        winrt::com_ptr<IUIAutomation> uia;  // released before CoUninitialize
        if (com) CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(uia.put()));
        while (WaitForSingleObject(g_btnEvent, INFINITE) == WAIT_OBJECT_0 && !g_stopping) {
            HWND tray = g_btnRequest.exchange(nullptr);
            std::vector<int> centers;
            if (!tray || !uia || g_unloading || !ReadButtons(uia.get(), tray, centers)) continue;
            std::lock_guard<std::mutex> l(g_btnMx);
            g_btnTray = tray;
            g_btnCenters = centers;
            g_btnTick = GetTickCount();
        }
    }
    if (com) CoUninitialize();
    return 0;
}

// Read the buttons of a taskbar (at most every 250 ms)
static void ReadButtonsAsync(HWND tray) {
    if (!tray || g_unloading || g_stopping) return;
    {
        std::lock_guard<std::mutex> l(g_btnMx);
        if (g_btnTray == tray && GetTickCount() - g_btnTick < 250) return;
    }
    if (!g_btnStarted.exchange(true)) {
        g_btnEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (g_btnEvent && !StartWorker(ReadButtonsThread, nullptr)) {
            CloseHandle(g_btnEvent);
            g_btnEvent = nullptr;
        }
    }
    if (!g_btnEvent) return;
    g_btnRequest = tray;
    SetEvent(g_btnEvent);
}

// Place at a point of a taskbar (number of its buttons left of it), -1 without a fresh reading
static int ButtonIndexAt(HWND tray, POINT pt) {
    std::lock_guard<std::mutex> l(g_btnMx);
    if (!tray || g_btnTray != tray || GetTickCount() - g_btnTick > 3000) return -1;
    int i = 0;
    for (int c : g_btnCenters) i += c < pt.x;
    return i;
}

using DragCompleted11_t = void (*)(void*);
static DragCompleted11_t DragCompleted11_orig;
static void DragCompleted11_hook(void* self) {
    TT_HOOK_GUARD();
    if (g_unloading) return DragCompleted11_orig(self);
    void* g = g_dragGroup;
    g_dragGroup = nullptr;
    POINT p{};
    GetCursorPos(&p);
    HMONITOR target = nullptr;
    HWND tray = TrayAt(p, &target);
    DestroyDragImage();
    DragCompleted11_orig(self);
    if (g_dragFrom && (!target || target == GetMonitor_orig(g_dragFrom))) SaveBarOrder(g_dragFrom);
    g_sortingBar = nullptr;
    if (g && g_dragFrom) MovePinTo(g, GetMonitor_orig(g_dragFrom), target, ButtonIndexAt(tray, p));
    if (g) ((IUnknown*)g)->Release();
}

static bool RecentPinEvent();
using PersistOrder_t = void (*)(void*);
static PersistOrder_t PersistOrder_orig;
static void PersistOrder_hook(void* self) {
    TT_HOOK_GUARD();
    if (g_unloading) return PersistOrder_orig(self);
    void* tl = BarOf(self);
    // Windows also persists after pinning, and the other taskbars after it moved their buttons to
    // the new global order. Only a drag on this taskbar is the user sorting it: the taskbar under the
    // mouse, not right after pinning or unpinning.
    bool user = false;
    if (tl && !RecentPinEvent()) {
        POINT pt{};
        GetCursorPos(&pt);
        user = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST) == GetMonitor_orig(tl);
    }
    if (user) SaveBarOrder(tl);
    PersistOrder_orig(self);
    // then give every taskbar its own order back
    if (g_msgWnd && !g_s.pinsEverywhere) SetTimer(g_msgWnd, kOrderTimerId, 250, nullptr);
}

static void SaveOrderOnUnload() {
    std::lock_guard<std::mutex> l(g_orderMx);
    if (g_orderLoaded) SavePinOrderLocked();
    Wh_Log(L"-> Button order saved on unload");
}

static void OrderSaveTimerProc() {
    KillTimer(g_msgWnd, kOrderSaveTimerId);
    std::lock_guard<std::mutex> l(g_orderMx);
    if (g_orderLoaded) SavePinOrderLocked();
}

static void OrderTimerProc() {
    KillTimer(g_msgWnd, kOrderTimerId);
    RefreshBars();
    std::set<void*> bars;
    {
        std::lock_guard<std::mutex> l(g_mx);
        bars = g_bars;
    }
    for (void* tl : bars) ApplyPinOrder(tl);
}

static void SyncAll() {
    if (!pGroupVft || !pGroupItemFromWindow || !GetMonitor_orig || g_unloading) return;
    RefreshBars();
    std::set<void*> bars;
    {
        std::lock_guard<std::mutex> l(g_mx);
        bars = g_bars;
    }
    // 1. collect the groups of all taskbars (with a reference each)
    std::set<void*> groups;
    for (void* tl : bars) GroupsOfBar(tl, groups);
    // 2. windows: each window button gets its taskbar
    std::vector<HWND> wins;
    EnumWindows(CollectWnd, (LPARAM)&wins);
    int moved = 0, pinsOff = 0, pinsOn = 0;
    for (void* g : groups) {
        for (HWND h : wins) {
            void* item = GroupItem(g, h);
            if (!item) continue;
            TrackWindow(h, g);
            HMONITOR now = WinMonitor(h);
            std::set<HMONITOR> allowed;
            for (void* tl : bars) {
                HMONITOR bm = GetMonitor_orig(tl);
                if (WinAllowed(h, now, bm)) {
                    allowed.insert(bm);
                    if (!ItemOnBar(tl, g, h)) CreateOnBar((char*)tl - 0x28, g, item, 1);
                }
            }
            {
                std::lock_guard<std::mutex> l(g_mx);
                auto it = g_wins.find(h);
                if (it != g_wins.end()) it->second.bars = allowed;
            }
            ReleaseItem(item);
        }
    }
    // remove windows that are stuck on foreign taskbars
    for (void* g : groups)
        for (void* tl : bars) moved += PruneForeignItems(tl, g);
    // 3. pins: only where allowed (or where a window of the app is)
    for (void* g : groups) {
        if (!Pinned(g) || !pGetTBGroup) continue;
        for (void* tl : bars) {
            int i = -1;
            bool has = pGetTBGroup((char*)tl - 0x28, g, &i) != nullptr;
            if (ShouldShow(tl, g, nullptr)) {
                if (!has) {
                    CreateOnBar((char*)tl - 0x28, g, nullptr, 1);
                    pinsOn++;
                }
            } else if (has && !OtherWindowOnBar(tl, g, nullptr)) {
                RemovePinButton(tl, g);
                pinsOff++;
            }
        }
    }
    for (void* g : groups) ((IUnknown*)g)->Release();
    for (void* tl : bars) ApplyPinOrder(tl);  // remembered pin order of each taskbar
    TT_LOG(L"pins: sync: %d groups, %d taskbars, window fixes %d, pins removed %d, pins added %d", (int)groups.size(),
           (int)bars.size(), moved, pinsOff, pinsOn);
}

static void InitTaskbarViewHooks();
static void SyncTimerProc() {
    KillTimer(g_msgWnd, kSyncTimerId);
    InitTaskbarViewHooks();  // TRAYTRAY: Taskbar.View.dll may load after the feature was turned on
    SyncAll();
    if (++g_syncRuns < 2) SetTimer(g_msgWnd, kSyncTimerId, 5000, nullptr);  // second pass
}

// A number that goes to a new monitor: drop the old monitor's pins
static void ForgetMonitor(int n) {
    auto rules = LoadPinRules();
    for (auto& [key, mask] : rules) mask &= ~(1u << (n - 1));
    std::erase_if(rules, [](auto& kv) { return kv.second == 0; });
    SavePinRules(rules);
    LoadRules();
    {
        std::lock_guard<std::mutex> l(g_orderMx);
        LoadPinOrderLocked();
        g_pinOrder.erase(n);
        SaveOrderLocked(n);  // deletes the value
    }
    if (g_msgWnd) PostMessageW(g_msgWnd, kMsgSync, 0, 0);  // pins that lost their taskbar
    Wh_Log(L"-> Taskbar number %d reused for a new monitor", n);
}

// .lnk file behind the pin (empty for packaged apps without a shortcut)
static std::wstring GroupLinkPath(void* g) {
    PCIDLIST_ABSOLUTE p = pGroupGetShortcutIDList ? pGroupGetShortcutIDList(g) : nullptr;
    wchar_t path[MAX_PATH] = {};
    if (!p || !SHGetPathFromIDListW(p, path)) return L"";
    std::wstring s = path;
    if (s.size() < 4 || _wcsicmp(s.c_str() + s.size() - 4, L".lnk") != 0) return L"";
    return s;
}

// ---------- Bring a running app to the front instead of starting it again
// A pin on a taskbar without a window of the app (the window is on another monitor): clicking it brings the
// app's window to the front. Shift+click or middle-click starts a new instance as usual.
using Launch_t = HRESULT (*)(void*, void*, const POINT*, int);
static Launch_t Launch_orig;
static HRESULT Launch_hook(void* self, void* g, const POINT* pt, int opt) {
    TT_HOOK_GUARD();
    if (g_unloading || !g) return Launch_orig(self, g, pt, opt);
    bool wantNew = opt != 0 || (GetAsyncKeyState(VK_SHIFT) & 0x8000) || (GetAsyncKeyState(VK_MBUTTON) & 0x8000);
    if (!wantNew && TryActivateExisting(g)) return S_OK;
    return Launch_orig(self, g, pt, opt);
}

// ---------- Pin/unpin via the normal right-click menu - per taskbar
// The jump list runs in ShellExperienceHost and changes the global pin list directly.
// The mod turns this into per-taskbar pins:
//  1. Pin on taskbar X (app not pinned anywhere): Windows pins -> rule = X only
//  2. Pin on taskbar Y (app already pinned on X): the jump list on Y shows "Pin" (pin flag
//     removed briefly during ShowJumpView). Click -> Windows rereads the pin list -> add Y
//  3. Unpin on X (only pinned there): real unpin, rule removed
//  4. Unpin on X (also on Y): Windows would unpin globally -> skipped, only X is removed

static const wchar_t* AppOf(void* g) {
    PCWSTR id = (g && pGroupGetAppID) ? pGroupGetAppID(g) : nullptr;
    return id ? id : L"?";
}
static std::wstring KeyOf(void* g) { return Lower(AppOf(g)); }
// Key of the app without the suffix of "Disable grouping on the taskbar" (pin rules use it)
static std::wstring BaseKeyOf(void* g) {
    PCWSTR id = AppOf(g);
    return Lower(std::wstring(id, BaseAppIdLen(id)));
}

// Pinned group of this app (key without suffix) on any taskbar, with a reference (or nullptr).
static void* FindPinnedGroup(const std::wstring& base, void* except) {
    if (!pGroupGetAppID || !pGroupGetFlags) return nullptr;
    std::set<void*> bars;
    {
        std::lock_guard<std::mutex> l(g_mx);
        bars = g_bars;
    }
    std::set<void*> groups;
    for (void* tl : bars) GroupsOfBar(tl, groups);
    void* found = nullptr;
    for (void* o : groups) {
        if (!found && o != except && Pinned(o) && BaseKeyOf(o) == base) found = o;
        else ((IUnknown*)o)->Release();
    }
    return found;
}

// Pinned group behind a window group of "Disable grouping on the taskbar" (pins stay in place):
// the window has its own group with a suffixed app ID, the pin is a separate group. Returns the
// pinned group with a reference (release with Release), or nullptr. Without that mod an unpinned
// group next to a pinned one of the same app doesn't exist (Windows groups the window with the pin).
static void* PinGroupFor(void* g) {
    if (!g || Pinned(g)) return nullptr;
    return FindPinnedGroup(BaseKeyOf(g), g);
}

// this of a CTaskListWnd call -> known tl pointer (or nullptr)
static void* BarOf(void* self) {
    std::lock_guard<std::mutex> l(g_mx);
    if (g_bars.count(self)) return self;
    if (g_bars.count((char*)self + 0x28)) return (char*)self + 0x28;
    return nullptr;
}

static int PrimaryNumber() {
    POINT pt{0, 0};
    return MonNumber(MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY));
}

// Current mask of a pinned app (without a rule: primary taskbar only)
static unsigned MaskOf(void* g) {
    unsigned m = AssignedMonitor(g);
    if (m) return m;
    if (kPinsOnAll) {  // all connected taskbars
        std::vector<std::pair<LONG, HMONITOR>> v;
        EnumDisplayMonitors(nullptr, nullptr, MonEnum, (LPARAM)&v);
        unsigned all = 0;
        for (auto& [x, hm] : v) {
            int n = MonNumber(hm);
            if (n >= 1) all |= 1u << (n - 1);
        }
        return all;
    }
    int p = PrimaryNumber();
    return p >= 1 ? 1u << (p - 1) : 0;
}

// Real user actions only: not right after startup, not during our own flag toggle,
// only if mouse/keyboard was just used. Multiple calls (one per taskbar) count once.
static std::wstring g_lastEvt;
static DWORD g_lastEvtTick = 0;
static bool RecentPinEvent() { return g_lastEvtTick && GetTickCount() - g_lastEvtTick < 3000; }
static bool TakePinEvent(void* g, bool pin, std::wstring& key) {
    if (g_selfFlag || !g || !pGroupGetAppID) return false;
    DWORD now = GetTickCount();
    LASTINPUTINFO li{.cbSize = sizeof(li)};
    if (now - g_initTick < 10000 || !GetLastInputInfo(&li) || now - li.dwTime > 8000) return false;
    key = BaseKeyOf(g);
    std::wstring tag = (pin ? L"+" : L"-") + key;
    if (tag == g_lastEvt && now - g_lastEvtTick < 3000) return false;
    g_lastEvt = tag;
    g_lastEvtTick = now;
    return true;
}

// Most recently opened jump list (taskbar + group)
static HMONITOR g_jumpMon = nullptr;

// Monitor of the action: jump list of the last 20 s, otherwise the mouse cursor (e.g. Start menu)
static int ActionMonitor() {
    if (g_jumpMon && GetTickCount() - g_jumpTick < 20000) return MonNumber(g_jumpMon);
    POINT pt;
    GetCursorPos(&pt);
    return MonNumber(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST));
}

static void SetFakeGroup(void* g) {
    if (g) ((IUnknown*)g)->AddRef();
    if (g_fakeGroup) ((IUnknown*)g_fakeGroup)->Release();
    g_fakeGroup = g;
}

// Freshly pinned: the primary taskbar may play along briefly while reading (otherwise Windows
// unpins it right away), the follow-up removes it there again
static DWORD g_newPinTick = 0;
static bool IsNewPin(void* g) {
    return !g_newPinKey.empty() && GetTickCount() - g_newPinTick < 3000 && Pinned(g) && BaseKeyOf(g) == g_newPinKey;
}

using GroupEvt_t = void (*)(void*, void*);
static GroupEvt_t PinnedEvt_orig;
static GroupEvt_t UnpinnedEvt_orig;  // TRAYTRAY: Windows 11 signature (no flags parameter)

// A shortcut (e.g. from the desktop) dropped on a taskbar to pin it there: it lands right away where it
// was dropped (index = place in that taskbar's button list - the gap the taskbar showed while dragging)
using InsertPinned_t = HRESULT (*)(void*, void*, void*, void*, int);
static InsertPinned_t InsertPinned_orig;
static HRESULT InsertPinned_hook(void* self, void* tl, void* data, void* g, int index) {
    TT_HOOK_GUARD();
    if (g_unloading) return InsertPinned_orig(self, tl, data, g, index);
    if (tl && g && Readable(tl, 8) && *(void**)tl == pTlVftUI && Readable(g, 8) && *(void**)g == pGroupVft)
        PlacePin(tl, KeyOf(g), index);
    HRESULT hr = InsertPinned_orig(self, tl, data, g, index);
    if (SUCCEEDED(hr) && g_msgWnd && !g_s.pinsEverywhere) SetTimer(g_msgWnd, kOrderTimerId, 250, nullptr);
    return hr;
}

static void PinnedEvt_hook(void* self, void* g) {
    TT_HOOK_GUARD();
    std::wstring key;
    if (g_unloading || g_s.pinsEverywhere || !TakePinEvent(g, true, key)) {
        PinnedEvt_orig(self, g);
        return;
    }
    int mon = ActionMonitor();
    if (mon >= 1 && mon <= kMaxMon) {
        SetRule(key, 1u << (mon - 1));  // before Windows rebuilds, so that the filter already applies
        Wh_Log(L"-> Pinned on monitor %d: %ls", mon, key.c_str());
    }
    g_newPinKey = key;
    g_newPinTick = GetTickCount();
    PinnedEvt_orig(self, g);
    QueueApply(g);
}

// Really unpinned globally (last taskbar, Start menu, ...): rule removed
static void UnpinnedEvt_hook(void* self, void* g) {
    TT_HOOK_GUARD();
    UnpinnedEvt_orig(self, g);
    std::wstring key;
    if (!g_unloading && !g_s.pinsEverywhere && TakePinEvent(g, false, key)) {
        SetRule(key, 0);
        Wh_Log(L"-> Unpinned: %ls", key.c_str());
    }
}

// Most recently opened jump list: keep the group (AddRef)
static void* g_jumpGroup = nullptr;
static void SetJumpGroup(void* g) {
    if (g) ((IUnknown*)g)->AddRef();
    if (g_jumpGroup) ((IUnknown*)g_jumpGroup)->Release();
    g_jumpGroup = g;
}

// Request from the jump list (ShellExperienceHost) before it unpins globally:
// if the app is pinned on other taskbars too, only remove it from this taskbar -> 1
// "Pin to taskbar" in a trick jump list (app already pinned on another taskbar):
// Windows' PinManager removes the app from the pin list and appends it again - which moves
// it to the end on all taskbars. Instead: just add this taskbar, list unchanged.

static bool SamePinTarget(const std::wstring& path, void* g) {
    std::wstring link = GroupLinkPath(g);
    if (link.empty() || !_wcsicmp(path.c_str(), link.c_str())) return true;
    Target a, b;
    ResolveTarget(path, a);
    ResolveTarget(link, b);
    if (a.exactPath.empty() || b.exactPath.empty()) return true;  // can't tell (e.g. Squirrel apps)
    return a.exactPath == b.exactPath;
}

static bool HandleExtraPin(const wchar_t* app, const wchar_t* path) {
    void* g = g_fakeGroup;
    if (!g || GetTickCount() - g_jumpTick > 20000 || !Pinned(g)) return false;
    // Same app? By app ID if there is one, otherwise by target
    bool other = (app && *app) ? Lower(std::wstring(app, BaseAppIdLen(app))) != BaseKeyOf(g)
                               : (path && *path && !SamePinTarget(path, g));
    if (other) {  // another app was pinned
        SetFakeGroup(nullptr);
        return false;
    }
    int mon = MonNumber(g_jumpMon);
    if (mon < 1 || mon > kMaxMon) return false;
    unsigned m = MaskOf(g) | (1u << (mon - 1));
    SetRule(BaseKeyOf(g), m);
    Wh_Log(L"-> Additionally pinned on monitor %d (mask 0x%X, order kept): %ls", mon, m, AppOf(g));
    g_swallowAddKey = BaseKeyOf(g);  // SKA1 sends the app ID without suffix
    g_swallowAddTick = GetTickCount();
    QueueApply(g);
    SetFakeGroup(nullptr);
    return true;
}

static LRESULT HandleUnpinOne(const wchar_t* app) {
    if (g_s.pinsEverywhere) return 0;  // pins are global: unpin normally
    if (HandleExtraPin(app, nullptr)) return 1;
    void* g = g_jumpGroup;
    Wh_Log(L"-> Unpin request app=%ls jump=%.40ls age=%lu ms pinned=%d mask=0x%X mon=%d", app ? app : L"?",
           g ? AppOf(g) : L"-", GetTickCount() - g_jumpTick, g ? Pinned(g) : 0, g ? MaskOf(g) : 0, MonNumber(g_jumpMon));
    if (!g || GetTickCount() - g_jumpTick > 20000 || !Pinned(g)) return 0;
    int mon = MonNumber(g_jumpMon);
    unsigned mask = MaskOf(g);
    if (mon < 1 || mon > kMaxMon || !InMask(mask, mon)) return 0;
    unsigned rest = mask & ~(1u << (mon - 1));
    if (!rest) return 0;  // last taskbar: let it unpin normally
    SetRule(BaseKeyOf(g), rest);
    Wh_Log(L"-> Unpinned only from monitor %d, stays on mask 0x%X: %ls", mon, rest, AppOf(g));
    QueueApply(g);
    return 1;
}

// Jump list: show as "not pinned" on taskbars where the pin isn't allowed
using ShowJump_t = HRESULT (*)(void*, void*, void*, bool);
static ShowJump_t ShowJump_orig;
static HRESULT ShowJump_hook(void* self, void* wg, void* item, bool b) {
    TT_HOOK_GUARD();
    if (g_unloading) return ShowJump_orig(self, wg, item, b);
    void* tl = BarOf(self);
    // Window button of "Disable grouping on the taskbar": its jump list shows the pin state of the
    // separate pinned group (that mod switches to it) - so work on that group
    void* pg = tl ? PinGroupFor(wg) : nullptr;
    void* g = pg ? pg : wg;
    bool fake = false;
    if (tl && g && Pinned(g) && !ShouldShow(tl, g, nullptr) && pGroupUpdateFlags) {
        g_selfFlag = true;
        pGroupUpdateFlags(g, 0x1, 0);  // UpdateFlags(mask, value)
        fake = !Pinned(g);
    }
    HRESULT hr = ShowJump_orig(self, wg, item, b);
    if (fake) pGroupUpdateFlags(g, 0x1, 0x1);
    g_selfFlag = false;
    if (tl) {
        g_jumpMon = GetMonitor_orig(tl);
        g_jumpTick = GetTickCount();
        SetFakeGroup(fake ? g : nullptr);
        SetJumpGroup(g);
    }
    Wh_Log(L"-> Jump list on monitor %d%ls%ls: %.40ls", tl ? MonNumber(GetMonitor_orig(tl)) : 0, fake ? L" (as not pinned)" : L"",
           pg ? L" (pin of a window group)" : L"", AppOf(g));
    if (pg) ((IUnknown*)pg)->Release();
    return hr;
}

// The pin list was reread: was this the click on "Pin" in a trick jump list?
using EnumPinned_t = HRESULT (*)(void*, bool, bool, bool);
static EnumPinned_t EnumPinned_orig;
static HRESULT EnumPinned_hook(void* self, bool a, bool b, bool c) {
    TT_HOOK_GUARD();
    HRESULT hr = EnumPinned_orig(self, a, b, c);
    if (g_unloading) return hr;
    LASTINPUTINFO li{.cbSize = sizeof(li)};
    DWORD now = GetTickCount();
    void* g = g_fakeGroup;
    if (g && now - g_jumpTick < 20000 && GetLastInputInfo(&li) && now - li.dwTime < 8000 && Pinned(g)) {
        int mon = MonNumber(g_jumpMon);
        if (mon >= 1 && mon <= kMaxMon) {
            unsigned m = MaskOf(g) | (1u << (mon - 1));
            SetRule(BaseKeyOf(g), m);
            Wh_Log(L"-> Additionally pinned on monitor %d (mask 0x%X): %ls", mon, m, AppOf(g));
            QueueApply(g);
        }
        SetFakeGroup(nullptr);
    }
    return hr;
}

// ---------- "Show my taskbar apps on: All taskbars" while the feature is on
// The mod needs Windows to create every button on every taskbar (MMTaskbarMode = 0) and filters
// them itself. Instead of changing the user's setting, taskbar.dll is told that the value is 0
// while the feature is on. taskbar.dll reads it with RegGetValueW, and reads it again when the
// "TraySettings" change is broadcast, so the change applies right away and nothing is written.

static const wchar_t kAdvKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced";

using RegGetValueW_t = decltype(&RegGetValueW);
static RegGetValueW_t RegGetValueW_orig;

static bool IsTaskbarDllAddress(void* p) { return g_tbLo && (char*)p >= g_tbLo && (char*)p < g_tbHi; }

static LSTATUS WINAPI RegGetValueW_hook(HKEY hkey, LPCWSTR subKey, LPCWSTR value, DWORD flags, LPDWORD type, PVOID data,
                                        LPDWORD size) {
    TT_HOOK_GUARD();
    void* ret = _ReturnAddress();
    LSTATUS r = RegGetValueW_orig(hkey, subKey, value, flags, type, data, size);
    if (r == ERROR_SUCCESS && data && size && *size == sizeof(DWORD) && value && _wcsicmp(value, L"MMTaskbarMode") == 0 &&
        (!type || *type == REG_DWORD) && IsTaskbarDllAddress(ret)) {
        // TRAYTRAY: the window filter follows the user's real choice; resync when it changed under the override
        DWORD real = *(DWORD*)data;
        if (g_realMode.exchange(real) != real && !g_unloading && g_msgWnd) PostMessageW(g_msgWnd, kMsgResync, 0, 0);
        int forced = g_reportedAppsMode;
        if (forced >= 0) *(DWORD*)data = (DWORD)forced;
        else if (!g_unloading) *(DWORD*)data = 0;
    }
    return r;
}

// The real value of a setting (the hook only changes reads from taskbar.dll)
static DWORD ReadAdvancedDword(const wchar_t* name, DWORD def) {
    DWORD v = def, cb = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, kAdvKey, name, RRF_RT_REG_DWORD, nullptr, &v, &cb) != ERROR_SUCCESS) return def;
    return v;
}

// Make the taskbar read its settings again. Like the Settings app
// does with a broadcast, but only for the top-level windows of Explorer - the setting change is
// handled by one of them (not by the taskbar windows themselves).
// Sent synchronously: the string lives in the mod, it must not be read after an unload.
static BOOL CALLBACK NotifyExplorerWnd(HWND h, LPARAM) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId()) return TRUE;
    DWORD_PTR r = 0;
    SendMessageTimeoutW(h, WM_SETTINGCHANGE, 0, (LPARAM)L"TraySettings", SMTO_BLOCK | SMTO_ABORTIFHUNG, 2000, &r);
    return TRUE;
}
static void NotifyTaskbar() { EnumWindows(NotifyExplorerWnd, 0); }

// ---------- Pin list (twinui.pcshell.dll, in Explorer and in sihost.exe)
// "Unpin from taskbar" in the jump list ends up in the PinManager, which changes the pin list
// via CPinnedList::Modify(old, nullptr). Before that the mod asks the taskbar thread in
// Explorer: if it only applies to one taskbar, the global unpin is skipped.

static HRESULT (*pGetAppIDForPinned)(void*, PCIDLIST_ABSOLUTE, PWSTR*);
using PinModify_t = HRESULT (*)(void*, PCIDLIST_ABSOLUTE, PCIDLIST_ABSOLUTE, int);
static PinModify_t PinModify_orig;

// TRAYTRAY: only while separate pins are on (in Explorer: and the feature is active there)
static bool PinListOn() {
    if (g_mode != (uint32_t)tt::TaskbarPins::Separate) return false;
    return !g_isExplorer || (!g_unloading && !g_s.pinsEverywhere);
}

// TRAYTRAY: Explorer's message window (the shell's), not a stale one of an unloaded copy
static HWND ExplorerMsgWnd() {
    DWORD shell = 0;
    GetWindowThreadProcessId(GetShellWindow(), &shell);
    for (HWND w = FindWindowExW(HWND_MESSAGE, nullptr, kMsgClass, nullptr); w;
         w = FindWindowExW(HWND_MESSAGE, w, kMsgClass, nullptr)) {
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        if (shell && pid == shell) return w;
    }
    return nullptr;
}

// Ask Explorer whether pinning this item is only "additionally pin on this taskbar" (then the
// mod handles it and the pin list stays unchanged). Sent as "path|aumid".
static bool AskExtraPin(PCIDLIST_ABSOLUTE pidl) {
    HWND w = ExplorerMsgWnd();
    if (!w) return false;
    wchar_t path[MAX_PATH] = {};
    std::wstring data;
    if (pidl) {
        SHGetPathFromIDListW(pidl, path);
        data = path;
        std::wstring id = PidlAppId(pidl);
        if (!id.empty()) data += L'|' + id;
    }
    DWORD_PTR r = 0;
    COPYDATASTRUCT cd{0x534B5032, (DWORD)((data.size() + 1) * sizeof(wchar_t)), (void*)data.c_str()};  // "SKP2"
    return SendMessageTimeoutW(w, WM_COPYDATA, 0, (LPARAM)&cd, SMTO_ABORTIFHUNG, 1500, &r) && r == 1;
}

static HRESULT PinModify_hook(void* self, PCIDLIST_ABSOLUTE from, PCIDLIST_ABSOLUTE to, int caller) {
    TT_HOOK_GUARD();
    if (!PinListOn()) return PinModify_orig(self, from, to, caller);
    if (from && !to) {
        PWSTR app = nullptr;
        if (pGetAppIDForPinned) pGetAppIDForPinned(self, from, &app);
        HWND w = ExplorerMsgWnd();
        DWORD_PTR r = 0;
        bool onlyHere = false;
        if (w) {
            const wchar_t* s = app ? app : L"";
            COPYDATASTRUCT cd{kCopyUnpinOne, (DWORD)((wcslen(s) + 1) * sizeof(wchar_t)), (PVOID)s};
            onlyHere = SendMessageTimeoutW(w, WM_COPYDATA, 0, (LPARAM)&cd, SMTO_ABORTIFHUNG, 1500, &r) && r == 1;
        }
        TT_LOG(L"pins: pin list: unpin %s (caller %d): %s", app ? app : L"?", caller,
               !w ? L"taskbar not reachable" : onlyHere ? L"one taskbar only" : L"everywhere");
        if (app) CoTaskMemFree(app);
        if (onlyHere) return S_OK;
    }
    if (!from && to) {  // adding: does it belong to an intercepted "additionally pin"?
        PWSTR app = nullptr;
        if (pGetAppIDForPinned) pGetAppIDForPinned(self, to, &app);
        std::wstring id = app ? app : L"";
        if (app) CoTaskMemFree(app);
        std::wstring base = id.substr(0, BaseAppIdLen(id.c_str()));
        HWND w = ExplorerMsgWnd();
        DWORD_PTR r = 0;
        bool swallow = false;
        if (w && !base.empty()) {
            COPYDATASTRUCT cd{0x534B4131, (DWORD)((base.size() + 1) * sizeof(wchar_t)), (PVOID)base.c_str()};
            swallow = SendMessageTimeoutW(w, WM_COPYDATA, 0, (LPARAM)&cd, SMTO_ABORTIFHUNG, 1500, &r) && r == 1;
        }
        Wh_Log(L"-> Pin list: append %ls (caller %d)%ls", id.empty() ? L"?" : id.c_str(), caller, swallow ? L" - intercepted" : L"");
        if (swallow) return S_OK;
    }
    return PinModify_orig(self, from, to, caller);
}

// Pinning from the jump list (PinManager): if it's only "additionally on this taskbar", do it
// ourselves and don't touch the pin list at all - otherwise the app moves to the end
using PinTrusted_t = HRESULT (*)(void*, PCIDLIST_ABSOLUTE, int);
static PinTrusted_t PinTrusted_orig;
static HRESULT PinTrusted_hook(void* self, PCIDLIST_ABSOLUTE pidl, int caller) {
    TT_HOOK_GUARD();
    if (!PinListOn()) return PinTrusted_orig(self, pidl, caller);
    bool extra = AskExtraPin(pidl);
    TT_LOG(L"pins: PinManager: pin (caller %d)%s", caller, extra ? L" - additional taskbar only" : L"");
    if (extra) return S_OK;
    return PinTrusted_orig(self, pidl, caller);
}

// Queues the pin-list hooks (twinui.pcshell.dll). Explorer: optional; sihost.exe: the only job.
static bool InitPinListHooks(std::wstring* problem) {
    HMODULE tw = GetModuleHandleW(L"twinui.pcshell.dll");
    if (!tw) {
        *problem = L"twinui.pcshell.dll not loaded";
        return false;
    }
    if (g_pinListHooked) return true;
    namespace s = tt::symbols;
    WindhawkUtils::SYMBOL_HOOK pinListHooks[] = {
        {{s::kCPinnedListGetAppIDForPinnedItem}, &pGetAppIDForPinned},
        {{s::kCPinnedListModify}, &PinModify_orig, PinModify_hook},
        {{s::kPinManagerPinItemFromTrustedCaller}, &PinTrusted_orig, PinTrusted_hook, true},
    };
    std::wstring before = LastSymbolProblem();
    bool ok = HookSymbols(tw, pinListHooks, ARRAYSIZE(pinListHooks));
    std::wstring after = LastSymbolProblem();
    if (g_isExplorer) NoteSymbolProblem(before);  // optional in Explorer: not the tray copy's problem
    if (!ok) {
        *problem = after.empty() ? L"twinui.pcshell.dll symbols missing" : after;
        return false;
    }
    g_pinListHooked = true;
    TT_LOG(L"pins: pin list hooks queued (PinManager %s)", PinTrusted_orig ? L"yes" : L"no");
    return true;
}

// ---------- Label fix (Taskbar.View.dll)
// Windows bug: the XAML taskbar recycles button elements. If a former pin (44 px, no label)
// is reused for a window, it gets HasLabel=1 but isn't measured again -> the label is cut off
// (e.g. Steam, whose window is only hidden when closed).
// Workaround: have the width recalculated when the label changes or the element is reused.
// The XAML element of a TaskListButton is located 3 pointers after "this" (as in other
// Windhawk taskbar mods). Check first that a vtable from Taskbar.View.dll is there.
static uintptr_t g_tvLo = 0, g_tvHi = 0;
static IUnknown* ButtonUnknown(void* btn) {
    void** p = (void**)btn + 3;
    if (!g_tvLo || !Readable(p, sizeof(void*))) return nullptr;
    uintptr_t vt = (uintptr_t)*p;
    if (vt < g_tvLo || vt >= g_tvHi) return nullptr;
    return (IUnknown*)p;
}
static void RemeasureButton(void* btn) {
    try {
        winrt::Windows::UI::Xaml::UIElement el{nullptr};
        IUnknown* u = ButtonUnknown(btn);
        if (u && SUCCEEDED(u->QueryInterface(winrt::guid_of<winrt::Windows::UI::Xaml::UIElement>(), winrt::put_abi(el))) && el)
            el.InvalidateMeasure();
    } catch (...) {
    }
}
using BtnHasLabel_t = void (*)(void*, bool);
static BtnHasLabel_t BtnHasLabel_orig;
static void BtnHasLabel_hook(void* s, bool v) {
    TT_HOOK_GUARD();
    BtnHasLabel_orig(s, v);
    if (!g_unloading) RemeasureButton(s);
}
using BtnPrepared_t = void (*)(void*, bool);
static BtnPrepared_t BtnPrepared_orig;
static void BtnPrepared_hook(void* s, bool v) {
    TT_HOOK_GUARD();
    BtnPrepared_orig(s, v);
    if (v && !g_unloading) RemeasureButton(s);
}

static void QueueTaskbarViewHooks(HMODULE tv) {
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(tv);
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const BYTE*>(tv) + dos->e_lfanew);
    g_tvLo = (uintptr_t)tv;
    g_tvHi = g_tvLo + nt->OptionalHeader.SizeOfImage;
    namespace s = tt::symbols;
    WindhawkUtils::SYMBOL_HOOK taskbarViewHooks[] = {
        {{s::kTaskListButtonHasLabel}, &BtnHasLabel_orig, BtnHasLabel_hook, true},
        {{s::kTaskListButtonPrepared}, &BtnPrepared_orig, BtnPrepared_hook, true},
        {{s::kTaskListButtonDragStarted}, &DragStarted11_orig, DragStarted11_hook, true},
        {{s::kTaskListButtonDragCompleted}, &DragCompleted11_orig, DragCompleted11_hook, true},
        {{s::kTaskListButtonGetPositionInSet}, &pPositionInSet, nullptr, true},
    };
    std::wstring before = LastSymbolProblem();
    HookSymbols(tv, taskbarViewHooks, ARRAYSIZE(taskbarViewHooks));
    NoteSymbolProblem(before);
    g_taskbarViewHooked = true;
    TT_LOG(L"pins: label fix %s, pin drag %s", (BtnHasLabel_orig && BtnPrepared_orig) ? L"active" : L"partial",
           (DragStarted11_orig && DragCompleted11_orig && pPositionInSet) ? L"active" : L"MISSING");
}

// Taskbar.View.dll is loaded after Explorer starts: hooked at init when it's there, otherwise on the
// taskbar thread once it shows up (from the sync timer)
static void InitTaskbarViewHooks() {
    if (g_taskbarViewHooked) return;
    HMODULE tv = GetModuleHandleW(L"Taskbar.View.dll");
    if (!tv) return;
    QueueTaskbarViewHooks(tv);
    Wh_ApplyHookOperations();
}

static void CleanupOnTrayThread() {
    if (g_msgWnd) SendMessageW(g_msgWnd, kMsgCleanup, 0, 0);
}

}  // namespace

namespace tt::shell {

bool PinsInit() {
    g_isExplorer = true;
    HMODULE tb = GetModuleHandleW(L"taskbar.dll");
    if (!tb) tb = LoadLibraryExW(L"taskbar.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!tb) {
        SetProblem(L"taskbar.dll not loaded");
        return false;
    }
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(tb);
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const BYTE*>(tb) + dos->e_lfanew);
    g_tbLo = (char*)tb;
    g_tbHi = g_tbLo + nt->OptionalHeader.SizeOfImage;

    namespace s = tt::symbols;
    WindhawkUtils::SYMBOL_HOOK hooks[] = {
        // required: the window filter
        {{s::kCTaskGroupGetAppID}, &pGroupGetAppID},
        {{s::kCTaskGroupGetFlags}, &pGroupGetFlags},
        {{s::kCTaskGroupGetShortcutIDList}, &pGroupGetShortcutIDList},
        {{s::kCTaskGroupGetItemFromWindow}, &pGroupItemFromWindow},
        {{s::kCTaskGroupVftable}, &pGroupVft},
        {{s::kCTaskListWndTaskCreated}, &TaskCreated_orig, TaskCreated_hook},
        {{s::kCTaskListWndTaskCreatedInternal}, &TaskCreatedInt_orig, TaskCreatedInt_hook},
        {{s::kCTaskListWndTaskInclusionChanged}, &TaskIncl_orig, TaskIncl_hook},
        {{s::kCTaskListWndTaskDestroyed}, &TaskDestroyed_orig, TaskDestroyed_hook},
        {{s::kCTaskListWndGetMonitor}, &GetMonitor_orig, GetMonitor_hook},
        {{s::kCTaskListWndIsTaskAllowed}, &IsAllowed_orig, IsAllowed_hook},
        {{s::kCTaskListWndGetTBGroupFromGroup}, &pGetTBGroup},
        {{s::kCTaskListWndGetButtonGroupCount}, &pGetButtonGroupCount},
        {{s::kCTaskListWndVftableUI}, &pTlVftUI},
        {{s::kCTaskListWndVftableWnd}, &pTlVftWnd},
        {{s::kCTaskBtnGroupGetNumItems}, &pBtnGetNumItems},
        {{s::kCTaskBtnGroupGetTaskItem}, &pBtnGetTaskItem},
        {{s::kCWindowTaskItemGetWindow}, &pItemGetWindow},
        {{s::kCWindowTaskItemVftable}, &pWindowItemVft},
        {{s::kCImmersiveTaskItemGetWindow}, &pImmersiveItemGetWindow},
        {{s::kCImmersiveTaskItemVftable}, &pImmersiveItemVft},
        {{s::kCTaskBandHandleMonitorChanged}, &MonChanged_orig, MonChanged_hook},
        // optional: a taskbar is still recognized by its CImpWndProc vtable / no bring-to-front
        {{s::kCTaskListWndVftableSite}, &pTlVftOther[0], nullptr, true},
        {{s::kCTaskListWndVftableDrop}, &pTlVftOther[1], nullptr, true},
        {{s::kCTaskListWndVftableCapture}, &pTlVftOther[2], nullptr, true},
        {{s::kCTaskListWndVftableObject}, &pTlVftOther[3], nullptr, true},
        {{s::kCTaskListWndVftableUnknown}, &pTlVftOther[4], nullptr, true},
        {{s::kCTaskBandLaunch}, &Launch_orig, Launch_hook, true},
        // separate pins (all needed for that mode)
        {{s::kCTaskGroupUpdateFlags}, &pGroupUpdateFlags, nullptr, true},
        {{s::kCTaskListWndShowJumpView}, &ShowJump_orig, ShowJump_hook, true},
        {{s::kCTaskBandEnumPinnedItems}, &EnumPinned_orig, EnumPinned_hook, true},
        {{s::kCTaskListWndSetRelativeTaskOrder}, &SetOrder_orig, SetOrder_hook, true},
        {{s::kCTaskListWndHandleTaskGroupPinned}, &PinnedEvt_orig, PinnedEvt_hook, true},
        {{s::kCTaskListWndHandleTaskGroupUnpinned}, &UnpinnedEvt_orig, UnpinnedEvt_hook, true},
        {{s::kCTaskBandInsertPinnedItem}, &InsertPinned_orig, InsertPinned_hook, true},
        // button order per taskbar (optional)
        {{s::kCTaskGroupGetVisualOrder}, &GetVisualOrder_orig, GetVisualOrder_hook, true},
        {{s::kCTaskListWndUpdateVisualTaskOrder}, &UpdateVisual11_orig, UpdateVisual11_hook, true},
        {{s::kCTaskListWndCreateTBGroup}, &CreateTBGroup_orig, CreateTBGroup_hook, true},
        {{s::kCTaskListWndPersistVisualOrder}, &PersistOrder_orig, PersistOrder_hook, true},
    };
    // A problem here belongs to this feature only: keep it out of the tray copy's symbol status.
    std::wstring before = LastSymbolProblem();
    bool ok = HookSymbols(tb, hooks, ARRAYSIZE(hooks));
    std::wstring problem = LastSymbolProblem();
    NoteSymbolProblem(before);
    if (!ok) {
        SetProblem(problem.empty() ? L"taskbar.dll symbols missing" : problem);
        TT_LOG(L"pins: unavailable: %s", problem.c_str());
        return false;
    }
    InitDpaOffset();
    void* regGetValue = GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "RegGetValueW");
    if (!regGetValue ||
        !WindhawkUtils::SetFunctionHook(reinterpret_cast<RegGetValueW_t>(regGetValue), RegGetValueW_hook, &RegGetValueW_orig)) {
        SetProblem(L"RegGetValueW hook failed");
        return false;
    }
    g_separateAvailable = pGroupUpdateFlags && ShowJump_orig && EnumPinned_orig && SetOrder_orig && PinnedEvt_orig &&
                          UnpinnedEvt_orig;
    std::wstring pinListProblem;
    bool pinList = InitPinListHooks(&pinListProblem);
    if (HMODULE tv = GetModuleHandleW(L"Taskbar.View.dll")) QueueTaskbarViewHooks(tv);
    TT_LOG(L"pins: available; separate pins %s, pin order %s, pin list in Explorer %s", g_separateAvailable ? L"yes" : L"NO",
           (GetVisualOrder_orig && UpdateVisual11_orig && PersistOrder_orig) ? L"yes" : L"partial",
           pinList ? L"yes" : pinListProblem.c_str());
    g_available = true;
    return true;
}

void PinsSetMode(tt::TaskbarPins mode) {
    g_mode = (uint32_t)mode;
    if (!g_available) return;
    bool on = mode != tt::TaskbarPins::Off;
    bool everywhere = !(mode == tt::TaskbarPins::Separate && g_separateAvailable);
    if (on && !g_unloading) {
        if (g_s.pinsEverywhere == everywhere) return;
        // shared <-> separate: off and on again, so that every taskbar is rebuilt in the order of the new mode
        PinsSetMode(tt::TaskbarPins::Off);
        g_mode = (uint32_t)mode;
    }
    if (on) {
        g_s.pinsEverywhere = everywhere;
        LoadRules();
        g_realMode = ReadAdvancedDword(L"MMTaskbarMode", 0);
        g_initTick = GetTickCount();
        g_msgWndFailed = false;
        g_reportedAppsMode = -1;
        g_unloading = false;
        RunOnTrayThread(EnsureMsgWnd);
        NotifyTaskbar();  // taskbar.dll reads MMTaskbarMode = 0 and rebuilds its buttons through the filter
        TT_LOG(L"pins: on (%s, MMTaskbarMode %lu)", everywhere ? L"shared" : L"separate", g_realMode.load());
    } else if (!g_unloading) {
        // Give the taskbar its normal buttons back: a change of the "show taskbar apps on" mode makes it
        // recreate all of them. If the real value is 0 too (what was reported), another value is reported
        // first so that the taskbar rebuilds at all.
        g_unloading = true;
        if (!RunOnTrayThread(CleanupOnTrayThread)) g_msgWnd = nullptr;  // no taskbar thread: keep the references
        if (ReadAdvancedDword(L"MMTaskbarMode", 0) == 0) {
            g_reportedAppsMode = 1;
            NotifyTaskbar();
        }
        g_reportedAppsMode = -1;
        NotifyTaskbar();  // taskbar.dll reads the real value again and rebuilds its buttons natively
        TT_LOG(L"pins: off");
    }
}

void PinsShutdown() {
    if (g_isExplorer) PinsSetMode(tt::TaskbarPins::Off);
    g_mode = (uint32_t)tt::TaskbarPins::Off;
    g_stopping = true;
    if (g_btnEvent) SetEvent(g_btnEvent);  // the button reader ends
    std::vector<HANDLE> threads;
    {
        std::lock_guard<std::mutex> l(g_threadsMx);
        threads.swap(g_threads);
    }
    for (HANDLE t : threads) {
        WaitForSingleObject(t, 5000);
        CloseHandle(t);
    }
    if (g_btnEvent) CloseHandle(g_btnEvent);
    g_btnEvent = nullptr;
    if (g_msgClassRegistered && !g_msgWnd && UnregisterClassW(kMsgClass, ModInstance())) g_msgClassRegistered = false;
    if (g_dragImgRegistered && !g_dragImg && UnregisterClassW(kDragImgClass, ModInstance())) g_dragImgRegistered = false;
}

PinsState PinsCurrentState(std::wstring* reason, uint32_t* features) {
    reason->clear();
    *features = 0;
    auto mode = (tt::TaskbarPins)g_mode.load();
    if (mode == tt::TaskbarPins::Off) return PinsState::Off;
    if (!g_available) {
        std::lock_guard<std::mutex> l(g_problemMx);
        *reason = g_problem;
        return PinsState::Unavailable;
    }
    if (!ReadAdvancedDword(L"MMTaskbarEnabled", 0)) {
        *reason = L"one taskbar only (Show my taskbar on all displays is off)";
        return PinsState::NotNeeded;
    }
    if (mode == tt::TaskbarPins::Shared && ReadAdvancedDword(L"MMTaskbarMode", 0) == 0) {
        *reason = L"Windows already shows taskbar apps on all taskbars";
        return PinsState::NotNeeded;
    }
    if (g_unloading) return PinsState::Off;
    *features |= FeatPinsAllTaskbars;
    if (!g_s.pinsEverywhere) *features |= FeatPinsSeparate;
    if (!g_s.pinsEverywhere && g_pinListHooked) *features |= FeatPinList;
    if (mode == tt::TaskbarPins::Separate && g_s.pinsEverywhere)
        *reason = L"separate pins unavailable (taskbar.dll symbols missing); showing the same pins on every taskbar";
    return PinsState::Active;
}

bool PinListInit(std::wstring* reason) {
    g_isExplorer = false;
    if (!InitPinListHooks(reason)) return false;
    return true;
}

void PinListSetMode(tt::TaskbarPins mode) { g_mode = (uint32_t)mode; }

bool PinListActive() { return g_pinListHooked && g_mode == (uint32_t)tt::TaskbarPins::Separate; }

}  // namespace tt::shell
