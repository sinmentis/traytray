// traytray_shell.dll lifecycle: one DLL for explorer.exe, ShellHost.exe and sihost.exe (docs/architecture.md).
//  * reads Local\TrayTray.ShellState, writes its Local\TrayTray.ShellStatus slot (observed state only)
//  * refuses (and leaves native) on sentinel, pre-signaled kill switch, missing controller/state, unknown host,
//    or failed symbol resolution/self-test (D1 auto-adapt)
//  * unloads itself (FreeLibraryAndExitThread, after restoring native UI) on kill switch, controller exit, sentinel
#include "windhawk_utils.h"

#include "../common/tt_common.h"

#include <sddl.h>
#include <shellscalingapi.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <mutex>

namespace tt::shell {

namespace {

HMODULE g_module;
HostKind g_host = HostKind::None;
std::wstring g_ns;  // test-only object-name suffix (TRAYTRAY_TEST_NS, set by `shelldev selftest`), empty in the shell

std::wstring Obj(const wchar_t* name) { return std::wstring(name) + g_ns; }

// ---- logging
std::mutex g_logMutex;
HANDLE g_logFile = INVALID_HANDLE_VALUE;
bool g_verbose;

void OpenLog() {
    std::wstring dir = SubDir(L"logs");
    const wchar_t* name = g_host == HostKind::Explorer    ? L"explorer"
                          : g_host == HostKind::ShellHost ? L"shellhost"
                          : g_host == HostKind::Sihost    ? L"sihost"
                                                          : L"other";
    std::wstring path = dir + Format(L"\\shell-%s-%lu.log", name, GetCurrentProcessId());
    g_logFile = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    g_verbose = GetFileAttributesW((DataDir() + L"\\shell-verbose").c_str()) != INVALID_FILE_ATTRIBUTES;
}

void CloseLog() {
    std::lock_guard lock(g_logMutex);
    if (g_logFile != INVALID_HANDLE_VALUE) CloseHandle(g_logFile);
    g_logFile = INVALID_HANDLE_VALUE;
}

// ---- shared objects
const ShellState* g_state;
HANDLE g_stateMap;
ShellStatus* g_status;
HANDLE g_statusMap;
ShellStatusSlot* g_slot;
HANDLE g_statusChanged;
HANDLE g_stateChanged;
HANDLE g_killSwitch;
HANDLE g_controller;
DWORD g_controllerPid;
FlyoutArm* g_arm;
HANDLE g_armMap;

SRWLOCK g_policyLock = SRWLOCK_INIT;
Policy g_policy;
std::wstring g_symbolDir;
std::atomic<uint32_t> g_policyGeneration{0};

// ---- status values (explorer)
std::mutex g_statusMutex;
bool g_imeInstalled;
uint32_t g_hostFeatures;  // ShellHost feature bits

std::wstring SameUserSddl() {
    std::wstring sddl = L"D:(A;;GA;;;SY)(A;;GA;;;BA)";
    HANDLE tok = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
        BYTE buf[256];
        DWORD len = 0;
        if (GetTokenInformation(tok, TokenUser, buf, sizeof(buf), &len)) {
            LPWSTR s = nullptr;
            if (ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buf)->User.Sid, &s)) {
                sddl += L"(A;;GA;;;" + std::wstring(s) + L")";
                LocalFree(s);
            }
        }
        CloseHandle(tok);
    }
    return sddl + L"S:(ML;;NW;;;ME)";
}

void* OpenOrCreateMapping(const wchar_t* name, DWORD size, HANDLE* handle) {
    *handle = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, name);
    if (!*handle) {
        PSECURITY_DESCRIPTOR sd = nullptr;
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, FALSE};
        if (ConvertStringSecurityDescriptorToSecurityDescriptorW(SameUserSddl().c_str(), SDDL_REVISION_1, &sd, nullptr))
            sa.lpSecurityDescriptor = sd;
        *handle = CreateFileMappingW(INVALID_HANDLE_VALUE, sd ? &sa : nullptr, PAGE_READWRITE, 0, size, name);
        if (sd) LocalFree(sd);
    }
    return *handle ? MapViewOfFile(*handle, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, size) : nullptr;
}

