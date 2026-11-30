#include "updater.h"

#include <shellapi.h>
#include <shlobj.h>
#include <exdisp.h>
#include <sddl.h>
#include <shldisp.h>
#include <tlhelp32.h>
#include <winhttp.h>
#include <bcrypt.h>

#include <cstdarg>
#include <functional>
#include <memory>
#include <vector>

#include "controller.h"
#include "tt_version.h"
#include "update.h"
#include "util.h"

namespace tt {

namespace {

const wchar_t* kComp = L"update";
constexpr uint64_t kMaxPackageBytes = 512ull << 20;

// The elevated helper never writes into the user's profile (a medium-integrity process could redirect it).
bool g_quiet = false;

void ULog(const wchar_t* fmt, ...) {
  if (g_quiet) return;
  va_list ap;
  va_start(ap, fmt);
  wchar_t buf[2048];
  _vsnwprintf_s(buf, _TRUNCATE, fmt, ap);
  va_end(ap);
  Log(kComp, L"%s", buf);
}

std::wstring UpdateDir() { return SubDir(L"update"); }
std::wstring ResultPath() { return UpdateDir() + L"\\result.json"; }

// Development/test override: a base URL serving latest.json and the release files (tools/update-e2e.ps1).
std::string Feed() {
  wchar_t buf[512];
  DWORD n = GetEnvironmentVariableW(L"TRAYTRAY_UPDATE_FEED", buf, ARRAYSIZE(buf));
  if (!n || n >= ARRAYSIZE(buf)) return "";
  std::string f = Utf8(std::wstring(buf, n));
  while (!f.empty() && f.back() == '/') f.pop_back();
  return f;
}
std::string ApiUrl() {
  std::string f = Feed();
  return f.empty() ? update::kReleaseApiUrl : f + "/latest.json";
}
std::string AssetPrefix() {
  std::string f = Feed();
  return f.empty() ? update::kAssetUrlPrefix : f + "/";
}

std::string Win32Error(const char* what, DWORD e) {
  char buf[160];
  snprintf(buf, sizeof(buf), "%s (error %lu)", what, e);
  return buf;
}

void Emit(const json::Value& v) {
  std::string out = v.Dump() + "\n";
  DWORD w = 0;
  WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), out.data(), (DWORD)out.size(), &w, nullptr);
}

int EmitError(const char* code, const std::string& detail) {
  ULog(L"%S: %s", code, Wide(detail).c_str());
  json::Value v = json::Value::MakeObject();
  v["ok"] = false;
  v["error"] = code;
  v["detail"] = detail;
  Emit(v);
  return 1;
}

// ---------------------------------------------------------------- HTTP / files

struct Internet {
  HINTERNET h = nullptr;
  ~Internet() {
    if (h) WinHttpCloseHandle(h);
  }
};

using Sink = std::function<bool(const char* data, DWORD size)>;
using Progress = std::function<void(uint64_t done, uint64_t total)>;

bool HttpGet(const std::string& url8, const wchar_t* accept, const Sink& sink, const Progress& progress, std::string* err) {
  std::wstring url = Wide(url8);
  wchar_t host[256], path[2048], extra[2048];
  URL_COMPONENTS uc{sizeof(uc)};
  uc.lpszHostName = host;
  uc.dwHostNameLength = ARRAYSIZE(host);
  uc.lpszUrlPath = path;
  uc.dwUrlPathLength = ARRAYSIZE(path);
  uc.lpszExtraInfo = extra;
  uc.dwExtraInfoLength = ARRAYSIZE(extra);
  if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) {
    *err = "invalid URL " + url8;
    return false;
  }
  bool secure = uc.nScheme == INTERNET_SCHEME_HTTPS;
  bool loopback = !_wcsicmp(host, L"127.0.0.1") || !_wcsicmp(host, L"localhost");
  if (!secure && (Feed().empty() || !loopback)) {
    *err = "refusing a non-HTTPS URL";
    return false;
  }
  std::wstring agent = L"TrayTray/" + Wide(TT_VERSION);
  Internet session{WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                               WINHTTP_NO_PROXY_BYPASS, 0)};
  if (!session.h) {
    *err = Win32Error("WinHttpOpen failed", GetLastError());
    return false;
  }
  WinHttpSetTimeouts(session.h, 15000, 15000, 30000, 60000);
  Internet connect{WinHttpConnect(session.h, host, uc.nPort, 0)};
  std::wstring object = std::wstring(path, uc.dwUrlPathLength) + std::wstring(extra, uc.dwExtraInfoLength);
  const wchar_t* types[] = {accept, nullptr};
  Internet request{connect.h ? WinHttpOpenRequest(connect.h, L"GET", object.c_str(), nullptr, WINHTTP_NO_REFERER, types,
                                                  secure ? WINHTTP_FLAG_SECURE : 0)
                             : nullptr};
  if (!request.h || !WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
      !WinHttpReceiveResponse(request.h, nullptr)) {
    *err = Win32Error("cannot reach the update server", GetLastError());
    return false;
  }
  DWORD status = 0, size = sizeof(status);
  WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                      &status, &size, WINHTTP_NO_HEADER_INDEX);
  if (status != 200) {
    *err = "HTTP " + std::to_string(status) + " from " + url8;
    return false;
  }
  uint64_t total = 0, done = 0;
  wchar_t length[32];
  DWORD lengthSize = sizeof(length);
  if (WinHttpQueryHeaders(request.h, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, length, &lengthSize,
                          WINHTTP_NO_HEADER_INDEX))
    total = _wcstoui64(length, nullptr, 10);
  std::vector<char> buf(1 << 16);
  for (;;) {
    DWORD n = 0;
    if (!WinHttpReadData(request.h, buf.data(), (DWORD)buf.size(), &n)) {
      *err = Win32Error("download interrupted", GetLastError());
      return false;
    }
    if (!n) break;
    if (!sink(buf.data(), n)) {
      *err = "cannot store the download";
      return false;
    }
    done += n;
    if (progress) progress(done, total);
  }
  if (total && done != total) {
    *err = "download incomplete";
    return false;
  }
  return true;
}

