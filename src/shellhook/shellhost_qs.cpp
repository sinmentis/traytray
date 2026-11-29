// ShellHost side: open Quick Settings (ControlCenter.dll, also the volume/network/battery flyouts) on the acting
// monitor. On 26300 ControlCenter positions itself from ControlCenterUtilities::GetPrimaryMonitorRect/WorkArea/DPI
// and an inline MonitorFromPoint({0,0}); while a target is active those answer with the target monitor
// (verified approach of spike S4, independent implementation on Detours).
// Target: explicit arm from a click on a copied control-center button (explorer, Local\TrayTray.FlyoutArm), else
// D3 (winAFollowsCursor): the cursor's monitor if it shows a tray, otherwise the first tray monitor.
#include "windhawk_utils.h"

#include <shellscalingapi.h>

#include <atomic>

namespace tt::shell {

namespace {

using GetRect_t = RECT(__cdecl*)();
using GetUint_t = UINT(__cdecl*)();
using Method_t = void(__fastcall*)(void* self);

GetRect_t Real_GetPrimaryMonitorRect;
GetRect_t Real_GetPrimaryMonitorWorkArea;
GetUint_t Real_GetPrimaryMonitorDPI;
Method_t Real_ShowAndPositionWindow;
decltype(&MonitorFromPoint) Real_MonitorFromPoint;
decltype(&MonitorFromWindow) Real_MonitorFromWindow;

std::atomic<bool> g_live{false};
std::atomic<bool> g_user32Hooked{false};
std::atomic<BYTE*> g_ccBase{nullptr};
SIZE_T g_ccSize;

struct Target {
    bool valid = false;
    RECT monitor{};
    RECT work{};
    UINT dpi = 96;
};

thread_local Target t_show;  // decided once per ShowAndPositionWindow call
SRWLOCK g_stickyLock = SRWLOCK_INIT;
Target g_sticky;              // kept while the redirected ControlCenterWindow stays visible
std::atomic<HWND> g_ccWindow{nullptr};
std::atomic<ULONGLONG> g_ccWindowLookup{0};

HMONITOR RealMonitorFromPoint(POINT pt, DWORD flags) {
    return Real_MonitorFromPoint ? Real_MonitorFromPoint(pt, flags) : MonitorFromPoint(pt, flags);
}

bool TargetFromRect(const RECT& rect, Target* t) {
    POINT c{(rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2};
    HMONITOR m = RealMonitorFromPoint(c, MONITOR_DEFAULTTONULL);
    MONITORINFO mi{sizeof(mi)};
    if (!m || !GetMonitorInfoW(m, &mi) || !EqualRect(&mi.rcMonitor, &rect)) return false;
    UINT dx = 96, dy = 96;
    GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &dx, &dy);
    *t = {true, mi.rcMonitor, mi.rcWork, dx};
    return true;
}

HWND ControlCenterWindow() {
    HWND h = g_ccWindow.load();
    if (h && IsWindow(h)) return h;
    ULONGLONG now = GetTickCount64();
    if (now - g_ccWindowLookup.load() < 500) return nullptr;
    g_ccWindowLookup = now;
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, L"ControlCenterWindow", nullptr));) {
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        if (pid == GetCurrentProcessId()) {
            g_ccWindow = w;
            return w;
        }
    }
    return nullptr;
}

// ControlCenter's thread is not per-monitor aware: cursor and monitor queries would be DPI-virtualized there.
struct PhysicalCoordinates {
    DPI_AWARENESS_CONTEXT previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ~PhysicalCoordinates() {
        if (previous) SetThreadDpiAwarenessContext(previous);
    }
};

