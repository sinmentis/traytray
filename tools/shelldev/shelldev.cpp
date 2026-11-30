// shelldev.exe: development stand-in for the parts of traytray.exe the shell hook DLL depends on.
// It never injects anything (injection stays with the controller / tools\recovery injector).
//   shelldev symbols [--dir <dir>]   build <image>_<timestamp><size>.sym caches (PDB from msdl.microsoft.com)
//   shelldev host [<ini>]            create/write Local\TrayTray.ShellState from an ini file and keep it alive;
//                                    this process is ShellState.controllerPid (exit => hook DLLs unload)
//   shelldev status                  print Local\TrayTray.ShellStatus slots
//   shelldev bundle <outDir> [--from <fullCacheDir>]
//                                    trimmed caches for the release (repo symbols/): only the names listed in
//                                    src/shellhook/symbol_list.h; builds full caches from public PDBs if needed
//   shelldev selftest <dll>          offline test: renamed copies of this tool (explorer.exe / ShellHost.exe /
//                                    other.exe) load the DLL into themselves; no shell process is touched
// ini keys (re-read on change): mode=active|native, tray=secondary|all|none|<1-based list>, hidePrimary=0|1,
//   winA=0|1, symbolDir=<dir>
#include "../../src/common/tt_common.h"
#include "../../src/common/tt_shell_contract.h"
#include "../../src/shellhook/symbol_list.h"

#include <dbghelp.h>
#include <tlhelp32.h>
#include <sddl.h>
#include <shellscalingapi.h>
#include <urlmon.h>

#include <cstddef>
#include <cstdio>
#include <map>
#include <set>
#include <thread>
#include <string>
#include <vector>

#ifndef UNDNAME_NO_PTR64
#define UNDNAME_NO_PTR64 0x20000
#endif

#pragma comment(lib, "dbghelp.lib")
#pragma comment(lib, "urlmon.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shcore.lib")
#pragma comment(lib, "ole32.lib")

using namespace tt;

namespace {

// ---------------------------------------------------------------- symbols (port of S2 prep.cpp)
std::vector<BYTE> ReadFileBytes(const std::wstring& path) {
    std::vector<BYTE> data;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return data;
    LARGE_INTEGER size;
    GetFileSizeEx(h, &size);
    data.resize(static_cast<size_t>(size.QuadPart));
    DWORD read = 0;
    ReadFile(h, data.data(), static_cast<DWORD>(data.size()), &read, nullptr);
    CloseHandle(h);
    return data;
}

struct PeInfo {
    DWORD timeDateStamp = 0, sizeOfImage = 0, pdbAge = 0;
    GUID pdbGuid{};
    std::string pdbName;
};

DWORD RvaToOffset(const IMAGE_NT_HEADERS64* nt, DWORD rva) {
    auto* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++) {
        DWORD size = sec->Misc.VirtualSize > sec->SizeOfRawData ? sec->Misc.VirtualSize : sec->SizeOfRawData;
        if (rva >= sec->VirtualAddress && rva < sec->VirtualAddress + size) return rva - sec->VirtualAddress + sec->PointerToRawData;
    }
    return 0;
}