bool ProcessAlive(DWORD pid) {
    HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!h) return GetLastError() == ERROR_ACCESS_DENIED;
    bool alive = WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
    CloseHandle(h);
    return alive;
}

bool ClaimSlot() {
    if (!g_status) return false;
    LONG pid = static_cast<LONG>(GetCurrentProcessId());
    for (auto& s : g_status->slots) {
        if (s.pid == pid) {
            g_slot = &s;
            return true;
        }
    }
    for (int pass = 0; pass < 2; pass++) {
        for (auto& s : g_status->slots) {
            LONG cur = s.pid;
            bool free = cur == 0 || (pass == 1 && !ProcessAlive(static_cast<DWORD>(cur)));
            if (free && InterlockedCompareExchange(&s.pid, pid, cur) == cur) {
                g_slot = &s;
                return true;
            }
        }
    }
    return false;
}

void WriteSlot(HookState state, uint32_t features, uint32_t trays, bool primaryHidden, const std::wstring& reason,
               uint32_t lastError = 0) {
    if (!g_slot) return;
    g_slot->host = g_host;
    g_slot->state = state;
    g_slot->featureMask = features;
    g_slot->appliedGeneration = g_policyGeneration.load();
    g_slot->traysShown = trays;
    g_slot->primaryHidden = primaryHidden ? 1 : 0;
    g_slot->lastError = lastError;
    wcsncpy_s(g_slot->reason, reason.c_str(), _TRUNCATE);
    GetSystemTimeAsFileTime(&g_slot->updated);
    MemoryBarrier();
    if (g_statusChanged) SetEvent(g_statusChanged);
}

bool ReadState(ShellState* out) {
    if (!g_state) return false;
    for (int i = 0; i < 20; i++) {
        LONG g1 = g_state->generation;
        MemoryBarrier();
        memcpy(out, g_state, sizeof(*out));
        MemoryBarrier();
        if (g_state->generation == g1) {
            return out->version == kShellContractVersion && out->size >= sizeof(ShellState);
        }
        Sleep(5);
    }
    return false;
}

Policy PolicyFrom(const ShellState& s) {
    Policy p;
    p.active = s.mode == ShellMode::Active;
    p.winAFollowsCursor = s.winAFollowsCursor != 0;
    // Independent of the tray layout mode; the controller gates it.
    p.taskbarPins = s.taskbarPins <= (uint32_t)TaskbarPins::Separate ? (TaskbarPins)s.taskbarPins : TaskbarPins::Off;
    bool primaryShows = false;
    for (uint32_t i = 0; i < s.monitorCount && i < kMaxMonitors; i++) {
        p.monitors.push_back(s.monitors[i]);
        if ((s.monitors[i].flags & MonPrimary) && (s.monitors[i].flags & MonShowTray)) primaryShows = true;
    }
    // MonShowTray on the primary wins over hidePrimaryTray (the safer reading of a contradictory request).
    p.hidePrimaryTray = p.active && s.hidePrimaryTray && !primaryShows;
    return p;
}

bool SamePolicy(const Policy& a, const Policy& b) {
    if (a.active != b.active || a.hidePrimaryTray != b.hidePrimaryTray || a.monitors.size() != b.monitors.size()) return false;
    for (size_t i = 0; i < a.monitors.size(); i++) {
        if (!EqualRect(&a.monitors[i].rect, &b.monitors[i].rect) || a.monitors[i].flags != b.monitors[i].flags) return false;
    }
    return true;
}

