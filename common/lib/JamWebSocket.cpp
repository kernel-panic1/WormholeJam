#include "JamWebSocket.h"

#include <cctype>

namespace wormhole::jam {

bool socketAddressOf(const std::string& url, SocketAddress& out) {
  std::string rest;
  if (url.rfind("wss://", 0) == 0) {
    out.secure = true;
    rest = url.substr(6);
  } else if (url.rfind("ws://", 0) == 0) {
    out.secure = false;
    rest = url.substr(5);
  } else {
    return false;
  }
  const size_t slash = rest.find('/');
  const std::string authority = rest.substr(0, slash);
  out.path = slash == std::string::npos ? "/" : rest.substr(slash);
  std::string port;
  if (!authority.empty() && authority[0] == '[') {
    const size_t close = authority.find(']');
    if (close == std::string::npos) return false;
    out.host = authority.substr(1, close - 1);
    if (close + 1 < authority.size()) {
      if (authority[close + 1] != ':') return false;
      port = authority.substr(close + 2);
    }
  } else {
    const size_t colon = authority.find(':');
    out.host = authority.substr(0, colon);
    if (colon != std::string::npos) port = authority.substr(colon + 1);
  }
  if (out.host.empty()) return false;
  if (port.empty()) {
    out.port = out.secure ? 443 : 80;
  } else {
    if (port.size() > 5) return false;
    for (const char c : port)
      if (!std::isdigit(static_cast<unsigned char>(c))) return false;
    out.port = std::stoi(port);
    if (out.port < 1 || out.port > 65535) return false;
  }
  return true;
}

}  // namespace wormhole::jam