bool ReadPeInfo(const std::wstring& path, PeInfo* info) {
    std::vector<BYTE> bytes = ReadFileBytes(path);
    if (bytes.size() < 0x400) return false;
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(bytes.data());
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(bytes.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return false;
    info->timeDateStamp = nt->FileHeader.TimeDateStamp;
    info->sizeOfImage = nt->OptionalHeader.SizeOfImage;
    auto& dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
    DWORD off = RvaToOffset(nt, dd.VirtualAddress);
    for (DWORD i = 0; off && i < dd.Size / sizeof(IMAGE_DEBUG_DIRECTORY); i++) {
        auto* dbg = reinterpret_cast<IMAGE_DEBUG_DIRECTORY*>(bytes.data() + off) + i;
        if (dbg->Type != IMAGE_DEBUG_TYPE_CODEVIEW) continue;
        const BYTE* cv = bytes.data() + dbg->PointerToRawData;
        if (memcmp(cv, "RSDS", 4) != 0) continue;
        memcpy(&info->pdbGuid, cv + 4, sizeof(GUID));
        memcpy(&info->pdbAge, cv + 20, sizeof(DWORD));
        info->pdbName = reinterpret_cast<const char*>(cv + 24);
        size_t slash = info->pdbName.find_last_of("\\/");
        if (slash != std::string::npos) info->pdbName = info->pdbName.substr(slash + 1);
        return true;
    }
    return false;
}

std::wstring BaseName(const std::wstring& path) {
    size_t slash = path.find_last_of(L'\\');
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

// Same identity the DLL computes from the loaded image (src/shellhook/hooks.cpp ModuleIdentity).
std::wstring Identity(const std::wstring& path, const PeInfo& pe) {
    std::wstring id = Format(L"%s_%08X%X", BaseName(path).c_str(), pe.timeDateStamp, pe.sizeOfImage);
    for (auto& c : id) c = towlower(c);
    return id;
}

bool DownloadPdb(const PeInfo& pe, const std::wstring& pdbDir, std::wstring* pdbPath) {
    std::wstring sig = Format(L"%08X%04X%04X%02X%02X%02X%02X%02X%02X%02X%02X%X", pe.pdbGuid.Data1, pe.pdbGuid.Data2,
                              pe.pdbGuid.Data3, pe.pdbGuid.Data4[0], pe.pdbGuid.Data4[1], pe.pdbGuid.Data4[2],
                              pe.pdbGuid.Data4[3], pe.pdbGuid.Data4[4], pe.pdbGuid.Data4[5], pe.pdbGuid.Data4[6],
                              pe.pdbGuid.Data4[7], pe.pdbAge);
    std::wstring name(pe.pdbName.begin(), pe.pdbName.end());
    std::wstring dir = pdbDir + L"\\" + name;
    CreateDirectoryW(dir.c_str(), nullptr);
    dir += L"\\" + sig;
    CreateDirectoryW(dir.c_str(), nullptr);
    *pdbPath = dir + L"\\" + name;
    if (GetFileAttributesW(pdbPath->c_str()) != INVALID_FILE_ATTRIBUTES) return true;
    std::wstring url = L"https://msdl.microsoft.com/download/symbols/" + name + L"/" + sig + L"/" + name;
    wprintf(L"  downloading %s\n", url.c_str());
    return SUCCEEDED(URLDownloadToFileW(nullptr, url.c_str(), pdbPath->c_str(), 0, nullptr));
}

struct EnumContext {
    FILE* out;
    DWORD64 base;
    size_t count;
};

BOOL CALLBACK EnumSymbolsProc(PSYMBOL_INFOW sym, ULONG, PVOID ctxPtr) {
    auto* ctx = static_cast<EnumContext*>(ctxPtr);
    wchar_t undecorated[4096];
    const wchar_t* name = sym->Name;
    if (sym->Name[0] == L'?' && UnDecorateSymbolNameW(sym->Name, undecorated, ARRAYSIZE(undecorated), UNDNAME_NO_PTR64))
        name = undecorated;
    std::wstring text = name;
    for (size_t pos; (pos = text.find(L" __ptr64")) != std::wstring::npos;) text.erase(pos, 8);
    fwprintf(ctx->out, L"%llx\t%s\n", sym->Address - ctx->base, text.c_str());
    ctx->count++;
    return TRUE;
}

bool BuildSymbolCache(const std::wstring& imagePath, const std::wstring& symDir, const std::wstring& pdbDir) {
    PeInfo pe;
    if (!ReadPeInfo(imagePath, &pe) || pe.pdbName.empty()) {
        wprintf(L"skip %s (no PE/CodeView info)\n", imagePath.c_str());
        return false;
    }
    std::wstring outPath = symDir + L"\\" + Identity(imagePath, pe) + L".sym";
    if (GetFileAttributesW(outPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        wprintf(L"cached %s\n", outPath.c_str());
        return true;
    }
    std::wstring pdbPath;
    if (!DownloadPdb(pe, pdbDir, &pdbPath)) {
        wprintf(L"FAILED to download PDB for %s\n", imagePath.c_str());
        return false;
    }
    HANDLE process = reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(0x5452));  // pseudo handle, no live process
    SymSetOptions(SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_EXACT_SYMBOLS);
    std::wstring searchPath = pdbPath.substr(0, pdbPath.find_last_of(L'\\'));
    if (!SymInitializeW(process, searchPath.c_str(), FALSE)) return false;
    const DWORD64 base = 0x10000000;
    DWORD64 loaded = SymLoadModuleExW(process, nullptr, imagePath.c_str(), nullptr, base, pe.sizeOfImage, nullptr, 0);
    IMAGEHLP_MODULEW64 mi{sizeof(mi)};
    if (!loaded || !SymGetModuleInfoW64(process, base, &mi) || mi.SymType != SymPdb) {
        wprintf(L"FAILED to load PDB for %s\n", imagePath.c_str());
        SymCleanup(process);
        return false;
    }
    std::wstring tmp = outPath + L".tmp";
    FILE* out = nullptr;
    _wfopen_s(&out, tmp.c_str(), L"w, ccs=UTF-8");
    if (!out) {
        SymCleanup(process);
        return false;
    }
    EnumContext ctx{out, base, 0};
    SymEnumSymbolsW(process, base, L"*", EnumSymbolsProc, &ctx);
    fclose(out);
    SymCleanup(process);
    MoveFileExW(tmp.c_str(), outPath.c_str(), MOVEFILE_REPLACE_EXISTING);
    wprintf(L"wrote %s (%zu symbols)\n", outPath.c_str(), ctx.count);
    return true;
}

std::vector<std::wstring> TargetImages() {
    wchar_t windir[MAX_PATH];
    GetWindowsDirectoryW(windir, MAX_PATH);
    std::wstring w = windir, core = w + L"\\SystemApps\\MicrosoftWindows.Client.Core_cw5n1h2txyewy";
    return {w + L"\\System32\\taskbar.dll", w + L"\\System32\\ControlCenter.dll", core + L"\\SystemTray.dll",
            core + L"\\Taskbar.View.dll", w + L"\\System32\\twinui.pcshell.dll"};
}

int CmdSymbols(const std::wstring& dir) {
    std::wstring symDir = dir.empty() ? SubDir(L"symbols") : dir;
    CreateDirectoryW(symDir.c_str(), nullptr);
    std::wstring pdbDir = SubDir(L"pdb");
    int failures = 0;
    for (auto& p : TargetImages()) {
        if (GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        if (!BuildSymbolCache(p, symDir, pdbDir)) failures++;
    }
    return failures ? 1 : 0;
}

// ---------------------------------------------------------------- trimmed bundle (repo symbols/)
std::string Utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), out.data(), n, nullptr, nullptr);
    return out;
}