void SetPolicy(const ShellState& s) {
    Policy p = PolicyFrom(s);
    AcquireSRWLockExclusive(&g_policyLock);
    g_policy = std::move(p);
    g_symbolDir = s.symbolCacheDir[0] ? std::wstring(s.symbolCacheDir) : DataDir() + L"\\symbols";
    ReleaseSRWLockExclusive(&g_policyLock);
    g_policyGeneration = static_cast<uint32_t>(s.generation);
}

// EnumDisplayMonitors, not MonitorFrom*: those are redirected by the mod while a flyout context is armed.
bool LiveMonitorRect(const RECT& rect) {
    struct Ctx {
        RECT rect;
        bool found;
    } ctx{rect, false};
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR, HDC, LPRECT r, LPARAM l) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(l);
        if (EqualRect(r, &c->rect)) c->found = true;
        return !c->found;
    }, reinterpret_cast<LPARAM>(&ctx));
    return ctx.found;
}

// ---- explorer status
int g_lastTrays = 1;
bool g_lastPrimaryHidden;
bool g_lastPrimaryFound;
bool g_anyApply;

void PublishExplorerStatus() {
    std::lock_guard lock(g_statusMutex);
    Policy p = CurrentPolicy();
    std::wstring pinsWhy;
    uint32_t pinsFeatures = 0;
    PinsState pins = PinsCurrentState(&pinsWhy, &pinsFeatures);
    // Unavailable, or active but degraded (separate pins fell back to shared)
    bool pinsProblem = pins == PinsState::Unavailable || (pins == PinsState::Active && !pinsWhy.empty());
    std::wstring pinsReason = L"pinned apps on other taskbars: " + pinsWhy;
    if (!p.active) {
        WriteSlot(pinsProblem ? HookState::Degraded : HookState::Ok, pinsFeatures, 1, false,
                  pinsProblem ? pinsReason : L"native layout (mode Native)");
        return;
    }
    int copies = g_lastTrays - (g_lastPrimaryHidden ? 0 : 1);
    int expected = 0;
    for (auto& m : p.monitors) {
        if ((m.flags & MonShowTray) && !(m.flags & MonPrimary) && LiveMonitorRect(m.rect)) expected++;
    }
    uint32_t features = pinsFeatures;
    if (copies > 0) features |= FeatTrayCopy | FeatOverflow;
    if (g_lastPrimaryHidden) features |= FeatHidePrimary;
    if (g_imeInstalled && copies > 0) features |= FeatIme;
    std::wstring reason;
    if (!g_anyApply) {
        reason = L"waiting for the first apply pass";
    } else if (!g_lastPrimaryFound) {
        reason = L"taskbar XAML not found (self-test failed)";
    } else if (copies < expected) {
        reason = Format(L"tray copied on %d of %d monitors", copies, expected);
    } else if (p.hidePrimaryTray && !g_lastPrimaryHidden) {
        reason = L"primary tray kept visible: no usable copied tray";
    } else if (!g_imeInstalled && copies > 0) {
        reason = L"IME flyout redirect unavailable";
    } else if (pinsProblem) {
        reason = pinsReason;
    }
    std::wstring sym = LastSymbolProblem();
    if (reason.empty() && !sym.empty()) reason = sym;
    WriteSlot(reason.empty() ? HookState::Ok : HookState::Degraded, features, g_lastTrays, g_lastPrimaryHidden, reason);
}

void PublishShellHostStatus(const std::wstring& reason) {
    Policy p = CurrentPolicy();
    uint32_t f = g_hostFeatures;
    if (!(f & FeatQuickSettings) || !p.active || !p.winAFollowsCursor) f &= ~FeatWinA;
    WriteSlot(HookState::Ok, p.active ? f : 0, 0, false, reason);
}

void PublishSihostStatus() {
    bool on = PinListActive();
    WriteSlot(HookState::Ok, on ? FeatPinList : 0, 0, false, on ? L"" : L"idle: separate pins are off");
}

