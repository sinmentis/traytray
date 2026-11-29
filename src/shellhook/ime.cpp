// explorer side: the copied IME/language indicator opens the keyboard-layout flyout (left click) and the IME
// mode menu (right click) on its own monitor. Explorer's indicator calls InputSwitch.dll's IInputSwitchControl
// with an anchor rect taken from the primary tray (spike S4: InputSwitch places the flyout with MonitorFromRect
// on that anchor). We detour the two implementation functions, found through the vtable of a throwaway
// CLSID_InputSwitchControl instance (no symbols needed), and move the anchor to the copied tray under the
// cursor. Vtable layout from the public InputSwitch.dll PDB (26300): Init[3] SetCallback[4]
// ShowInputSwitch(const RECT*)[5] ... ClickImeModeItem(int, POINT, const RECT*)[9].
// Mouse invocations only: keyboard/touch-less invocations keep the native placement.
#include "windhawk_utils.h"

#include <shellscalingapi.h>

#include <atomic>

namespace tt::shell {

namespace {

const CLSID kClsidInputSwitchControl = {0xB9BC2A50, 0x43C3, 0x41AA, {0xA0, 0x86, 0x5D, 0xB1, 0x4E, 0x18, 0x4B, 0xAE}};

using ShowInputSwitch_t = HRESULT(STDMETHODCALLTYPE*)(void* self, const RECT* anchor);
using ClickImeModeItem_t = HRESULT(STDMETHODCALLTYPE*)(void* self, int kind, POINT pt, const RECT* anchor);
ShowInputSwitch_t Real_ShowInputSwitch;
ClickImeModeItem_t Real_ClickImeModeItem;
std::atomic<bool> g_active{false};

UINT AnchorDpi(POINT pt) {
    struct Ctx {
        POINT pt;
        UINT dpi;
    } ctx{pt, 96};
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR m, HDC, LPRECT r, LPARAM l) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(l);
        if (!PtInRect(r, c->pt)) return TRUE;
        UINT x = 96, y = 96;
        if (SUCCEEDED(GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &x, &y))) c->dpi = x;
        return FALSE;
    }, reinterpret_cast<LPARAM>(&ctx));
    return ctx.dpi;
}

// New anchor on the copied tray under the cursor: the original anchor's size (DPI-rescaled), centred on the
// cursor and spanning the copied system-icon stack vertically.
bool RetargetAnchor(const RECT* anchor, RECT* out, POINT* cursor) {
    if (!g_active.load() || !anchor) return false;
    POINT pt{};
    if (!GetCursorPos(&pt)) return false;
    RECT stack{}, target{};
    UINT dpi = 96;
    if (!TtFindCopiedSystemIconsAt(pt, &stack, &dpi, &target)) return false;
    // Monitor APIs are redirected by the mod while a flyout context is armed, so classify the anchor by rect.
    POINT center{(anchor->left + anchor->right) / 2, (anchor->top + anchor->bottom) / 2};
    if (PtInRect(&target, center)) return false;
    UINT srcDpi = AnchorDpi(center);
    LONG w = MulDiv(anchor->right - anchor->left, static_cast<int>(dpi), static_cast<int>(srcDpi ? srcDpi : 96));
    if (w <= 0 || w > stack.right - stack.left + 64) w = MulDiv(32, static_cast<int>(dpi), 96);
    *out = {pt.x - w / 2, stack.top, pt.x - w / 2 + w, stack.bottom};
    *cursor = pt;
    return true;
}

HRESULT STDMETHODCALLTYPE Hook_ShowInputSwitch(void* self, const RECT* anchor) {
    TT_HOOK_GUARD();
    RECT moved;
    POINT cursor;
    if (RetargetAnchor(anchor, &moved, &cursor)) {
        TT_LOG(L"IME flyout anchor [%ld,%ld,%ld,%ld] -> [%ld,%ld,%ld,%ld]", anchor->left, anchor->top, anchor->right,
               anchor->bottom, moved.left, moved.top, moved.right, moved.bottom);
        return Real_ShowInputSwitch(self, &moved);
    }
    Wh_Log(L"IME flyout native anchor=%p", anchor);
    return Real_ShowInputSwitch(self, anchor);
}

