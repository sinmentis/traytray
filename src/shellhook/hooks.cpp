// Hooking layer of traytray_shell.dll: Microsoft Detours (MIT) behind the Windhawk-style calls the ported mod
// makes, symbol resolution from the out-of-process cache (D1 auto-adapt, no dbghelp/network in the shell), and
// comctl32 subclass helpers.
#include "windhawk_utils.h"

#include <commctrl.h>
#include <tlhelp32.h>

#include <detours.h>

#include <atomic>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace tt::shell {

namespace {

std::atomic<LONG> g_inFlight{0};

struct HookRecord {
    void** original;  // the caller's variable: target before commit, trampoline after
    void* hook;
    void* target;
};

std::mutex g_hookMutex;
std::vector<HookRecord> g_pending;
std::vector<HookRecord> g_installed;

std::mutex g_problemMutex;
std::wstring g_lastProblem;

// Opens every other thread of this process for DetourUpdateThread.
std::vector<HANDLE> OpenOtherThreads() {
    std::vector<HANDLE> out;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;
    THREADENTRY32 te{sizeof(te)};
    DWORD pid = GetCurrentProcessId(), self = GetCurrentThreadId();
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != pid || te.th32ThreadID == self) continue;
        HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT, FALSE, te.th32ThreadID);
        if (h) out.push_back(h);
    }
    CloseHandle(snap);
    return out;
}

// Runs one Detours transaction with every other thread suspended (so no thread is left inside a rewritten
// prologue). The process heap is locked first: Detours allocates while threads are suspended, and a suspended
// thread must never be the heap-lock owner.
LONG RunTransaction(const std::vector<HookRecord>& records, bool attach, std::vector<bool>* ok) {
    std::vector<HANDLE> threads = OpenOtherThreads();
    HANDLE heap = GetProcessHeap();
    HeapLock(heap);
    ok->assign(records.size(), false);
    LONG error = DetourTransactionBegin();
    if (error == NO_ERROR) {
        for (size_t i = 0; i < records.size(); i++) {
            LONG e = attach ? DetourAttach(records[i].original, records[i].hook)
                            : DetourDetach(records[i].original, records[i].hook);
            (*ok)[i] = e == NO_ERROR;
        }
        for (HANDLE h : threads) DetourUpdateThread(h);
        error = DetourTransactionCommit();
    }
    HeapUnlock(heap);
    for (HANDLE h : threads) CloseHandle(h);
    return error;
}

std::string Utf8(const std::wstring& s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n, nullptr, nullptr);
    return out;
}

// Collapses runs of spaces and trims, so "...(void)const " and "...(void)const" compare equal.
template <typename C>
void NormalizeInto(const C* p, size_t n, std::basic_string<C>* out) {
    out->clear();
    for (size_t i = 0; i < n; i++) {
        C c = p[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!out->empty() && out->back() != ' ') out->push_back(' ');
        } else {
            out->push_back(c);
        }
    }
    while (!out->empty() && out->back() == ' ') out->pop_back();
}

const IMAGE_SECTION_HEADER* SectionOf(HMODULE module, DWORD rva) {
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(module);
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const BYTE*>(module) + dos->e_lfanew);
    if (rva >= nt->OptionalHeader.SizeOfImage) return nullptr;
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++) {
        DWORD size = sec->Misc.VirtualSize ? sec->Misc.VirtualSize : sec->SizeOfRawData;
        if (rva >= sec->VirtualAddress && rva < sec->VirtualAddress + size) return sec;
    }
    return nullptr;
}

}  // namespace

HookGuard::HookGuard() { g_inFlight.fetch_add(1, std::memory_order_acq_rel); }
HookGuard::~HookGuard() { g_inFlight.fetch_sub(1, std::memory_order_acq_rel); }
LONG HooksInFlight() { return g_inFlight.load(std::memory_order_acquire); }

bool QueueHook(void* target, void* hook, void** original) {
    if (!target || !hook || !original) return false;
    std::lock_guard lock(g_hookMutex);
    *original = target;
    g_pending.push_back({original, hook, target});
    return true;
}

