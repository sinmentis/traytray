#include "inject.h"

namespace tt {

void DeleteStaleInjectCopies() {
  std::wstring dir = InjectDir();
  WIN32_FIND_DATAW fd;
  HANDLE f = FindFirstFileW((dir + L"\\*.dll").c_str(), &fd);
  if (f == INVALID_HANDLE_VALUE) return;
  do DeleteFileW((dir + L"\\" + fd.cFileName).c_str());  // loaded copies stay locked; fine
  while (FindNextFileW(f, &fd));
  FindClose(f);
}

InjectResult InjectDll(DWORD pid, const std::wstring& dllPath, std::wstring* detail) {
  auto fail = [&](InjectResult r, const std::wstring& msg) {
    if (detail) *detail = msg;
    return r;
  };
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

  ResetKillSwitch();
  SetInjectionActive(true);  // arm the crash-loop breaker before touching the target

  size_t bytes = (copy.size() + 1) * sizeof(wchar_t);
  void* remote = VirtualAllocEx(proc, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
  DWORD remoteResult = 0;
  std::wstring err;
  if (remote && WriteProcessMemory(proc, remote, copy.c_str(), bytes, nullptr)) {
    auto loadLib = reinterpret_cast<LPTHREAD_START_ROUTINE>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
    HANDLE th = CreateRemoteThread(proc, nullptr, 0, loadLib, remote, 0, nullptr);
    if (th) {
      if (WaitForSingleObject(th, 15000) == WAIT_OBJECT_0) {
        GetExitCodeThread(th, &remoteResult);
        VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
        remote = nullptr;
      } else {
        err = L"remote LoadLibraryW did not finish within 15 s";
      }
      CloseHandle(th);
    } else {
      err = Format(L"CreateRemoteThread failed: %u", GetLastError());
    }
  } else {
    err = Format(L"remote alloc/write failed: %u", GetLastError());
  }
  if (remote) VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
  CloseHandle(proc);

  if (ListModulesUnder(pid, copy).empty()) {
    SetInjectionActive(CountInjectedModules() > 0);
    DeleteFileW(copy.c_str());
    if (err.empty())
      err = Format(L"module not loaded (LoadLibraryW returned 0x%08X; the DLL may have refused to load)", remoteResult);
    return fail(InjectResult::Failed, err);
  }
  return fail(InjectResult::Ok, copy);
}

}  // namespace tt