bool Sha256File(const std::wstring& path, std::string* hex) {
  BCRYPT_ALG_HANDLE alg = nullptr;
  if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return false;
  bool ok = false;
  BCRYPT_HASH_HANDLE hash = nullptr;
  HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN,
                         nullptr);
  if (f != INVALID_HANDLE_VALUE && BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) >= 0) {
    std::vector<UCHAR> buf(1 << 16);
    DWORD n = 0;
    BOOL read = FALSE;
    ok = true;
    while (ok && (read = ReadFile(f, buf.data(), (DWORD)buf.size(), &n, nullptr)) && n)
      ok = BCryptHashData(hash, buf.data(), n, 0) >= 0;
    UCHAR digest[32];
    ok = ok && read && BCryptFinishHash(hash, digest, sizeof(digest), 0) >= 0;
    if (ok) {
      static const char kHex[] = "0123456789abcdef";
      hex->clear();
      for (UCHAR b : digest) {
        hex->push_back(kHex[b >> 4]);
        hex->push_back(kHex[b & 15]);
      }
    }
    BCryptDestroyHash(hash);
  }
  if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
  BCryptCloseAlgorithmProvider(alg, 0);
  return ok;
}

bool Exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

std::vector<std::wstring> ListDir(const std::wstring& dir) {
  std::vector<std::wstring> names;
  WIN32_FIND_DATAW fd;
  HANDLE f = FindFirstFileW((dir + L"\\*").c_str(), &fd);
  if (f == INVALID_HANDLE_VALUE) return names;
  do {
    if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..")) names.push_back(fd.cFileName);
  } while (FindNextFileW(f, &fd));
  FindClose(f);
  return names;
}

bool DeleteTree(const std::wstring& path) {
  DWORD a = GetFileAttributesW(path.c_str());
  if (a == INVALID_FILE_ATTRIBUTES) return true;
  if (a & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(path.c_str(), a & ~FILE_ATTRIBUTE_READONLY);
  if (!(a & FILE_ATTRIBUTE_DIRECTORY)) return DeleteFileW(path.c_str()) != FALSE;
  bool ok = true;
  if (!(a & FILE_ATTRIBUTE_REPARSE_POINT))
    for (const auto& n : ListDir(path)) ok = DeleteTree(path + L"\\" + n) && ok;
  return RemoveDirectoryW(path.c_str()) && ok;
}

bool CopyTree(const std::wstring& src, const std::wstring& dst) {
  DWORD a = GetFileAttributesW(src.c_str());
  if (a == INVALID_FILE_ATTRIBUTES || (a & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
  if (!(a & FILE_ATTRIBUTE_DIRECTORY)) return CopyFileW(src.c_str(), dst.c_str(), TRUE) != FALSE;
  if (!CreateDirectoryW(dst.c_str(), nullptr)) return false;
  for (const auto& n : ListDir(src))
    if (!CopyTree(src + L"\\" + n, dst + L"\\" + n)) return false;
  return true;
}

bool RunAndWait(std::wstring cmd, DWORD timeoutMs, DWORD* exitCode, std::string* err) {
  STARTUPINFOW si{sizeof(si)};
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
    *err = Win32Error("cannot start process", GetLastError());
    return false;
  }
  CloseHandle(pi.hThread);
  bool done = WaitForSingleObject(pi.hProcess, timeoutMs) == WAIT_OBJECT_0;
  if (!done) {
    TerminateProcess(pi.hProcess, 1);
    *err = "timed out";
  }
  GetExitCodeProcess(pi.hProcess, exitCode);
  CloseHandle(pi.hProcess);
  return done;
}

std::string FileProductVersion(const std::wstring& path) {
  DWORD handle = 0, size = GetFileVersionInfoSizeW(path.c_str(), &handle);
  if (!size) return "";
  std::vector<BYTE> data(size);
  if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())) return "";
  struct LangCp {
    WORD lang, cp;
  }* tr = nullptr;
  UINT len = 0;
  if (!VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&tr), &len) ||
      len < sizeof(LangCp))
    return "";
  wchar_t key[64];
  swprintf_s(key, L"\\StringFileInfo\\%04x%04x\\ProductVersion", tr->lang, tr->cp);
  wchar_t* value = nullptr;
  if (!VerQueryValueW(data.data(), key, reinterpret_cast<void**>(&value), &len) || !len) return "";
  return Utf8(value);
}

bool HasVersion(const std::wstring& exe, const std::string& version) {
  return FileProductVersion(exe).rfind(version + "+", 0) == 0;
}

