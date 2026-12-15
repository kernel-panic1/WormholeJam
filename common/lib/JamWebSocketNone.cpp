// No socket on this platform yet (see JamWebSocket.h): the plugin says so.

#include "JamWebSocket.h"

namespace wormhole::jam {

bool WebSocket::available() { return false; }

std::unique_ptr<WebSocket> WebSocket::open(const std::string&, Events) { return nullptr; }

}  // namespace wormhole::jam
