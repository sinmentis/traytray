#include "ipc.h"

#include <sddl.h>

#include <memory>

namespace tt {

bool ParseRequest(std::string_view line, IpcRequest* req, std::string* errorLine) {
  while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) line.remove_suffix(1);
  json::Value v;
  std::string err;
  if (!json::Parse(line, &v, &err)) {
    *errorLine = ErrorLine(json::Value(), kErrParse, err);
    return false;
  }
  if (!v.IsObject()) {
    *errorLine = ErrorLine(json::Value(), kErrInvalidRequest, "request must be a JSON object");
    return false;
  }
  const json::Value& id = v.Get("id");
  if (!id.IsNumber() && !id.IsString()) {
    *errorLine = ErrorLine(json::Value(), kErrInvalidRequest, "missing id (number or string)");
    return false;
  }
  const json::Value& method = v.Get("method");
  if (!method.IsString() || method.AsString().empty()) {
    *errorLine = ErrorLine(id, kErrInvalidRequest, "missing method");
    return false;
  }
  const json::Value& params = v.Get("params");
  if (!params.IsNull() && !params.IsObject()) {
    *errorLine = ErrorLine(id, kErrInvalidRequest, "params must be an object");
    return false;
  }
  req->id = id;
  req->method = method.AsString();
  req->params = params.IsObject() ? params : json::Value::MakeObject();
  return true;
}

std::string ResultLine(const json::Value& id, const json::Value& result) {
  std::string s = "{\"id\":";
  id.DumpTo(s);
  s += ",\"result\":";
  result.DumpTo(s);
  s += '}';
  return s;
}

std::string ErrorLine(const json::Value& id, std::string_view code, std::string_view message) {
  json::Value e = json::Value::MakeObject();
  e["code"] = code;
  e["message"] = message;
  std::string s = "{\"id\":";
  id.DumpTo(s);
  s += ",\"error\":";
  e.DumpTo(s);
  s += '}';
  return s;
}

std::string NotificationLine(std::string_view method, const json::Value& params) {
  std::string s = "{\"method\":";
  json::EscapeString(method, s);
  s += ",\"params\":";
  params.DumpTo(s);
  s += '}';
  return s;
}

std::wstring PipeName() {
  // Dev/test only: run beside another server (e.g. the settings UI's mock) under a different name.
  wchar_t over[128];
  if (GetEnvironmentVariableW(L"TRAYTRAY_PIPE", over, ARRAYSIZE(over)) - 1u < ARRAYSIZE(over) - 1u)
    return std::wstring(L"\\\\.\\pipe\\") + over;
  DWORD session = 0;
  ProcessIdToSessionId(GetCurrentProcessId(), &session);
  return Format(L"\\\\.\\pipe\\TrayTray.Control.%u", session);
}

namespace {

constexpr DWORD kBufSize = 64 * 1024;
constexpr size_t kMaxLine = 8u << 20;
constexpr size_t kMaxClients = 16;

std::wstring UserSid() {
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

struct Client {
  HANDLE pipe = INVALID_HANDLE_VALUE;
  OVERLAPPED ov{};
  char buf[4096];
  std::string pending;
  bool subscribed = false;

  Client() { ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr); }
  ~Client() {
    if (pipe != INVALID_HANDLE_VALUE) {
      CancelIoEx(pipe, nullptr);
      DisconnectNamedPipe(pipe);
      CloseHandle(pipe);
    }
    CloseHandle(ov.hEvent);
  }
  bool StartRead() {
    ResetEvent(ov.hEvent);
    if (ReadFile(pipe, buf, sizeof(buf), nullptr, &ov)) return true;
    return GetLastError() == ERROR_IO_PENDING;
  }
  bool Write(const std::string& line) {
    std::string data = line + "\n";
    OVERLAPPED w{};
    w.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    bool ok = WriteFile(pipe, data.data(), (DWORD)data.size(), nullptr, &w) || GetLastError() == ERROR_IO_PENDING;
    if (ok && WaitForSingleObject(w.hEvent, 5000) != WAIT_OBJECT_0) {
      CancelIoEx(pipe, &w);
      ok = false;
    }
    DWORD n = 0;
    ok = GetOverlappedResult(pipe, &w, &n, TRUE) && ok && n == data.size();
    CloseHandle(w.hEvent);
    return ok;
  }
};

}  // namespace

bool IpcServer::Start(Handler handler) {
  handler_ = std::move(handler);
  stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  thread_ = CreateThread(nullptr, 0, ThreadProc, this, 0, nullptr);
  return thread_ != nullptr;
}

void IpcServer::Stop() {
  if (!thread_) return;
  SetEvent(stop_);
  WaitForSingleObject(thread_, 5000);
  CloseHandle(thread_);
  thread_ = nullptr;
}

void IpcServer::Broadcast(const std::string& line) {
  if (!thread_) return;
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (outbox_.size() > 256) outbox_.erase(outbox_.begin());
    outbox_.push_back(line);
  }
  SetEvent(wake_);
}

DWORD WINAPI IpcServer::ThreadProc(LPVOID self) {
  static_cast<IpcServer*>(self)->Run();
  return 0;
}