bool ValidatePackage(const std::wstring& dir, const std::string& version, std::string* err) {
  for (const wchar_t* f : {L"traytray.exe", L"traytray_shell.dll", L"settings\\TrayTray.Settings.exe"})
    if (!Exists(dir + L"\\" + f)) {
      *err = "package is missing " + Utf8(f);
      return false;
    }
  if (!HasVersion(dir + L"\\traytray.exe", version)) {
    *err = "package traytray.exe is not version " + version;
    return false;
  }
  return true;
}

// ---------------------------------------------------------------- processes

// Processes whose image is one of the package's top-level items in dir (dir\<item> or below dir\<item>\).
std::vector<DWORD> ProcessesUsing(const std::wstring& dir, const std::vector<std::wstring>& items) {
  std::vector<DWORD> pids;
  std::vector<std::wstring> files, dirs;
  for (const auto& i : items) {
    files.push_back(Lower(dir + L"\\" + i));
    dirs.push_back(files.back() + L"\\");
  }
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap == INVALID_HANDLE_VALUE) return pids;
  PROCESSENTRY32W pe{sizeof(pe)};
  for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
    if (pe.th32ProcessID == GetCurrentProcessId()) continue;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
    if (!p) continue;
    wchar_t image[MAX_PATH * 2];
    DWORD n = ARRAYSIZE(image);
    if (QueryFullProcessImageNameW(p, 0, image, &n)) {
      std::wstring path = Lower(std::wstring(image, n));
      for (size_t i = 0; i < files.size(); ++i)
        if (path == files[i] || path.rfind(dirs[i], 0) == 0) {
          pids.push_back(pe.th32ProcessID);
          break;
        }
    }
    CloseHandle(p);
  }
  CloseHandle(snap);
  return pids;
}

// Waits for TrayTray processes (settings app, helper children) running from the items being replaced, then ends
// the stragglers. Other programs in the same folder are left alone.
void StopProcessesUsing(const std::wstring& dir, const std::vector<std::wstring>& items, DWORD graceMs) {
  ULONGLONG end = GetTickCount64() + graceMs;
  while (!ProcessesUsing(dir, items).empty() && GetTickCount64() < end) Sleep(250);
  for (DWORD pid : ProcessesUsing(dir, items)) {
    HANDLE p = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
    if (!p) continue;
    ULog(L"terminating pid %u (%s) still running from the install directory", pid, ProcessName(pid).c_str());
    TerminateProcess(p, 1);
    WaitForSingleObject(p, 5000);
    CloseHandle(p);
  }
}

template <class T>
struct Com {
  T* p = nullptr;
  ~Com() {
    if (p) p->Release();
  }
  T* operator->() const { return p; }
};

// From an elevated process, starts exe through the desktop's Explorer so it runs unelevated as the signed-in user.
bool ShellExecuteAsDesktopUser(const std::wstring& exe, const std::wstring& dir) {
  HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
  bool ok = false;
  {
    Com<IShellWindows> windows;
    Com<IDispatch> desktop, background, application;
    Com<IServiceProvider> provider;
    Com<IShellBrowser> browser;
    Com<IShellView> view;
    Com<IShellFolderViewDual> folderView;
    Com<IShellDispatch2> shell;
    VARIANT empty{};
    long hwnd = 0;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&windows.p))) &&
        windows->FindWindowSW(&empty, &empty, SWC_DESKTOP, &hwnd, SWFO_NEEDDISPATCH, &desktop.p) == S_OK &&
        SUCCEEDED(desktop->QueryInterface(IID_PPV_ARGS(&provider.p))) &&
        SUCCEEDED(provider->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser.p))) &&
        SUCCEEDED(browser->QueryActiveShellView(&view.p)) &&
        SUCCEEDED(view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&background.p))) &&
        SUCCEEDED(background->QueryInterface(IID_PPV_ARGS(&folderView.p))) &&
        SUCCEEDED(folderView->get_Application(&application.p)) &&
        SUCCEEDED(application->QueryInterface(IID_PPV_ARGS(&shell.p)))) {
      BSTR file = SysAllocString(exe.c_str());
      VARIANT args{}, workDir{}, verb{}, show{};
      workDir.vt = VT_BSTR;
      workDir.bstrVal = SysAllocString(dir.c_str());
      show.vt = VT_I4;
      show.lVal = SW_SHOWNORMAL;
      ok = SUCCEEDED(shell->ShellExecute(file, args, workDir, verb, show));
      SysFreeString(file);
      VariantClear(&workDir);
    }
  }
  if (SUCCEEDED(init)) CoUninitialize();
  return ok;
}

bool StartTrayTray(const std::wstring& exe) {
  std::wstring dir = exe.substr(0, exe.find_last_of(L'\\'));
  if (IsElevated()) {
    if (ShellExecuteAsDesktopUser(exe, dir)) {
      ULog(L"started %s unelevated through Explorer", exe.c_str());
      return true;
    }
    ULog(L"WARNING: could not start unelevated through Explorer; starting directly");
  }
  STARTUPINFOW si{sizeof(si)};
  PROCESS_INFORMATION pi{};
  std::wstring cmd = L"\"" + exe + L"\"";
  if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) {
    ULog(L"ERROR: cannot start %s: %u", exe.c_str(), GetLastError());
    return false;
  }
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  ULog(L"started %s (pid %u)", exe.c_str(), pi.dwProcessId);
  return true;
}