// Same comparison as the DLL (src/shellhook/hooks.cpp NormalizeInto): collapse whitespace runs, trim.
std::string Normalize(const std::string& in) {
    std::string out;
    for (char c : in) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!out.empty() && out.back() != ' ') out.push_back(' ');
        } else {
            out.push_back(c);
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

// Writes <outDir>\<identity>.sym for every image in tt::symbols::kImages that exists on this machine, keeping only
// the names the DLL resolves. Full caches come from <fromDir> (default %LOCALAPPDATA%\TrayTray\symbols) and are
// built from Microsoft's public PDBs when absent. Fails if a required symbol is not found.
int CmdBundle(const std::wstring& outDir, std::wstring fromDir) {
    if (fromDir.empty()) fromDir = SubDir(L"symbols");
    CreateDirectoryW(outDir.c_str(), nullptr);
    std::vector<std::wstring> images = TargetImages();
    wchar_t windir[MAX_PATH];
    GetWindowsDirectoryW(windir, MAX_PATH);
    images.push_back(std::wstring(windir) + L"\\explorer.exe");
    images.push_back(std::wstring(windir) + L"\\System32\\ShellHost.exe");
    int errors = 0;
    for (const auto& path : images) {
        PeInfo pe;
        if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES || !ReadPeInfo(path, &pe)) continue;
        std::wstring name = Identity(path, pe) + L".sym";
        std::wstring base = BaseName(path);
        for (auto& c : base) c = towlower(c);
        const symbols::ImageSymbols* spec = nullptr;
        for (const auto& i : symbols::kImages) {
            if (base == i.image) spec = &i;
        }
        if (!spec) continue;
        std::map<std::string, const symbols::Required*> wanted;
        for (size_t i = 0; i < spec->count; i++) wanted[Normalize(Utf8(spec->names[i].name))] = &spec->names[i];
        std::string out;
        std::set<std::string> found;
        if (!wanted.empty()) {
            std::wstring full = fromDir + L"\\" + name;
            if (GetFileAttributesW(full.c_str()) == INVALID_FILE_ATTRIBUTES && !BuildSymbolCache(path, fromDir, SubDir(L"pdb"))) {
                wprintf(L"ERROR %s: no full cache and PDB build failed\n", name.c_str());
                errors++;
                continue;
            }
            std::vector<BYTE> bytes = ReadFileBytes(full);
            std::string text(bytes.begin(), bytes.end());
            size_t pos = text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
            while (pos < text.size()) {
                size_t eol = text.find('\n', pos);
                if (eol == std::string::npos) eol = text.size();
                std::string line = text.substr(pos, eol - pos);
                pos = eol + 1;
                size_t tab = line.find('\t');
                if (tab == std::string::npos) continue;
                std::string key = Normalize(line.substr(tab + 1));
                if (!wanted.count(key)) continue;
                while (!line.empty() && line.back() == '\r') line.pop_back();
                out += line + "\n";
                found.insert(key);
            }
        }
        size_t missingRequired = 0, missingOptional = 0;
        for (auto& [key, req] : wanted) {
            if (found.count(key)) continue;
            (req->optional ? missingOptional : missingRequired)++;
            wprintf(L"  %s %s missing: %S\n", name.c_str(), req->optional ? L"optional" : L"REQUIRED", key.c_str());
        }
        std::wstring dst = outDir + L"\\" + name, tmp = dst + L".tmp";
        HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD written = 0;
        bool ok = h != INVALID_HANDLE_VALUE && (out.empty() || WriteFile(h, out.data(), (DWORD)out.size(), &written, nullptr));
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        ok = ok && MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING);
        wprintf(L"%s %s: %zu/%zu names, %zu bytes\n", ok ? L"wrote" : L"FAILED", name.c_str(), found.size(), wanted.size(), out.size());
        if (!ok || missingRequired) errors++;
    }
    return errors ? 1 : 0;
}

// ---------------------------------------------------------------- ShellState harness
std::wstring CurrentUserSid() {
    HANDLE tok = nullptr;
    std::wstring out;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return out;
    BYTE buf[256];
    DWORD len = 0;
    if (GetTokenInformation(tok, TokenUser, buf, sizeof(buf), &len)) {
        LPWSTR s = nullptr;
        if (ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buf)->User.Sid, &s)) {
            out = s;
            LocalFree(s);
        }
    }
    CloseHandle(tok);
    return out;
}

void* CreateSharedMapping(const wchar_t* name, DWORD size, HANDLE* handle) {
    std::wstring sddl = L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;" + CurrentUserSid() + L")S:(ML;;NW;;;ME)";
    PSECURITY_DESCRIPTOR sd = nullptr;
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, FALSE};
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd, nullptr))
        sa.lpSecurityDescriptor = sd;
    *handle = CreateFileMappingW(INVALID_HANDLE_VALUE, sd ? &sa : nullptr, PAGE_READWRITE, 0, size, name);
    if (sd) LocalFree(sd);
    return *handle ? MapViewOfFile(*handle, FILE_MAP_ALL_ACCESS, 0, 0, size) : nullptr;
}

struct LiveMonitor {
    RECT rect;
    bool primary;
    UINT dpi;
};

std::vector<LiveMonitor> EnumLiveMonitors() {
    std::vector<LiveMonitor> out;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR m, HDC, LPRECT, LPARAM l) -> BOOL {
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(m, &mi);
        UINT dx = 96, dy = 96;
        GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &dx, &dy);
        reinterpret_cast<std::vector<LiveMonitor>*>(l)->push_back({mi.rcMonitor, (mi.dwFlags & MONITORINFOF_PRIMARY) != 0, dx});
        return TRUE;
    }, reinterpret_cast<LPARAM>(&out));
    return out;
}