// Decision for a new open (called at ShowAndPositionWindow entry).
Target DecideOpenTarget(PCWSTR* why) {
    PhysicalCoordinates physical;
    Target t;
    FlyoutArm arm;
    if (ReadQuickSettingsArm(&arm) && TargetFromRect(arm.monitorRect, &t)) {
        if (arm.dpi) t.dpi = arm.dpi;
        *why = L"armed by copied control-center click";
        return t;
    }
    Policy p = CurrentPolicy();
    if (!p.active || !p.winAFollowsCursor) {
        *why = L"native (winAFollowsCursor off or mode Native)";
        return {};
    }
    POINT cursor{};
    GetPhysicalCursorPos(&cursor);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(RealMonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST), &mi);
    // Tray monitors in ShellState order; the primary counts while its tray is not hidden.
    auto showsTray = [&](const ShellMonitor& m) {
        return (m.flags & MonShowTray) || ((m.flags & MonPrimary) && !p.hidePrimaryTray);
    };
    const ShellMonitor* chosen = nullptr;
    for (auto& m : p.monitors) {
        if (showsTray(m) && EqualRect(&m.rect, &mi.rcMonitor)) chosen = &m;
    }
    *why = L"cursor monitor shows the tray";
    if (!chosen) {
        *why = L"cursor monitor has no tray: first tray monitor";
        for (auto& m : p.monitors) {
            Target probe;
            if (showsTray(m) && TargetFromRect(m.rect, &probe)) {
                chosen = &m;
                break;
            }
        }
    }
    if (!chosen) {
        *why = L"no tray monitor: native";
        return {};
    }
    if ((chosen->flags & MonPrimary) || !TargetFromRect(chosen->rect, &t)) return {};  // primary = native placement
    return t;
}

// Target for a query from ControlCenter (inside an open, an explicit arm, or the sticky open).
Target CurrentTarget() {
    if (!g_live.load()) return {};
    if (t_show.valid) return t_show;
    Target t;
    FlyoutArm arm;
    if (ReadQuickSettingsArm(&arm)) {
        PhysicalCoordinates physical;
        if (TargetFromRect(arm.monitorRect, &t)) {
            if (arm.dpi) t.dpi = arm.dpi;
            return t;
        }
    }
    AcquireSRWLockShared(&g_stickyLock);
    t = g_sticky;
    ReleaseSRWLockShared(&g_stickyLock);
    if (!t.valid) return {};
    HWND cc = ControlCenterWindow();
    if (cc && IsWindowVisible(cc)) return t;
    AcquireSRWLockExclusive(&g_stickyLock);
    g_sticky = {};
    ReleaseSRWLockExclusive(&g_stickyLock);
    return {};
}

bool FromControlCenter(void* ret) {
    BYTE* base = g_ccBase.load();
    return base && static_cast<BYTE*>(ret) >= base && static_cast<BYTE*>(ret) < base + g_ccSize;
}

void __fastcall Hook_ShowAndPositionWindow(void* self) {
    TT_HOOK_GUARD();
    PCWSTR why = L"";
    Target t = g_live.load() ? DecideOpenTarget(&why) : Target{};
    AcquireSRWLockExclusive(&g_stickyLock);
    g_sticky = t;
    ReleaseSRWLockExclusive(&g_stickyLock);
    t_show = t;
    TT_LOG(L"Quick Settings open -> %s [%ld,%ld,%ld,%ld] dpi %u (%s)", t.valid ? L"redirect" : L"native", t.monitor.left,
           t.monitor.top, t.monitor.right, t.monitor.bottom, t.dpi, why);
    Real_ShowAndPositionWindow(self);
    t_show = {};
}

RECT Hook_GetPrimaryMonitorRect() {
    TT_HOOK_GUARD();
    Target t = CurrentTarget();
    return t.valid ? t.monitor : Real_GetPrimaryMonitorRect();
}

RECT Hook_GetPrimaryMonitorWorkArea() {
    TT_HOOK_GUARD();
    Target t = CurrentTarget();
    return t.valid ? t.work : Real_GetPrimaryMonitorWorkArea();
}

UINT Hook_GetPrimaryMonitorDPI() {
    TT_HOOK_GUARD();
    Target t = CurrentTarget();
    return t.valid ? t.dpi : Real_GetPrimaryMonitorDPI();
}

HMONITOR WINAPI Hook_MonitorFromPoint(POINT pt, DWORD flags) {
    TT_HOOK_GUARD();
    if (pt.x == 0 && pt.y == 0 && FromControlCenter(_ReturnAddress())) {
        Target t = CurrentTarget();
        if (t.valid) return Real_MonitorFromPoint({(t.monitor.left + t.monitor.right) / 2, (t.monitor.top + t.monitor.bottom) / 2},
                                                  MONITOR_DEFAULTTONEAREST);
    }
    return Real_MonitorFromPoint(pt, flags);
}