// The new controller counts as started when its window exists, it runs from exe, and it is still alive 8 s later.
bool WaitControllerHealthy(const std::wstring& exe, std::string* err) {
  ULONGLONG end = GetTickCount64() + 30000;
  DWORD pid = 0;
  while (!pid && GetTickCount64() < end) {
    if (HWND w = FindWindowW(kControllerWindowClass, nullptr)) GetWindowThreadProcessId(w, &pid);
    else Sleep(250);
  }
  if (!pid) {
    *err = "the new version did not start";
    return false;
  }
  HANDLE p = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!p) {
    *err = Win32Error("cannot open the new controller", GetLastError());
    return false;
  }
  wchar_t image[MAX_PATH * 2];
  DWORD n = ARRAYSIZE(image);
  bool ours = QueryFullProcessImageNameW(p, 0, image, &n) && Lower(std::wstring(image, n)) == Lower(exe);
  bool alive = ours && WaitForSingleObject(p, 8000) == WAIT_TIMEOUT && FindWindowW(kControllerWindowClass, nullptr);
  CloseHandle(p);
  if (!ours) *err = "a different TrayTray started";
  else if (!alive) *err = "the new version exited during startup";
  return alive;
}

// Replaces the top-level items of an installation with those of a staged package, keeping the old ones as
// "<name>.tt-old" until Commit() or Rollback().
class Swap {
 public:
  Swap(std::wstring target, std::wstring staging) : target_(std::move(target)), staging_(std::move(staging)) {}

  bool Apply(std::string* err) {
    auto names = ListDir(staging_);
    if (names.empty()) {
      *err = "the staged package is empty";
      return false;
    }
    for (const auto& n : names) {
      std::wstring cur = target_ + L"\\" + n, old = cur + L".tt-old";
      DeleteTree(old);
      Item item{n, false};
      if (Exists(cur)) {
        if (!MoveFileExW(cur.c_str(), old.c_str(), 0)) {
          *err = Win32Error(("cannot replace " + Utf8(n)).c_str(), GetLastError());
          return false;
        }
        item.hadOld = true;
      }
      items_.push_back(item);
      if (!CopyTree(staging_ + L"\\" + n, cur)) {
        *err = Win32Error(("cannot install " + Utf8(n)).c_str(), GetLastError());
        return false;
      }
    }
    ULog(L"installed %zu item(s) into %s", items_.size(), target_.c_str());
    return true;
  }

  void Rollback() {
    for (auto it = items_.rbegin(); it != items_.rend(); ++it) {
      std::wstring cur = target_ + L"\\" + it->name;
      DeleteTree(cur);
      if (it->hadOld && !MoveFileExW((cur + L".tt-old").c_str(), cur.c_str(), 0))
        ULog(L"ERROR: cannot restore %s: %u", cur.c_str(), GetLastError());
    }
    ULog(L"rolled back %zu item(s)", items_.size());
    items_.clear();
  }

  void Commit() {
    for (const auto& i : items_) {
      std::wstring old = target_ + L"\\" + i.name + L".tt-old";
      if (!i.hadOld || DeleteTree(old)) continue;
      // The elevated helper runs from the old traytray.exe, so that one can only go at the next restart.
      if (IsElevated() && MoveFileExW(old.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT)) continue;
      ULog(L"could not remove %s.tt-old; it is removed later", i.name.c_str());
    }
    items_.clear();
  }

 private:
  struct Item {
    std::wstring name;
    bool hadOld;
  };
  std::wstring target_, staging_;
  std::vector<Item> items_;
};

void WriteResult(const std::wstring& path, const char* result, const std::string& from, const std::string& to,
                 const std::string& detail) {
  json::Value v = json::Value::MakeObject();
  v["result"] = result;
  v["from"] = from;
  v["to"] = to;
  v["detail"] = detail;
  if (!path.empty()) WriteFileAtomic(path, v.Dump());
  ULog(L"result %S: %S -> %S %s", result, from.c_str(), to.c_str(), Wide(detail).c_str());
}

std::wstring ArgAfter(int argc, wchar_t** argv, const wchar_t* flag) {
  for (int i = 2; i < argc - 1; ++i)
    if (_wcsicmp(argv[i], flag) == 0) return argv[i + 1];
  return L"";
}

// bsdtar refuses absolute paths and ".." entries by default.
bool ExtractPackage(const std::wstring& zip, const std::wstring& dir, const std::string& version, const char** code,
                    std::string* err) {
  wchar_t sys[MAX_PATH];
  GetSystemDirectoryW(sys, MAX_PATH);
  DWORD exit = 1;
  *code = "extract";
  if (!CreateDirectoryW(dir.c_str(), nullptr) ||
      !RunAndWait(Format(L"\"%s\\tar.exe\" -xf \"%s\" -C \"%s\"", sys, zip.c_str(), dir.c_str()), 180000, &exit, err))
    return false;
  if (exit != 0) {
    *err = "tar.exe exit code " + std::to_string(exit);
    return false;
  }
  *code = "badPackage";
  return ValidatePackage(dir, version, err);
}

std::wstring HelperEventName(DWORD helperPid, const wchar_t* what) {
  return Format(L"Local\\TrayTray.Update.%u.%s", helperPid, what);
}

