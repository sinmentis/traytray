// explorer side: a left press on a copied language indicator (拼/ENG) opens the keyboard-layout flyout.
// Explorer's own indicator uses SystemTray!LanguageSystemTrayIconDataModel::TryShowInputSwitcher, which does
// nothing for a copy (runtime, 26300). Calling IInputSwitchControl::ShowInputSwitch from inside explorer opens the
// flyout, but always on the primary (runtime, client types 2 and 3); from another process it honors the anchor
// (spike S4). So the press (detected in multi_tray_mod.cpp from the measured tray layout) is handed to traytray.exe
// through tt::ImeRequest when the controller provides it (flyout on the copy's monitor); otherwise the in-proc
// call is the fallback (flyout on the primary, documented limitation).
// The IME mode menu (right click) needs nothing: the copy's native call already carries the copy's coordinates.
// The fallback worker is an STA thread created on demand; it owns the flyout window and exits after a minute idle.
#include "windhawk_utils.h"

#include <atomic>
#include <memory>
#include <mutex>

namespace tt::shell {

namespace {

const CLSID kClsidInputSwitchControl = {0xB9BC2A50, 0x43C3, 0x41AA, {0xA0, 0x86, 0x5D, 0xB1, 0x4E, 0x18, 0x4B, 0xAE}};
constexpr int kClientType = 2;  // 0/1/4 => E_ACCESSDENIED (S4); 2 works
constexpr UINT kMsgShow = WM_APP + 1;
constexpr UINT_PTR kIdleTimer = 1;
constexpr UINT kIdleMs = 60000;

struct IInputSwitchControlVtbl {
    HRESULT(STDMETHODCALLTYPE* QueryInterface)(void*, REFIID, void**);
    ULONG(STDMETHODCALLTYPE* AddRef)(void*);
    ULONG(STDMETHODCALLTYPE* Release)(void*);
    HRESULT(STDMETHODCALLTYPE* Init)(void*, int clientType);
    HRESULT(STDMETHODCALLTYPE* SetCallback)(void*, IUnknown*);
    HRESULT(STDMETHODCALLTYPE* ShowInputSwitch)(void*, const RECT*);
};
struct IInputSwitchControl {
    IInputSwitchControlVtbl* v;
};

std::atomic<bool> g_active{false};
bool g_available;
std::mutex g_workerMutex;
HANDLE g_worker;
DWORD g_workerId;
HANDLE g_workerReady;
std::mutex g_requestMutex;
RECT g_requestRect;

struct ProbeContext {
    HookGuard lifetime;
    std::atomic<bool> available{false};
};

DWORD WINAPI Worker(void*) {
    TT_HOOK_GUARD();  // unload waits for this thread like for a hook call
    MSG msg;
    PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);  // create the queue before signaling ready
    SetEvent(g_workerReady);
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 0;
    IInputSwitchControl* isc = nullptr;
    HRESULT hr = CoCreateInstance(kClsidInputSwitchControl, nullptr, CLSCTX_INPROC_SERVER, IID_IUnknown,
                                  reinterpret_cast<void**>(&isc));
    if (SUCCEEDED(hr)) hr = isc->v->Init(isc, kClientType);
    TT_LOG(L"input switcher worker started (hr=0x%08lX)", hr);
    SetTimer(nullptr, kIdleTimer, kIdleMs, nullptr);
    ULONGLONG lastUse = GetTickCount64();
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.hwnd == nullptr && msg.message == kMsgShow) {
            RECT r;
            {
                std::lock_guard lock(g_requestMutex);
                r = g_requestRect;
            }
            HRESULT shown = SUCCEEDED(hr) ? isc->v->ShowInputSwitch(isc, &r) : hr;
            lastUse = GetTickCount64();
            TT_LOG(L"ShowInputSwitch([%ld,%ld,%ld,%ld]) hr=0x%08lX", r.left, r.top, r.right, r.bottom, shown);
            continue;
        }
        if (msg.hwnd == nullptr && msg.message == WM_TIMER && GetTickCount64() - lastUse >= kIdleMs) break;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (isc) isc->v->Release(isc);
    CoUninitialize();
    TT_LOG(L"input switcher worker stopped");
    return 0;
}