std::map<std::wstring, std::wstring> ReadIni(const std::wstring& path) {
    std::map<std::wstring, std::wstring> kv;
    FILE* f = _wfsopen(path.c_str(), L"r, ccs=UTF-8", _SH_DENYNO);
    if (!f) return kv;
    wchar_t line[1024];
    auto trim = [](std::wstring v) {
        while (!v.empty() && iswspace(v.back())) v.pop_back();
        while (!v.empty() && iswspace(v.front())) v.erase(v.begin());
        return v;
    };
    while (fgetws(line, ARRAYSIZE(line), f)) {
        std::wstring s = line;
        size_t c = s.find_first_of(L";#");
        if (c != std::wstring::npos) s.resize(c);
        size_t eq = s.find(L'=');
        if (eq == std::wstring::npos) continue;
        kv[trim(s.substr(0, eq))] = trim(s.substr(eq + 1));
    }
    fclose(f);
    return kv;
}

void BuildState(const std::map<std::wstring, std::wstring>& kv, ShellState* s) {
    auto get = [&](const wchar_t* k, const wchar_t* d) {
        auto it = kv.find(k);
        return it == kv.end() ? std::wstring(d) : it->second;
    };
    std::vector<LiveMonitor> mons = EnumLiveMonitors();
    std::wstring tray = get(L"tray", L"secondary");
    s->mode = _wcsicmp(get(L"mode", L"active").c_str(), L"native") == 0 ? ShellMode::Native : ShellMode::Active;
    s->hidePrimaryTray = _wtoi(get(L"hidePrimary", L"0").c_str()) != 0;
    s->winAFollowsCursor = _wtoi(get(L"winA", L"1").c_str()) != 0;
    s->monitorCount = 0;
    for (size_t i = 0; i < mons.size() && i < kMaxMonitors; i++) {
        bool show = tray == L"all" || (tray == L"secondary" && !mons[i].primary);
        if (!tray.empty() && iswdigit(tray[0])) {
            for (size_t p = 0;;) {
                if ((size_t)_wtoi(tray.c_str() + p) == i + 1) show = true;
                size_t comma = tray.find(L',', p);
                if (comma == std::wstring::npos) break;
                p = comma + 1;
            }
        }
        ShellMonitor& m = s->monitors[s->monitorCount++];
        m.rect = mons[i].rect;
        m.dpi = mons[i].dpi;
        m.flags = (mons[i].primary ? MonPrimary : 0) | (show ? MonShowTray : 0);
    }
    std::wstring dir = get(L"symbolDir", L"");
    if (dir.empty()) dir = SubDir(L"symbols");
    wcsncpy_s(s->symbolCacheDir, dir.c_str(), _TRUNCATE);
}

void PrintStatus(const ShellStatus* st) {
    static const wchar_t* states[] = {L"empty", L"starting", L"ok", L"degraded", L"refused", L"unloading"};
    for (const auto& slot : st->slots) {
        if (!slot.pid) continue;
        SYSTEMTIME t{};
        FILETIME local{};
        FileTimeToLocalFileTime(&slot.updated, &local);
        FileTimeToSystemTime(&local, &t);
        wprintf(L"  pid %5ld %s state=%s features=0x%02x gen=%u trays=%u primaryHidden=%u err=0x%x %02u:%02u:%02u.%03u \"%s\"\n",
                slot.pid, slot.host == HostKind::Explorer ? L"explorer" : slot.host == HostKind::ShellHost ? L"shellhost" : L"?",
                (uint32_t)slot.state < 6 ? states[(uint32_t)slot.state] : L"?", slot.featureMask, slot.appliedGeneration,
                slot.traysShown, slot.primaryHidden, slot.lastError, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, slot.reason);
    }
}

int CmdStatus() {
    HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, kShellStatusName);
    if (!h) {
        wprintf(L"no %s\n", kShellStatusName);
        return 1;
    }
    auto* st = static_cast<const ShellStatus*>(MapViewOfFile(h, FILE_MAP_READ, 0, 0, sizeof(ShellStatus)));
    PrintStatus(st);
    return 0;
}

// Reference for traytray.exe: serve tt::ImeRequest from the explorer DLL with an out-of-process
// IInputSwitchControl (spike S4: Init(2) + ShowInputSwitch(anchor) places the flyout at the anchor).
DWORD WINAPI ImeRequestServer(void*) {
    static const CLSID clsid = {0xB9BC2A50, 0x43C3, 0x41AA, {0xA0, 0x86, 0x5D, 0xB1, 0x4E, 0x18, 0x4B, 0xAE}};
    struct Vtbl {
        HRESULT(STDMETHODCALLTYPE* QueryInterface)(void*, REFIID, void**);
        ULONG(STDMETHODCALLTYPE* AddRef)(void*);
        ULONG(STDMETHODCALLTYPE* Release)(void*);
        HRESULT(STDMETHODCALLTYPE* Init)(void*, int);
        HRESULT(STDMETHODCALLTYPE* SetCallback)(void*, IUnknown*);
        HRESULT(STDMETHODCALLTYPE* ShowInputSwitch)(void*, const RECT*);
    };
    HANDLE map;
    auto* req = static_cast<ImeRequest*>(CreateSharedMapping(kImeRequestName, sizeof(ImeRequest), &map));
    HANDLE event = CreateSharedEvent(kImeRequestEventName, false);
    if (!req || !event) return 1;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    struct Obj {
        Vtbl* v;
    }* isc = nullptr;
    HRESULT hr = CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, IID_IUnknown, reinterpret_cast<void**>(&isc));
    if (SUCCEEDED(hr)) hr = isc->v->Init(isc, 2);
    wprintf(L"IME request server: InputSwitchControl hr=0x%08lX\n", hr);
    for (;;) {
        DWORD w = MsgWaitForMultipleObjects(1, &event, FALSE, INFINITE, QS_ALLINPUT);
        if (w == WAIT_OBJECT_0 && SUCCEEDED(hr)) {
            RECT r = req->anchor;
            HRESULT shown = isc->v->ShowInputSwitch(isc, &r);
            wprintf(L"%s ShowInputSwitch([%ld,%ld,%ld,%ld]) hr=0x%08lX\n", Now().c_str(), r.left, r.top, r.right, r.bottom, shown);
        }
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
}

