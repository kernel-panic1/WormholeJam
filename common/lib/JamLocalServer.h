// The local line's socket (*Starting and joining a Jam show* in
// docs/design/jam-start.md): a WebSocket server on 127.0.0.1 alone, polled by
// the plugin's link thread - no thread of its own, nothing blocking. The words
// are JamLocalLine's; this is the plumbing: accept, the upgrade, frames, the
// `hello` (its version, and the token where the client came with no `Origin`),
// pings answered, a close. What a client says past its hello comes out of
// `poll` as JSON for the link to answer. Winsock on Windows, POSIX sockets
// elsewhere. Plain C++17.

#pragma once

#include <memory>
#include <string>
#include <vector>

#include "JamJson.h"

namespace wormhole::jam::line {

class LocalServer {
 public:
  // At most this many clients at once: a page or two and the host.
  static constexpr int kMaxClients = 8;
  // A client that has not finished its upgrade and hello in this long is closed.
  static constexpr double kHelloWithinMs = 5000;
  // A port taken (a second DAW with the same plugin) is tried again this often.
  static constexpr double kRetryListenMs = 10000;

  // `token`: what a client with no `Origin` must say in its hello; empty lets none in.
  // `pages`: whether a browser's page of an allowed origin may connect, or only a program by its token.
  LocalServer(int port, std::string token, bool pages = true);
  ~LocalServer();
  LocalServer(const LocalServer&) = delete;
  LocalServer& operator=(const LocalServer&) = delete;

  struct Message {
    int client = 0;
    Json message;  // the client's words; `{"type":"hello"}` once its hello was taken
  };
  // Everything that came since the last poll. Listens first where not yet listening.
  std::vector<Message> poll(double nowMs);
  // To one client past its hello, or to every one; false where it has gone.
  bool send(int client, const std::string& text);
  void broadcast(const std::string& text);

  bool listening() const;
  int port() const { return port_; }
  int clients() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  int port_;
};

}  // namespace wormhole::jam::line
