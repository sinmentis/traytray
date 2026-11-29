// Non-persistent remote-LoadLibraryW injection (ported from tools/recovery/inject.cpp, Phase 0).
// The DLL is copied to %LOCALAPPDATA%\TrayTray\inject\ first so build outputs never get locked and
// recovery tooling can identify TrayTray modules by path. Ejection only via the kill switch.
#pragma once
#include <string>

#include "../common/tt_common.h"

namespace tt {

// AccessDenied: protected host (some ShellHost.exe instances); skipped, not a failure.
enum class InjectResult { Ok, AlreadyLoaded, Refused, AccessDenied, Failed };

// Caller must hold the watchdog role (controller). Refuses when the sentinel exists.
InjectResult InjectDll(DWORD pid, const std::wstring& dllPath, std::wstring* detail);
void DeleteStaleInjectCopies();

}  // namespace tt
