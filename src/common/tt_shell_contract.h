// Controller <-> shell hook DLL contract (shared memory). See docs/architecture.md.
// POD only, no pointers; both sides must check `version` and `size`.
#pragma once
#include <windows.h>
#include <stdint.h>

namespace tt {

// Written by traytray.exe only. Read by the hook DLL in explorer.exe, ShellHost.exe and sihost.exe.
constexpr wchar_t kShellStateName[] = L"Local\\TrayTray.ShellState";
// Per-reader auto-reset event "Local\TrayTray.ShellStateChanged.<pid>", created by each hook
// DLL instance (pid = its host process). After each write the controller signals the event of
// every claimed status slot. Readers always re-read and compare `generation`.
constexpr wchar_t kShellStateChangedPrefix[] = L"Local\\TrayTray.ShellStateChanged.";
// Written by each hook DLL instance into its own slot; read by traytray.exe.
constexpr wchar_t kShellStatusName[] = L"Local\\TrayTray.ShellStatus";
constexpr wchar_t kShellStatusChangedName[] = L"Local\\TrayTray.ShellStatusChanged";
// Held by traytray.exe for its lifetime (single instance).
constexpr wchar_t kControllerMutexName[] = L"Local\\TrayTray.Controller";

constexpr uint32_t kShellContractVersion = 2;
constexpr uint32_t kMaxMonitors = 16;
constexpr uint32_t kMaxStatusSlots = 8;

enum class ShellMode : uint32_t {
    Native = 0,  // hooks may stay installed but must present the native layout
    Active = 1,
};

enum MonitorFlags : uint32_t {
    MonPrimary = 1u << 0,
    MonShowTray = 1u << 1,  // tray (icons + system buttons) should be present on this taskbar
};

struct ShellMonitor {
    RECT rect;          // physical pixels, virtual-screen coords (GetMonitorInfo rcMonitor)
    uint32_t flags;     // MonitorFlags
    uint32_t dpi;       // effective DPI, informational
};

struct ShellState {
    uint32_t version;       // kShellContractVersion
    uint32_t size;          // sizeof(ShellState)
    volatile LONG generation;  // incremented after every complete write
    uint32_t controllerPid; // hook DLL must unload when this process exits
    ShellMode mode;
    uint32_t hidePrimaryTray;    // request; DLL still enforces the >=1 usable tray guard
    uint32_t winAFollowsCursor;  // D3: Win+A opens Quick Settings on the cursor monitor if it shows a tray
    uint32_t monitorCount;
    ShellMonitor monitors[kMaxMonitors];
    wchar_t symbolCacheDir[MAX_PATH];  // where the controller placed resolved symbol caches
    uint32_t taskbarPins;  // v2: TaskbarPins; window buttons keep the user's MMTaskbarMode
};

// Pinned apps on secondary taskbars (ShellState.taskbarPins).
enum class TaskbarPins : uint32_t {
    Off = 0,       // Windows default
    Shared = 1,    // the same pins on every taskbar
    Separate = 2,  // each taskbar has its own pins (needs the pin-list hooks in sihost.exe)
};

enum class HostKind : uint32_t { None = 0, Explorer = 1, ShellHost = 2, Sihost = 3 };

enum class HookState : uint32_t {
    Empty = 0,
    Starting = 1,
    Ok = 2,         // hooks installed, state applied
    Degraded = 3,   // running, some features off (see featureMask/reason)
    Refused = 4,    // did not install hooks (unknown build, symbols missing, sentinel, ...)
    Unloading = 5,
};

enum FeatureBits : uint32_t {
    FeatTrayCopy = 1u << 0,      // explorer: tray copied to secondary taskbars
    FeatHidePrimary = 1u << 1,   // explorer: primary tray hidden in place
    FeatOverflow = 1u << 2,      // explorer
    FeatQuickSettings = 1u << 3, // ShellHost: ControlCenter redirect
    FeatWinA = 1u << 4,          // ShellHost: Win+A follows cursor
    FeatIme = 1u << 5,           // IME flyout/menu on acting monitor
    FeatPinsAllTaskbars = 1u << 6,  // explorer: pinned apps shown on secondary taskbars (shared or separate)
    FeatPinsSeparate = 1u << 7,     // explorer: each taskbar has its own pins
    FeatPinList = 1u << 8,          // sihost/explorer: unpin from one taskbar only (pin-list hooks)
};

struct ShellStatusSlot {
    volatile LONG pid;      // 0 = free; claim with InterlockedCompareExchange
    HostKind host;
    HookState state;
    uint32_t featureMask;   // FeatureBits currently working
    uint32_t appliedGeneration;  // last ShellState.generation fully applied
    uint32_t traysShown;    // number of taskbars currently showing a usable tray
    uint32_t primaryHidden; // 1 if the primary tray is currently hidden
    uint32_t lastError;     // Win32/HRESULT or 0
    wchar_t reason[128];    // short human-readable reason for Refused/Degraded
    FILETIME updated;
};

struct ShellStatus {
    uint32_t version;
    uint32_t size;
    ShellStatusSlot slots[kMaxStatusSlots];
};

// IME keyboard-layout switcher for a copied language icon (explorer hook DLL -> traytray.exe).
// Inside explorer, IInputSwitchControl::ShowInputSwitch always lands on the primary (runtime, 26300); from another
// process it honors the anchor (spike S4). Both objects are created by traytray.exe. On a left press on a copied
// language icon the DLL writes `anchor` (screen rect of that icon, physical px), increments `seq` and signals the
// auto-reset event. traytray.exe then calls CoCreateInstance(CLSID {B9BC2A50-43C3-41AA-A086-5DB14E184BAE}) on an STA
// thread with a message loop, Init(2) once, ShowInputSwitch(&anchor) (vtable slots 3 and 5) once the left button is
// released (shown while the button is down, the release dismisses it; runtime 26300).
constexpr wchar_t kImeRequestName[] = L"Local\\TrayTray.ImeRequest";
constexpr wchar_t kImeRequestEventName[] = L"Local\\TrayTray.ImeRequestEvent";

struct ImeRequest {
    uint32_t version;   // kShellContractVersion
    volatile LONG seq;  // incremented by the DLL after writing anchor
    RECT anchor;
};

}  // namespace tt