FILETIME LastWrite(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a);
    return a.ftLastWriteTime;
}

int CmdHost(std::wstring ini) {
    if (ini.empty()) ini = SubDir(L"dev") + L"\\shellstate.ini";
    if (GetFileAttributesW(ini.c_str()) == INVALID_FILE_ATTRIBUTES) {
        FILE* f = nullptr;
        _wfopen_s(&f, ini.c_str(), L"w");
        if (f) {
            fputws(L"mode=active\ntray=secondary\nhidePrimary=0\nwinA=1\n", f);
            fclose(f);
        }
    }
    HANDLE ctl = CreateMutexW(nullptr, TRUE, kControllerMutexName);
    if (ctl && GetLastError() == ERROR_ALREADY_EXISTS) {
        wprintf(L"another controller (traytray.exe or shelldev host) is running\n");
        return 1;
    }
    HANDLE stateMap, statusMap;
    auto* state = static_cast<ShellState*>(CreateSharedMapping(kShellStateName, sizeof(ShellState), &stateMap));
    auto* status = static_cast<ShellStatus*>(CreateSharedMapping(kShellStatusName, sizeof(ShellStatus), &statusMap));
    if (!state || !status) {
        wprintf(L"mapping failed %lu\n", GetLastError());
        return 1;
    }
    if (!status->version) {
        status->size = sizeof(ShellStatus);
        status->version = kShellContractVersion;
    }
    HANDLE statusChanged = CreateSharedEvent(kShellStatusChangedName, false);
    CloseHandle(CreateThread(nullptr, 0, ImeRequestServer, nullptr, 0, nullptr));
    wprintf(L"shelldev host pid %lu, ini %s (edit it to re-apply; Ctrl+C => hook DLLs unload)\n", GetCurrentProcessId(),
            ini.c_str());

    FILETIME seen{};
    std::vector<LiveMonitor> lastMons;
    for (;;) {
        FILETIME w = LastWrite(ini);
        std::vector<LiveMonitor> mons = EnumLiveMonitors();
        bool topology = mons.size() != lastMons.size();
        for (size_t i = 0; !topology && i < mons.size(); i++)
            topology = !EqualRect(&mons[i].rect, &lastMons[i].rect) || mons[i].dpi != lastMons[i].dpi;
        if (CompareFileTime(&w, &seen) != 0 || topology) {
            seen = w;
            lastMons = mons;
            ShellState next{};
            BuildState(ReadIni(ini), &next);
            next.controllerPid = GetCurrentProcessId();
            const size_t from = offsetof(ShellState, controllerPid);
            memcpy(reinterpret_cast<BYTE*>(state) + from, reinterpret_cast<BYTE*>(&next) + from, sizeof(ShellState) - from);
            state->version = kShellContractVersion;
            state->size = sizeof(ShellState);
            LONG gen = InterlockedIncrement(&state->generation);
            wprintf(L"%s wrote generation %ld: mode=%s hidePrimary=%u winA=%u\n", Now().c_str(), gen,
                    next.mode == ShellMode::Active ? L"active" : L"native", next.hidePrimaryTray, next.winAFollowsCursor);
            for (uint32_t i = 0; i < next.monitorCount; i++) {
                auto& m = next.monitors[i];
                wprintf(L"  #%u [%ld,%ld,%ld,%ld] dpi %u%s%s\n", i + 1, m.rect.left, m.rect.top, m.rect.right,
                        m.rect.bottom, m.dpi, (m.flags & MonPrimary) ? L" primary" : L"", (m.flags & MonShowTray) ? L" tray" : L"");
            }
            for (const auto& slot : status->slots) {
                if (!slot.pid) continue;
                HANDLE e = OpenEventW(EVENT_MODIFY_STATE, FALSE, Format(L"%s%ld", kShellStateChangedPrefix, slot.pid).c_str());
                if (e) {
                    SetEvent(e);
                    CloseHandle(e);
                }
            }
        }
        if (WaitForSingleObject(statusChanged, 500) == WAIT_OBJECT_0) {
            wprintf(L"%s status:\n", Now().c_str());
            PrintStatus(status);
        }
    }
}

}  // namespace