// ---- lifetime
bool StopRequested(std::wstring* why) {
    if (SentinelExists()) {
        *why = L"sentinel present";
        return true;
    }
    if (g_killSwitch && WaitForSingleObject(g_killSwitch, 0) == WAIT_OBJECT_0) {
        *why = L"kill switch";
        return true;
    }
    if (g_controller && WaitForSingleObject(g_controller, 0) == WAIT_OBJECT_0) {
        *why = L"controller exited";
        return true;
    }
    return false;
}

bool OpenController(DWORD pid) {
    if (pid == g_controllerPid && g_controller) return true;
    HANDLE h = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
    if (!h) return false;
    if (g_controller) CloseHandle(g_controller);
    g_controller = h;
    g_controllerPid = pid;
    return WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
}

void CloseShared() {
    if (g_state) UnmapViewOfFile(g_state);
    if (g_stateMap) CloseHandle(g_stateMap);
    if (g_status) UnmapViewOfFile(g_status);
    if (g_statusMap) CloseHandle(g_statusMap);
    if (g_arm) UnmapViewOfFile(g_arm);
    if (g_armMap) CloseHandle(g_armMap);
    for (HANDLE h : {g_statusChanged, g_stateChanged, g_killSwitch, g_controller}) {
        if (h) CloseHandle(h);
    }
}

// Waits until no thread can return into this DLL. False => stay loaded but inert.
bool WaitForQuiescence() {
    ULONGLONG end = GetTickCount64() + 3000;
    while (HooksInFlight() > 0 && GetTickCount64() < end) Sleep(10);
    Sleep(100);  // threads that just left a guard still run its epilogue
    return HooksInFlight() == 0;
}

[[noreturn]] void Unload(HookState finalState, const std::wstring& reason, bool hooksTouched) {
    bool safe = true;
    // Give taskbar.dll the real MMTaskbarMode back (and let it rebuild natively) while the hooks still exist.
    if (g_host == HostKind::Explorer || g_host == HostKind::Sihost) PinsShutdown();
    if (hooksTouched) {
        RemoveAllHooks();
        RemoveRemainingSubclasses();
        safe = WaitForQuiescence();
    }
    std::wstring text = safe ? reason : reason + L" (hooks removed; staying loaded inert: a hook call is still on a stack)";
    WriteSlot(finalState, 0, g_host == HostKind::Explorer ? 1 : 0, false, text);
    TT_LOG(L"unloading: %s", text.c_str());
    CloseLog();
    CloseShared();
    if (!safe) ExitThread(2);
    FreeLibraryAndExitThread(g_module, 0);
}

