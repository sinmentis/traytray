#include "shellmem.h"

#include <objbase.h>
#include <sddl.h>

namespace tt {

namespace {

HANDLE CreateSection(const wchar_t* name, DWORD size, bool* created) {
  // Same DACL as CreateSharedEvent: SYSTEM, Administrators, current user; medium IL label so
  // explorer.exe (medium) can open it even when the controller runs elevated.
  std::wstring sddl = L"D:(A;;GA;;;SY)(A;;GA;;;BA)";
  HANDLE tok = nullptr;
  if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
    BYTE buf[256];
    DWORD len = 0;
    LPWSTR s = nullptr;
    if (GetTokenInformation(tok, TokenUser, buf, sizeof(buf), &len) &&
        ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buf)->User.Sid, &s)) {
      sddl += L"(A;;GA;;;" + std::wstring(s) + L")";
      LocalFree(s);
    }
    CloseHandle(tok);
  }
  sddl += L"S:(ML;;NW;;;ME)";
  PSECURITY_DESCRIPTOR sd = nullptr;
  SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, FALSE};
  if (ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd, nullptr))
    sa.lpSecurityDescriptor = sd;
  HANDLE h = CreateFileMappingW(INVALID_HANDLE_VALUE, sa.lpSecurityDescriptor ? &sa : nullptr, PAGE_READWRITE, 0,
                                size, name);
  *created = h && GetLastError() != ERROR_ALREADY_EXISTS;
  if (sd) LocalFree(sd);
  return h;
}

}  // namespace

ShellMem::~ShellMem() {
  if (state_) UnmapViewOfFile(state_);
  if (status_) UnmapViewOfFile(status_);
  if (stateMap_) CloseHandle(stateMap_);
  if (statusMap_) CloseHandle(statusMap_);
  if (statusEvent_) CloseHandle(statusEvent_);
}

bool ShellMem::Create() {
  bool c1 = false, c2 = false;
  stateMap_ = CreateSection(kShellStateName, sizeof(ShellState), &c1);
  statusMap_ = CreateSection(kShellStatusName, sizeof(ShellStatus), &c2);
  if (!stateMap_ || !statusMap_) return false;
  state_ = static_cast<ShellState*>(MapViewOfFile(stateMap_, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(ShellState)));
  status_ = static_cast<ShellStatus*>(MapViewOfFile(statusMap_, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(ShellStatus)));
  if (!state_ || !status_) return false;
  // Sections may survive a controller crash while a hook DLL still holds them; keep slots then.
  if (status_->version != kShellContractVersion || status_->size != sizeof(ShellStatus)) {
    ZeroMemory(status_, sizeof(ShellStatus));
    status_->version = kShellContractVersion;
    status_->size = sizeof(ShellStatus);
  }
  statusEvent_ = CreateSharedEvent(kShellStatusChangedName, false);
  return statusEvent_ != nullptr;
}

void ShellMem::Write(const ShellState& s) {
  LONG gen = state_->generation;
  if (gen & 1) ++gen;  // recover from a crashed writer
  InterlockedExchange(&state_->generation, gen + 1);
  state_->version = kShellContractVersion;
  state_->size = sizeof(ShellState);
  state_->controllerPid = s.controllerPid;
  state_->mode = s.mode;
  state_->hidePrimaryTray = s.hidePrimaryTray;
  state_->winAFollowsCursor = s.winAFollowsCursor;
  state_->pinsOnAllTaskbars = s.pinsOnAllTaskbars;
  state_->monitorCount = s.monitorCount;
  memcpy(state_->monitors, s.monitors, sizeof(s.monitors));
  memcpy(state_->symbolCacheDir, s.symbolCacheDir, sizeof(s.symbolCacheDir));
  InterlockedExchange(&state_->generation, gen + 2);
}

std::vector<ShellStatusSlot> ShellMem::ReadSlots() const {
  std::vector<ShellStatusSlot> out;
  for (const auto& s : status_->slots) {
    ShellStatusSlot copy;
    memcpy(&copy, (const void*)&s, sizeof(copy));
    if (copy.pid) out.push_back(copy);
  }
  return out;
}

void ShellMem::SignalReaders() const {
  for (const auto& s : status_->slots) {
    LONG pid = s.pid;
    if (!pid) continue;
    HANDLE e = OpenEventW(EVENT_MODIFY_STATE, FALSE, Format(L"%s%ld", kShellStateChangedPrefix, pid).c_str());
    if (e) {
      SetEvent(e);
      CloseHandle(e);
    }
  }
}

