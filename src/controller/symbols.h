// Symbol caches for the hook DLL (D1/D2). Format agreed with the shell-hook session:
//   <symbolCacheDir>\<lowercase image name>_<TimeDateStamp:%08X><SizeOfImage:%X>.sym (lowercased)
//   UTF-8 text, one "<hex rva>\t<undecorated name>" per line (S2 prep.cpp format).
// Resolution order: cache -> bundled <exe dir>\symbols -> PDB (local, or msdl.microsoft.com only if
// symbolsAllowDownload) parsed out of process (traytray.exe --resolve-symbols).
#pragma once
#include <string>
#include <vector>

namespace tt {

std::wstring SymbolCacheDir();
std::vector<std::wstring> SymbolImages();          // images the hook DLL needs (existing files only)
std::wstring SymbolCacheName(const std::wstring& imagePath);  // "" if not a readable PE
// Copies bundled caches into the cache dir; returns images that still have no cache.
std::vector<std::wstring> MissingSymbolCaches();
// Spawns the resolver child for `images` and waits. Returns the number still missing.
size_t ResolveSymbolsOutOfProcess(const std::vector<std::wstring>& images, bool allowDownload, unsigned timeoutMs);
// Child entry point: traytray.exe --resolve-symbols [--download] <image>...
int ResolveSymbolsMain(int argc, wchar_t** argv);

}  // namespace tt