// ---- explorer
void RunExplorer(const ShellState& initial) {
    WriteSlot(HookState::Starting, 0, 1, false, L"installing hooks");
    if (!Wh_ModInit()) {
        std::wstring why = LastSymbolProblem();
        Unload(HookState::Refused, why.empty() ? L"taskbar hook init failed" : why, true);
    }
    bool pinsAvailable = PinsInit();  // optional: only this feature is lost when it fails
    if (!Wh_ApplyHookOperations()) Unload(HookState::Refused, L"Detours could not install the taskbar hooks", true);
    g_imeInstalled = InitIme();
    TT_LOG(L"pinned apps on other taskbars %s", pinsAvailable ? L"available" : L"unavailable");

    Policy current = PolicyFrom(initial);
    bool applied = false;
    if (current.active) {
        SetImeActive(true);
        Wh_ModAfterInit();
        applied = true;
    } else {
        TtEnterNativeMode(false);
    }
    PinsSetMode(current.taskbarPins);
    PublishExplorerStatus();
    TT_LOG(L"running (mode %s)", current.active ? L"active" : L"native");

    std::wstring why;
    ULONGLONG selfTestDeadline = GetTickCount64() + 60000;  // covers the mod's startup retry schedule (~47 s)
    for (;;) {
        HANDLE waits[] = {g_killSwitch, g_controller, g_stateChanged};
        DWORD w = WaitForMultipleObjects(3, waits, FALSE, 2000);
        if (StopRequested(&why)) break;
        bool found;
        {
            std::lock_guard lock(g_statusMutex);
            found = g_lastPrimaryFound;
        }
        if (found) {
            selfTestDeadline = 0;
        } else if (selfTestDeadline && current.active && GetTickCount64() > selfTestDeadline) {
            // D1: symbols resolved but the taskbar structure was never found => refuse, stay native.
            TtEnterNativeMode(applied);
            Unload(HookState::Refused, L"refused: self-test failed (taskbar XAML not found within 60 s)", true);
        }
        if (w != WAIT_OBJECT_0 + 2 && w != WAIT_TIMEOUT) continue;
        ShellState s;
        if (!ReadState(&s) || static_cast<uint32_t>(s.generation) == g_policyGeneration.load()) {
            if (w == WAIT_TIMEOUT && current.active && !g_anyApply) PublishExplorerStatus();
            continue;
        }
        if (!OpenController(s.controllerPid)) {
            why = L"controller exited";
            break;
        }
        Policy next = PolicyFrom(s);
        bool same = SamePolicy(next, current);
        SetPolicy(s);
        PinsSetMode(next.taskbarPins);
        if (same) {
            current = next;
            PublishExplorerStatus();
            continue;
        }
        TT_LOG(L"ShellState generation %ld: mode %s hidePrimary %d", s.generation, next.active ? L"active" : L"native",
               next.hidePrimaryTray);
        if (!next.active && current.active) {
            SetImeActive(false);
            TtEnterNativeMode(applied);
            {
                std::lock_guard lock(g_statusMutex);
                g_lastTrays = 1;
                g_lastPrimaryHidden = false;
            }
        } else if (next.active && !current.active) {
            SetImeActive(true);
            g_anyApply = false;
            TtLeaveNativeMode();
            applied = true;
        } else if (next.active) {
            Wh_ModSettingsChanged();
        }
        current = next;
        PublishExplorerStatus();
    }

    TT_LOG(L"stopping: %s", why.c_str());
    WriteSlot(HookState::Unloading, 0, 1, false, why);
    SetImeActive(false);
    PinsShutdown();
    if (current.active) Wh_ModBeforeUninit();
    Unload(HookState::Unloading, L"unloaded: " + why + L"; native layout restored", true);
}

// ---- ShellHost
using LdrDllNotification_t = VOID(CALLBACK*)(ULONG reason, const void* data, PVOID context);
using LdrRegister_t = LONG(NTAPI*)(ULONG flags, LdrDllNotification_t fn, PVOID context, PVOID* cookie);
using LdrUnregister_t = LONG(NTAPI*)(PVOID cookie);
HANDLE g_ccLoaded;

struct UnicodeStr {
    USHORT Length, MaximumLength;
    PWSTR Buffer;
};
struct DllNotificationData {
    ULONG Flags;
    const UnicodeStr* FullDllName;
    const UnicodeStr* BaseDllName;
    PVOID DllBase;
    ULONG SizeOfImage;
};

VOID CALLBACK OnDllNotification(ULONG reason, const void* data, PVOID) {
    auto* d = static_cast<const DllNotificationData*>(data);
    if (!d || !d->BaseDllName || !d->BaseDllName->Buffer) return;
    if (CompareStringOrdinal(d->BaseDllName->Buffer, d->BaseDllName->Length / 2, L"ControlCenter.dll", -1, TRUE) != CSTR_EQUAL)
        return;
    if (reason == 2) {  // LDR_DLL_NOTIFICATION_REASON_UNLOADED: its hooks die with it, never detach unmapped code
        ForgetHooksInRange(d->DllBase, d->SizeOfImage);
        StopQuickSettings();
    }
    SetEvent(g_ccLoaded);
}

