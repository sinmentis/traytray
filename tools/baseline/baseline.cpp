// traytray-baseline.exe — samples shell process resource usage, writes CSV + Markdown summary.
//   traytray-baseline [--minutes N=10] [--interval S=1] [--label stock] [--out DIR]
//                     [--procs a.exe,b.exe,...]
//   traytray-baseline --summarize <csv> [--exclude 295-330,600-620]   (re-summarize, seconds since start)
// CPU% is normalized to the whole machine (100% = all logical CPUs busy), like Task Manager.
#include "../../src/common/tt_common.h"

#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cstdio>
#include <share.h>
#include <map>
#include <set>

using namespace tt;

namespace {

struct Row {
  double t;  // seconds since start
  std::wstring name;
  DWORD pid;
  double cpu;  // <0 = n/a (first sample of a process)
  double wsMB, privMB;
  DWORD handles, gdi, user;
};

struct Tracked {
  HANDLE h = nullptr;
  ULONGLONG lastCpu = 0;  // 100 ns
  bool primed = false;
};

ULONGLONG Ft(const FILETIME& f) { return (ULONGLONG(f.dwHighDateTime) << 32) | f.dwLowDateTime; }

std::wstring Lower(std::wstring s) {
  for (auto& c : s) c = (wchar_t)towlower(c);
  return s;
}

std::wstring RegStr(HKEY root, const wchar_t* key, const wchar_t* val) {
  wchar_t buf[256];
  DWORD size = sizeof(buf);
  if (RegGetValueW(root, key, val, RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS) return L"?";
  return buf;
}

DWORD RegDword(HKEY root, const wchar_t* key, const wchar_t* val) {
  DWORD v = 0, size = sizeof(v);
  RegGetValueW(root, key, val, RRF_RT_REG_DWORD, nullptr, &v, &size);
  return v;
}

BOOL CALLBACK MonEnum(HMONITOR m, HDC, LPRECT, LPARAM lp) {
  MONITORINFOEXW mi{};
  mi.cbSize = sizeof(mi);
  GetMonitorInfoW(m, &mi);
  auto* s = reinterpret_cast<std::wstring*>(lp);
  *s += Format(L"%s %ldx%ld at (%ld,%ld)%s; ", mi.szDevice, mi.rcMonitor.right - mi.rcMonitor.left,
               mi.rcMonitor.bottom - mi.rcMonitor.top, mi.rcMonitor.left, mi.rcMonitor.top,
               (mi.dwFlags & MONITORINFOF_PRIMARY) ? L" primary" : L"");
  return TRUE;
}

double Percentile(std::vector<double> v, double p) {
  if (v.empty()) return 0;
  std::sort(v.begin(), v.end());
  size_t idx = (size_t)std::min<double>(double(v.size() - 1), p * (v.size() - 1) + 0.5);
  return v[idx];
}

using Window = std::pair<double, double>;

int WriteSummary(const std::wstring& base, const std::wstring& title, const std::vector<Row>& all,
                 const std::vector<Window>& excl, const std::wstring& excludeNote) {
  std::vector<Row> rows;
  for (const auto& r : all) {
    bool skip = false;
    for (const auto& w : excl) skip = skip || (r.t >= w.first && r.t <= w.second);
    if (!skip) rows.push_back(r);
  }
  // Aggregate per process name per sample (sum over instances).
  std::map<std::wstring, std::map<double, Row>> perName;
  std::map<std::wstring, std::set<DWORD>> pidsByName;
  for (const auto& r : rows) {
    auto& slot = perName[r.name][r.t];
    pidsByName[r.name].insert(r.pid);
    if (slot.name.empty()) {
      slot = r;
      if (slot.cpu < 0) slot.cpu = 0;
    } else {
      slot.cpu += std::max(0.0, r.cpu);
      slot.wsMB += r.wsMB;
      slot.privMB += r.privMB;
      slot.handles += r.handles;
      slot.gdi += r.gdi;
      slot.user += r.user;
    }
  }

  std::set<double> ts;
  for (const auto& r : rows)
    if (r.name == L"_system") ts.insert(r.t);
  double spanMin = ts.size() > 1 ? (*ts.rbegin() - *ts.begin()) / 60 : 0;
  SYSTEM_INFO si;
  GetSystemInfo(&si);

  FILE* md = nullptr;
  _wfopen_s(&md, (base + L".md").c_str(), L"w");
  if (!md) return 1;
  const wchar_t* cv = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
  std::wstring mons;
  EnumDisplayMonitors(nullptr, nullptr, MonEnum, reinterpret_cast<LPARAM>(&mons));
  MEMORYSTATUSEX ms{sizeof(ms)};
  GlobalMemoryStatusEx(&ms);
  fwprintf(md, L"# Shell resource baseline: %s\n\n", title.c_str());
  fwprintf(md, L"- OS: build %s.%u (%s), %s\n", RegStr(HKEY_LOCAL_MACHINE, cv, L"CurrentBuild").c_str(),
           RegDword(HKEY_LOCAL_MACHINE, cv, L"UBR"),
           RegStr(HKEY_LOCAL_MACHINE, cv, L"DisplayVersion").c_str(),
           RegStr(HKEY_LOCAL_MACHINE, cv, L"BuildLabEx").c_str());
  fwprintf(md, L"- CPU: %s, %u logical; RAM %.1f GB\n",
           RegStr(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                  L"ProcessorNameString").c_str(),
           si.dwNumberOfProcessors, ms.ullTotalPhys / 1073741824.0);
  fwprintf(md, L"- Monitors: %s\n", mons.c_str());
  fwprintf(md, L"- Sampling: %zu samples over %.1f min. CPU%% = share of whole machine "
               L"(%u logical CPUs); per-name values are summed over instances.\n",
           ts.size(), spanMin, si.dwNumberOfProcessors);
  if (!excludeNote.empty()) fwprintf(md, L"- Excluded: %s\n", excludeNote.c_str());
  fwprintf(md, L"- Raw CSV: `%s.csv` (not committed)\n\n", base.c_str());
  fwprintf(md, L"| process | pids | CPU%% avg | CPU%% p95 | CPU%% max | WS MB avg (min-max) | "
               L"Private MB first->last (max) | handles first->last (max) | GDI first->last (max) | "
               L"USER first->last (max) |\n|---|---|---|---|---|---|---|---|---|---|\n");
  for (auto& [name, byT] : perName) {
    std::vector<double> cpu, ws, priv;
    double hMax = 0, gMax = 0, uMax = 0, wMin = 1e18, wMax = 0, pMax = 0;
    for (auto& [t, r] : byT) {
      cpu.push_back(r.cpu);
      ws.push_back(r.wsMB);
      priv.push_back(r.privMB);
      hMax = std::max(hMax, (double)r.handles);
      gMax = std::max(gMax, (double)r.gdi);
      uMax = std::max(uMax, (double)r.user);
      wMin = std::min(wMin, r.wsMB);
      wMax = std::max(wMax, r.wsMB);
      pMax = std::max(pMax, r.privMB);
    }
    double cpuAvg = 0, wsAvg = 0;
    for (double v : cpu) cpuAvg += v;
    for (double v : ws) wsAvg += v;
    cpuAvg /= cpu.size();
    wsAvg /= ws.size();
    const Row& f = byT.begin()->second;
    const Row& l = byT.rbegin()->second;
    if (name == L"_system") {
      fwprintf(md, L"| _system (all processes) | - | %.2f | %.2f | %.2f | - | - | - | - | - |\n",
               cpuAvg, Percentile(cpu, 0.95), Percentile(cpu, 1.0));
      continue;
    }
    fwprintf(md,
             L"| %s | %zu | %.3f | %.3f | %.3f | %.1f (%.1f-%.1f) | %.1f->%.1f (%.1f) | %u->%u (%.0f) | "
             L"%u->%u (%.0f) | %u->%u (%.0f) |\n",
             name.c_str(), pidsByName[name].size(), cpuAvg, Percentile(cpu, 0.95),
             Percentile(cpu, 1.0), wsAvg, wMin, wMax, f.privMB, l.privMB, pMax, f.handles, l.handles,
             hMax, f.gdi, l.gdi, gMax, f.user, l.user, uMax);
  }
  fclose(md);
  wprintf(L"summary: %s.md\n", base.c_str());
  wprintf(L"summary: %s.md\n", base.c_str());
  return 0;
}

std::vector<std::wstring> SplitCsv(const std::wstring& line) {
  std::vector<std::wstring> out;
  size_t s = 0;
  for (;;) {
    size_t e = line.find(L',', s);
    out.push_back(line.substr(s, e == std::wstring::npos ? std::wstring::npos : e - s));
    if (e == std::wstring::npos) break;
    s = e + 1;
  }
  return out;
}

// Re-summarizes an existing CSV, e.g. to exclude windows disturbed by other activity.
int SummarizeCsv(const std::wstring& csvPath, const std::wstring& excludeSpec) {
  FILE* f = _wfsopen(csvPath.c_str(), L"r", _SH_DENYNO);
  if (!f) {
    fwprintf(stderr, L"cannot read %s\n", csvPath.c_str());
    return 1;
  }
  std::vector<Row> rows;
  wchar_t buf[1024];
  fgetws(buf, ARRAYSIZE(buf), f);  // header
  double firstT = -1;
  while (fgetws(buf, ARRAYSIZE(buf), f)) {
    std::wstring line = buf;
    while (!line.empty() && (line.back() == L'\n' || line.back() == L'\r')) line.pop_back();
    auto c = SplitCsv(line);
    if (c.size() < 9) continue;
    Row r{_wtof(c[0].c_str()), c[1], (DWORD)wcstoul(c[2].c_str(), nullptr, 10),
          c[3].empty() ? -1 : _wtof(c[3].c_str()), _wtof(c[4].c_str()), _wtof(c[5].c_str()),
          (DWORD)wcstoul(c[6].c_str(), nullptr, 10), (DWORD)wcstoul(c[7].c_str(), nullptr, 10),
          (DWORD)wcstoul(c[8].c_str(), nullptr, 10)};
    if (firstT < 0) firstT = r.t;
    if (r.t == firstT) continue;  // priming sample (no CPU delta), as in capture mode
    rows.push_back(r);
  }
  fclose(f);
  std::vector<Window> excl;
  for (const auto& w : SplitCsv(excludeSpec)) {
    size_t dash = w.find(L'-');
    if (dash != std::wstring::npos)
      excl.push_back({_wtof(w.substr(0, dash).c_str()), _wtof(w.substr(dash + 1).c_str())});
  }
  std::wstring base = csvPath.substr(0, csvPath.size() - 4);
  std::wstring title = base.substr(base.find_last_of(L'\\') + 1);
  std::wstring note;
  for (const auto& w : excl) note += Format(L"t=%.0f-%.0f s; ", w.first, w.second);
  return WriteSummary(base, title, rows, excl, note);
}

}  // namespace
int wmain(int argc, wchar_t** argv) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);  // real monitor pixels
  if (argc >= 3 && !_wcsicmp(argv[1], L"--summarize"))
    return SummarizeCsv(argv[2], argc >= 5 && !_wcsicmp(argv[3], L"--exclude") ? argv[4] : L"");
  double minutes = 10, interval = 1;
  std::wstring label = L"stock", outDir;
  std::wstring procList =
      L"explorer.exe,ShellHost.exe,StartMenuExperienceHost.exe,ShellExperienceHost.exe,"
      L"SearchHost.exe,TextInputHost.exe,sihost.exe,dwm.exe,traytray-baseline.exe";
  for (int i = 1; i < argc - 1; ++i) {
    if (!_wcsicmp(argv[i], L"--minutes")) minutes = _wtof(argv[++i]);
    else if (!_wcsicmp(argv[i], L"--interval")) interval = _wtof(argv[++i]);
    else if (!_wcsicmp(argv[i], L"--label")) label = argv[++i];
    else if (!_wcsicmp(argv[i], L"--out")) outDir = argv[++i];
    else if (!_wcsicmp(argv[i], L"--procs")) procList = argv[++i];
  }
  if (outDir.empty()) outDir = SubDir(L"baseline");
  CreateDirectoryW(outDir.c_str(), nullptr);

  std::vector<std::wstring> procs;  // lower-case
  for (size_t s = 0; s <= procList.size();) {
    size_t e = procList.find(L',', s);
    if (e == std::wstring::npos) e = procList.size();
    if (e > s) procs.push_back(Lower(procList.substr(s, e - s)));
    s = e + 1;
  }

  SYSTEM_INFO si;
  GetSystemInfo(&si);
  const double ncpu = si.dwNumberOfProcessors;
  DWORD mySession = 0;
  ProcessIdToSessionId(GetCurrentProcessId(), &mySession);

  std::wstring stamp = Stamp();
  std::wstring base = outDir + L"\\baseline-" + label + L"-" + stamp;
  FILE* csv = _wfsopen((base + L".csv").c_str(), L"w", _SH_DENYWR);  // readable while sampling
  if (!csv) {
    fwprintf(stderr, L"cannot write %s.csv\n", base.c_str());
    return 1;
  }
  fwprintf(csv, L"t_s,process,pid,cpu_pct,working_set_mb,private_mb,handles,gdi,user\n");

  std::map<std::pair<DWORD, ULONGLONG>, Tracked> tracked;  // (pid, creation time)
  std::vector<Row> rows;
  LARGE_INTEGER freq, t0, prevT;
  QueryPerformanceFrequency(&freq);
  QueryPerformanceCounter(&t0);
  prevT = t0;
  FILETIME sIdle, sK, sU;
  GetSystemTimes(&sIdle, &sK, &sU);
  ULONGLONG prevIdle = Ft(sIdle), prevBusy = Ft(sK) + Ft(sU);

  int samples = (int)(minutes * 60 / interval + 0.5);
  wprintf(L"sampling %zu process names every %.1f s for %.1f min -> %s.csv\n", procs.size(),
          interval, minutes, base.c_str());
  for (int s = 0; s <= samples; ++s) {
    if (s > 0) {
      LARGE_INTEGER target;
      target.QuadPart = t0.QuadPart + (LONGLONG)(s * interval * freq.QuadPart);
      LARGE_INTEGER now;
      QueryPerformanceCounter(&now);
      if (target.QuadPart > now.QuadPart)
        Sleep((DWORD)((target.QuadPart - now.QuadPart) * 1000 / freq.QuadPart));
    }
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    double t = double(now.QuadPart - t0.QuadPart) / freq.QuadPart;
    double dWall100ns = double(now.QuadPart - prevT.QuadPart) / freq.QuadPart * 1e7;
    prevT = now;

    GetSystemTimes(&sIdle, &sK, &sU);
    ULONGLONG idle = Ft(sIdle), busy = Ft(sK) + Ft(sU);  // kernel time includes idle
    if (s > 0 && busy > prevBusy) {
      double sysCpu = 100.0 * (1.0 - double(idle - prevIdle) / double(busy - prevBusy));
      rows.push_back({t, L"_system", 0, sysCpu, 0, 0, 0, 0, 0});
      fwprintf(csv, L"%.2f,_system,0,%.3f,,,,,\n", t, sysCpu);
    }
    prevIdle = idle;
    prevBusy = busy;

    std::set<std::pair<DWORD, ULONGLONG>> seen;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W pe{sizeof(pe)};
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
      std::wstring lname = Lower(pe.szExeFile);
      if (std::find(procs.begin(), procs.end(), lname) == procs.end()) continue;
      DWORD sess = 0;
      if (!ProcessIdToSessionId(pe.th32ProcessID, &sess) || sess != mySession) continue;
      HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE,
                             pe.th32ProcessID);
      if (!h) h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
      if (!h) continue;
      FILETIME c, e, k, u;
      if (!GetProcessTimes(h, &c, &e, &k, &u)) {
        CloseHandle(h);
        continue;
      }
      auto key = std::make_pair(pe.th32ProcessID, Ft(c));
      seen.insert(key);
      Tracked& tr = tracked[key];
      if (!tr.h) tr.h = h;
      else CloseHandle(h);
      ULONGLONG cpu = Ft(k) + Ft(u);
      double cpuPct = tr.primed ? 100.0 * double(cpu - tr.lastCpu) / (dWall100ns * ncpu) : -1;
      tr.lastCpu = cpu;
      tr.primed = true;

      PROCESS_MEMORY_COUNTERS_EX pmc{};
      pmc.cb = sizeof(pmc);
      bool mem = GetProcessMemoryInfo(tr.h, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc));
      DWORD handles = 0;
      GetProcessHandleCount(tr.h, &handles);
      DWORD gdi = GetGuiResources(tr.h, GR_GDIOBJECTS);
      DWORD user = GetGuiResources(tr.h, GR_USEROBJECTS);
      Row r{t, pe.szExeFile, pe.th32ProcessID, cpuPct,
            mem ? pmc.WorkingSetSize / 1048576.0 : -1, mem ? pmc.PrivateUsage / 1048576.0 : -1,
            handles, gdi, user};
      if (s > 0) rows.push_back(r);
      fwprintf(csv, L"%.2f,%s,%u,%s,%.2f,%.2f,%u,%u,%u\n", t, r.name.c_str(), r.pid,
               cpuPct < 0 ? L"" : Format(L"%.3f", cpuPct).c_str(), r.wsMB, r.privMB, handles, gdi,
               user);
    }
    CloseHandle(snap);
    for (auto it = tracked.begin(); it != tracked.end();) {
      if (!seen.count(it->first)) {
        CloseHandle(it->second.h);
        it = tracked.erase(it);
      } else {
        ++it;
      }
    }
    fflush(csv);
    if (s % 60 == 0) wprintf(L"  %.0f s\n", t);
  }
  fclose(csv);

  return WriteSummary(base, label + L" (" + stamp + L")", rows, {}, L"");
}
