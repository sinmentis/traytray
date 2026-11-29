#include "inject.h"

#include <memory>
#include <new>

namespace tt {

namespace {

struct PendingLoad {
  HANDLE process;
  HANDLE thread;
  void* remote;
  DWORD pid;
  std::wstring copy;
  std::wstring marker;
};

std::wstring PendingMarker(const std::wstring& copy) { return copy + L".pending"; }

bool CreatePendingMarker(const std::wstring& marker, DWORD pid, DWORD* error) {
  HANDLE file = CreateFileW(marker.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_HIDDEN, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    if (error) *error = GetLastError();
    return false;
  }
  DWORD written = 0;
  BOOL ok = WriteFile(file, &pid, sizeof(pid), &written, nullptr);
  DWORD writeError = ok ? ERROR_SUCCESS : GetLastError();
  CloseHandle(file);
  if (!ok || written != sizeof(pid)) {
    DeleteFileW(marker.c_str());
    if (error) *error = writeError ? writeError : ERROR_WRITE_FAULT;
    return false;
  }
  return true;
}

bool PendingTargetAlive(const std::wstring& marker) {
  HANDLE file = CreateFileW(marker.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return true;
  DWORD pid = 0, read = 0;
  BOOL ok = ReadFile(file, &pid, sizeof(pid), &read, nullptr);
  CloseHandle(file);
  if (!ok || read != sizeof(pid) || !pid) return true;

  HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
  if (!process) return true;
  DWORD wait = WaitForSingleObject(process, 0);
  CloseHandle(process);
  return wait != WAIT_OBJECT_0;
}

DWORD WINAPI ReapPendingLoad(void* param) {
  std::unique_ptr<PendingLoad> pending(static_cast<PendingLoad*>(param));
  DWORD wait = WaitForSingleObject(pending->thread, INFINITE);
  if (wait == WAIT_OBJECT_0) {
    VirtualFreeEx(pending->process, pending->remote, 0, MEM_RELEASE);
    if (ListModulesUnder(pending->pid, pending->copy).empty()) DeleteFileW(pending->copy.c_str());
    DeleteFileW(pending->marker.c_str());
  } else {
    Log(L"controller", L"pending injection cleanup wait failed for pid %u: %u", pending->pid, GetLastError());
  }
  CloseHandle(pending->thread);
  CloseHandle(pending->process);
  return 0;
}

}  // namespace

void DeleteStaleInjectCopies() {
  std::wstring dir = InjectDir();
  WIN32_FIND_DATAW fd;
  HANDLE f = FindFirstFileW((dir + L"\\*.dll").c_str(), &fd);
  if (f == INVALID_HANDLE_VALUE) return;
  do {
    std::wstring copy = dir + L"\\" + fd.cFileName;
    std::wstring marker = PendingMarker(copy);
    if (GetFileAttributesW(marker.c_str()) != INVALID_FILE_ATTRIBUTES) {
      if (PendingTargetAlive(marker)) continue;
      DeleteFileW(marker.c_str());
    }
    DeleteFileW(copy.c_str());  // loaded copies stay locked; fine
  }
  while (FindNextFileW(f, &fd));
  FindClose(f);
}

InjectResult InjectDll(DWORD pid, const std::wstring& dllPath, std::wstring* detail,
                       const RemoteThreadStarter& startRemoteThread) {
  auto fail = [&](InjectResult r, const std::wstring& msg) {
    if (detail) *detail = msg;
    return r;
  };
  if (!startRemoteThread) return fail(InjectResult::Failed, L"remote thread starter is unavailable");
  if (SentinelExists()) return fail(InjectResult::Refused, L"sentinel present");
  if (GetFileAttributesW(dllPath.c_str()) == INVALID_FILE_ATTRIBUTES)
    return fail(InjectResult::Refused, L"DLL not found: " + dllPath);
  if (!ListModulesUnder(pid, InjectDir() + L"\\").empty())
    return fail(InjectResult::AlreadyLoaded, L"a TrayTray module is already loaded");

  HANDLE proc = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ |
                                PROCESS_QUERY_INFORMATION | SYNCHRONIZE,
                            FALSE, pid);
  if (!proc) {
    DWORD e = GetLastError();
    return fail(e == ERROR_ACCESS_DENIED ? InjectResult::AccessDenied : InjectResult::Failed,
                Format(L"OpenProcess failed: %u", e));
  }
  BOOL wow = FALSE;
  if (IsWow64Process(proc, &wow) && wow) {
    CloseHandle(proc);
    return fail(InjectResult::Refused, L"32-bit process");
  }