void RunShellHost(const ShellState&) {
    WriteSlot(HookState::Starting, 0, 0, false, L"installing hooks");
    g_ccLoaded = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    auto reg = reinterpret_cast<LdrRegister_t>(GetProcAddress(ntdll, "LdrRegisterDllNotification"));
    auto unreg = reinterpret_cast<LdrUnregister_t>(GetProcAddress(ntdll, "LdrUnregisterDllNotification"));
    PVOID cookie = nullptr;
    if (reg) reg(0, OnDllNotification, nullptr, &cookie);

    bool installed = false;
    std::wstring reason;
    auto tryInstall = [&]() {
        QsResult r = InstallQuickSettingsHooks(&reason);
        if (r == QsResult::Refused) {
            if (cookie && unreg) unreg(cookie);
            Unload(HookState::Refused, reason, true);
        }
        installed = r == QsResult::Installed;
        g_hostFeatures = installed ? (FeatQuickSettings | FeatWinA) : 0;
        PublishShellHostStatus(installed ? reason : L"idle: ControlCenter.dll not loaded in this ShellHost");
    };
    tryInstall();
    TT_LOG(L"running (Quick Settings hooks %s)", installed ? L"installed" : L"waiting for ControlCenter.dll");

    std::wstring why;
    for (;;) {
        HANDLE waits[] = {g_killSwitch, g_controller, g_stateChanged, g_ccLoaded};
        DWORD w = WaitForMultipleObjects(4, waits, FALSE, 2000);
        if (StopRequested(&why)) break;
        if (w == WAIT_OBJECT_0 + 3) {
            installed = QuickSettingsLive();
            if (!installed && GetModuleHandleW(L"ControlCenter.dll")) {
                tryInstall();
            } else if (!installed) {
                g_hostFeatures = 0;
                PublishShellHostStatus(L"idle: ControlCenter.dll not loaded in this ShellHost");
            }
        }
        if (w != WAIT_OBJECT_0 + 2) continue;
        ShellState s;
        if (!ReadState(&s) || static_cast<uint32_t>(s.generation) == g_policyGeneration.load()) continue;
        if (!OpenController(s.controllerPid)) {
            why = L"controller exited";
            break;
        }
        SetPolicy(s);
        PublishShellHostStatus(installed ? reason : L"idle: ControlCenter.dll not loaded in this ShellHost");
    }
    TT_LOG(L"stopping: %s", why.c_str());
    WriteSlot(HookState::Unloading, 0, 0, false, why);
    StopQuickSettings();
    if (cookie && unreg) unreg(cookie);
    Unload(HookState::Unloading, L"unloaded: " + why, true);
}

// ---- sihost.exe: only the pin list (unpin from one taskbar asks Explorer first)
void RunSihost(const ShellState& initial) {
    WriteSlot(HookState::Starting, 0, 0, false, L"installing hooks");
    std::wstring reason;
    if (!PinListInit(&reason)) Unload(HookState::Refused, L"refused: pin list hooks unavailable: " + reason, true);
    if (!Wh_ApplyHookOperations()) Unload(HookState::Refused, L"Detours could not install the pin list hooks", true);
    PinListSetMode(PolicyFrom(initial).taskbarPins);
    PublishSihostStatus();
    TT_LOG(L"running (pin list hooks installed)");
    std::wstring why;
    for (;;) {
        HANDLE waits[] = {g_killSwitch, g_controller, g_stateChanged};
        DWORD w = WaitForMultipleObjects(3, waits, FALSE, 2000);
        if (StopRequested(&why)) break;
        if (w != WAIT_OBJECT_0 + 2) continue;
        ShellState s;
        if (!ReadState(&s) || static_cast<uint32_t>(s.generation) == g_policyGeneration.load()) continue;
        if (!OpenController(s.controllerPid)) {
            why = L"controller exited";
            break;
        }
        SetPolicy(s);
        PinListSetMode(PolicyFrom(s).taskbarPins);
        PublishSihostStatus();
    }
    TT_LOG(L"stopping: %s", why.c_str());
    WriteSlot(HookState::Unloading, 0, 0, false, why);
    Unload(HookState::Unloading, L"unloaded: " + why, true);
}