void IpcServer::Run() {
  std::wstring sddl = L"D:P(A;;GA;;;SY)";
  std::wstring sid = UserSid();
  if (!sid.empty()) sddl += L"(A;;GA;;;" + sid + L")";
  PSECURITY_DESCRIPTOR sd = nullptr;
  ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd, nullptr);
  SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
  std::wstring name = PipeName();

  bool first = true;
  HANDLE listenEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  HANDLE listenPipe = INVALID_HANDLE_VALUE;
  OVERLAPPED listenOv{};
  std::vector<std::unique_ptr<Client>> clients;

  int failures = 0;
  auto newListener = [&]() -> bool {
    ResetEvent(listenEvent);
    DWORD flags = PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (first ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0);
    listenPipe = CreateNamedPipeW(name.c_str(), flags,
                                  PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                  PIPE_UNLIMITED_INSTANCES, kBufSize, kBufSize, 0, sd ? &sa : nullptr);
    if (listenPipe == INVALID_HANDLE_VALUE) {
      if (failures++ == 0)
        Log(L"controller", L"IPC: CreateNamedPipe(%s) failed: %u (another process owns the pipe?); retrying",
            name.c_str(), GetLastError());
      return false;
    }
    failures = 0;
    first = false;
    listenOv = {};
    listenOv.hEvent = listenEvent;
    ResetEvent(listenEvent);
    if (!ConnectNamedPipe(listenPipe, &listenOv)) {
      DWORD e = GetLastError();
      if (e == ERROR_PIPE_CONNECTED) SetEvent(listenEvent);
      else if (e != ERROR_IO_PENDING) {
        CloseHandle(listenPipe);
        listenPipe = INVALID_HANDLE_VALUE;
        return false;
      }
    }
    return true;
  };

  // Squatted or lingering pipe: keep retrying (never share it with another server).
  while (!newListener()) {
    if (WaitForSingleObject(stop_, 5000) == WAIT_OBJECT_0) {
      if (sd) LocalFree(sd);
      CloseHandle(listenEvent);
      return;
    }
  }
  Log(L"controller", L"IPC listening on %s", name.c_str());

  auto handleLines = [&](Client& c) -> bool {
    size_t nl;
    while ((nl = c.pending.find('\n')) != std::string::npos) {
      std::string line = c.pending.substr(0, nl);
      c.pending.erase(0, nl + 1);
      if (line.find_first_not_of(" \r\t") == std::string::npos) continue;
      bool sub = false;
      std::string resp = handler_(line, &sub);
      if (sub) c.subscribed = true;
      if (!resp.empty() && !c.Write(resp)) return false;
    }
    return c.pending.size() <= kMaxLine;
  };

  for (;;) {
    std::vector<HANDLE> waits = {stop_, wake_, listenEvent};
    for (auto& c : clients) waits.push_back(c->ov.hEvent);
    DWORD r = WaitForMultipleObjects((DWORD)waits.size(), waits.data(), FALSE,
                                     listenPipe == INVALID_HANDLE_VALUE ? 5000 : INFINITE);
    if (r == WAIT_OBJECT_0) break;
    if (r == WAIT_TIMEOUT) {
      newListener();
      continue;
    }
    if (r == WAIT_OBJECT_0 + 1) {
      std::vector<std::string> out;
      {
        std::lock_guard<std::mutex> lock(mu_);
        out.swap(outbox_);
      }
      for (size_t i = 0; i < clients.size();) {
        bool ok = true;
        if (clients[i]->subscribed)
          for (const auto& l : out)
            if (ok) ok = clients[i]->Write(l);
        if (ok) ++i;
        else clients.erase(clients.begin() + i);
      }
      continue;
    }
    if (r == WAIT_OBJECT_0 + 2) {
      DWORD n = 0;
      bool connected = GetOverlappedResult(listenPipe, &listenOv, &n, FALSE) || GetLastError() == ERROR_PIPE_CONNECTED;
      if (connected && clients.size() < kMaxClients) {
        auto c = std::make_unique<Client>();
        c->pipe = listenPipe;
        if (c->StartRead()) clients.push_back(std::move(c));
      } else {
        DisconnectNamedPipe(listenPipe);
        CloseHandle(listenPipe);
      }
      listenPipe = INVALID_HANDLE_VALUE;
      newListener();
      continue;
    }
    size_t idx = r - WAIT_OBJECT_0 - 3;
    if (idx >= clients.size()) continue;
    Client& c = *clients[idx];
    DWORD n = 0;
    bool ok = GetOverlappedResult(c.pipe, &c.ov, &n, FALSE) != FALSE;
    if (!ok && GetLastError() == ERROR_MORE_DATA) ok = true;
    if (ok) {
      c.pending.append(c.buf, n);
      ok = handleLines(c) && c.StartRead();
    }
    if (!ok) clients.erase(clients.begin() + idx);
  }

  clients.clear();
  if (listenPipe != INVALID_HANDLE_VALUE) {
    CancelIoEx(listenPipe, nullptr);
    CloseHandle(listenPipe);
  }
  CloseHandle(listenEvent);
  if (sd) LocalFree(sd);
}

}  // namespace tt
