// Internal API of traytray_shell.dll (not part of the controller contract).
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string>
#include <vector>

#include "../common/tt_shell_contract.h"

namespace tt::shell {

// ---- logging (shell.cpp). Verbose lines are dropped unless %LOCALAPPDATA%\TrayTray\shell-verbose exists.
void LogLine(bool verbose, const char* function, const wchar_t* format, ...);
#define TT_LOG(format, ...) ::tt::shell::LogLine(false, __FUNCTION__, format __VA_OPT__(, ) __VA_ARGS__)

// ---- policy snapshot of ShellState (shell.cpp)
struct Policy {
    bool active = false;
    bool hidePrimaryTray = false;  // request, already combined with the primary's MonShowTray flag
    bool winAFollowsCursor = false;
    tt::TaskbarPins taskbarPins = tt::TaskbarPins::Off;  // also in mode Native: independent of the tray layout
    std::vector<tt::ShellMonitor> monitors;
};
Policy CurrentPolicy();
bool PrimaryTrayHideRequested();
bool MonitorShowsTray(HMONITOR monitor);  // rcMonitor equals a ShellState monitor rect with MonShowTray
std::wstring SymbolCacheDir();

// ---- explorer -> status (called from the taskbar thread after every apply pass)
void ReportExplorerApply(int traysShown, bool primaryHidden, bool primaryFound);

// ---- explorer -> ShellHost Quick Settings arm (named mapping Local\TrayTray.FlyoutArm)
struct FlyoutArm {
    volatile LONG seq;  // odd while writing
    RECT monitorRect;
    RECT workRect;
    UINT dpi;
    ULONGLONG untilTick;  // GetTickCount64 deadline, 0 = disarmed
};
void PublishQuickSettingsArm(HMONITOR monitor, UINT dpi, DWORD durationMs);
bool ReadQuickSettingsArm(FlyoutArm* out);  // true when armed and not expired

// ---- hooks (hooks.cpp): Detours with whole-process thread update, in-flight accounting for safe unload
struct HookGuard {
    HookGuard();
    ~HookGuard();
};
bool QueueHook(void* target, void* hook, void** original);
bool ApplyQueuedHooks();
void RemoveAllHooks();
void ForgetHooksInRange(const void* base, SIZE_T size);  // module unloaded: drop its records without detaching
LONG HooksInFlight();

// Symbol resolution from the out-of-process cache (D1 auto-adapt). Fills `rvas` (0 = missing) and returns
// false with `error` set when the cache for the loaded image identity is absent or unreadable.
std::wstring ModuleIdentity(HMODULE module);
bool ResolveSymbols(HMODULE module, const std::vector<std::vector<std::wstring>>& names, std::vector<DWORD>* rvas,
                    std::wstring* error);
// Prologue/self-test sanity for a resolved code address: inside an executable section, starts a function per
// .pdata (when present) and is not already patched by another hooker. `why` explains a rejection.
bool CheckCodeAddress(HMODULE module, DWORD rva, std::wstring* why);
bool CheckDataAddress(HMODULE module, DWORD rva, std::wstring* why);

// Last symbol problem seen by HookSymbols (for ShellStatus.reason).
void NoteSymbolProblem(const std::wstring& text);
std::wstring LastSymbolProblem();

// ---- host-specific parts
// explorer (multi_tray_mod.cpp + ime.cpp)
bool InitIme();
void SetImeActive(bool active);
void ShowInputSwitcherAt(const RECT& anchor);  // screen rect of the clicked copied language icon
// ShellHost (shellhost_qs.cpp)
enum class QsResult { NotLoaded, Installed, Refused };
QsResult InstallQuickSettingsHooks(std::wstring* reason);
void StopQuickSettings();
bool QuickSettingsLive();

}  // namespace tt::shell

// Ported mod entry points / TRAYTRAY additions (multi_tray_mod.cpp)
void TtEnterNativeMode(bool anythingApplied);
void TtLeaveNativeMode();

// Pinned apps on secondary taskbars (pins_mod.cpp). Explorer: PinsInit queues the hooks (applied with the tray
// copy's in one transaction); a false return only disables this feature. PinsSetMode is idempotent and may block on
// the taskbar thread. sihost.exe: PinListInit hooks the pin list only (unpin from one taskbar asks Explorer first).
// PinsShutdown must run before the hooks are removed.
namespace tt::shell {
enum class PinsState { Off, Unavailable, NotNeeded, Active };
bool PinsInit();
void PinsSetMode(tt::TaskbarPins mode);
void PinsShutdown();
PinsState PinsCurrentState(std::wstring* reason, uint32_t* features);
bool PinListInit(std::wstring* reason);
void PinListSetMode(tt::TaskbarPins mode);
bool PinListActive();
}  // namespace tt::shell