DWORD WINAPI MainThread(void*) {
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const wchar_t* name = wcsrchr(exe, L'\\') ? wcsrchr(exe, L'\\') + 1 : exe;
    g_host = !_wcsicmp(name, L"explorer.exe")    ? HostKind::Explorer
             : !_wcsicmp(name, L"ShellHost.exe") ? HostKind::ShellHost
             : !_wcsicmp(name, L"sihost.exe")    ? HostKind::Sihost
                                                 : HostKind::None;
    wchar_t ns[32] = {};
    if (GetEnvironmentVariableW(L"TRAYTRAY_TEST_NS", ns, ARRAYSIZE(ns)) && ns[0]) g_ns = std::wstring(L".") + ns;
    OpenLog();
    TT_LOG(L"loaded into %s pid=%lu module=%p", name, GetCurrentProcessId(), g_module);

    g_statusChanged = CreateSharedEvent(Obj(kShellStatusChangedName).c_str(), false);
    g_status = static_cast<ShellStatus*>(OpenOrCreateMapping(Obj(kShellStatusName).c_str(), sizeof(ShellStatus), &g_statusMap));
    if (g_status && !g_status->version) {
        g_status->size = sizeof(ShellStatus);
        g_status->version = kShellContractVersion;
    }
    if (g_status && (g_status->version != kShellContractVersion || g_status->size < sizeof(ShellStatus))) g_status = nullptr;
    ClaimSlot();

    g_killSwitch = CreateSharedEvent(Obj(kKillSwitchName).c_str(), true);
    g_stateChanged = CreateSharedEvent((Obj(kShellStateChangedPrefix) + Format(L"%lu", GetCurrentProcessId())).c_str(), false);
    g_stateMap = OpenFileMappingW(FILE_MAP_READ, FALSE, Obj(kShellStateName).c_str());
    if (g_stateMap) g_state = static_cast<const ShellState*>(MapViewOfFile(g_stateMap, FILE_MAP_READ, 0, 0, sizeof(ShellState)));
    g_arm = static_cast<FlyoutArm*>(OpenOrCreateMapping(Obj(L"Local\\TrayTray.FlyoutArm").c_str(), sizeof(FlyoutArm), &g_armMap));

    ShellState s{};
    std::wstring refuse;
    if (g_host == HostKind::None) refuse = L"unexpected host process";
    else if (!g_killSwitch || !g_stateChanged) refuse = L"cannot create TrayTray events";
    else if (SentinelExists()) refuse = L"sentinel present";
    else if (WaitForSingleObject(g_killSwitch, 0) == WAIT_OBJECT_0) refuse = L"kill switch already signaled";
    else if (!g_state || !ReadState(&s)) refuse = L"no valid ShellState (controller not running or contract mismatch)";
    else if (!OpenController(s.controllerPid)) refuse = L"controller process not running";
    else if (!g_slot) refuse = L"no free ShellStatus slot";
    if (!refuse.empty()) Unload(HookState::Refused, L"refused: " + refuse, false);

    SetPolicy(s);
    if (g_host == HostKind::Explorer) RunExplorer(s);
    if (g_host == HostKind::Sihost) RunSihost(s);
    RunShellHost(s);
    return 0;
}

}  // namespace