// Elevated helper exit codes, reported by the unelevated updater.
enum HelperExit : DWORD {
  H_OK = 0, H_USAGE = 20, H_CHECKSUM, H_EXTRACT, H_PACKAGE, H_SWAP, H_NOT_EXITED, H_ROLLED_BACK
};

std::string HelperFailure(DWORD code) {
  switch (code) {
    case H_CHECKSUM: return "the package did not match its checksum";
    case H_EXTRACT: return "the package could not be extracted";
    case H_PACKAGE: return "the package is incomplete";
    case H_SWAP: return "the files could not be replaced";
    case H_NOT_EXITED: return "TrayTray did not exit";
    default: return "the elevated update helper failed (" + std::to_string(code) + ")";
  }
}

bool WaitPidExit(DWORD pid, DWORD ms) {
  HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid);
  if (!p) return true;
  bool exited = WaitForSingleObject(p, ms) == WAIT_OBJECT_0;
  CloseHandle(p);
  return exited;
}

}  // namespace

// ---------------------------------------------------------------- child modes

int UpdateCheckMain() {
  std::string body, err;
  Sink sink = [&](const char* d, DWORD n) {
    if (body.size() + n > (1u << 20)) return false;
    body.append(d, n);
    return true;
  };
  if (!HttpGet(ApiUrl(), L"application/vnd.github+json", sink, nullptr, &err)) return EmitError("network", err);
  update::Release r;
  if (!update::ParseRelease(body, AssetPrefix(), &r, &err)) return EmitError("noRelease", err);
  update::Version current, latest;
  update::ParseVersion(TT_VERSION, &current);
  update::ParseVersion(r.version, &latest);
  json::Value v = json::Value::MakeObject();
  v["ok"] = true;
  v["latest"] = r.version;
  v["available"] = update::Compare(latest, current) > 0;
  v["notesUrl"] = r.notesUrl;
  v["zipUrl"] = r.zipUrl;
  v["sumsUrl"] = r.sumsUrl;
  ULog(L"check: current %S, latest %S", TT_VERSION, r.version.c_str());
  Emit(v);
  return 0;
}

int UpdateDownloadMain(int argc, wchar_t** argv) {
  if (argc < 5) return EmitError("failed", "usage: --update-download <version> <zipUrl> <sumsUrl>");
  std::string version = Utf8(argv[2]), zipUrl = Utf8(argv[3]), sumsUrl = Utf8(argv[4]), prefix = AssetPrefix();
  update::Version v;
  if (!update::ParseVersion(version, &v) || !v.pre.empty() || version[0] == 'v' || zipUrl.rfind(prefix, 0) ||
      sumsUrl.rfind(prefix, 0))
    return EmitError("failed", "invalid download request");
  std::wstring dir = UpdateDir() + L"\\" + Wide(version);
  DeleteTree(dir);
  if (!CreateDirectoryW(dir.c_str(), nullptr)) return EmitError("failed", Win32Error("cannot create staging", GetLastError()));

  std::string sums, err, expected, actual;
  Sink sumsSink = [&](const char* d, DWORD n) {
    if (sums.size() + n > (64u << 10)) return false;
    sums.append(d, n);
    return true;
  };
  if (!HttpGet(sumsUrl, L"*/*", sumsSink, nullptr, &err)) return EmitError("network", err);
  std::string zipName = "TrayTray-" + version + "-win-x64.zip";
  if (!update::FindChecksum(sums, zipName, &expected)) return EmitError("checksum", "SHA256SUMS.txt has no entry for " + zipName);

  std::wstring zip = dir + L"\\" + Wide(zipName);
  HANDLE f = CreateFileW(zip.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) return EmitError("failed", Win32Error("cannot create the download file", GetLastError()));
  uint64_t written = 0;
  int lastPercent = -1;
  Sink fileSink = [&](const char* d, DWORD n) {
    DWORD w = 0;
    written += n;
    return written <= kMaxPackageBytes && WriteFile(f, d, n, &w, nullptr) && w == n;
  };
  Progress progress = [&](uint64_t done, uint64_t total) {
    if (!total) return;
    int percent = (int)(done * 100 / total);
    if (percent == lastPercent) return;
    lastPercent = percent;
    json::Value p = json::Value::MakeObject();
    p["progress"] = percent;
    Emit(p);
  };
  bool downloaded = HttpGet(zipUrl, L"application/octet-stream", fileSink, progress, &err);
  CloseHandle(f);
  if (!downloaded) return EmitError("network", err);
  if (!Sha256File(zip, &actual) || actual != expected) return EmitError("checksum", "SHA-256 mismatch for " + zipName);

  std::wstring files = dir + L"\\files";
  const char* code = "";
  if (!ExtractPackage(zip, files, version, &code, &err)) return EmitError(code, err);

  json::Value done = json::Value::MakeObject();
  done["ok"] = true;
  done["staging"] = Utf8(files);
  done["zip"] = Utf8(zip);
  done["sha256"] = expected;
  ULog(L"download: %S verified and staged in %s", version.c_str(), files.c_str());
  Emit(done);
  return 0;
}

// ---------------------------------------------------------------- elevated helper

