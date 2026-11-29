// Recovery primitives (ported from tools/recovery/recovery_core.h, Phase 0).
#pragma once
#include "../common/tt_common.h"

namespace tt {

struct Health {
  DWORD shellPid = 0;
  bool primary = false;
  bool primaryResponsive = false;
  int monitors = 0;
  int expectedSecondary = -1;  // -1 = unknown (MMTaskbarEnabled not set)
  int secondary = 0;
  int secondaryResponsive = 0;
  int injectedModules = 0;
  std::wstring moduleDetails;

  bool TaskbarsOk() const;
  bool Healthy() const { return TaskbarsOk() && injectedModules == 0; }
  std::wstring Describe() const;
};

Health CheckHealth();
bool WaitHealthy(DWORD timeoutMs, Health* last = nullptr);

enum class ShellExit { NotRunning, Graceful, GracefulThenTerminated, Terminated, Failed };
ShellExit ExitShell(const wchar_t* component);
bool StartShell(const wchar_t* component);
bool RestartExplorer(const wchar_t* component);

struct RestoreResult {
  bool ok = false;
  bool restarted = false;
  Health health;
};
// Kill switch -> sentinel -> wait for unload -> verify -> restart Explorer if unhealthy.
RestoreResult DoRestore(const wchar_t* component, bool allowRestart, bool forceRestart);

}  // namespace tt
