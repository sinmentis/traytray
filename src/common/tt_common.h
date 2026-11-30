// Shared TrayTray recovery contract + small Win32 helpers.
// Header is dependency-free (Win32 + C++ std only). Safe to use from an injected DLL
// worker thread; only SentinelExists() is intended to be called from DllMain.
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

namespace tt {

// ---- Recovery contract (shared with every TrayTray component) ----
// Manual-reset event. Injected code must watch it and, when signaled, unhook,
// restore native UI and unload itself.
constexpr wchar_t kKillSwitchName[] = L"Local\\TrayTray.KillSwitch";
// Held by the watchdog for its lifetime; injectors refuse to inject without it.
constexpr wchar_t kWatchdogMutexName[] = L"Local\\TrayTray.Watchdog";
// Manual-reset event owned by the watchdog; set by injectors while an injection is
// active so the watchdog can arm its Explorer crash-loop breaker.
constexpr wchar_t kInjectionActiveName[] = L"Local\\TrayTray.InjectionActive";
constexpr wchar_t kWatchdogWindowClass[] = L"TrayTray.Watchdog";
// Sentinel: %LOCALAPPDATA%\TrayTray\disable

std::wstring DataDir();                    // %LOCALAPPDATA%\TrayTray (created)
std::wstring SubDir(const wchar_t* name);  // DataDir()\name (created)
std::wstring SentinelPath();
std::wstring InjectDir();                  // copies of injected DLLs live here
bool SentinelExists();                     // kernel32-only; DllMain-safe
bool CreateSentinel(const wchar_t* reason);
bool DeleteSentinel();

// Appends "<time> [pid] message" to DataDir()\logs\<component>.log and echoes to the
// console when one is attached.
void Log(const wchar_t* component, const wchar_t* fmt, ...);

// Creates/opens a named event with an explicit same-user + medium-IL DACL so objects
// created by an elevated tool remain usable by explorer.exe (medium IL).
HANDLE CreateSharedEvent(const wchar_t* name, bool manualReset);
bool SignalKillSwitch();
bool ResetKillSwitch();
bool IsKillSwitchSignaled();
bool IsWatchdogRunning();
bool SetInjectionActive(bool active);  // false if watchdog's event does not exist
bool IsInjectionActive();

bool IsElevated();
std::wstring Now();    // local time "YYYY-MM-DD HH:MM:SS.mmm"
std::wstring Stamp();  // "YYYYMMDD-HHMMSS"
std::wstring Format(const wchar_t* fmt, ...);

// ---- Processes / modules ----
std::vector<DWORD> FindProcessesInSession(const wchar_t* exeName);
std::wstring ProcessName(DWORD pid);
DWORD ShellPid();  // owner of Shell_TrayWnd, 0 if none
// Full paths of modules in `pid` whose path starts with `dirPrefix` (case-insensitive).
std::vector<std::wstring> ListModulesUnder(DWORD pid, const std::wstring& dirPrefix);
// Processes TrayTray may inject into: the shell explorer + all ShellHost.exe and sihost.exe in session.
std::vector<DWORD> InjectionTargets();
// Total TrayTray-injected modules (from InjectDir) across InjectionTargets().
int CountInjectedModules(std::wstring* details = nullptr);

}  // namespace tt