// Runs elevated from the installed traytray.exe when the install directory is not writable. It trusts nothing in the
// user's profile: it copies the ZIP into an administrators-only directory inside the installation, verifies the
// SHA-256 again, extracts and swaps there, and never writes outside the installation. The unelevated updater starts
// the new version and tells it, through events, whether to commit or roll back.
int UpdateSwapMain(int argc, wchar_t** argv) {
  g_quiet = IsElevated();
  std::wstring target = ArgAfter(argc, argv, L"--target"), zip = ArgAfter(argc, argv, L"--zip");
  std::string sha = Utf8(ArgAfter(argc, argv, L"--sha256")), version = Utf8(ArgAfter(argc, argv, L"--version"));
  DWORD controller = wcstoul(ArgAfter(argc, argv, L"--wait").c_str(), nullptr, 10);
  update::Version v;
  if (target.empty() || zip.empty() || sha.size() != 64 || !update::ParseVersion(version, &v) || !v.pre.empty())
    return H_USAGE;
  DWORD self = GetCurrentProcessId();
  HANDLE swapped = CreateSharedEvent(HelperEventName(self, L"Swapped").c_str(), true);
  HANDLE failed = CreateSharedEvent(HelperEventName(self, L"Failed").c_str(), true);
  HANDLE commit = CreateSharedEvent(HelperEventName(self, L"Commit").c_str(), true);
  HANDLE rollback = CreateSharedEvent(HelperEventName(self, L"Rollback").c_str(), true);
  HANDLE cancel = CreateSharedEvent(HelperEventName(self, L"Cancel").c_str(), true);
  if (!swapped || !failed || !commit || !rollback || !cancel) return H_USAGE;

  std::wstring staging = target + Format(L"\\.tt-staging-%u", self);
  auto done = [&](DWORD code) {
    DeleteTree(staging);
    if (code != H_OK && code != H_ROLLED_BACK) SetEvent(failed);
    return (int)code;
  };
  DeleteTree(staging);
  SECURITY_ATTRIBUTES sa{sizeof(sa)};
  PSECURITY_DESCRIPTOR sd = nullptr;
  if (IsElevated() &&
      ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;OICI;FA;;;BA)(A;OICI;FA;;;SY)", SDDL_REVISION_1, &sd,
                                                           nullptr))
    sa.lpSecurityDescriptor = sd;
  BOOL created = CreateDirectoryW(staging.c_str(), sa.lpSecurityDescriptor ? &sa : nullptr);
  if (sd) LocalFree(sd);
  if (!created) return done(H_SWAP);

  std::wstring localZip = staging + L"\\package.zip", files = staging + L"\\files";
  std::string actual, err;
  const char* code = "";
  std::string want = Utf8(Lower(Wide(sha)));
  if (!CopyFileW(zip.c_str(), localZip.c_str(), FALSE) || !Sha256File(localZip, &actual) || actual != want)
    return done(H_CHECKSUM);
  if (!ExtractPackage(localZip, files, version, &code, &err)) return done(strcmp(code, "extract") ? H_PACKAGE : H_EXTRACT);
  // The controller cancels us if it cannot start the unelevated updater; it then keeps running.
  HANDLE controllerProcess = OpenProcess(SYNCHRONIZE, FALSE, controller);
  HANDLE exitOrCancel[] = {cancel, controllerProcess};
  DWORD exited = controllerProcess ? WaitForMultipleObjects(2, exitOrCancel, FALSE, 30000) : WAIT_OBJECT_0 + 1;
  if (controllerProcess) CloseHandle(controllerProcess);
  if (exited != WAIT_OBJECT_0 + 1 || WaitForSingleObject(cancel, 0) == WAIT_OBJECT_0) return done(H_NOT_EXITED);

  auto items = ListDir(files);
  StopProcessesUsing(target, items, 15000);
  Swap swap(target, files);
  if (!swap.Apply(&err)) {
    swap.Rollback();
    return done(H_SWAP);
  }
  SetEvent(swapped);
  HANDLE decision[] = {commit, rollback};
  DWORD w = WaitForMultipleObjects(2, decision, FALSE, 5 * 60 * 1000);
  if (w == WAIT_OBJECT_0 + 1) {
    StopProcessesUsing(target, items, 3000);
    swap.Rollback();
    return done(H_ROLLED_BACK);
  }
  // On commit drop the old files; without an answer keep the new ones and leave *.tt-old for later cleanup.
  if (w == WAIT_OBJECT_0) swap.Commit();
  return done(H_OK);
}

// ---------------------------------------------------------------- updater process

