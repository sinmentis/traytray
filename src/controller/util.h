// Small helpers used across the controller.
#pragma once
#include "../common/tt_common.h"

#include <string>
#include <string_view>
#include <vector>

namespace tt {

std::string Utf8(std::wstring_view w);
std::wstring Wide(std::string_view s);
std::wstring Lower(std::wstring s);

bool ReadFileBytes(const std::wstring& path, std::string* out, size_t maxBytes = 64u << 20);
// Writes path.tmp then renames over path.
bool WriteFileAtomic(const std::wstring& path, const std::string& data);

std::string Base64(const std::string& bytes);
std::wstring ExeDir();   // directory of traytray.exe, no trailing backslash
std::wstring ExePath();
std::wstring RoamingDir();  // %APPDATA%\TrayTray (created)

// Milliseconds since the process started; 0 if it cannot be queried.
ULONGLONG ProcessAgeMs(DWORD pid);

}  // namespace tt
