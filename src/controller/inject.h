// Remote-LoadLibraryW injection; timed-out loads retain their remote path and staged DLL until safe cleanup.
// The DLL is copied to %LOCALAPPDATA%\TrayTray\inject\ first so build outputs never get locked and
// recovery tooling can identify TrayTray modules by path. Ejection only via the kill switch.
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

#include "../common/tt_common.h"

namespace tt {

class InjectionGate {
 public:
  uint64_t Generation() const { return generation_.load(std::memory_order_acquire); }

  template <typename F>
  bool WithCurrentGeneration(uint64_t generation, F&& action) {
    std::lock_guard lock(mutex_);
    if (generation_.load(std::memory_order_acquire) != generation) return false;
    action();
    return true;
  }

  void Cancel() {
    std::lock_guard lock(mutex_);
    generation_.fetch_add(1, std::memory_order_acq_rel);
  }

 private:
  std::mutex mutex_;
  std::atomic<uint64_t> generation_{0};
};

struct RemoteThreadStart {
  bool cancelled = false;
  HANDLE thread = nullptr;
  DWORD error = ERROR_SUCCESS;
};

using RemoteThreadStarter =
    std::function<RemoteThreadStart(HANDLE, LPTHREAD_START_ROUTINE, void*)>;

// AccessDenied: protected host (some ShellHost.exe instances); skipped, not a failure.
enum class InjectResult { Ok, AlreadyLoaded, Refused, AccessDenied, Failed };

// Caller must hold the watchdog role (controller). Refuses when the sentinel exists.
InjectResult InjectDll(DWORD pid, const std::wstring& dllPath, std::wstring* detail,
                       const RemoteThreadStarter& startRemoteThread);
void DeleteStaleInjectCopies();

}  // namespace tt
