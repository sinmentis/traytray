// Independently written stand-in for the Windhawk mod API surface used by taskbar-multi-tray (MIT).
// No Windhawk (GPL-3.0) code is used; only the call signatures the mod expects are reproduced.
// Implemented in hooks.cpp on top of Microsoft Detours and the TrayTray symbol cache.
#pragma once

#include <windows.h>
#include <unknwn.h>

#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "tt_shell.h"

#define WH_MOD_ID L"traytray-shell"

// The mod logs a lot (hover, monitor queries); those lines are verbose-only.
#define Wh_Log(format, ...) ::tt::shell::LogLine(true, __FUNCTION__, format __VA_OPT__(, ) __VA_ARGS__)
// Counts threads inside a hook so unload can wait until none can return into the DLL.
#define TT_HOOK_GUARD() ::tt::shell::HookGuard ttHookGuard_

BOOL Wh_SetFunctionHook(void* targetFunction, void* hookFunction, void** originalFunction);
BOOL Wh_ApplyHookOperations();

namespace WindhawkUtils {

template <typename Prototype>
BOOL SetFunctionHook(Prototype* targetFunction, Prototype* hookFunction, Prototype** originalFunction) {
    return Wh_SetFunctionHook(reinterpret_cast<void*>(targetFunction), reinterpret_cast<void*>(hookFunction),
                              reinterpret_cast<void**>(originalFunction));
}

struct SYMBOL_HOOK {
    std::vector<std::wstring_view> symbols;
    void** pOriginalFunction = nullptr;
    void* hookFunction = nullptr;
    bool optional = false;

    template <typename Prototype>
    SYMBOL_HOOK(std::vector<std::wstring_view> symbols, Prototype** originalFunction,
                std::type_identity_t<Prototype*> hookFunction = nullptr, bool optional = false)
        : symbols(std::move(symbols)),
          pOriginalFunction(reinterpret_cast<void**>(originalFunction)),
          hookFunction(reinterpret_cast<void*>(hookFunction)),
          optional(optional) {}
};

using WNDPROC_SUBCLASS = LRESULT(CALLBACK*)(HWND, UINT, WPARAM, LPARAM, DWORD_PTR);
bool SetWindowSubclassFromAnyThread(HWND hWnd, WNDPROC_SUBCLASS subclassProc, DWORD_PTR refData);
bool RemoveWindowSubclassFromAnyThread(HWND hWnd, WNDPROC_SUBCLASS subclassProc);

}  // namespace WindhawkUtils

bool HookSymbols(HMODULE module, const WindhawkUtils::SYMBOL_HOOK* symbolHooks, size_t symbolHooksCount);
void RemoveRemainingSubclasses();

// Mod entry points implemented by the ported mod source.
BOOL Wh_ModInit();
void Wh_ModAfterInit();
void Wh_ModBeforeUninit();
void Wh_ModSettingsChanged();
