// The relay's socket on Windows: WinHTTP's WebSocket (see JamWebSocket.h).
// Synchronous calls on the socket's own thread; a send from another thread is
// one of the two operations WinHTTP lets run beside a pending receive.

#include "JamWebSocket.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>

#include <atomic>
#include <mutex>
#include <thread>
#include <vector>

#pragma comment(lib, "winhttp.lib")

namespace wormhole::jam {

namespace {

std::wstring wide(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring out(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
  return out;
}

// How long dialling and the handshake may take, and how long the socket may
// hear nothing: a joined plugin pings every 5 s, so 30 s silent is a dead line.
constexpr int kDialMs = 10000;
constexpr int kSilentMs = 30000;

class WinWebSocket final : public WebSocket {
 public:
  WinWebSocket(SocketAddress address, Events events) : address_(std::move(address)), events_(std::move(events)) {
    thread_ = std::thread([this] { run(); });
  }

  ~WinWebSocket() override { close(); }

  bool send(const std::string& text) override {
    std::lock_guard<std::mutex> lock(sendLock_);
    HINTERNET ws = socket_.load();
    if (!ws || stopping_.load()) return false;
    return WinHttpWebSocketSend(ws, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE, const_cast<char*>(text.data()), static_cast<DWORD>(text.size())) == NO_ERROR;
  }

  void close() override {
    if (stopping_.exchange(true)) {
      if (thread_.joinable() && thread_.get_id() != std::this_thread::get_id()) thread_.join();
      return;
    }
    {
      std::lock_guard<std::mutex> lock(sendLock_);
      if (HINTERNET ws = socket_.load()) WinHttpWebSocketShutdown(ws, 1000, nullptr, 0);
    }
    // Closing the handles ends any call the thread is waiting in.
    closeHandles();
    if (thread_.joinable() && thread_.get_id() != std::this_thread::get_id()) thread_.join();
  }

 private:
  void closeHandles() {
    std::lock_guard<std::mutex> lock(handleLock_);
    for (auto* h : {&socket_, &request_, &connection_, &session_}) {
      if (HINTERNET handle = h->exchange(nullptr)) WinHttpCloseHandle(handle);
    }
  }

  void finish(int code) {
    if (!stopping_.load() && events_.closed) events_.closed(code);
  }

  void run() {
    session_ = WinHttpOpen(L"Wormhole Jam", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session_.load()) return finish(1006);
    WinHttpSetTimeouts(session_.load(), kDialMs, kDialMs, kDialMs, kSilentMs);
    connection_ = WinHttpConnect(session_.load(), wide(address_.host).c_str(), static_cast<INTERNET_PORT>(address_.port), 0);
    if (!connection_.load() || stopping_.load()) return finish(1006);
    request_ = WinHttpOpenRequest(connection_.load(), L"GET", wide(address_.path).c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, address_.secure ? WINHTTP_FLAG_SECURE : 0);
    if (!request_.load() || stopping_.load()) return finish(1006);
    if (!WinHttpSetOption(request_.load(), WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0)) return finish(1006);
    if (!WinHttpSendRequest(request_.load(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) return finish(1006);
    if (!WinHttpReceiveResponse(request_.load(), nullptr)) return finish(1006);
    DWORD status = 0, size = sizeof status;
    WinHttpQueryHeaders(request_.load(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
    if (status != 101) return finish(1006);
    HINTERNET ws = WinHttpWebSocketCompleteUpgrade(request_.load(), 0);
    if (!ws) return finish(1006);
    {
      std::lock_guard<std::mutex> lock(handleLock_);
      if (HINTERNET request = request_.exchange(nullptr)) WinHttpCloseHandle(request);
      if (stopping_.load()) {
        WinHttpCloseHandle(ws);
        return;
      }
      socket_ = ws;
    }
    if (events_.opened) events_.opened();

    std::vector<char> buffer(16 * 1024);
    std::string message;
    for (;;) {
      DWORD read = 0;
      WINHTTP_WEB_SOCKET_BUFFER_TYPE type{};
      const DWORD error = WinHttpWebSocketReceive(ws, buffer.data(), static_cast<DWORD>(buffer.size()), &read, &type);
      if (error != NO_ERROR || stopping_.load()) return finish(1006);
      if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) {
        USHORT code = 1005;
        DWORD reasonLength = 0;
        char reason[128];
        WinHttpWebSocketQueryCloseStatus(ws, &code, reason, sizeof reason, &reasonLength);
        return finish(code);
      }
      if (type == WINHTTP_WEB_SOCKET_UTF8_FRAGMENT_BUFFER_TYPE || type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE) {
        message.append(buffer.data(), read);
        if (message.size() > 1024 * 1024) return finish(1009);  // far past any relay message
        if (type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE) {
          if (events_.text) events_.text(message);
          message.clear();
        }
      }
      // A binary message (the relay sends a plugin none) is read and dropped.
    }
  }

  SocketAddress address_;
  Events events_;
  std::atomic<HINTERNET> session_{nullptr}, connection_{nullptr}, request_{nullptr}, socket_{nullptr};
  std::atomic<bool> stopping_{false};
  std::mutex sendLock_, handleLock_;
  std::thread thread_;
};

}  // namespace

bool WebSocket::available() { return true; }

std::unique_ptr<WebSocket> WebSocket::open(const std::string& url, Events events) {
  SocketAddress address;
  if (!socketAddressOf(url, address)) return nullptr;
  return std::make_unique<WinWebSocket>(std::move(address), std::move(events));
}

}  // namespace wormhole::jam