void ShellMem::ClearSlot(DWORD pid) {
  for (auto& s : status_->slots)
    if ((DWORD)s.pid == pid) {
      InterlockedCompareExchange(&s.pid, 0, (LONG)pid);
    }
}

namespace {

struct ImeServer {
  HANDLE map = nullptr;
  ImeRequest* req = nullptr;
  HANDLE event = nullptr;
};

// IInputSwitchControl (undocumented, vtable slots 3 = Init, 5 = ShowInputSwitch).
struct InputSwitchVtbl {
  HRESULT(STDMETHODCALLTYPE* QueryInterface)(void*, REFIID, void**);
  ULONG(STDMETHODCALLTYPE* AddRef)(void*);
  ULONG(STDMETHODCALLTYPE* Release)(void*);
  HRESULT(STDMETHODCALLTYPE* Init)(void*, int);
  HRESULT(STDMETHODCALLTYPE* SetCallback)(void*, IUnknown*);
  HRESULT(STDMETHODCALLTYPE* ShowInputSwitch)(void*, const RECT*);
};
struct InputSwitch {
  InputSwitchVtbl* v;
};

DWORD WINAPI ImeServerProc(void* p) {
  static const CLSID kClsid = {0xB9BC2A50, 0x43C3, 0x41AA, {0xA0, 0x86, 0x5D, 0xB1, 0x4E, 0x18, 0x4B, 0xAE}};
  auto* s = static_cast<ImeServer*>(p);
  if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
  InputSwitch* isc = nullptr;
  HRESULT created = S_FALSE;  // S_FALSE: not attempted yet
  for (;;) {
    DWORD w = MsgWaitForMultipleObjects(1, &s->event, FALSE, INFINITE, QS_ALLINPUT);
    if (w == WAIT_OBJECT_0) {
      if (s->req->version == kShellContractVersion) {
        if (created == S_FALSE) {
          created = CoCreateInstance(kClsid, nullptr, CLSCTX_INPROC_SERVER, IID_IUnknown, reinterpret_cast<void**>(&isc));
          if (SUCCEEDED(created)) created = isc->v->Init(isc, 2);
          if (created == S_FALSE) created = S_OK;
          Log(L"controller", L"IME: InputSwitchControl create/Init hr=0x%08X", (unsigned)created);
        }
        if (SUCCEEDED(created)) {
          // The DLL signals on press; a switcher shown while the button is still down is dismissed by the release.
          int vk = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;  // physical state of the logical left
          for (ULONGLONG end = GetTickCount64() + 3000; (GetAsyncKeyState(vk) & 0x8000) && GetTickCount64() < end;) {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 15, QS_ALLINPUT);
            MSG pm;
            while (PeekMessageW(&pm, nullptr, 0, 0, PM_REMOVE)) {
              TranslateMessage(&pm);
              DispatchMessageW(&pm);
            }
          }
          MemoryBarrier();
          RECT r = s->req->anchor;
          HRESULT hr = isc->v->ShowInputSwitch(isc, &r);
          // Foreground (granted by the DLL via AllowSetForegroundWindow) gives keyboard focus and light dismiss.
          EnumThreadWindows(GetCurrentThreadId(), [](HWND h, LPARAM) -> BOOL {
            wchar_t cls[64];
            if (IsWindowVisible(h) && GetClassNameW(h, cls, 64) && !wcscmp(cls, L"Shell_InputSwitchTopLevelWindow")) {
              SetForegroundWindow(h);
              return FALSE;
            }
            return TRUE;
          }, 0);
          Log(L"controller", L"IME: ShowInputSwitch(seq %ld, [%ld,%ld,%ld,%ld]) hr=0x%08X", s->req->seq, r.left, r.top,
              r.right, r.bottom, (unsigned)hr);
        }
      }
    } else if (w == WAIT_FAILED) {
      return 1;
    }
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&m);
      DispatchMessageW(&m);
    }
  }
}

}  // namespace

bool StartImeServer() {
  auto* s = new ImeServer;
  bool created = false;
  s->map = CreateSection(kImeRequestName, sizeof(ImeRequest), &created);
  if (s->map) s->req = static_cast<ImeRequest*>(MapViewOfFile(s->map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(ImeRequest)));
  s->event = CreateSharedEvent(kImeRequestEventName, false);
  if (!s->req || !s->event) {
    Log(L"controller", L"WARNING: IME request channel unavailable: %u", GetLastError());
    return false;  // process-lifetime objects; nothing to free on this path that matters
  }
  HANDLE th = CreateThread(nullptr, 0, ImeServerProc, s, 0, nullptr);
  if (!th) return false;
  CloseHandle(th);
  return true;
}

}  // namespace tt