bool ApplyQueuedHooks() {
    std::lock_guard lock(g_hookMutex);
    if (g_pending.empty()) return true;
    std::vector<HookRecord> records;
    records.swap(g_pending);
    std::vector<bool> ok;
    LONG error = RunTransaction(records, true, &ok);
    if (error != NO_ERROR) {
        for (auto& r : records) *r.original = r.target;
        LogLine(false, __FUNCTION__, L"DetourTransactionCommit failed %ld (%zu hooks not installed)", error, records.size());
        return false;
    }
    bool all = true;
    for (size_t i = 0; i < records.size(); i++) {
        if (ok[i]) {
            g_installed.push_back(records[i]);
        } else {
            *records[i].original = records[i].target;
            all = false;
            LogLine(false, __FUNCTION__, L"DetourAttach failed for target %p", records[i].target);
        }
    }
    return all;
}

void RemoveAllHooks() {
    std::lock_guard lock(g_hookMutex);
    g_pending.clear();
    if (g_installed.empty()) return;
    std::vector<bool> ok;
    LONG error = RunTransaction(g_installed, false, &ok);
    LogLine(false, __FUNCTION__, L"detached %zu hooks, commit=%ld", g_installed.size(), error);
    if (error == NO_ERROR) g_installed.clear();
}

void ForgetHooksInRange(const void* base, SIZE_T size) {
    std::lock_guard lock(g_hookMutex);
    auto inRange = [&](const HookRecord& r) {
        auto* t = static_cast<const BYTE*>(r.target);
        return t >= static_cast<const BYTE*>(base) && t < static_cast<const BYTE*>(base) + size;
    };
    std::erase_if(g_installed, inRange);
    std::erase_if(g_pending, inRange);
}

std::wstring ModuleIdentity(HMODULE module) {
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(module);
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const BYTE*>(module) + dos->e_lfanew);
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(module, path, MAX_PATH);
    const wchar_t* name = wcsrchr(path, L'\\');
    name = name ? name + 1 : path;
    wchar_t buffer[MAX_PATH + 32];
    swprintf_s(buffer, L"%s_%08X%X", name, nt->FileHeader.TimeDateStamp, nt->OptionalHeader.SizeOfImage);
    std::wstring id = buffer;
    for (auto& c : id) c = towlower(c);
    return id;
}

bool ResolveSymbols(HMODULE module, const std::vector<std::vector<std::wstring>>& names, std::vector<DWORD>* rvas,
                    std::wstring* error) {
    rvas->assign(names.size(), 0);
    std::wstring path = SymbolCacheDir() + L"\\" + ModuleIdentity(module) + L".sym";
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        *error = L"symbol cache missing: " + ModuleIdentity(module) + L".sym";
        return false;
    }
    LARGE_INTEGER size{};
    GetFileSizeEx(f, &size);
    if (size.QuadPart < 0 || size.QuadPart > (512ll << 20)) {
        CloseHandle(f);
        *error = L"symbol cache unreadable: " + path;
        return false;
    }
    std::string data(static_cast<size_t>(size.QuadPart), '\0');
    DWORD read = 0;
    BOOL readOk = data.empty() || ReadFile(f, data.data(), static_cast<DWORD>(data.size()), &read, nullptr);
    CloseHandle(f);
    if (!readOk || read != data.size()) {
        *error = L"symbol cache read failed: " + path;
        return false;
    }

    // wanted (normalized UTF-8) -> (hook index, alternative index); lower alternative index wins
    std::unordered_map<std::string, std::vector<std::pair<size_t, size_t>>> wanted;
    for (size_t i = 0; i < names.size(); i++) {
        for (size_t a = 0; a < names[i].size(); a++) {
            std::wstring n;
            NormalizeInto(names[i][a].data(), names[i][a].size(), &n);
            wanted[Utf8(n)].push_back({i, a});
        }
    }
    std::vector<size_t> best(names.size(), SIZE_MAX);
    std::string norm;
    const char* p = data.data();
    const char* end = p + data.size();
    if (end - p >= 3 && (BYTE)p[0] == 0xEF && (BYTE)p[1] == 0xBB && (BYTE)p[2] == 0xBF) p += 3;
    while (p < end) {
        const char* eol = static_cast<const char*>(memchr(p, '\n', end - p));
        if (!eol) eol = end;
        const char* tab = static_cast<const char*>(memchr(p, '\t', eol - p));
        if (tab) {
            NormalizeInto(tab + 1, static_cast<size_t>(eol - tab - 1), &norm);
            auto it = wanted.find(norm);
            if (it != wanted.end()) {
                DWORD rva = strtoul(std::string(p, tab).c_str(), nullptr, 16);
                for (auto [index, alt] : it->second) {
                    if (alt < best[index]) {
                        best[index] = alt;
                        (*rvas)[index] = rva;
                    }
                }
            }
        }
        p = eol + 1;
    }
    return true;
}