int ApplyUpdateMain(int argc, wchar_t** argv) {
  std::wstring target = ArgAfter(argc, argv, L"--target"), staging = ArgAfter(argc, argv, L"--staging");
  std::wstring resultPath = ArgAfter(argc, argv, L"--result");
  std::string version = Utf8(ArgAfter(argc, argv, L"--version")), from = Utf8(ArgAfter(argc, argv, L"--from"));
  DWORD pid = wcstoul(ArgAfter(argc, argv, L"--wait").c_str(), nullptr, 10);
  DWORD helperPid = wcstoul(ArgAfter(argc, argv, L"--helper").c_str(), nullptr, 10);
  if (target.empty() || version.empty() || staging.empty()) return 2;
  std::wstring exe = target + L"\\traytray.exe";
  ULog(L"updater: %S -> %S in %s (elevated=%d, helper=%u)", from.c_str(), version.c_str(), target.c_str(), IsElevated(),
       helperPid);

  std::wstring stagingRoot = staging.substr(0, staging.find_last_of(L'\\'));
  auto items = ListDir(staging);
  auto finish = [&](const char* result, const std::string& detail) {
    WriteResult(resultPath, result, from, version, detail);
    StartTrayTray(exe);
    DeleteTree(stagingRoot);
    return strcmp(result, "updated") == 0 ? 0 : 1;
  };

  if (helperPid) {
    // The elevated helper replaces the files; this process starts and checks the new version.
    HANDLE helper = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, helperPid);
    HANDLE swapped = nullptr, failed = nullptr, commit = nullptr, rollback = nullptr;
    for (ULONGLONG end = GetTickCount64() + 15000; helper && GetTickCount64() < end; Sleep(100)) {
      const DWORD access = SYNCHRONIZE | EVENT_MODIFY_STATE;
      if (!swapped) swapped = OpenEventW(access, FALSE, HelperEventName(helperPid, L"Swapped").c_str());
      if (!failed) failed = OpenEventW(access, FALSE, HelperEventName(helperPid, L"Failed").c_str());
      if (!commit) commit = OpenEventW(access, FALSE, HelperEventName(helperPid, L"Commit").c_str());
      if (!rollback) rollback = OpenEventW(access, FALSE, HelperEventName(helperPid, L"Rollback").c_str());
      if ((swapped && failed && commit && rollback) || WaitForSingleObject(helper, 0) == WAIT_OBJECT_0) break;
    }
    auto close = [&] {
      for (HANDLE h : {helper, swapped, failed, commit, rollback})
        if (h) CloseHandle(h);
    };
    if (!WaitPidExit(pid, 30000)) {
      close();
      WriteResult(resultPath, "failed", from, version, "TrayTray did not exit");
      return 1;
    }
    if (!helper || !swapped || !failed || !commit || !rollback) {
      close();
      return finish("failed", "the elevated update helper did not start");
    }
    HANDLE waits[] = {swapped, failed, helper};
    if (WaitForMultipleObjects(3, waits, FALSE, 10 * 60 * 1000) != WAIT_OBJECT_0) {
      WaitForSingleObject(helper, 10000);
      DWORD code = 0;
      GetExitCodeProcess(helper, &code);
      close();
      return finish("failed", HelperFailure(code));
    }
    std::string err;
    WriteResult(resultPath, "updated", from, version, "");
    bool healthy = StartTrayTray(exe) && WaitControllerHealthy(exe, &err);
    if (!healthy) StopProcessesUsing(target, items, 3000);
    SetEvent(healthy ? commit : rollback);
    WaitForSingleObject(helper, 60000);
    close();
    if (healthy) {
      DeleteTree(stagingRoot);
      ULog(L"update to %S complete", version.c_str());
      return 0;
    }
    if (err.empty()) err = "the new version could not be started";
    ULog(L"new version unhealthy (%s); rolled back by the helper", Wide(err).c_str());
    return finish("rolledBack", err);
  }

  if (!WaitPidExit(pid, 30000)) {
    WriteResult(resultPath, "failed", from, version, "TrayTray did not exit");
    return 1;
  }
  StopProcessesUsing(target, items, 15000);

  std::string err;
  Swap swap(target, staging);
  if (!swap.Apply(&err)) {
    swap.Rollback();
    return finish("failed", err);
  }
  WriteResult(resultPath, "updated", from, version, "");
  if (StartTrayTray(exe) && WaitControllerHealthy(exe, &err)) {
    swap.Commit();
    DeleteTree(stagingRoot);
    ULog(L"update to %S complete", version.c_str());
    return 0;
  }
  if (err.empty()) err = "the new version could not be started";
  ULog(L"new version unhealthy (%s); rolling back", Wide(err).c_str());
  StopProcessesUsing(target, items, 3000);
  swap.Rollback();
  return finish("rolledBack", err);
}

// ---------------------------------------------------------------- controller side

namespace {

struct ChildJob {
  HWND wnd;
  UINT msg;
  WPARAM tag;
  std::wstring cmd;
};

DWORD WINAPI ChildThread(LPVOID param) {
  std::unique_ptr<ChildJob> job(static_cast<ChildJob*>(param));
  SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
  HANDLE rd = nullptr, wr = nullptr;
  if (CreatePipe(&rd, &wr, &sa, 1 << 16)) {
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    PROCESS_INFORMATION pi{};
    BOOL started = CreateProcessW(nullptr, job->cmd.data(), nullptr, nullptr, TRUE,
                                  CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, nullptr, nullptr, &si, &pi);
    CloseHandle(wr);
    if (started) {
      CloseHandle(pi.hThread);
      std::string pending;
      char chunk[4096];
      DWORD n = 0;
      while (ReadFile(rd, chunk, sizeof(chunk), &n, nullptr) && n) {
        pending.append(chunk, n);
        for (size_t nl; (nl = pending.find('\n')) != std::string::npos;) {
          auto* line = new std::string(pending.substr(0, nl));
          pending.erase(0, nl + 1);
          if (!PostMessageW(job->wnd, job->msg, job->tag, (LPARAM)line)) delete line;
        }
      }
      WaitForSingleObject(pi.hProcess, 5000);
      CloseHandle(pi.hProcess);
    } else {
      ULog(L"cannot start update child: %u", GetLastError());
    }
    CloseHandle(rd);
  }
  PostMessageW(job->wnd, job->msg, job->tag, 0);
  return 0;
}

}  // namespace