HMONITOR WINAPI Hook_MonitorFromWindow(HWND hwnd, DWORD flags) {
    TT_HOOK_GUARD();
    if (hwnd && g_live.load() && hwnd == ControlCenterWindow()) {
        Target t = CurrentTarget();
        if (t.valid) return Real_MonitorFromPoint({(t.monitor.left + t.monitor.right) / 2, (t.monitor.top + t.monitor.bottom) / 2},
                                                  MONITOR_DEFAULTTONEAREST);
    }
    return Real_MonitorFromWindow(hwnd, flags);
}

}  // namespace

QsResult InstallQuickSettingsHooks(std::wstring* reason) {
    HMODULE cc = GetModuleHandleW(L"ControlCenter.dll");
    if (!cc) return QsResult::NotLoaded;
    std::vector<std::vector<std::wstring>> names = {
        {L"struct tagRECT __cdecl ControlCenterUtilities::GetPrimaryMonitorRect(void)"},
        {L"struct tagRECT __cdecl ControlCenterUtilities::GetPrimaryMonitorWorkArea(void)"},
        {L"unsigned int __cdecl ControlCenterUtilities::GetPrimaryMonitorDPI(void)"},
        {L"private: void __cdecl winrt::ControlCenter::ControlCenterApplication::ShowAndPositionWindow(void)"},
    };
    void* hooks[] = {reinterpret_cast<void*>(Hook_GetPrimaryMonitorRect), reinterpret_cast<void*>(Hook_GetPrimaryMonitorWorkArea),
                     reinterpret_cast<void*>(Hook_GetPrimaryMonitorDPI), reinterpret_cast<void*>(Hook_ShowAndPositionWindow)};
    void** originals[] = {reinterpret_cast<void**>(&Real_GetPrimaryMonitorRect), reinterpret_cast<void**>(&Real_GetPrimaryMonitorWorkArea),
                          reinterpret_cast<void**>(&Real_GetPrimaryMonitorDPI), reinterpret_cast<void**>(&Real_ShowAndPositionWindow)};
    std::vector<DWORD> rvas;
    std::wstring identity = ModuleIdentity(cc);
    if (!ResolveSymbols(cc, names, &rvas, reason)) return QsResult::Refused;
    for (size_t i = 0; i < names.size(); i++) {
        std::wstring why = L"not in cache";
        if (!rvas[i] || !CheckCodeAddress(cc, rvas[i], &why)) {
            *reason = identity + L": " + why + L": " + names[i][0];
            return QsResult::Refused;
        }
    }
    for (size_t i = 0; i < names.size(); i++) QueueHook(reinterpret_cast<BYTE*>(cc) + rvas[i], hooks[i], originals[i]);
    bool user32 = !g_user32Hooked.load();
    if (user32) {
        QueueHook(reinterpret_cast<void*>(MonitorFromPoint), reinterpret_cast<void*>(Hook_MonitorFromPoint),
                  reinterpret_cast<void**>(&Real_MonitorFromPoint));
        QueueHook(reinterpret_cast<void*>(MonitorFromWindow), reinterpret_cast<void*>(Hook_MonitorFromWindow),
                  reinterpret_cast<void**>(&Real_MonitorFromWindow));
    }
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(reinterpret_cast<BYTE*>(cc) + reinterpret_cast<IMAGE_DOS_HEADER*>(cc)->e_lfanew);
    g_ccSize = nt->OptionalHeader.SizeOfImage;
    g_ccBase = reinterpret_cast<BYTE*>(cc);
    if (!ApplyQueuedHooks()) {
        *reason = L"Detours could not install the Quick Settings hooks";
        return QsResult::Refused;
    }
    if (user32) g_user32Hooked = true;
    g_live = true;
    *reason = L"";
    TT_LOG(L"Quick Settings hooks installed (%s)", identity.c_str());
    return QsResult::Installed;
}

void StopQuickSettings() {
    g_live = false;
    g_ccBase = nullptr;
}

bool QuickSettingsLive() { return g_live.load(); }

}  // namespace tt::shell