// ---------------------------------------------------------------- offline self-test (no shell process involved)
// The DLL decides its role from the process image name, so renamed copies of this tool host it.
namespace selftest {

using GetPrimaryFn = RECT(__cdecl*)();

struct FlyoutArmView {  // layout of tt::shell::FlyoutArm (src/shellhook/tt_shell.h)
    volatile LONG seq;
    RECT monitorRect;
    RECT workRect;
    UINT dpi;
    ULONGLONG untilTick;
};

const wchar_t kNs[] = L"selftest";
std::wstring N(const wchar_t* name) { return std::wstring(name) + L"." + kNs; }

int g_fail;
void Check(bool ok, const wchar_t* what) {
    wprintf(L"  %s %s %s\n", Now().c_str() + 11, ok ? L"PASS" : L"FAIL", what);
    if (!ok) g_fail++;
}

const ShellStatusSlot* WaitSlot(const ShellStatus* st, DWORD ms) {
    ULONGLONG end = GetTickCount64() + ms;
    for (;;) {
        for (auto& s : st->slots) {
            if (s.pid == (LONG)GetCurrentProcessId() && s.state != HookState::Starting && s.state != HookState::Empty) return &s;
        }
        if (GetTickCount64() > end) return nullptr;
        Sleep(50);
    }
}

DWORD SymbolRva(const std::wstring& cacheFile, const char* name) {
    std::vector<BYTE> b = ReadFileBytes(cacheFile);
    std::string text(b.begin(), b.end());
    size_t pos = text.find(std::string("\t") + name + "\n");
    if (pos == std::string::npos) pos = text.find(std::string("\t") + name + "\r");
    if (pos == std::string::npos) return 0;
    size_t start = text.rfind('\n', pos);
    start = start == std::string::npos ? 0 : start + 1;
    return strtoul(text.substr(start, pos - start).c_str(), nullptr, 16);
}

std::wstring CacheFileFor(HMODULE m) {
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(reinterpret_cast<BYTE*>(m) + reinterpret_cast<IMAGE_DOS_HEADER*>(m)->e_lfanew);
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(m, path, MAX_PATH);
    PeInfo pe{nt->FileHeader.TimeDateStamp, nt->OptionalHeader.SizeOfImage};
    return SubDir(L"symbols") + L"\\" + Identity(path, pe) + L".sym";
}

bool UnloadedWithin(const std::wstring& dllName, DWORD ms) {
    ULONGLONG end = GetTickCount64() + ms;
    while (GetModuleHandleW(dllName.c_str())) {
        if (GetTickCount64() > end) return false;
        Sleep(50);
    }
    return true;
}

void* InputSwitchShowImpl() {
    static const CLSID clsid = {0xB9BC2A50, 0x43C3, 0x41AA, {0xA0, 0x86, 0x5D, 0xB1, 0x4E, 0x18, 0x4B, 0xAE}};
    void* fn = nullptr;
    std::thread([&] {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        IUnknown* o = nullptr;
        if (SUCCEEDED(CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, IID_IUnknown, (void**)&o)) && o) {
            fn = (*reinterpret_cast<void***>(o))[5];
            o->Release();
        }
        CoUninitialize();
    }).join();
    return fn;
}

