#include "JamLocalServer.h"

#include <cstring>
#include <map>

#include "JamLocalLine.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using Socket = SOCKET;
namespace {
const Socket kNone = INVALID_SOCKET;
void closeSocket(Socket s) { closesocket(s); }
bool wouldBlock() { return WSAGetLastError() == WSAEWOULDBLOCK; }
bool nonBlocking(Socket s) {
  u_long on = 1;
  return ioctlsocket(s, FIONBIO, &on) == 0;
}
struct Startup {
  bool ok;
  Startup() {
    WSADATA data;
    ok = WSAStartup(MAKEWORD(2, 2), &data) == 0;
  }
  ~Startup() {
    if (ok) WSACleanup();
  }
};
}  // namespace
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
using Socket = int;
namespace {
const Socket kNone = -1;
void closeSocket(Socket s) { ::close(s); }
bool wouldBlock() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }
bool nonBlocking(Socket s) {
  const int flags = fcntl(s, F_GETFL, 0);
  return flags >= 0 && fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
}
struct Startup {
  bool ok = true;
};
}  // namespace
#endif

namespace wormhole::jam::line {

namespace {

#ifdef _WIN32
int sendFlags() { return 0; }
#elif defined(MSG_NOSIGNAL)
int sendFlags() { return MSG_NOSIGNAL; }
#else
int sendFlags() { return 0; }
#endif

struct Client {
  Socket socket = kNone;
  double since = 0;
  std::string in, out;
  bool upgraded = false, hello = false, needsToken = false, closing = false;
};

}  // namespace

struct LocalServer::Impl {
  Startup startup;
  std::string token;
  bool pages = true;
  Socket listener = kNone;
  double triedAt = -1e18;
  int nextId = 1;
  std::map<int, Client> clients;

  ~Impl() {
    for (auto& [id, c] : clients) closeSocket(c.socket);
    if (listener != kNone) closeSocket(listener);
  }

  void listen(int port, double nowMs) {
    if (listener != kNone || !startup.ok || nowMs - triedAt < kRetryListenMs) return;
    triedAt = nowMs;
    Socket s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == kNone) return;
#ifdef _WIN32
    // Two programs never share a port: the second DAW's plugin has no line, rather than half of one.
    BOOL exclusive = TRUE;
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof exclusive);
#else
    // A port left in TIME_WAIT by the last run taken again; Linux and macOS still refuse a second listener.
    int reuse = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof reuse);
#endif
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<unsigned short>(port));
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  // this PC alone, never the LAN
    if (::bind(s, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0 || ::listen(s, 8) != 0 || !nonBlocking(s)) {
      closeSocket(s);
      return;
    }
    listener = s;
  }

  void accept(double nowMs) {
    if (listener == kNone) return;
    for (;;) {
      Socket s = ::accept(listener, nullptr, nullptr);
      if (s == kNone) return;
      if (static_cast<int>(clients.size()) >= kMaxClients || !nonBlocking(s)) {
        closeSocket(s);
        continue;
      }
      int one = 1;
      setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), sizeof one);
      Client c;
      c.socket = s;
      c.since = nowMs;
      clients[nextId++] = std::move(c);
    }
  }

  // Writes what is waiting; false where the socket is gone.
  static bool flush(Client& c) {
    while (!c.out.empty()) {
      const auto n = ::send(c.socket, c.out.data(), static_cast<int>(c.out.size()), sendFlags());
      if (n < 0) return wouldBlock();
      if (n == 0) return true;
      c.out.erase(0, static_cast<std::size_t>(n));
    }
    return true;
  }

  // Reads what came; false where the socket closed or failed.
  static bool read(Client& c) {
    char buffer[4096];
    for (;;) {
      const auto n = ::recv(c.socket, buffer, sizeof buffer, 0);
      if (n > 0) {
        c.in.append(buffer, static_cast<std::size_t>(n));
        if (c.in.size() > kMaxRequest + kMaxPayload) return false;
        continue;
      }
      if (n == 0) return false;
      return wouldBlock();
    }
  }

  void refuse(Client& c, int code) {
    c.out += writeClose(code);
    c.closing = true;
  }

  // The client's bytes as far as they go: the upgrade, then frames.
  void take(int id, Client& c, std::vector<Message>& out) {
    if (!c.upgraded) {
      auto upgrade = readUpgrade(c.in);
      if (upgrade.state == Upgrade::State::Need) return;
      if (upgrade.state == Upgrade::State::Ok && !pages && !upgrade.origin.empty()) {
        upgrade.state = Upgrade::State::Refused;
        upgrade.response = "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
      }
      c.out += upgrade.response;
      if (upgrade.state == Upgrade::State::Refused) {
        c.closing = true;
        return;
      }
      c.in.erase(0, upgrade.used);
      c.upgraded = true;
      c.needsToken = upgrade.origin.empty();
    }
    Frame frame;
    for (;;) {
      const auto got = readFrame(c.in, frame);
      if (got == FrameRead::Need) return;
      if (got == FrameRead::Bad) return refuse(c, 1002);
      if (frame.opcode == kClose) {
        c.out += writeClose(1000);
        c.closing = true;
        return;
      }
      if (frame.opcode == kPing) {
        c.out += writeFrame(kPong, frame.payload);
        continue;
      }
      if (frame.opcode != kText) continue;
      const auto message = Json::parse(frame.payload);
      if (!message || !message->isObject()) return refuse(c, 1007);
      if (!c.hello) {
        // The first words are a hello of this version, with the token where no browser vouched for the origin.
        const auto& m = *message;
        if (m["type"].str() != "hello") return refuse(c, 1008);
        if (static_cast<int>(m["v"].numberOr(0)) != kVersion) return refuse(c, 4000);
        if (c.needsToken && (token.empty() || m["token"].str() != token)) return refuse(c, 4003);
        c.hello = true;
        out.push_back({id, Json::object({{"type", "hello"}})});
        continue;
      }
      out.push_back({id, *message});
    }
  }
};

LocalServer::LocalServer(int port, std::string token, bool pages) : impl_(std::make_unique<Impl>()), port_(port) {
  impl_->token = std::move(token);
  impl_->pages = pages;
}

LocalServer::~LocalServer() = default;

std::vector<LocalServer::Message> LocalServer::poll(double nowMs) {
  std::vector<Message> out;
  auto& s = *impl_;
  s.listen(port_, nowMs);
  s.accept(nowMs);
  for (auto it = s.clients.begin(); it != s.clients.end();) {
    auto& c = it->second;
    bool alive = Impl::read(c);
    if (alive && !c.closing) s.take(it->first, c, out);
    if (!c.hello && !c.closing && nowMs - c.since > kHelloWithinMs) s.refuse(c, 1008);
    alive = Impl::flush(c) && alive;
    if (!alive || (c.closing && c.out.empty())) {
      closeSocket(c.socket);
      it = s.clients.erase(it);
    } else {
      ++it;
    }
  }
  return out;
}

bool LocalServer::send(int client, const std::string& text) {
  auto it = impl_->clients.find(client);
  if (it == impl_->clients.end() || !it->second.hello || it->second.closing) return false;
  it->second.out += writeFrame(kText, text);
  return Impl::flush(it->second);
}

void LocalServer::broadcast(const std::string& text) {
  for (auto& [id, c] : impl_->clients)
    if (c.hello && !c.closing) {
      c.out += writeFrame(kText, text);
      Impl::flush(c);
    }
}

bool LocalServer::listening() const { return impl_->listener != kNone; }

int LocalServer::clients() const { return static_cast<int>(impl_->clients.size()); }

}  // namespace wormhole::jam::line
