// TrayTray explorer side: pinned apps on every taskbar. Reduced port of the Windhawk mod "Independent taskbar per
// monitor" v1.7.2 by 2ndSky95 (MIT, pristine copy in third_party/taskbar-independent-per-monitor). Local changes are
// marked TRAYTRAY; everything else keeps upstream's logic and comments.
//
// Windows 11 shows pinned apps on secondary taskbars only in the "All taskbars" mode (MMTaskbarMode = 0), which also
// repeats every window button on every taskbar. While the feature is on, taskbar.dll is told that the value is 0
// (RegGetValueW, reads from taskbar.dll only, nothing is written), so Windows creates every button on every taskbar,
// and the window buttons are filtered back to what the user's real setting asks for:
//   MMTaskbarMode 2 ("taskbar where the window is open"): window buttons only on their monitor's taskbar
//   MMTaskbarMode 1 ("main taskbar and taskbar where the window is open"): the primary also shows every window
//   MMTaskbarMode 0 / MMTaskbarEnabled 0: Windows already shows everything (or there is one taskbar): nothing to filter
// Pins stay on every taskbar.
//
// TRAYTRAY: kept from upstream: the window filter (IsTaskAllowed, _TaskCreated, TaskInclusionChanged, TaskDestroyed),
// the redistribution when a window changes monitors, the startup sync and "clicking the pin of a running app brings
// its window to the front". Removed: per-taskbar pins, rules and order, pin drag, jump list, animation, launching on the
// clicked monitor, "always on all taskbars" list, Windows 10, sihost.exe/RuntimeBroker.exe. Settings come from
// Local\TrayTray.ShellState (shell.cpp calls PinsSetActive); the window mode follows the real MMTaskbarMode.
#include "windhawk_utils.h"
#include "symbol_list.h"
#include "tt_shell.h"

#include <windows.h>
#include <intrin.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <propsys.h>
#include <appmodel.h>

#include <atomic>
#include <cwchar>
#include <cwctype>
#include <list>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <winrt/base.h>

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace {

// ---------- Callable taskbar functions (resolved only, not hooked)

PCWSTR (*pGroupGetAppID)(void*);
DWORD (*pGroupGetFlags)(void*);
PCIDLIST_ABSOLUTE (*pGroupGetShortcutIDList)(void*);
HWND (*pItemGetWindow)(void*);   // CWindowTaskItem::GetWindow (resolved only)
void* pWindowItemVft = nullptr;  // class identity of CWindowTaskItem
HWND (*pImmersiveItemGetWindow)(void*);  // CImmersiveTaskItem::GetWindow (resolved only)
void* pImmersiveItemVft = nullptr;       // class identity of CImmersiveTaskItem
HRESULT (*pGroupItemFromWindow)(void*, HWND, void**) = nullptr;  // CTaskGroup::GetItemFromWindow

// TRAYTRAY: feature state. g_active gates every hook: while it is false they pass straight through.
std::atomic<bool> g_available{false};  // hooks resolved and queued
std::atomic<bool> g_wanted{false};     // requested by the controller (ShellState)
std::atomic<bool> g_active{false};     // filtering and the MMTaskbarMode override are on
std::atomic<DWORD> g_realMode{0};      // the user's real MMTaskbarMode, as last read
std::mutex g_problemMx;
std::wstring g_problem;  // why the feature is unavailable

// ---------- Helpers

std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

const wchar_t kAdvKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced";

// The real value of a setting (the hook only changes reads from taskbar.dll)
DWORD ReadAdvancedDword(const wchar_t* name, DWORD def) {
    DWORD v = def, cb = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, kAdvKey, name, RRF_RT_REG_DWORD, nullptr, &v, &cb) != ERROR_SUCCESS) return def;
    return v;
}

// TRAYTRAY: upstream's "windowMode" setting, derived from the real MMTaskbarMode.
// 0 = own monitor only, 1 = primary shows all, 2 = all taskbars (nothing to filter)
int WindowMode() {
    DWORD m = g_realMode.load();
    return m == 2 ? 0 : m == 1 ? 1 : 2;
}

bool MonIsPrimary(HMONITOR m) {
    MONITORINFO mi{.cbSize = sizeof(mi)};
    return m && GetMonitorInfoW(m, &mi) && (mi.dwFlags & MONITORINFOF_PRIMARY);
}

std::wstring ProcPath(DWORD pid) {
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

const PROPERTYKEY kAumid = {{0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}}, 5};