bool CheckCodeAddress(HMODULE module, DWORD rva, std::wstring* why) {
    const IMAGE_SECTION_HEADER* sec = SectionOf(module, rva);
    if (!sec || !(sec->Characteristics & IMAGE_SCN_MEM_EXECUTE)) {
        *why = L"not in an executable section";
        return false;
    }
    const BYTE* code = reinterpret_cast<const BYTE*>(module) + rva;
    DWORD64 imageBase = 0;
    if (PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(code), &imageBase, nullptr)) {
        if (fn->BeginAddress != rva) {
            *why = L"not a function start per .pdata";
            return false;
        }
    }
    if (code[0] == 0xE9 || code[0] == 0xCC || (code[0] == 0xFF && code[1] == 0x25)) {
        *why = L"prologue already patched (another hooker?)";
        return false;
    }
    return true;
}

bool CheckDataAddress(HMODULE module, DWORD rva, std::wstring* why) {
    const IMAGE_SECTION_HEADER* sec = SectionOf(module, rva);
    if (!sec || (sec->Characteristics & IMAGE_SCN_MEM_EXECUTE) || !(sec->Characteristics & IMAGE_SCN_MEM_READ)) {
        *why = L"not in a readable data section";
        return false;
    }
    return true;
}

void NoteSymbolProblem(const std::wstring& text) {
    std::lock_guard lock(g_problemMutex);
    g_lastProblem = text;
}

std::wstring LastSymbolProblem() {
    std::lock_guard lock(g_problemMutex);
    return g_lastProblem;
}

}  // namespace tt::shell

// ---- Windhawk API stand-ins ---------------------------------------------------

using namespace tt::shell;

BOOL Wh_SetFunctionHook(void* target, void* hook, void** original) {
    return QueueHook(target, hook, original) ? TRUE : FALSE;
}

BOOL Wh_ApplyHookOperations() { return ApplyQueuedHooks() ? TRUE : FALSE; }

bool HookSymbols(HMODULE module, const WindhawkUtils::SYMBOL_HOOK* hooks, size_t count) {
    std::vector<std::vector<std::wstring>> names(count);
    for (size_t i = 0; i < count; i++) {
        for (auto n : hooks[i].symbols) names[i].emplace_back(n);
    }
    std::vector<DWORD> rvas;
    std::wstring error;
    std::wstring identity = ModuleIdentity(module);
    if (!ResolveSymbols(module, names, &rvas, &error)) {
        NoteSymbolProblem(error);
        TT_LOG(L"%s", error.c_str());
        return false;
    }
    std::vector<void*> addresses(count, nullptr);
    std::wstring missingOptional;
    for (size_t i = 0; i < count; i++) {
        std::wstring why;
        bool isData = names[i][0].find(L"`vftable'") != std::wstring::npos;
        if (!rvas[i]) {
            why = L"not in cache";
        } else if (isData ? CheckDataAddress(module, rvas[i], &why) : CheckCodeAddress(module, rvas[i], &why)) {
            addresses[i] = reinterpret_cast<BYTE*>(module) + rvas[i];
            continue;
        }
        std::wstring text = identity + L": " + (hooks[i].optional ? L"optional" : L"REQUIRED") + L" symbol " + why + L": " +
                            names[i][0];
        TT_LOG(L"%s", text.c_str());
        if (!hooks[i].optional) {
            NoteSymbolProblem(text);
            return false;
        }
        missingOptional += missingOptional.empty() ? L"" : L", ";
        missingOptional += names[i][0].substr(0, 60);
    }
    if (!missingOptional.empty()) NoteSymbolProblem(identity + L": optional symbols missing: " + missingOptional);
    for (size_t i = 0; i < count; i++) {
        if (!addresses[i]) continue;
        if (hooks[i].hookFunction) {
            if (!QueueHook(addresses[i], hooks[i].hookFunction, hooks[i].pOriginalFunction) && !hooks[i].optional) return false;
        } else {
            *hooks[i].pOriginalFunction = addresses[i];
        }
    }
    TT_LOG(L"resolved %zu symbols for %s", count, identity.c_str());
    return true;
}