int Child(const std::wstring& role, const std::wstring& dll) {
    HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, N(kShellStatusName).c_str());
    auto* st = h ? static_cast<const ShellStatus*>(MapViewOfFile(h, FILE_MAP_READ, 0, 0, sizeof(ShellStatus))) : nullptr;
    HANDLE sh = OpenFileMappingW(FILE_MAP_READ, FALSE, N(kShellStateName).c_str());
    auto* state = sh ? static_cast<const ShellState*>(MapViewOfFile(sh, FILE_MAP_READ, 0, 0, sizeof(ShellState))) : nullptr;
    if (!st || !state) {
        wprintf(L"  FAIL no mappings\n");
        return 1;
    }
    std::wstring dllName = BaseName(dll);
    HMODULE cc = nullptr;
    GetPrimaryFn getRect = nullptr, getWork = nullptr;
    void* imeFn = nullptr;
    if (role == L"shellhost") {
        cc = LoadLibraryW(L"ControlCenter.dll");
        Check(cc != nullptr, L"ControlCenter.dll loaded in test process");
        if (!cc) return 1;
        std::wstring cache = CacheFileFor(cc);
        DWORD r1 = SymbolRva(cache, "struct tagRECT __cdecl ControlCenterUtilities::GetPrimaryMonitorRect(void)");
        DWORD r2 = SymbolRva(cache, "struct tagRECT __cdecl ControlCenterUtilities::GetPrimaryMonitorWorkArea(void)");
        Check(r1 && r2, L"GetPrimaryMonitorRect/WorkArea in symbol cache");
        getRect = reinterpret_cast<GetPrimaryFn>(reinterpret_cast<BYTE*>(cc) + r1);
        getWork = reinterpret_cast<GetPrimaryFn>(reinterpret_cast<BYTE*>(cc) + r2);
    }
    if (role == L"explorer") {
        LoadLibraryW(L"InputSwitch.dll");  // keep it mapped: COM unloads it after the probe
        imeFn = InputSwitchShowImpl();
        wchar_t windir[MAX_PATH];
        GetWindowsDirectoryW(windir, MAX_PATH);
        // So the DLL also resolves and hooks the SystemTray.dll symbols (it does so for an already-loaded module).
        HMODULE st = LoadLibraryExW((std::wstring(windir) + L"\\SystemApps\\MicrosoftWindows.Client.Core_cw5n1h2txyewy\\SystemTray.dll").c_str(),
                                    nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!st) wprintf(L"  SystemTray.dll LoadLibrary error %lu\n", GetLastError());
        Check(st != nullptr, L"SystemTray.dll loaded in test process");
    }

    if (!LoadLibraryW(dll.c_str())) {
        Check(role == L"other", L"LoadLibrary (refusal by DllMain is only expected for 'other')");
        return g_fail;
    }
    const ShellStatusSlot* slot = WaitSlot(st, 15000);
    Check(slot != nullptr, L"status slot written");
    if (!slot) {
        wprintf(L"  my pid %lu, slots:\n", GetCurrentProcessId());
        PrintStatus(st);
        return 1;
    }
    wprintf(L"  status: state=%u features=0x%x trays=%u reason=\"%s\"\n", (uint32_t)slot->state, slot->featureMask, slot->traysShown,
            slot->reason);
    if (role == L"other") {
        Check(slot->state == HookState::Refused, L"unexpected host refused");
        Check(UnloadedWithin(dllName, 3000), L"refused DLL unloaded itself");
        return g_fail;
    }
    Check(slot->state == HookState::Ok || slot->state == HookState::Degraded, L"not refused");

    RECT primary{}, secondary{}, secondaryWork{};
    for (auto& m : EnumLiveMonitors()) {
        if (m.primary) primary = m.rect;
        else secondary = m.rect;
    }
    {
        MONITORINFO mi{sizeof(mi)};
        POINT c{(secondary.left + secondary.right) / 2, (secondary.top + secondary.bottom) / 2};
        GetMonitorInfoW(MonitorFromPoint(c, MONITOR_DEFAULTTONEAREST), &mi);
        secondaryWork = mi.rcWork;
    }
    if (role == L"shellhost") {
        Check((slot->featureMask & FeatQuickSettings) != 0, L"Quick Settings feature reported");
        Check(*reinterpret_cast<BYTE*>(getRect) == 0xE9, L"GetPrimaryMonitorRect detoured");
        RECT r = getRect();
        Check(EqualRect(&r, &primary), L"unarmed: primary rect (native)");
        HANDLE am = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, N(L"Local\\TrayTray.FlyoutArm").c_str());
        auto* arm = am ? static_cast<FlyoutArmView*>(MapViewOfFile(am, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(FlyoutArmView))) : nullptr;
        Check(arm != nullptr, L"FlyoutArm mapping exists");
        if (arm && !IsRectEmpty(&secondary)) {
            InterlockedIncrement(&arm->seq);
            arm->monitorRect = secondary;
            arm->workRect = secondaryWork;
            arm->dpi = 96;
            arm->untilTick = GetTickCount64() + 1500;
            InterlockedIncrement(&arm->seq);
            r = getRect();
            Check(EqualRect(&r, &secondary), L"armed: GetPrimaryMonitorRect -> clicked (secondary) monitor");
            r = getWork();
            Check(EqualRect(&r, &secondaryWork), L"armed: GetPrimaryMonitorWorkArea -> secondary work area");
            Sleep(1700);
            r = getRect();
            Check(EqualRect(&r, &primary), L"arm expired: primary rect again");
            arm->untilTick = GetTickCount64() + 60000;  // armed while the DLL unloads: must not matter afterwards
        }
    }
    if (role == L"explorer" || role == L"shellhost") {
        // Every name in src/shellhook/symbol_list.h for the loaded images resolved and passed the sanity checks.
        std::vector<BYTE> b = ReadFileBytes(SubDir(L"logs") + Format(L"\\shell-%s-%lu.log", role.c_str(), GetCurrentProcessId()));
        std::string log(b.begin(), b.end());
        auto has = [&](const char* t) { return log.find(t) != std::string::npos; };
        Check(!has("symbol cache missing") && !has("REQUIRED symbol") && !has("optional symbol"), L"no missing/rejected symbols in the DLL log");
        if (role == L"explorer") {
            Check(has("resolved 10 symbols for taskbar.dll_"), L"taskbar.dll: 10/10 resolved");
            Check(has("resolved 39 symbols for taskbar.dll_"), L"taskbar.dll pins: 39/39 resolved");
            Check(has("resolved 6 symbols for systemtray.dll_"), L"SystemTray.dll: 6/6 resolved");
        } else {
            Check(has("Quick Settings hooks installed (controlcenter.dll_"), L"ControlCenter.dll: 4/4 resolved");
        }
    }
    if (role == L"explorer") {
        Check(imeFn && *reinterpret_cast<BYTE*>(imeFn) != 0xE9, L"InputSwitch code left unpatched (switcher is called, not hooked)");
    }

    // Controller exit => the DLL restores and unloads itself.
    HANDLE ctl = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, state->controllerPid);
    TerminateProcess(ctl, 0);
    WaitForSingleObject(ctl, 3000);
    Check(UnloadedWithin(dllName, 8000), L"controller exit: DLL unloaded itself");
    wprintf(L"  final: state=%u reason=\"%s\"\n", (uint32_t)slot->state, slot->reason);
    if (role == L"shellhost") {
        Check(*reinterpret_cast<BYTE*>(getRect) != 0xE9, L"GetPrimaryMonitorRect prologue restored");
        RECT r = getRect();
        Check(EqualRect(&r, &primary), L"after unload: primary rect even while armed");
    }
    return g_fail;
}

