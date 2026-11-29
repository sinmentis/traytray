// Shared memory with the hook DLLs (src/common/tt_shell_contract.h).
#pragma once
#include <vector>

#include "../common/tt_common.h"
#include "../common/tt_shell_contract.h"

namespace tt {

class ShellMem {
 public:
  ~ShellMem();
  bool Create();
  // Seqlock write: generation is odd while the body is being written and even (incremented again)
  // once complete, so readers that see an odd value or a change across their copy simply retry.
  void Write(const ShellState& s);
  const ShellState& Current() const { return *state_; }
  std::vector<ShellStatusSlot> ReadSlots() const;  // claimed slots only (pid != 0)
  void SignalReaders() const;                       // ShellStateChanged.<pid> of every claimed slot
  void ClearSlot(DWORD pid);                        // free a slot whose process is gone
  HANDLE StatusEvent() const { return statusEvent_; }

 private:
  HANDLE stateMap_ = nullptr;
  HANDLE statusMap_ = nullptr;
  ShellState* state_ = nullptr;
  ShellStatus* status_ = nullptr;
  HANDLE statusEvent_ = nullptr;
};

// Serves tt::ImeRequest for the explorer hook DLL: an STA thread that shows the input switcher at
// the requested anchor (IInputSwitchControl honors the anchor only out of explorer). The COM object
// is created on the first request so the resident process does not map the switcher until used.
bool StartImeServer();

}  // namespace tt