// ---- subclass helpers -------------------------------------------------------

namespace {

std::mutex g_subclassMutex;
std::set<std::pair<HWND, WindhawkUtils::WNDPROC_SUBCLASS>> g_subclasses;

LRESULT CALLBACK SubclassThunk(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR refData) {
    TT_HOOK_GUARD();
    auto proc = reinterpret_cast<WindhawkUtils::WNDPROC_SUBCLASS>(id);
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hWnd, SubclassThunk, id);
        std::lock_guard lock(g_subclassMutex);
        g_subclasses.erase({hWnd, proc});
    }
    return proc(hWnd, msg, wParam, lParam, refData);
}

struct ThreadCall {
    void (*fn)(void*);
    void* param;
};

UINT RunOnWindowThreadMessage() {
    static UINT msg = RegisterWindowMessageW(L"TrayTray_Shell_RunOnWindowThread");
    return msg;
}

LRESULT CALLBACK RunOnWindowThreadHook(int code, WPARAM wParam, LPARAM lParam) {
    if (code == HC_ACTION) {
        auto* cwp = reinterpret_cast<const CWPSTRUCT*>(lParam);
        if (cwp->message == RunOnWindowThreadMessage()) {
            auto* call = reinterpret_cast<ThreadCall*>(cwp->lParam);
            call->fn(call->param);
        }
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

bool RunOnWindowThread(HWND hWnd, void (*fn)(void*), void* param) {
    DWORD tid = GetWindowThreadProcessId(hWnd, nullptr);
    if (!tid) return false;
    if (tid == GetCurrentThreadId()) {
        fn(param);
        return true;
    }
    HHOOK hook = SetWindowsHookExW(WH_CALLWNDPROC, RunOnWindowThreadHook, nullptr, tid);
    if (!hook) return false;
    // Blocking send (no timeout): a timed-out send could still run later against this stack frame.
    ThreadCall call{fn, param};
    SendMessageW(hWnd, RunOnWindowThreadMessage(), 0, reinterpret_cast<LPARAM>(&call));
    UnhookWindowsHookEx(hook);
    return true;
}

struct SubclassOp {
    HWND hWnd;
    WindhawkUtils::WNDPROC_SUBCLASS proc;
    DWORD_PTR refData;
    bool install;
    bool result;
};

void DoSubclassOp(void* p) {
    auto* op = static_cast<SubclassOp*>(p);
    if (op->install) {
        op->result = SetWindowSubclass(op->hWnd, SubclassThunk, reinterpret_cast<UINT_PTR>(op->proc), op->refData) != FALSE;
        if (op->result) {
            std::lock_guard lock(g_subclassMutex);
            g_subclasses.insert({op->hWnd, op->proc});
        }
    } else {
        op->result = RemoveWindowSubclass(op->hWnd, SubclassThunk, reinterpret_cast<UINT_PTR>(op->proc)) != FALSE;
        std::lock_guard lock(g_subclassMutex);
        g_subclasses.erase({op->hWnd, op->proc});
    }
}

}  // namespace

bool WindhawkUtils::SetWindowSubclassFromAnyThread(HWND hWnd, WNDPROC_SUBCLASS proc, DWORD_PTR refData) {
    SubclassOp op{hWnd, proc, refData, true, false};
    return RunOnWindowThread(hWnd, DoSubclassOp, &op) && op.result;
}

bool WindhawkUtils::RemoveWindowSubclassFromAnyThread(HWND hWnd, WNDPROC_SUBCLASS proc) {
    SubclassOp op{hWnd, proc, 0, false, false};
    return RunOnWindowThread(hWnd, DoSubclassOp, &op) && op.result;
}

void RemoveRemainingSubclasses() {
    std::vector<std::pair<HWND, WindhawkUtils::WNDPROC_SUBCLASS>> left;
    {
        std::lock_guard lock(g_subclassMutex);
        left.assign(g_subclasses.begin(), g_subclasses.end());
    }
    for (auto& [hWnd, proc] : left) {
        TT_LOG(L"removing leftover subclass hwnd=%p", hWnd);
        WindhawkUtils::RemoveWindowSubclassFromAnyThread(hWnd, proc);
    }
}
