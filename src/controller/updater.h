// One-click update: child modes, the updater process and the controller-side launcher (docs/architecture.md, "Updates").
#pragma once
#include "../common/tt_common.h"

#include <string>

#include "json.h"

namespace tt {

// Child modes (main.cpp). Each prints JSON lines to stdout.
int UpdateCheckMain();                             // --update-check
int UpdateDownloadMain(int argc, wchar_t** argv);  // --update-download <version> <zipUrl> <sumsUrl>
// The updater process: --apply-update --target <dir> --wait <pid> --version <v> --from <v> --result <file>
//                      --staging <dir> [--helper <pid>]
int ApplyUpdateMain(int argc, wchar_t** argv);
// Elevated helper, run from the installed traytray.exe when the install directory is not writable:
// --update-swap --target <dir> --zip <file> --sha256 <hex> --version <v> --wait <pid>
int UpdateSwapMain(int argc, wchar_t** argv);

// Runs "traytray.exe <args>" hidden on a worker thread. Each stdout line is posted to wnd as
// msg(tag, (LPARAM)new std::string); msg(tag, 0) follows when the child has exited.
void RunUpdateChild(HWND wnd, UINT msg, WPARAM tag, const std::wstring& args);

bool InstallDirWritable();

struct UpdaterLaunch {
  std::string version;   // version being installed
  std::wstring staging;  // extracted package in the user's profile
  std::wstring zip;      // verified download, re-verified by the elevated helper
  std::string sha256;
};
// Copies this executable into the update directory and starts it with --apply-update. The updater waits for this
// process to exit, installs the update, starts TrayTray again and rolls back if the new version does not start.
// WinGet installs are updated the same way, since GitHub Releases can be ahead of the WinGet catalog.
// May show the UAC prompt, so call it off the UI thread. On failure *code is elevationCancelled or failed.
bool LaunchUpdater(const UpdaterLaunch& l, std::string* code, std::string* detail);

// The updater's report for the controller that starts next ({result, from, to, detail}); read once.
bool TakeUpdateResult(json::Value* out);
// Removes leftover updater copies and staging directories.
void CleanupUpdateFiles();

}  // namespace tt
