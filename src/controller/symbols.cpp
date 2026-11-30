// PDB -> .sym resolver.
#include "symbols.h"

#include "../common/tt_common.h"
#include <dbghelp.h>
#include <urlmon.h>

#include <cstdio>

#include "util.h"

#ifndef UNDNAME_NO_PTR64
#define UNDNAME_NO_PTR64 0x20000
#endif

namespace tt {

namespace {

const wchar_t* kComp = L"symbols";

struct PeInfo {
  DWORD timeDateStamp = 0;
  DWORD sizeOfImage = 0;
  GUID pdbGuid{};
  DWORD pdbAge = 0;
  std::string pdbName;
  bool ok = false;
};

DWORD RvaToOffset(const IMAGE_NT_HEADERS64* nt, DWORD rva) {
  auto* sec = IMAGE_FIRST_SECTION(nt);
  for (WORD i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++) {
    DWORD size = sec->Misc.VirtualSize > sec->SizeOfRawData ? sec->Misc.VirtualSize : sec->SizeOfRawData;
    if (rva >= sec->VirtualAddress && rva < sec->VirtualAddress + size) return rva - sec->VirtualAddress + sec->PointerToRawData;
  }
  return 0;
}

const IMAGE_NT_HEADERS64* NtHeaders(const std::string& bytes) {
  if (bytes.size() < sizeof(IMAGE_DOS_HEADER)) return nullptr;
  auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(bytes.data());
  if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 ||
      (size_t)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS64) > bytes.size())
    return nullptr;
  auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(bytes.data() + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return nullptr;
  return nt;
}

bool ReadHead(const std::wstring& path, std::string* out, DWORD bytes) {
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  out->resize(bytes);
  DWORD read = 0;
  bool ok = ReadFile(h, out->data(), bytes, &read, nullptr) != FALSE;
  out->resize(read);
  CloseHandle(h);
  return ok;
}

PeInfo ReadPeInfo(const std::wstring& path) {
  PeInfo info;
  std::string bytes;
  if (!ReadFileBytes(path, &bytes, 512u << 20)) return info;
  auto* nt = NtHeaders(bytes);
  if (!nt) return info;
  info.timeDateStamp = nt->FileHeader.TimeDateStamp;
  info.sizeOfImage = nt->OptionalHeader.SizeOfImage;
  const auto& dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
  DWORD off = RvaToOffset(nt, dd.VirtualAddress);
  for (DWORD i = 0; off && i < dd.Size / sizeof(IMAGE_DEBUG_DIRECTORY); i++) {
    if (off + (i + 1) * sizeof(IMAGE_DEBUG_DIRECTORY) > bytes.size()) break;
    auto* dbg = reinterpret_cast<const IMAGE_DEBUG_DIRECTORY*>(bytes.data() + off) + i;
    if (dbg->Type != IMAGE_DEBUG_TYPE_CODEVIEW || dbg->PointerToRawData + 24 >= bytes.size()) continue;
    const char* cv = bytes.data() + dbg->PointerToRawData;
    if (memcmp(cv, "RSDS", 4) != 0) continue;
    memcpy(&info.pdbGuid, cv + 4, sizeof(GUID));
    memcpy(&info.pdbAge, cv + 20, sizeof(DWORD));
    info.pdbName.assign(cv + 24, strnlen(cv + 24, bytes.size() - dbg->PointerToRawData - 24));
    size_t slash = info.pdbName.find_last_of("\\/");
    if (slash != std::string::npos) info.pdbName = info.pdbName.substr(slash + 1);
    break;
  }
  info.ok = info.timeDateStamp != 0;
  return info;
}

std::wstring BaseName(const std::wstring& path) {
  size_t slash = path.find_last_of(L'\\');
  return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

std::wstring CacheName(const std::wstring& path, DWORD stamp, DWORD size) {
  return Lower(Format(L"%s_%08X%X.sym", BaseName(path).c_str(), stamp, size));
}

bool FindOrDownloadPdb(const PeInfo& pe, bool allowDownload, std::wstring* pdbPath) {
  wchar_t sig[64];
  swprintf_s(sig, L"%08X%04X%04X%02X%02X%02X%02X%02X%02X%02X%02X%X", pe.pdbGuid.Data1, pe.pdbGuid.Data2,
             pe.pdbGuid.Data3, pe.pdbGuid.Data4[0], pe.pdbGuid.Data4[1], pe.pdbGuid.Data4[2], pe.pdbGuid.Data4[3],
             pe.pdbGuid.Data4[4], pe.pdbGuid.Data4[5], pe.pdbGuid.Data4[6], pe.pdbGuid.Data4[7], pe.pdbAge);
  std::wstring name = Wide(pe.pdbName);
  std::wstring dir = SubDir(L"pdb") + L"\\" + name;
  CreateDirectoryW(dir.c_str(), nullptr);
  dir += L"\\" + std::wstring(sig);
  CreateDirectoryW(dir.c_str(), nullptr);
  *pdbPath = dir + L"\\" + name;
  if (GetFileAttributesW(pdbPath->c_str()) != INVALID_FILE_ATTRIBUTES) return true;
  if (!allowDownload) {
    Log(kComp, L"no local PDB for %s and symbolsAllowDownload=false", name.c_str());
    return false;
  }
  // Only the system DLL's public identity (PDB name + GUID/age) is sent; no user data.
  std::wstring url = L"https://msdl.microsoft.com/download/symbols/" + name + L"/" + sig + L"/" + name;
  Log(kComp, L"downloading %s", url.c_str());
  return SUCCEEDED(URLDownloadToFileW(nullptr, url.c_str(), pdbPath->c_str(), 0, nullptr));
}

struct EnumContext {
  FILE* out;
  DWORD64 base;
  size_t count;
};

BOOL CALLBACK EnumSymbolsProc(PSYMBOL_INFOW sym, ULONG, PVOID ctxPtr) {
  auto* ctx = static_cast<EnumContext*>(ctxPtr);
  static wchar_t undecorated[4096];
  const wchar_t* name = sym->Name;
  if (sym->Name[0] == L'?' && UnDecorateSymbolNameW(sym->Name, undecorated, ARRAYSIZE(undecorated), UNDNAME_NO_PTR64))
    name = undecorated;
  std::wstring text = name;
  for (size_t pos; (pos = text.find(L" __ptr64")) != std::wstring::npos;) text.erase(pos, 8);
  fwprintf(ctx->out, L"%llx\t%s\n", sym->Address - ctx->base, text.c_str());
  ctx->count++;
  return TRUE;
}

bool BuildSymbolCache(const std::wstring& imagePath, bool allowDownload) {
  PeInfo pe = ReadPeInfo(imagePath);
  if (!pe.ok || pe.pdbName.empty()) {
    Log(kComp, L"skip %s (no PE/CodeView info)", imagePath.c_str());
    return false;
  }
  std::wstring outPath = SymbolCacheDir() + L"\\" + CacheName(imagePath, pe.timeDateStamp, pe.sizeOfImage);
  if (GetFileAttributesW(outPath.c_str()) != INVALID_FILE_ATTRIBUTES) return true;
  std::wstring pdbPath;
  if (!FindOrDownloadPdb(pe, allowDownload, &pdbPath)) return false;
  HANDLE process = reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(0x5452));  // pseudo handle, no live process
  SymSetOptions(SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_EXACT_SYMBOLS);
  std::wstring searchPath = pdbPath.substr(0, pdbPath.find_last_of(L'\\'));
  if (!SymInitializeW(process, searchPath.c_str(), FALSE)) {
    Log(kComp, L"SymInitialize failed %u", GetLastError());
    return false;
  }
  const DWORD64 base = 0x10000000;
  DWORD64 loaded = SymLoadModuleExW(process, nullptr, imagePath.c_str(), nullptr, base, pe.sizeOfImage, nullptr, 0);
  IMAGEHLP_MODULEW64 mi{sizeof(mi)};
  if (!loaded || !SymGetModuleInfoW64(process, base, &mi) || mi.SymType != SymPdb) {
    Log(kComp, L"FAILED to load PDB for %s (symtype=%d err=%u)", imagePath.c_str(), mi.SymType, GetLastError());
    SymCleanup(process);
    return false;
  }
  std::wstring tmp = outPath + L".tmp";
  FILE* out = nullptr;
  if (_wfopen_s(&out, tmp.c_str(), L"w, ccs=UTF-8") || !out) {
    SymCleanup(process);
    return false;
  }
  EnumContext ctx{out, base, 0};
  SymEnumSymbolsW(process, base, L"*", EnumSymbolsProc, &ctx);
  fclose(out);
  SymCleanup(process);
  bool ok = ctx.count > 0 && MoveFileExW(tmp.c_str(), outPath.c_str(), MOVEFILE_REPLACE_EXISTING);
  if (!ok) DeleteFileW(tmp.c_str());
  Log(kComp, L"%s %s (%zu symbols)", ok ? L"wrote" : L"FAILED", outPath.c_str(), ctx.count);
  return ok;
}

}  // namespace