// App ID (System.AppUserModel.ID) from a property store
std::wstring StoreAppId(IPropertyStore* ps) {
    std::wstring r;
    PROPVARIANT pv;
    PropVariantInit(&pv);
    if (ps && SUCCEEDED(ps->GetValue(kAumid, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) r = pv.pwszVal;
    PropVariantClear(&pv);
    return r;
}

std::wstring WindowAppId(HWND h) {
    winrt::com_ptr<IPropertyStore> ps;
    if (FAILED(SHGetPropertyStoreForWindow(h, IID_PPV_ARGS(ps.put())))) return L"";
    return StoreAppId(ps.get());
}

// Shortcut file, loaded read-only (nullptr if that fails)
winrt::com_ptr<IShellLinkW> LoadLink(const std::wstring& path) {
    winrt::com_ptr<IShellLinkW> sl;
    winrt::com_ptr<IPersistFile> pf;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(sl.put()))) ||
        FAILED(sl->QueryInterface(IID_PPV_ARGS(pf.put()))) || FAILED(pf->Load(path.c_str(), STGM_READ))) {
        return nullptr;
    }
    return sl;
}

// App ID of a packaged app (e.g. Windows Notepad) via its process
std::wstring PackageAppId(HWND h) {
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

std::wstring FileName(const std::wstring& p) {
    size_t i = p.find_last_of(L"\\/");
    return i == std::wstring::npos ? p : p.substr(i + 1);
}

std::wstring DirOf(const std::wstring& p) {
    size_t i = p.find_last_of(L"\\/");
    return i == std::wstring::npos ? L"" : p.substr(0, i + 1);
}

void ResolveTarget(const std::wstring& path, Target& t) {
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

bool PathMatches(FindCtx* c, DWORD pid) {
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
const size_t kLastMonMax = 2000, kLastMonKeep = 1800;
std::mutex g_lastMonMx;
std::list<HWND> g_lastMonLru;  // most recently used first
std::map<HWND, std::pair<HMONITOR, std::list<HWND>::iterator>> g_lastMon;

void LastMonSet(HWND h, HMONITOR m) {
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

HMONITOR LastMonGet(HWND h) {
    std::lock_guard<std::mutex> l(g_lastMonMx);
    auto it = g_lastMon.find(h);
    if (it == g_lastMon.end()) return nullptr;
    g_lastMonLru.splice(g_lastMonLru.begin(), g_lastMonLru, it->second.second);
    return it->second.first;
}

void LastMonForget(HWND h) {
    std::lock_guard<std::mutex> l(g_lastMonMx);
    auto it = g_lastMon.find(h);
    if (it == g_lastMon.end()) return;
    g_lastMonLru.erase(it->second.second);
    g_lastMon.erase(it);
}

void LastMonClear() {
    std::lock_guard<std::mutex> l(g_lastMonMx);
    g_lastMon.clear();
    g_lastMonLru.clear();
}

// remember: the window is tracked, so its monitor is stored for later (see above)
HMONITOR WinMonitor(HWND h, bool remember = false) {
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

BOOL CALLBACK EnumProc(HWND h, LPARAM lp) {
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

bool TryActivateExisting(void* g) {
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
// every taskbar. The mod only filters window buttons: only on the taskbar of the monitor the window is on.

using TaskCreated_t = HRESULT (*)(void*, void*, void*);
TaskCreated_t TaskCreated_orig;
using MonSelf_t = HMONITOR (*)(void*);
MonSelf_t GetMonitor_orig;
using TaskCreatedInt_t = HRESULT (*)(void*, void*, void*, int);
TaskCreatedInt_t TaskCreatedInt_orig;
TaskCreated_t TaskIncl_orig;
TaskCreated_t TaskDestroyed_orig;  // TRAYTRAY: Windows 11 signature only (no flags parameter)

std::mutex g_mx;
std::set<void*> g_bars;  // tl pointers of all taskbars
// Windows with a taskbar button, by window handle. The group is held with a reference so it
// stays valid; the task item itself is fetched from the group when it's needed (GroupItem).
struct WinInfo {
    void* g = nullptr;
    HMONITOR mon = nullptr;   // last known monitor
    std::set<HMONITOR> bars;  // taskbars (by monitor) the button is on
    bool frame = false;       // UWP frame window (ApplicationFrameWindow)
};
std::map<HWND, WinInfo> g_wins;
// Message window on the taskbar thread. The timers belong to this thread and must be removed
// there too - otherwise Windows calls the timer procedures in the unloaded DLL (crash).
HWND g_msgWnd = nullptr;
bool g_msgWndFailed = false;  // creating it failed, don't retry on every call
wchar_t g_msgClass[64];       // TRAYTRAY: unique per load, so a class of an earlier load is never reused
bool g_msgClassRegistered = false;
const UINT kMsgCleanup = WM_APP + 0x51;
const UINT kMsgResync = WM_APP + 0x52;  // TRAYTRAY: posted when the real MMTaskbarMode changed
const UINT_PTR kReevalTimerId = 1;
const UINT_PTR kSyncTimerId = 3;
const UINT_PTR kPruneTimerId = 5;
const UINT_PTR kFrameTimerId = 6;
void SyncTimerProc();

// Window handle of a button even if the window is already destroyed (for cleanup) - only if it
// is definitely a CWindowTaskItem or a CImmersiveTaskItem (UWP apps such as Settings)
HWND ItemWindowRaw(void* item) {
    if (!item) return nullptr;
    void* vft = *(void**)item;
    if (vft && vft == pWindowItemVft && pItemGetWindow) return pItemGetWindow(item);
    if (vft && vft == pImmersiveItemVft && pImmersiveItemGetWindow) return pImmersiveItemGetWindow(item);
    return nullptr;
}

// Window of a button
HWND ItemWindow(void* item) {
    HWND h = ItemWindowRaw(item);
    return (h && IsWindow(h)) ? h : nullptr;
}

HMONITOR ItemMonitor(void* item) { return WinMonitor(ItemWindow(item)); }

// Windows doesn't report monitor changes of UWP frame windows to the taskbar: while one is
// tracked, a timer checks their monitor
bool g_frameTimer = false;

bool IsFrameWindow(HWND h) {
    wchar_t cls[32];
    return GetClassNameW(h, cls, ARRAYSIZE(cls)) && !wcscmp(cls, L"ApplicationFrameWindow");
}

void TrackWindow(HWND h, void* g) {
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
    if (frame && g_msgWnd && !g_frameTimer && g_active) g_frameTimer = SetTimer(g_msgWnd, kFrameTimerId, 500, nullptr) != 0;
}

void UntrackWindow(HWND h) {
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
void ReleaseWindows(bool all) {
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

bool Pinned(void* g) { return pGroupGetFlags && (pGroupGetFlags(g) & 0x1); }

// May the window h (on monitor wm) be shown on the taskbar of monitor bar?
bool WinAllowed(HWND, HMONITOR wm, HMONITOR bar) {
    if (!wm || wm == bar) return true;  // monitor unknown -> don't filter
    int mode = WindowMode();
    if (mode == 2) return true;
    return mode == 1 && MonIsPrimary(bar);
}

// true = show on this taskbar. TRAYTRAY: pins are shown on every taskbar.
bool ShouldShow(void* tl, void* g, void* item) {
    if (!g || !GetMonitor_orig || !item) return true;
    HMONITOR bar = GetMonitor_orig(tl);
    HWND h = ItemWindow(item);
    return WinAllowed(h, WinMonitor(h), bar);
}

void QueueReeval(HWND h);
void EnsureMsgWnd();
bool OnTrayThread();
bool AddBar(void* tl);

HRESULT TaskCreated_hook(void* self, void* g, void* item) {
    TT_HOOK_GUARD();
    if (!g_active) return TaskCreated_orig(self, g, item);
    if (!g_msgWnd && !g_msgWndFailed && OnTrayThread()) EnsureMsgWnd();  // taskbar thread only
    if (!AddBar(self)) return TaskCreated_orig(self, g, item);  // unknown layout: don't filter
    if (item && g) {
        if (HWND h = ItemWindow(item)) TrackWindow(h, g);
    }
    return TaskCreated_orig(self, g, item);
}

// ---------- Restrict the windows of a group to one taskbar
// When an app gets a button group on a taskbar for the first time, Windows puts ALL
// windows of this app into it (e.g. the Steam main window next to the friends list,
// WhatsApp next to a call, windows next to the replacement pin). Right after that -
// before drawing - take out all windows that are on another monitor again.

void* (*pGetTBGroup)(void*, void*, int*);  // CTaskListWnd::_GetTBGroupFromGroup
// Window button of a group for a window (or nullptr). CTaskGroup::GetItemFromWindow returns
// the item with a reference (COM out parameter), free it with ReleaseItem.
void* GroupItem(void* g, HWND h) {
    void* item = nullptr;
    if (!pGroupItemFromWindow || FAILED(pGroupItemFromWindow(g, h, &item))) return nullptr;
    return item;
}
void ReleaseItem(void* item) {
    if (item) ((IUnknown*)item)->Release();
}

const wchar_t* AppOf(void* g) {
    PCWSTR id = (g && pGroupGetAppID) ? pGroupGetAppID(g) : nullptr;
    return id ? id : L"?";
}

BOOL CALLBACK CollectWnd(HWND h, LPARAM lp) {
    if (IsWindowVisible(h) || IsIconic(h)) ((std::vector<HWND>*)lp)->push_back(h);
    return TRUE;
}

bool Readable(const void* p, size_t n) {
    MEMORY_BASIC_INFORMATION mi;
    if (!VirtualQuery(p, &mi, sizeof(mi)) || mi.State != MEM_COMMIT) return false;
    if (mi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
    return (char*)p + n <= (char*)mi.BaseAddress + mi.RegionSize;
}

// Walk the entries of g's button group on the taskbar and remove windows that are on another
// monitor. Directly via the taskbar's button group - GetItemFromWindow doesn't always
// return the same object that is on the taskbar.
int (*pBtnGetNumItems)(void*) = nullptr;       // CTaskBtnGroup::GetNumItems
void* (*pBtnGetTaskItem)(void*, int) = nullptr;  // CTaskBtnGroup::GetTaskItem

// All button groups of a taskbar: CDPA<ITaskBtnGroup> in CTaskListWnd. The offset is taken
// from the code of GetButtonGroupCount ("mov rdx,[rcx+disp32]") at runtime.
// With "never combine" every window has its own group - _GetTBGroupFromGroup only finds
// the first one.
void* pGetButtonGroupCount = nullptr;
int g_dpaOffset = -1;  // from tl; -1 = unknown/disabled

void InitDpaOffset() {
    const unsigned char* p = (const unsigned char*)pGetButtonGroupCount;
    if (p && Readable(p, 8) && p[0] == 0x48 && p[1] == 0x8B && p[2] == 0x91) {
        int d = *(const int*)(p + 3);
        if (d > 0 && d < 0x1000) g_dpaOffset = d;
    }
    TT_LOG(L"pins: button group list %s (0x%X)", g_dpaOffset > 0 ? L"found" : L"NOT found", g_dpaOffset);
}

void* pGroupVft = nullptr;  // CTaskGroup identity (ITaskGroup)

// The image of taskbar.dll, set at init: the button groups' vtables must be inside it
char* g_tbLo = nullptr;
char* g_tbHi = nullptr;

// The button groups of a taskbar in their order, each with its group (ITaskBtnGroup::GetGroup =
// vtable[6], as Windows itself calls it; nullptr for an entry that doesn't look like a button group).
// The list is the CDPA at tl + g_dpaOffset: { int cp; void** pp; ... }, as in _GetTBGroupFromGroup
// ("mov rcx,[rax+8]"). No references.
struct BtnGroup {
    void* tbg;
    void* g;
};
std::vector<BtnGroup> BtnGroupList(void* tl) {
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
bool IsGroup(void* g) { return g && pGroupVft && Readable(g, sizeof(void*)) && *(void**)g == pGroupVft; }

std::vector<void*> BtnGroupsOf(void* tl, void* g) {
    std::vector<void*> r;
    for (auto& e : BtnGroupList(tl))
        if (g && e.g == g) r.push_back(e.tbg);
    return r;
}

// The items of window h that are on the taskbar (from its button groups, no reference)
std::vector<void*> ItemsOfWindowOnBar(void* tl, void* g, HWND h) {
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
bool ItemOnBar(void* tl, void* g, HWND h) {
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

int PruneForeignItems(void* tl, void* g) {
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
    if (!foreign.empty()) Wh_Log(L"-> removed %d foreign window(s) (of %d) %.40ls", (int)foreign.size(), cnt, AppOf(g));
    return (int)foreign.size();
}
// Check deferred: the visible taskbar (XAML) processes the insertion a bit later - removing
// it immediately would have no effect there and leave ghost buttons behind.
std::set<std::pair<void*, void*>> g_prune;  // (tl, group) with AddRef on the group

void QueuePrune(void* tl, void* g) {
    if (!g_msgWnd || !g) return;
    if (g_prune.insert({tl, g}).second) ((IUnknown*)g)->AddRef();
    SetTimer(g_msgWnd, kPruneTimerId, 60, nullptr);
}

void RefreshBars();
void PruneTimerProc() {
    KillTimer(g_msgWnd, kPruneTimerId);
    RefreshBars();  // drops requests for taskbars that no longer exist
    auto v = std::move(g_prune);
    g_prune.clear();
    for (auto& p : v) {
        PruneForeignItems(p.first, p.second);
        ((IUnknown*)p.second)->Release();
    }
}

void ReleasePrune() {
    for (auto& p : g_prune) ((IUnknown*)p.second)->Release();
    g_prune.clear();
}
void ReleasePruneFor(const std::set<void*>& live) {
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
HRESULT CreateOnBar(void* self, void* g, void* item, int a) {
    HRESULT hr = TaskCreatedInt_orig(self, g, item, a);
    QueuePrune((char*)self + 0x28, g);  // remove windows of other monitors that slipped in (deferred)
    return hr;
}

// this of a CTaskListWnd call -> known tl pointer (or nullptr)
void* BarOf(void* self) {
    std::lock_guard<std::mutex> l(g_mx);
    if (g_bars.count(self)) return self;
    if (g_bars.count((char*)self + 0x28)) return (char*)self + 0x28;
    return nullptr;
}

// The visible taskbar (XAML) builds its buttons from the WHOLE app group and asks
// CTaskListWnd::IsTaskAllowed for each window - this is how Windows filters in the "taskbar
// where the window is open" mode. Here: only windows on this taskbar's monitor are allowed.
using IsAllowed_t = bool (*)(void*, void*);
IsAllowed_t IsAllowed_orig;
bool IsAllowed_hook(void* self, void* item) {
    TT_HOOK_GUARD();
    bool r = IsAllowed_orig(self, item);
    if (!g_active || !r || !item || !GetMonitor_orig) return r;
    HMONITOR im = ItemMonitor(item);
    if (!im) return r;
    void* tl = BarOf(self);
    if (!tl) return r;
    return WinAllowed(ItemWindow(item), im, GetMonitor_orig(tl));
}

HRESULT TaskCreatedInt_hook(void* self, void* g, void* item, int a) {
    TT_HOOK_GUARD();
    if (!g_active) return TaskCreatedInt_orig(self, g, item, a);
    void* tl = BarOf(self);
    if (!tl) return TaskCreatedInt_orig(self, g, item, a);  // taskbar not known (yet): don't filter
    if (!ShouldShow(tl, g, item)) {
        // window is elsewhere: show the pin
        if (item && Pinned(g)) return CreateOnBar(self, g, nullptr, a);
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

HRESULT TaskIncl_hook(void* self, void* g, void* item) {
    TT_HOOK_GUARD();
    HRESULT hr = TaskIncl_orig(self, g, item);
    if (!g_active) return hr;
    // UWP frame windows get their buttons through here, bypassing IsTaskAllowed on other taskbars
    HWND h = ItemWindow(item);
    if (h && g && IsFrameWindow(h)) {
        TrackWindow(h, g);
        QueuePrune(self, g);
    }
    return hr;
}

HRESULT TaskDestroyed_hook(void* self, void* g, void* item) {
    TT_HOOK_GUARD();
    if (g_active) {
        HWND h = ItemWindowRaw(item);  // the window may already be destroyed
        if (h) UntrackWindow(h);
    }
    return TaskDestroyed_orig(self, g, item);
}

// ---------- Redistribute (window moved / host seen for the first time)

std::set<HWND> g_dirty;
bool g_reevalTimer = false;
bool g_reevalAll = false;

// Only touch affected taskbars (touching everything everywhere caused flicker).
// Windows usually creates the window button on the new taskbar itself. The mod only
// removes it from the old taskbars - a pinned group stays there as a pin.
void ReevalWindow(HWND h, void* g, const std::set<void*>& bars) {
    void* item = GroupItem(g, h);
    if (!item) return;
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
            removed++;
        }
    }
    ReleaseItem(item);
    Wh_Log(L"-> Window moved: removed from %d taskbar(s), created on %d", removed, added);
    std::lock_guard<std::mutex> l(g_mx);
    auto it = g_wins.find(h);
    if (it != g_wins.end()) it->second.bars = allowed;
}

void ReevalTimerProc() {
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

void QueueReeval(HWND h) {
    {
        std::lock_guard<std::mutex> l(g_mx);
        if (h) g_dirty.insert(h);
        else g_reevalAll = true;
    }
    if (!g_reevalTimer && g_msgWnd) g_reevalTimer = SetTimer(g_msgWnd, kReevalTimerId, 150, nullptr) != 0;
}

void FrameTimerProc() {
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

// Before the original: remember the new monitor. true = the window moved.
bool NoteMove(HWND h, HMONITOR& now) {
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
MonChanged_t MonChanged_orig;
void MonChanged_hook(void* self, HWND h) {
    TT_HOOK_GUARD();
    if (!g_active) return MonChanged_orig(self, h);
    HMONITOR now;
    bool moved = NoteMove(h, now);
    MonChanged_orig(self, h);
    if (moved && g_active) QueueReeval(h);
}

// ---------- Sync after startup (and after the feature is turned on)
// On startup Windows partly builds the taskbars in ways the filter doesn't see, or the
// feature is turned on when everything is already in place. The sync walks all groups of all
// taskbars: window buttons only on their monitor, pins everywhere.

int g_syncRuns = 0;

// Find the taskbars ourselves: every MSTaskListWClass window stores its CImpWndProc part in window
// data 0; the ITaskListUI part (= tl) is nearby, recognizable by its vtable.
void* pTlVftUI = nullptr;
void* pTlVftWnd = nullptr;

// The mod converts between the ITaskListUI part of CTaskListWnd (tl, the "this" of the virtual
// ITaskListUI methods) and the object itself (tl - 0x28, the "this" of _TaskCreated and
// _GetTBGroupFromGroup). Before a taskbar is used, both are checked against the CTaskListWnd
// vtables from the symbols, so a changed class layout disables the mod for that taskbar
// instead of crashing Explorer.
void* pTlVftOther[5];

bool ValidBar(void* tl) {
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

bool AddBar(void* tl) {
    {
        std::lock_guard<std::mutex> l(g_mx);
        if (g_bars.count(tl)) return true;
    }
    if (!ValidBar(tl)) return false;
    std::lock_guard<std::mutex> l(g_mx);
    g_bars.insert(tl);
    return true;
}

BOOL CALLBACK FindListWnd(HWND h, LPARAM lp) {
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
BOOL CALLBACK TrayWindowsProc(HWND h, LPARAM lp) {
    wchar_t cls[64];
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId() && GetClassNameW(h, cls, ARRAYSIZE(cls)) &&
        (!wcscmp(cls, L"Shell_TrayWnd") || !wcscmp(cls, L"Shell_SecondaryTrayWnd")))
        ((std::vector<HWND>*)lp)->push_back(h);
    return TRUE;
}
std::vector<HWND> TrayWindows() {
    std::vector<HWND> r;
    EnumWindows(TrayWindowsProc, (LPARAM)&r);
    return r;
}

// Taskbars come and go with monitors. Before the list is used outside of a taskbar call, it's
// rebuilt from the taskbar windows that currently exist, so the object of a removed taskbar is
// never touched. Pending prune requests for removed taskbars are dropped.
void RefreshBars() {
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
void GroupsOfBar(void* tl, std::set<void*>& groups) {
    for (auto& e : BtnGroupList(tl))
        if (IsGroup(e.g) && groups.insert(e.g).second) ((IUnknown*)e.g)->AddRef();
}

void SyncAll() {
    if (!pGroupVft || !pGroupItemFromWindow || !GetMonitor_orig || !g_active) return;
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
    int moved = 0, pinsOn = 0;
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
    // 3. pins: on every taskbar
    for (void* g : groups) {
        if (!Pinned(g) || !pGetTBGroup) continue;
        for (void* tl : bars) {
            int i = -1;
            if (!pGetTBGroup((char*)tl - 0x28, g, &i)) {
                CreateOnBar((char*)tl - 0x28, g, nullptr, 1);
                pinsOn++;
            }
        }
    }
    for (void* g : groups) ((IUnknown*)g)->Release();
    TT_LOG(L"pins: sync: %d groups, %d taskbars, window fixes %d, pins added %d", (int)groups.size(), (int)bars.size(), moved,
           pinsOn);
}

void SyncTimerProc() {
    KillTimer(g_msgWnd, kSyncTimerId);
    SyncAll();
    if (++g_syncRuns < 2) SetTimer(g_msgWnd, kSyncTimerId, 5000, nullptr);  // second pass
}

LRESULT CALLBACK MsgWndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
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
    if (msg == kMsgResync) {  // TRAYTRAY: the real MMTaskbarMode changed while the override hides it from Windows
        if (g_active) {
            g_syncRuns = 1;  // a single pass
            SetTimer(h, kSyncTimerId, 500, nullptr);
        }
        return 0;
    }
    if (msg == kMsgCleanup) {  // runs on the taskbar thread
        KillTimer(h, kReevalTimerId);
        KillTimer(h, kSyncTimerId);
        KillTimer(h, kPruneTimerId);
        KillTimer(h, kFrameTimerId);
        g_frameTimer = false;
        ReleasePrune();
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

HINSTANCE ModInstance() { return reinterpret_cast<HINSTANCE>(&__ImageBase); }

void EnsureMsgWnd() {
    if (g_msgWnd || g_msgWndFailed || !g_active) return;
    if (!g_msgClassRegistered) {
        swprintf_s(g_msgClass, L"TrayTrayPinsMsg_%p", (void*)ModInstance());
        WNDCLASSW wc{};
        wc.lpfnWndProc = MsgWndProc;
        wc.hInstance = ModInstance();
        wc.lpszClassName = g_msgClass;
        if (!RegisterClassW(&wc)) {
            g_msgWndFailed = true;
            TT_LOG(L"pins: message window class FAILED (%lu)", GetLastError());
            return;
        }
        g_msgClassRegistered = true;
    }
    g_msgWnd = CreateWindowExW(0, g_msgClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, ModInstance(), nullptr);
    if (!g_msgWnd) {
        g_msgWndFailed = true;  // don't retry on every call
        TT_LOG(L"pins: message window FAILED (%lu)", GetLastError());
        return;
    }
    g_syncRuns = 0;
    SetTimer(g_msgWnd, kSyncTimerId, 3000, nullptr);  // sync once the taskbar rebuilt its buttons
}

// Run a function on the taskbar thread: a short WH_CALLWNDPROC hook on the thread, then a message to the taskbar
UINT g_runMsg = 0;
LRESULT CALLBACK RunProc(int code, WPARAM wp, LPARAM lp) {
    TT_HOOK_GUARD();
    if (code == HC_ACTION) {
        auto* c = (CWPSTRUCT*)lp;
        if (c->message == g_runMsg && c->lParam == 0x534B) ((void (*)())c->wParam)();
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}
bool RunOnTrayThread(void (*fn)()) {
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    DWORD pid = 0;
    DWORD tid = tray ? GetWindowThreadProcessId(tray, &pid) : 0;
    if (!tid || pid != GetCurrentProcessId()) return false;
    if (tid == GetCurrentThreadId()) {
        fn();
        return true;
    }
    if (!g_runMsg) g_runMsg = RegisterWindowMessageW(L"TrayTrayPinsRun");
    HHOOK hk = SetWindowsHookExW(WH_CALLWNDPROC, RunProc, ModInstance(), tid);
    if (!hk) return false;
    SendMessageW(tray, g_runMsg, (WPARAM)fn, 0x534B);
    UnhookWindowsHookEx(hk);
    return true;
}

// Is this call running on the taskbar thread?
bool OnTrayThread() {
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    DWORD pid = 0;
    return tray && GetWindowThreadProcessId(tray, &pid) == GetCurrentThreadId() && pid == GetCurrentProcessId();
}

HMONITOR GetMonitor_hook(void* self) {
    TT_HOOK_GUARD();
    if (g_active) {
        AddBar(self);
        // Turned on while the taskbar was already up: start even without new buttons
        if (!g_msgWnd && !g_msgWndFailed && OnTrayThread()) EnsureMsgWnd();
    }
    return GetMonitor_orig(self);
}

// ---------- Bring a running app to the front instead of starting it again
// A pin on a taskbar without a window of the app (the window is on another monitor): clicking it brings the
// app's window to the front. Shift+click or middle-click starts a new instance as usual.
using Launch_t = HRESULT (*)(void*, void*, const POINT*, int);
Launch_t Launch_orig;
HRESULT Launch_hook(void* self, void* g, const POINT* pt, int opt) {
    TT_HOOK_GUARD();
    if (!g_active || !g || WindowMode() == 2) return Launch_orig(self, g, pt, opt);
    bool wantNew = opt != 0 || (GetAsyncKeyState(VK_SHIFT) & 0x8000) || (GetAsyncKeyState(VK_MBUTTON) & 0x8000);
    if (!wantNew && TryActivateExisting(g)) return S_OK;
    return Launch_orig(self, g, pt, opt);
}

// ---------- "Show my taskbar apps on: All taskbars" while the feature is on
// The mod needs Windows to create every button on every taskbar (MMTaskbarMode = 0) and filters
// them itself. Instead of changing the user's setting, taskbar.dll is told that the value is 0
// while the feature is on. taskbar.dll reads it with RegGetValueW, and reads it again when the
// "TraySettings" change is broadcast, so the change applies right away and nothing is written.

using RegGetValueW_t = decltype(&RegGetValueW);
RegGetValueW_t RegGetValueW_orig;

bool IsTaskbarDllAddress(void* p) { return g_tbLo && (char*)p >= g_tbLo && (char*)p < g_tbHi; }

LSTATUS WINAPI RegGetValueW_hook(HKEY hkey, LPCWSTR subKey, LPCWSTR value, DWORD flags, LPDWORD type, PVOID data,
                                 LPDWORD size) {
    TT_HOOK_GUARD();
    void* ret = _ReturnAddress();
    LSTATUS r = RegGetValueW_orig(hkey, subKey, value, flags, type, data, size);
    if (r == ERROR_SUCCESS && data && size && *size == sizeof(DWORD) && value && _wcsicmp(value, L"MMTaskbarMode") == 0 &&
        (!type || *type == REG_DWORD) && IsTaskbarDllAddress(ret)) {
        // TRAYTRAY: the window filter follows the user's real choice; resync when it changed under the override
        DWORD real = *(DWORD*)data;
        if (g_realMode.exchange(real) != real && g_active && g_msgWnd) PostMessageW(g_msgWnd, kMsgResync, 0, 0);
        if (g_active) *(DWORD*)data = 0;
    }
    return r;
}

// Make the taskbar read its settings again. Like the Settings app
// does with a broadcast, but only for the top-level windows of Explorer - the setting change is
// handled by one of them (not by the taskbar windows themselves).
// Sent synchronously: the string lives in the mod, it must not be read after an unload.
BOOL CALLBACK NotifyExplorerWnd(HWND h, LPARAM) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId()) return TRUE;
    DWORD_PTR r = 0;
    SendMessageTimeoutW(h, WM_SETTINGCHANGE, 0, (LPARAM)L"TraySettings", SMTO_BLOCK | SMTO_ABORTIFHUNG, 2000, &r);
    return TRUE;
}
void NotifyTaskbar() { EnumWindows(NotifyExplorerWnd, 0); }

void SetProblem(const std::wstring& text) {
    std::lock_guard<std::mutex> l(g_problemMx);
    g_problem = text;
}

void CleanupOnTrayThread() {
    if (g_msgWnd) SendMessageW(g_msgWnd, kMsgCleanup, 0, 0);
}

}  // namespace

namespace tt::shell {

bool PinsInit() {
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
        // optional: without them a taskbar is still recognized by its CImpWndProc vtable / no bring-to-front
        {{s::kCTaskListWndVftableSite}, &pTlVftOther[0], nullptr, true},
        {{s::kCTaskListWndVftableDrop}, &pTlVftOther[1], nullptr, true},
        {{s::kCTaskListWndVftableCapture}, &pTlVftOther[2], nullptr, true},
        {{s::kCTaskListWndVftableObject}, &pTlVftOther[3], nullptr, true},
        {{s::kCTaskListWndVftableUnknown}, &pTlVftOther[4], nullptr, true},
        {{s::kCTaskBandLaunch}, &Launch_orig, Launch_hook, true},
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
    g_available = true;
    return true;
}

void PinsSetActive(bool on) {
    g_wanted = on;
    if (!g_available || g_active == on) return;
    if (on) {
        g_realMode = ReadAdvancedDword(L"MMTaskbarMode", 0);
        g_msgWndFailed = false;
        g_active = true;
        RunOnTrayThread(EnsureMsgWnd);
        NotifyTaskbar();  // taskbar.dll reads MMTaskbarMode = 0 and rebuilds its buttons through the filter
        TT_LOG(L"pins: on (MMTaskbarMode %lu)", g_realMode.load());
    } else {
        g_active = false;
        if (!RunOnTrayThread(CleanupOnTrayThread)) {
            // no taskbar thread (Explorer is going away): keep the references rather than release them from here
            g_msgWnd = nullptr;
        }
        NotifyTaskbar();  // taskbar.dll reads the real value again and rebuilds its buttons natively
        TT_LOG(L"pins: off");
    }
}

void PinsShutdown() {
    PinsSetActive(false);
    if (g_msgClassRegistered && !g_msgWnd && UnregisterClassW(g_msgClass, ModInstance())) g_msgClassRegistered = false;
}

PinsState PinsCurrentState(std::wstring* reason) {
    reason->clear();
    if (!g_wanted) return PinsState::Off;
    if (!g_available) {
        std::lock_guard<std::mutex> l(g_problemMx);
        *reason = g_problem;
        return PinsState::Unavailable;
    }
    if (!ReadAdvancedDword(L"MMTaskbarEnabled", 0)) {
        *reason = L"one taskbar only (Show my taskbar on all displays is off)";
        return PinsState::NotNeeded;
    }
    if (ReadAdvancedDword(L"MMTaskbarMode", 0) == 0) {
        *reason = L"Windows already shows taskbar apps on all taskbars";
        return PinsState::NotNeeded;
    }
    return g_active ? PinsState::Active : PinsState::Off;
}

}  // namespace tt::shell