void LogLine(bool verbose, const char* function, const wchar_t* format, ...) {
    if (verbose && !g_verbose) return;
    wchar_t message[2048];
    va_list args;
    va_start(args, format);
    _vsnwprintf_s(message, _TRUNCATE, format, args);
    va_end(args);
    SYSTEMTIME st;
    GetLocalTime(&st);
    char line[4096];
    int n = _snprintf_s(line, _TRUNCATE, "%02d:%02d:%02d.%03d [%lu] [%s] ", st.wHour, st.wMinute, st.wSecond,
                        st.wMilliseconds, GetCurrentThreadId(), function);
    if (n < 0) n = 0;
    int m = WideCharToMultiByte(CP_UTF8, 0, message, -1, line + n, static_cast<int>(sizeof(line)) - n - 2, nullptr, nullptr);
    n += m > 0 ? m - 1 : 0;
    line[n++] = '\r';
    line[n++] = '\n';
    std::lock_guard lock(g_logMutex);
    if (g_logFile != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(g_logFile, line, n, &written, nullptr);
    }
}

Policy CurrentPolicy() {
    AcquireSRWLockShared(&g_policyLock);
    Policy p = g_policy;
    ReleaseSRWLockShared(&g_policyLock);
    return p;
}

bool PrimaryTrayHideRequested() {
    AcquireSRWLockShared(&g_policyLock);
    bool hide = g_policy.hidePrimaryTray;
    ReleaseSRWLockShared(&g_policyLock);
    return hide;
}

bool MonitorShowsTray(HMONITOR monitor) {
    MONITORINFO mi{sizeof(mi)};
    if (!monitor || !GetMonitorInfoW(monitor, &mi)) return false;
    bool shows = false;
    AcquireSRWLockShared(&g_policyLock);
    if (g_policy.active) {
        for (auto& m : g_policy.monitors) {
            if ((m.flags & MonShowTray) && EqualRect(&m.rect, &mi.rcMonitor)) shows = true;
        }
    }
    ReleaseSRWLockShared(&g_policyLock);
    return shows;
}

std::wstring SymbolCacheDir() {
    AcquireSRWLockShared(&g_policyLock);
    std::wstring dir = g_symbolDir;
    ReleaseSRWLockShared(&g_policyLock);
    return dir;
}

void ReportExplorerApply(int traysShown, bool primaryHidden, bool primaryFound) {
    {
        std::lock_guard lock(g_statusMutex);
        g_lastTrays = traysShown;
        g_lastPrimaryHidden = primaryHidden;
        g_lastPrimaryFound = primaryFound;
        g_anyApply = true;
    }
    TT_LOG(L"apply pass: trays shown %d, primary hidden %d, primary XAML %d", traysShown, primaryHidden, primaryFound);
    PublishExplorerStatus();
}

void PublishQuickSettingsArm(HMONITOR monitor, UINT dpi, DWORD durationMs) {
    MONITORINFO mi{sizeof(mi)};
    if (!g_arm || !GetMonitorInfoW(monitor, &mi)) return;
    LONG seq = InterlockedIncrement(&g_arm->seq);
    if (!(seq & 1)) seq = InterlockedIncrement(&g_arm->seq);
    g_arm->monitorRect = mi.rcMonitor;
    g_arm->workRect = mi.rcWork;
    g_arm->dpi = dpi;
    g_arm->untilTick = GetTickCount64() + durationMs;
    InterlockedIncrement(&g_arm->seq);
}

bool ReadQuickSettingsArm(FlyoutArm* out) {
    if (!g_arm) return false;
    for (int i = 0; i < 16; i++) {
        LONG a = g_arm->seq;
        if (a & 1) {
            YieldProcessor();
            continue;
        }
        MemoryBarrier();
        *out = *g_arm;
        MemoryBarrier();
        if (g_arm->seq == a) return out->untilTick && GetTickCount64() <= out->untilTick;
    }
    return false;
}

}  // namespace tt::shell

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        tt::shell::g_module = module;
        DisableThreadLibraryCalls(module);
        if (tt::SentinelExists()) return FALSE;
        HANDLE thread = CreateThread(nullptr, 0, tt::shell::MainThread, nullptr, 0, nullptr);
        if (!thread) return FALSE;
        CloseHandle(thread);
    }
    return TRUE;
}