std::wstring SymbolCacheDir() { return SubDir(L"symbols"); }

std::vector<std::wstring> SymbolImages() {
  wchar_t windir[MAX_PATH];
  GetWindowsDirectoryW(windir, MAX_PATH);
  std::wstring w = windir;
  std::wstring core = w + L"\\SystemApps\\MicrosoftWindows.Client.Core_cw5n1h2txyewy";
  std::vector<std::wstring> all = {
      w + L"\\System32\\taskbar.dll",       core + L"\\SystemTray.dll",          core + L"\\Taskbar.View.dll",
      w + L"\\System32\\ControlCenter.dll", w + L"\\System32\\twinui.pcshell.dll",
      w + L"\\explorer.exe",                w + L"\\System32\\ShellHost.exe"};
  std::vector<std::wstring> out;
  for (auto& p : all)
    if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) out.push_back(p);
  return out;
}

std::wstring SymbolCacheName(const std::wstring& imagePath) {
  std::string head;
  if (!ReadHead(imagePath, &head, 4096)) return L"";
  auto* nt = NtHeaders(head);
  if (!nt) return L"";
  return CacheName(imagePath, nt->FileHeader.TimeDateStamp, nt->OptionalHeader.SizeOfImage);
}

std::vector<std::wstring> MissingSymbolCaches() {
  std::vector<std::wstring> missing;
  std::wstring cache = SymbolCacheDir();
  std::wstring bundled = ExeDir() + L"\\symbols";
  for (const auto& img : SymbolImages()) {
    std::wstring name = SymbolCacheName(img);
    if (name.empty()) continue;
    std::wstring dst = cache + L"\\" + name;
    std::wstring src = bundled + L"\\" + name;
    if (GetFileAttributesW(dst.c_str()) != INVALID_FILE_ATTRIBUTES) {
      // A copy of an older trimmed bundle lacks names added since; a full cache built from the PDB is always larger
      // than any trimmed bundle and is kept.
      WIN32_FILE_ATTRIBUTE_DATA a{}, b{};
      if (GetFileAttributesExW(src.c_str(), GetFileExInfoStandard, &a) &&
          GetFileAttributesExW(dst.c_str(), GetFileExInfoStandard, &b) && a.nFileSizeHigh == 0 && b.nFileSizeHigh == 0 &&
          a.nFileSizeLow > b.nFileSizeLow && CopyFileW(src.c_str(), dst.c_str(), FALSE))
        Log(kComp, L"refreshed cache %s from the newer bundle", name.c_str());
      continue;
    }
    if (GetFileAttributesW(src.c_str()) != INVALID_FILE_ATTRIBUTES && CopyFileW(src.c_str(), dst.c_str(), TRUE)) {
      Log(kComp, L"using bundled cache %s", name.c_str());
      continue;
    }
    missing.push_back(img);
  }
  return missing;
}