void RunUpdateChild(HWND wnd, UINT msg, WPARAM tag, const std::wstring& args) {
  auto* job = new ChildJob{wnd, msg, tag, L"\"" + ExePath() + L"\" " + args};
  HANDLE h = CreateThread(nullptr, 0, ChildThread, job, 0, nullptr);
  if (h) {
    CloseHandle(h);
  } else {
    delete job;
    PostMessageW(wnd, msg, tag, 0);
  }
}

bool InstallDirWritable() {
  std::wstring probe = ExeDir() + Format(L"\\.tt-write-%u.tmp", GetCurrentProcessId());
  HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                         FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  CloseHandle(h);
  return true;
}

bool LaunchUpdater(const UpdaterLaunch& l, std::string* code, std::string* detail) {
  *code = "failed";
  DWORD helperPid = 0;
  HANDLE helper = nullptr;
  wchar_t test[8] = {};
  bool testHelper = GetEnvironmentVariableW(L"TRAYTRAY_UPDATE_TEST_HELPER", test, ARRAYSIZE(test)) && !wcscmp(test, L"1");
  if (testHelper || !InstallDirWritable()) {
    // The elevated part runs from the installed (administrator-protected) executable, not from the user's profile.
    std::wstring args = Format(L"--update-swap --target \"%s\" --zip \"%s\" --sha256 %S --version %S --wait %u",
                               ExeDir().c_str(), l.zip.c_str(), l.sha256.c_str(), l.version.c_str(),
                               GetCurrentProcessId());
    SHELLEXECUTEINFOW sei{sizeof(sei)};
    sei.fMask = SEE_MASK_NOASYNC | SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = testHelper ? L"open" : L"runas";
    std::wstring exe = ExePath();
    sei.lpFile = exe.c_str();
    sei.lpParameters = args.c_str();
    sei.nShow = SW_HIDE;
    ULog(L"starting update helper%s: %s %s", testHelper ? L" (test, unelevated)" : L" (elevated)", exe.c_str(),
         args.c_str());
    if (!ShellExecuteExW(&sei)) {
      DWORD e = GetLastError();
      if (e == ERROR_CANCELLED) *code = "elevationCancelled";
      *detail = Win32Error("cannot start the update helper", e);
      return false;
    }
    helperPid = sei.hProcess ? GetProcessId(sei.hProcess) : 0;
    helper = sei.hProcess;
    if (!helperPid) {
      *detail = "cannot identify the update helper";
      return false;
    }
  }
  // If the updater cannot start, cancel the helper and wait for it, so a retry never runs two helpers at once.
  auto abort = [&](std::string why) {
    *detail = std::move(why);
    if (helper) {
      for (ULONGLONG end = GetTickCount64() + 30000; GetTickCount64() < end;) {
        if (HANDLE cancel = OpenEventW(EVENT_MODIFY_STATE, FALSE, HelperEventName(helperPid, L"Cancel").c_str())) {
          SetEvent(cancel);
          CloseHandle(cancel);
          break;
        }
        if (WaitForSingleObject(helper, 100) == WAIT_OBJECT_0) break;
      }
      WaitForSingleObject(helper, 120000);
      CloseHandle(helper);
    }
    return false;
  };
  std::wstring copy = UpdateDir() + Format(L"\\updater-%u.exe", GetCurrentProcessId());
  if (!CopyFileW(ExePath().c_str(), copy.c_str(), FALSE))
    return abort(Win32Error("cannot prepare the updater", GetLastError()));
  std::wstring cmd = Format(
      L"\"%s\" --apply-update --target \"%s\" --wait %u --version %S --from %S --result \"%s\" --staging \"%s\"",
      copy.c_str(), ExeDir().c_str(), GetCurrentProcessId(), l.version.c_str(), TT_VERSION, ResultPath().c_str(),
      l.staging.c_str());
  if (helperPid) cmd += Format(L" --helper %u", helperPid);
  ULog(L"starting updater: %s", cmd.c_str());
  STARTUPINFOW si{sizeof(si)};
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(copy.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
    DWORD e = GetLastError();
    DeleteFileW(copy.c_str());
    return abort(Win32Error("cannot start the updater", e));
  }
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  if (helper) CloseHandle(helper);
  return true;
}

bool TakeUpdateResult(json::Value* out) {
  std::wstring path = ResultPath();
  std::string data;
  if (!ReadFileBytes(path, &data, 64u << 10)) return false;
  DeleteFileW(path.c_str());
  return json::Parse(data, out) && out->IsObject();
}

void CleanupUpdateFiles() {
  std::wstring dir = UpdateDir();
  for (const auto& n : ListDir(dir))
    if (n != L"result.json") DeleteTree(dir + L"\\" + n);
  // Leftovers in the installation (only removable when it is writable; otherwise the next update removes them).
  std::wstring exeDir = ExeDir();
  for (const auto& n : ListDir(exeDir)) {
    std::wstring lower = Lower(n);
    if ((lower.size() > 7 && lower.compare(lower.size() - 7, 7, L".tt-old") == 0) || lower.rfind(L".tt-staging-", 0) == 0)
      DeleteTree(exeDir + L"\\" + n);
  }
}

}  // namespace tt