HRESULT STDMETHODCALLTYPE Hook_ClickImeModeItem(void* self, int kind, POINT pt, const RECT* anchor) {
    TT_HOOK_GUARD();
    RECT moved;
    POINT cursor;
    if (RetargetAnchor(anchor, &moved, &cursor)) {
        TT_LOG(L"IME mode item kind=%d pt=(%ld,%ld) anchor [%ld,%ld,%ld,%ld] -> pt=(%ld,%ld) [%ld,%ld,%ld,%ld]", kind, pt.x,
               pt.y, anchor->left, anchor->top, anchor->right, anchor->bottom, cursor.x, cursor.y, moved.left, moved.top,
               moved.right, moved.bottom);
        return Real_ClickImeModeItem(self, kind, cursor, &moved);
    }
    Wh_Log(L"IME mode item native kind=%d pt=(%ld,%ld)", kind, pt.x, pt.y);
    return Real_ClickImeModeItem(self, kind, pt, anchor);
}

struct VtableProbe {
    void* show = nullptr;
    void* click = nullptr;
    HRESULT hr = E_FAIL;
};

// Apartment-threaded class: create it on a private STA so we get the object itself, not a proxy.
DWORD WINAPI ProbeThread(void* param) {
    auto* probe = static_cast<VtableProbe*>(param);
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 0;
    IUnknown* obj = nullptr;
    probe->hr = CoCreateInstance(kClsidInputSwitchControl, nullptr, CLSCTX_INPROC_SERVER, IID_IUnknown, reinterpret_cast<void**>(&obj));
    if (SUCCEEDED(probe->hr) && obj) {
        void** vtable = *reinterpret_cast<void***>(obj);
        probe->show = vtable[5];
        probe->click = vtable[9];
        obj->Release();
    }
    CoUninitialize();
    return 0;
}

bool InsideCode(HMODULE module, void* fn, std::wstring* why) {
    HMODULE owner = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            static_cast<LPCWSTR>(fn), &owner) || owner != module) {
        wchar_t name[MAX_PATH] = L"?";
        if (owner) GetModuleFileNameW(owner, name, MAX_PATH);
        *why = std::wstring(L"not in InputSwitch.dll but ") + name;
        return false;
    }
    return CheckCodeAddress(module, static_cast<DWORD>(static_cast<BYTE*>(fn) - reinterpret_cast<BYTE*>(module)), why);
}

}  // namespace

bool InstallImeHooks() {
    // Pin InputSwitch.dll first: COM may unload it after the probe, and hooked code must never go away.
    HMODULE pinned = nullptr;
    if (!LoadLibraryExW(L"InputSwitch.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) ||
        !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN, L"InputSwitch.dll", &pinned)) {
        TT_LOG(L"IME hooks not installed: InputSwitch.dll unavailable");
        return false;
    }
    VtableProbe probe;
    HANDLE t = CreateThread(nullptr, 0, ProbeThread, &probe, 0, nullptr);
    if (!t) return false;
    WaitForSingleObject(t, 10000);
    CloseHandle(t);
    HMODULE inputSwitch = GetModuleHandleW(L"InputSwitch.dll");
    std::wstring why = L"InputSwitch.dll not loaded";
    if (!inputSwitch || !probe.show || !probe.click || !InsideCode(inputSwitch, probe.show, &why) ||
        !InsideCode(inputSwitch, probe.click, &why)) {
        TT_LOG(L"IME hooks not installed (create hr=0x%08lX, show=%p, click=%p): %s", probe.hr, probe.show, probe.click, why.c_str());
        return false;
    }
    QueueHook(probe.show, reinterpret_cast<void*>(Hook_ShowInputSwitch), reinterpret_cast<void**>(&Real_ShowInputSwitch));
    QueueHook(probe.click, reinterpret_cast<void*>(Hook_ClickImeModeItem), reinterpret_cast<void**>(&Real_ClickImeModeItem));
    bool ok = ApplyQueuedHooks();
    TT_LOG(L"IME hooks %s (ShowInputSwitch=%p ClickImeModeItem=%p)", ok ? L"installed" : L"FAILED", probe.show, probe.click);
    return ok;
}

void SetImeActive(bool active) { g_active = active; }

}  // namespace tt::shell
