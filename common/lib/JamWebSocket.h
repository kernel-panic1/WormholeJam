// The socket to the relay: a WebSocket client, text messages only (the
// relay's words are JSON). On Windows it is WinHTTP's own (Windows 8 and
// later): TLS by the system and its certificates, the system's proxy, no
// library of ours to ship or keep patched. Elsewhere there is none yet
// (`available()` false): the plugin is built and tested for Windows, and a
// macOS one is a later step (*The Jam Plugin joins the show* in
// docs/design/band-audio.md). Plain C++17, no JUCE.
//
// Events come on the socket's own thread, in order: `opened` once, then
// `text` for each message, then `closed` once with the close code (1006
// where the connection failed or dropped without one). After `close()` no
// event comes at all.

#pragma once

#include <functional>
#include <memory>
#include <string>

namespace wormhole::jam {

class WebSocket {
 public:
  struct Events {
    std::function<void()> opened;
    std::function<void(const std::string&)> text;
    std::function<void(int code)> closed;
  };

  // Whether this build has a socket at all.
  static bool available();

  // A socket to `url` (`ws://` or `wss://`), connecting at once on its own thread.
  static std::unique_ptr<WebSocket> open(const std::string& url, Events events);

  virtual ~WebSocket() = default;
  // A text message; false where the socket is not open. From any thread.
  virtual bool send(const std::string& text) = 0;
  // Closed by this side (1000), waiting for its thread; no event after it.
  virtual void close() = 0;
};

// A `ws://` or `wss://` address in its parts, for a socket to dial.
struct SocketAddress {
  bool secure = false;
  std::string host;  // an IPv6 address without its brackets
  int port = 0;
  std::string path;  // "/" at least, with the query
};
bool socketAddressOf(const std::string& url, SocketAddress& out);

}  // namespace wormhole::jam
