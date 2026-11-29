// Settings UI <-> controller named-pipe JSON protocol (docs/architecture.md).
// Pipe \\.\pipe\TrayTray.Control.<SessionId>, current-user ACL, UTF-8, one JSON object per line.
#pragma once
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "../common/tt_common.h"
#include "json.h"

namespace tt {

struct IpcRequest {
  json::Value id;
  std::string method;
  json::Value params;  // always an object
};

// Error codes used in {"error":{"code":...}}.
constexpr char kErrParse[] = "parse_error";
constexpr char kErrInvalidRequest[] = "invalid_request";
constexpr char kErrMethodNotFound[] = "method_not_found";
constexpr char kErrInvalidParams[] = "invalid_params";
constexpr char kErrFailed[] = "failed";

// On failure returns false and sets *errorLine to the complete error response.
bool ParseRequest(std::string_view line, IpcRequest* req, std::string* errorLine);
std::string ResultLine(const json::Value& id, const json::Value& result);
std::string ErrorLine(const json::Value& id, std::string_view code, std::string_view message);
std::string NotificationLine(std::string_view method, const json::Value& params);
std::wstring PipeName();

class IpcServer {
 public:
  // Runs on the IPC thread for each received line; returns the response line ("" = none).
  // Set *subscribe to start sending notifications to this connection.
  using Handler = std::function<std::string(const std::string& line, bool* subscribe)>;

  bool Start(Handler handler);
  void Stop();
  void Broadcast(const std::string& line);  // thread-safe; subscribed connections only

 private:
  static DWORD WINAPI ThreadProc(LPVOID self);
  void Run();

  Handler handler_;
  HANDLE thread_ = nullptr;
  HANDLE stop_ = nullptr;
  HANDLE wake_ = nullptr;
  std::mutex mu_;
  std::vector<std::string> outbox_;
};

}  // namespace tt