  std::wstring stem = dllPath.substr(dllPath.find_last_of(L'\\') + 1);
  stem = stem.substr(0, stem.find_last_of(L'.'));
  std::wstring copy = Format(L"%s\\%s.%u.%s.dll", InjectDir().c_str(), stem.c_str(), pid, Stamp().c_str());
  if (!CopyFileW(dllPath.c_str(), copy.c_str(), FALSE)) {
    DWORD e = GetLastError();
    CloseHandle(proc);
    return fail(InjectResult::Failed, Format(L"copy to %s failed: %u", copy.c_str(), e));
  }

  size_t bytes = (copy.size() + 1) * sizeof(wchar_t);
  void* remote = VirtualAllocEx(proc, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
  DWORD remoteResult = 0;
  std::wstring err;
  bool cancelled = false;
  bool remotePending = false;
  if (remote && WriteProcessMemory(proc, remote, copy.c_str(), bytes, nullptr)) {
    auto loadLib = reinterpret_cast<LPTHREAD_START_ROUTINE>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
    std::wstring marker = PendingMarker(copy);
    DWORD markerError = ERROR_SUCCESS;
    if (!CreatePendingMarker(marker, pid, &markerError)) {
      err = Format(L"could not create pending-load marker: %u", markerError);
    } else {
      RemoteThreadStart start = startRemoteThread(proc, loadLib, remote);
      if (start.cancelled) {
        cancelled = true;
        err = L"injection cancelled before remote thread creation";
        DeleteFileW(marker.c_str());
      } else if (!start.thread) {
        err = Format(L"remote load start failed: %u", start.error);
        DeleteFileW(marker.c_str());
      } else {
        HANDLE th = start.thread;
        DWORD wait = WaitForSingleObject(th, 15000);
        if (wait == WAIT_OBJECT_0) {
          GetExitCodeThread(th, &remoteResult);
          VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
          remote = nullptr;
          DeleteFileW(marker.c_str());
        } else {
          remotePending = true;
          err = wait == WAIT_TIMEOUT ? L"remote LoadLibraryW did not finish within 15 s; resources retained"
                                     : Format(L"waiting for remote LoadLibraryW failed: %u", GetLastError());
          auto* pending = new (std::nothrow) PendingLoad{proc, th, remote, pid, copy, marker};
          HANDLE reaper = pending ? CreateThread(nullptr, 0, ReapPendingLoad, pending, 0, nullptr) : nullptr;
          if (reaper) {
            CloseHandle(reaper);
            proc = nullptr;
            th = nullptr;
            remote = nullptr;
          } else {
            delete pending;
            CloseHandle(th);
            th = nullptr;
            CloseHandle(proc);
            proc = nullptr;
          }
        }
        if (th) CloseHandle(th);
      }
    }
  } else {
    err = Format(L"remote alloc/write failed: %u", GetLastError());
  }
  if (remote && !remotePending && proc) VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
  if (proc) CloseHandle(proc);

  if (cancelled) {
    DeleteFileW(copy.c_str());
    return fail(InjectResult::Refused, err);
  }
  if (ListModulesUnder(pid, copy).empty()) {
    if (!remotePending) {
      SetInjectionActive(CountInjectedModules() > 0);
      DeleteFileW(copy.c_str());
    }
    if (err.empty())
      err = Format(L"module not loaded (LoadLibraryW returned 0x%08X; the DLL may have refused to load)", remoteResult);
    return fail(InjectResult::Failed, err);
  }
  return fail(InjectResult::Ok, copy);
}

}  // namespace tt
