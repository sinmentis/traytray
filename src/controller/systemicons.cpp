#include "systemicons.h"

#include "../common/tt_common.h"
#include <ole2.h>
#include <uiautomation.h>

#include <set>

#include "json.h"
#include "util.h"

namespace tt {

int SystemIconsMain() {
  json::Value names = json::Value::MakeArray();
  if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
    IUIAutomation* uia = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia)))) {
      // All taskbars: with the primary tray hidden, system icons live on the copied trays.
      std::vector<HWND> bars;
      if (HWND h = FindWindowW(L"Shell_TrayWnd", nullptr)) bars.push_back(h);
      for (HWND h = nullptr; (h = FindWindowExW(nullptr, h, L"Shell_SecondaryTrayWnd", nullptr)) != nullptr;)
        bars.push_back(h);
      std::set<std::wstring> seen;
      for (HWND h : bars) {
        IUIAutomationElement* tray = nullptr;
        if (SUCCEEDED(uia->ElementFromHandle(h, &tray)) && tray) {
          VARIANT v;
          VariantInit(&v);
          v.vt = VT_BSTR;
          v.bstrVal = SysAllocString(L"SystemTrayIcon");
          IUIAutomationCondition* cond = nullptr;
          IUIAutomationElementArray* arr = nullptr;
          if (SUCCEEDED(uia->CreatePropertyCondition(UIA_AutomationIdPropertyId, v, &cond)) &&
              SUCCEEDED(tray->FindAll(TreeScope_Descendants, cond, &arr)) && arr) {
            int n = 0;
            arr->get_Length(&n);
            for (int i = 0; i < n; ++i) {
              IUIAutomationElement* e = nullptr;
              if (FAILED(arr->GetElement(i, &e)) || !e) continue;
              BSTR name = nullptr, cls = nullptr;
              e->get_CurrentClassName(&cls);
              // The show-desktop button is a taskbar button, not a tray icon.
              bool skip = cls && wcsstr(cls, L"ShowDesktopButton");
              if (!skip && SUCCEEDED(e->get_CurrentName(&name)) && name && *name && seen.insert(name).second)
                names.Push(Utf8(name));
              SysFreeString(name);
              SysFreeString(cls);
              e->Release();
            }
            arr->Release();
          }
          if (cond) cond->Release();
          VariantClear(&v);
          tray->Release();
        }
      }
      uia->Release();
    }
    CoUninitialize();
  }
  std::string out = names.Dump() + "\n";
  DWORD w = 0;
  WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), out.data(), (DWORD)out.size(), &w, nullptr);
  return 0;
}

std::vector<std::string> QuerySystemIcons(unsigned timeoutMs) {
  std::vector<std::string> result;
  SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
  HANDLE rd = nullptr, wr = nullptr;
  if (!CreatePipe(&rd, &wr, &sa, 1 << 16)) return result;
  SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
  STARTUPINFOW si{sizeof(si)};
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdOutput = wr;
  si.hStdError = wr;
  si.hStdInput = nullptr;
  PROCESS_INFORMATION pi{};
  std::wstring cmd = L"\"" + ExePath() + L"\" --system-icons";
  BOOL started = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
  CloseHandle(wr);
  if (!started) {
    CloseHandle(rd);
    return result;
  }
  if (WaitForSingleObject(pi.hProcess, timeoutMs) != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 1);
  std::string out;
  char buf[4096];
  DWORD n = 0, avail = 0;
  while (PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail &&
         ReadFile(rd, buf, sizeof(buf), &n, nullptr) && n)
    out.append(buf, n);
  CloseHandle(rd);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  json::Value v;
  if (json::Parse(out, &v))
    for (const auto& s : v.Items())
      if (s.IsString()) result.push_back(s.AsString());
  return result;
}

}  // namespace tt