int Run(const std::wstring& dllArg) {
    SetEnvironmentVariableW(L"TRAYTRAY_TEST_NS", kNs);  // inherited by the children; isolates all named objects
    wchar_t full[MAX_PATH], self[MAX_PATH];
    GetFullPathNameW(dllArg.c_str(), MAX_PATH, full, nullptr);
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring dir = SubDir(L"selftest") + L"\\" + Stamp();  // fresh copies (old ones may still be mapped)
    CreateDirectoryW(dir.c_str(), nullptr);
    HANDLE stateMap, statusMap;
    auto* state = static_cast<ShellState*>(CreateSharedMapping(N(kShellStateName).c_str(), sizeof(ShellState), &stateMap));
    auto* status = static_cast<ShellStatus*>(CreateSharedMapping(N(kShellStatusName).c_str(), sizeof(ShellStatus), &statusMap));
    if (!state || !status) return 1;
    if (!status->version) {
        status->version = kShellContractVersion;
        status->size = sizeof(ShellStatus);
    }
    int failures = 0;
    for (const wchar_t* role : {L"other", L"shellhost", L"explorer"}) {
        std::wstring exe = dir + L"\\" + (!wcscmp(role, L"explorer") ? L"explorer.exe" : !wcscmp(role, L"shellhost") ? L"ShellHost.exe" : L"other.exe");
        if (!CopyFileW(self, exe.c_str(), FALSE)) {
            wprintf(L"  FAIL copy to %s\n", exe.c_str());
            failures++;
            continue;
        }
        // Stand-in controller process: the child terminates it to exercise "controller exited".
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION helper{}, child{};
        std::wstring hcmd = Format(L"\"%s\" sleep", self);
        CreateProcessW(nullptr, hcmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &helper);
        ShellState next{};
        BuildState({{L"mode", L"active"}, {L"tray", L"secondary"}, {L"hidePrimary", L"1"}, {L"winA", L"1"}}, &next);
        next.controllerPid = helper.dwProcessId;
        const size_t from = offsetof(ShellState, controllerPid);
        memcpy(reinterpret_cast<BYTE*>(state) + from, reinterpret_cast<BYTE*>(&next) + from, sizeof(ShellState) - from);
        state->version = kShellContractVersion;
        state->size = sizeof(ShellState);
        InterlockedIncrement(&state->generation);
        wprintf(L"[%s]\n", role);
        std::wstring ccmd = Format(L"\"%s\" selftest-child %s \"%s\"", exe.c_str(), role, full);
        if (!CreateProcessW(nullptr, ccmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &child)) {
            wprintf(L"  FAIL start %s\n", exe.c_str());
            failures++;
            continue;
        }
        WaitForSingleObject(child.hProcess, 60000);
        DWORD code = 1;
        GetExitCodeProcess(child.hProcess, &code);
        failures += code ? 1 : 0;
        TerminateProcess(helper.hProcess, 0);
        for (HANDLE x : {helper.hProcess, helper.hThread, child.hProcess, child.hThread}) CloseHandle(x);
    }
    wprintf(failures ? L"SELFTEST FAILED\n" : L"SELFTEST PASSED\n");
    return failures ? 1 : 0;
}

}  // namespace selftest

// Prints the call stacks of every thread of <pid> (DbgHelp, Microsoft public symbols via _NT_SYMBOL_PATH or the
// local PDB cache). For diagnosing hangs in test processes.
int CmdStacks(DWORD pid) {
    HANDLE proc = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!proc) {
        wprintf(L"OpenProcess failed %lu\n", GetLastError());
        return 1;
    }
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_FAIL_CRITICAL_ERRORS);
    std::wstring path = L"srv*" + SubDir(L"pdb") + L"*https://msdl.microsoft.com/download/symbols";
    SymInitializeW(proc, path.c_str(), TRUE);
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 te{sizeof(te)};
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != pid) continue;
        HANDLE th = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
        if (!th) continue;
        SuspendThread(th);
        CONTEXT ctx{};
        ctx.ContextFlags = CONTEXT_FULL;
        GetThreadContext(th, &ctx);
        STACKFRAME64 f{};
        f.AddrPC.Offset = ctx.Rip;
        f.AddrPC.Mode = AddrModeFlat;
        f.AddrFrame.Offset = ctx.Rbp;
        f.AddrFrame.Mode = AddrModeFlat;
        f.AddrStack.Offset = ctx.Rsp;
        f.AddrStack.Mode = AddrModeFlat;
        wprintf(L"thread %lu\n", te.th32ThreadID);
        for (int i = 0; i < 40 && StackWalk64(IMAGE_FILE_MACHINE_AMD64, proc, th, &f, &ctx, nullptr, SymFunctionTableAccess64,
                                                SymGetModuleBase64, nullptr); i++) {
            char buf[sizeof(SYMBOL_INFO) + 512] = {};
            auto* sym = reinterpret_cast<SYMBOL_INFO*>(buf);
            sym->SizeOfStruct = sizeof(SYMBOL_INFO);
            sym->MaxNameLen = 511;
            DWORD64 disp = 0;
            IMAGEHLP_MODULE64 mod{sizeof(mod)};
            SymGetModuleInfo64(proc, f.AddrPC.Offset, &mod);
            if (SymFromAddr(proc, f.AddrPC.Offset, &disp, sym))
                wprintf(L"  %S!%S+0x%llx\n", mod.ModuleName, sym->Name, disp);
            else
                wprintf(L"  %S+0x%llx\n", mod.ModuleName, f.AddrPC.Offset - mod.BaseOfImage);
        }
        ResumeThread(th);
        CloseHandle(th);
    }
    CloseHandle(snap);
    return 0;
}

int wmain(int argc, wchar_t** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    std::wstring cmd = argc > 1 ? argv[1] : L"";
    if (cmd == L"symbols") return CmdSymbols(argc > 3 && !wcscmp(argv[2], L"--dir") ? argv[3] : L"");
    if (cmd == L"host") return CmdHost(argc > 2 ? argv[2] : L"");
    if (cmd == L"status") return CmdStatus();
    if (cmd == L"bundle" && argc > 2) return CmdBundle(argv[2], argc > 4 && !wcscmp(argv[3], L"--from") ? argv[4] : L"");
    if (cmd == L"stacks" && argc > 2) return CmdStacks(_wtoi(argv[2]));
    if (cmd == L"selftest" && argc > 2) return selftest::Run(argv[2]);
    if (cmd == L"selftest-child" && argc > 3) return selftest::Child(argv[2], argv[3]);
    if (cmd == L"sleep") {
        Sleep(INFINITE);
        return 0;
    }
    wprintf(L"usage: shelldev symbols [--dir <dir>] | bundle <outDir> [--from <dir>] | host [<ini>] | status | selftest <dll>\n");
    return 2;
}