// Caller holds g_workerMutex.
bool EnsureWorker() {
    if (g_worker && WaitForSingleObject(g_worker, 0) == WAIT_TIMEOUT) return true;
    if (g_worker) CloseHandle(g_worker);
    g_workerReady = g_workerReady ? g_workerReady : CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_worker = CreateThread(nullptr, 0, Worker, nullptr, 0, &g_workerId);
    if (!g_worker) return false;
    WaitForSingleObject(g_workerReady, 2000);
    return true;
}

DWORD WINAPI ProbeThread(void* param) {
    TT_HOOK_GUARD();
    std::unique_ptr<std::shared_ptr<ProbeContext>> context(
        static_cast<std::shared_ptr<ProbeContext>*>(param));
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 0;
    IUnknown* obj = nullptr;
    (*context)->available.store(
        SUCCEEDED(CoCreateInstance(kClsidInputSwitchControl, nullptr, CLSCTX_INPROC_SERVER, IID_IUnknown,
                                   reinterpret_cast<void**>(&obj))),
        std::memory_order_release);
    if (obj) obj->Release();
    CoUninitialize();
    return 0;
}

}  // namespace

bool InitIme() {
    bool ok = false;
    auto context = std::make_shared<ProbeContext>();
    auto* threadContext = new std::shared_ptr<ProbeContext>(context);
    if (HANDLE t = CreateThread(nullptr, 0, ProbeThread, threadContext, 0, nullptr)) {
        DWORD wait = WaitForSingleObject(t, 10000);
        if (wait == WAIT_OBJECT_0) {
            ok = context->available.load(std::memory_order_acquire);
        } else if (wait == WAIT_TIMEOUT) {
            TT_LOG(L"input switcher probe did not finish within 10 s");
        } else {
            TT_LOG(L"input switcher probe wait failed: %u", GetLastError());
        }
        CloseHandle(t);
    } else {
        delete threadContext;
        TT_LOG(L"input switcher probe thread creation failed: %u", GetLastError());
    }
    g_available = ok;
    TT_LOG(L"input switcher %s", ok ? L"available" : L"unavailable (CLSID_InputSwitchControl not creatable)");
    return ok;
}

void SetImeActive(bool active) {
    g_active = active;
    if (active) return;
    std::lock_guard lock(g_workerMutex);
    if (g_worker) {
        PostThreadMessageW(g_workerId, WM_QUIT, 0, 0);
        if (WaitForSingleObject(g_worker, 5000) != WAIT_OBJECT_0) TT_LOG(L"input switcher worker did not stop in 5 s");
        CloseHandle(g_worker);
        g_worker = nullptr;
    }
}

// Hands the request to traytray.exe when it provides Local\TrayTray.ImeRequest(+Event).
bool RequestFromController(const RECT& anchor) {
    HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, kImeRequestEventName);
    if (!event) return false;
    // Explorer is foreground after the click; let the controller's switcher take focus so it light-dismisses.
    if (HANDLE sm = OpenFileMappingW(FILE_MAP_READ, FALSE, kShellStateName)) {
        if (auto* s = static_cast<const ShellState*>(MapViewOfFile(sm, FILE_MAP_READ, 0, 0, sizeof(ShellState)))) {
            AllowSetForegroundWindow(s->controllerPid);
            UnmapViewOfFile(s);
        }
        CloseHandle(sm);
    }
    bool ok = false;
    if (HANDLE map = OpenFileMappingW(FILE_MAP_WRITE | FILE_MAP_READ, FALSE, kImeRequestName)) {
        if (auto* r = static_cast<ImeRequest*>(MapViewOfFile(map, FILE_MAP_WRITE | FILE_MAP_READ, 0, 0, sizeof(ImeRequest)))) {
            r->version = kShellContractVersion;
            r->anchor = anchor;
            MemoryBarrier();
            InterlockedIncrement(&r->seq);
            ok = SetEvent(event) != FALSE;
            UnmapViewOfFile(r);
        }
        CloseHandle(map);
    }
    CloseHandle(event);
    return ok;
}

void ShowInputSwitcherAt(const RECT& anchor) {
    if (!g_active.load()) return;
    if (RequestFromController(anchor)) {
        TT_LOG(L"input switcher requested from traytray.exe at [%ld,%ld,%ld,%ld]", anchor.left, anchor.top, anchor.right, anchor.bottom);
        return;
    }
    if (!g_available) return;
    {
        std::lock_guard lock(g_requestMutex);
        g_requestRect = anchor;
    }
    std::lock_guard lock(g_workerMutex);
    if (EnsureWorker()) PostThreadMessageW(g_workerId, kMsgShow, 0, 0);
}

}  // namespace tt::shell