size_t ResolveSymbolsOutOfProcess(const std::vector<std::wstring>& images, bool allowDownload, unsigned timeoutMs) {
  if (images.empty()) return 0;
  std::wstring cmd = L"\"" + ExePath() + L"\" --resolve-symbols";
  if (allowDownload) cmd += L" --download";
  for (const auto& i : images) cmd += L" \"" + i + L"\"";
  STARTUPINFOW si{sizeof(si)};
  PROCESS_INFORMATION pi{};
  if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS,
                     nullptr, nullptr, &si, &pi)) {
    if (WaitForSingleObject(pi.hProcess, timeoutMs) != WAIT_OBJECT_0) {
      Log(kComp, L"resolver timed out after %u ms; terminating", timeoutMs);
      TerminateProcess(pi.hProcess, 1);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
  } else {
    Log(kComp, L"failed to start resolver: %u", GetLastError());
  }
  return MissingSymbolCaches().size();
}

int ResolveSymbolsMain(int argc, wchar_t** argv) {
  bool download = false;
  int failures = 0;
  for (int i = 2; i < argc; ++i) {
    if (_wcsicmp(argv[i], L"--download") == 0) {
      download = true;
      continue;
    }
    if (!BuildSymbolCache(argv[i], download)) ++failures;
  }
  return failures ? 1 : 0;
}

}  // namespace tt
