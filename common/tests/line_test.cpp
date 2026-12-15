// The local line, the plugin's side (*Starting and joining a Jam show* in
// docs/design/jam-start.md): its words held to core/localline.js by the
// fixture `npm run localline -- --fixture` writes, and the server itself on a
// real socket on 127.0.0.1 - a page's handshake let in, another site's
// refused, the host let in by its token alone, a give read.
//
//   line_test                    the parts and the socket
//   line_test --fixture <file>   every origin and give core/ read, read the same here

#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>

#include "JamLocalLine.h"
#include "JamLocalServer.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using Socket = SOCKET;
static void closeSocket(Socket s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
using Socket = int;
static void closeSocket(Socket s) { ::close(s); }
#endif

using namespace wormhole::jam;
using namespace wormhole::jam::line;

namespace {

int failures = 0;

void check(const std::string& label, bool ok, const std::string& detail = "") {
  std::printf("%s %s%s%s\n", ok ? "  ok  " : " FAIL ", label.c_str(), detail.empty() ? "" : "   ", detail.c_str());
  if (!ok) ++failures;
}

void heading(const char* text) { std::printf("\n%s\n", text); }

int fixture(const char* file) {
  std::ifstream in(file, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  const auto doc = Json::parse(text.str());
  if (!doc) {
    std::printf(" FAIL the fixture %s is not JSON\n", file);
    return 1;
  }
  heading("The words, as core/localline.js has them");
  check("the version", static_cast<int>((*doc)["version"].numberOr(0)) == kVersion);
  const auto& ports = (*doc)["ports"];
  check("the ports", static_cast<int>(ports["jam-standalone"].numberOr(0)) == kPortJamStandalone &&
                         static_cast<int>(ports["jam"].numberOr(0)) == kPortJam && static_cast<int>(ports["show"].numberOr(0)) == kPortShow);
  for (const auto& one : (*doc)["origins"].items()) {
    const auto origin = one["origin"].str();
    const bool want = one["allowed"].boolOr(false);
    check(std::string(want ? "let in: " : "refused: ") + (origin.empty() ? "(empty)" : origin), originAllowed(origin) == want);
  }
  for (const auto& one : (*doc)["gives"].items()) {
    const auto got = giveOf(one["give"]);
    const auto label = one["give"].dump();
    if (one["error"].boolOr(false)) {
      check("refused as core/ refuses it: " + label, !got, got ? got.value->relay : "");
    } else {
      const bool same = got && got.value->relay == one["relay"].str() && got.value->room == one["room"].str() && got.value->code == one["code"].str();
      check("read as core/ reads it: " + label, same, got ? got.value->relay + " | " + got.value->room + " | " + got.value->code : got.error);
    }
  }
  for (const auto& one : (*doc)["accepts"].items())
    check("the accept of " + one["key"].str(), acceptOf(one["key"].str()) == one["accept"].str(), acceptOf(one["key"].str()));
  std::printf(failures ? "\n%d local line check(s) failed\n" : "\nAll local line checks passed\n", failures);
  return failures ? 1 : 0;
}

// A masked client frame, as a browser writes one.
std::string clientFrame(int opcode, const std::string& payload) {
  std::string out;
  out.push_back(static_cast<char>(0x80 | opcode));
  const unsigned char mask[4] = {0x12, 0x34, 0x56, 0x78};
  if (payload.size() < 126) {
    out.push_back(static_cast<char>(0x80 | payload.size()));
  } else {
    out.push_back(static_cast<char>(0x80 | 126));
    out.push_back(static_cast<char>((payload.size() >> 8) & 0xFF));
    out.push_back(static_cast<char>(payload.size() & 0xFF));
  }
  for (unsigned char m : mask) out.push_back(static_cast<char>(m));
  for (std::size_t i = 0; i < payload.size(); ++i) out.push_back(static_cast<char>(payload[i] ^ mask[i & 3]));
  return out;
}

void parts() {
  heading("The handshake");
  const std::string page =
      "GET / HTTP/1.1\r\nHost: 127.0.0.1:19850\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
      "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\nOrigin: https://wormhole.kp1.dev\r\n\r\n";
  const auto ok = readUpgrade(page);
  check("a page of the app let in", ok.state == Upgrade::State::Ok && ok.used == page.size() && ok.origin == "https://wormhole.kp1.dev");
  check("its accept as RFC 6455's example", ok.response.find("s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") != std::string::npos);
  check("half a request waits", readUpgrade(page.substr(0, 40)).state == Upgrade::State::Need);
  auto evil = page;
  evil.replace(evil.find("https://wormhole.kp1.dev"), 24, "https://evil.example.com");
  check("another site refused", readUpgrade(evil).state == Upgrade::State::Refused && readUpgrade(evil).response.rfind("HTTP/1.1 403", 0) == 0);
  auto program = page;
  program.erase(program.find("Origin:"), std::string("Origin: https://wormhole.kp1.dev\r\n").size());
  const auto host = readUpgrade(program);
  check("no Origin: let in to say its token", host.state == Upgrade::State::Ok && host.origin.empty());
  check("a POST refused", readUpgrade("POST / HTTP/1.1\r\n\r\n").state == Upgrade::State::Refused);
  check("endless headers refused", readUpgrade(std::string(kMaxRequest + 1, 'x')).state == Upgrade::State::Refused);

  heading("Frames");
  std::string buffer = clientFrame(kText, "{\"type\":\"hello\"}") + clientFrame(kText, std::string(300, 'a'));
  Frame frame;
  check("a short frame unmasked", readFrame(buffer, frame) == FrameRead::Got && frame.payload == "{\"type\":\"hello\"}");
  check("a longer one", readFrame(buffer, frame) == FrameRead::Got && frame.payload == std::string(300, 'a') && buffer.empty());
  std::string unmasked = writeFrame(kText, "x");
  check("an unmasked client frame is bad", readFrame(unmasked, frame) == FrameRead::Bad);
  std::string half = clientFrame(kText, "hello").substr(0, 4);
  check("half a frame waits", readFrame(half, frame) == FrameRead::Need);
  check("a server frame's head", writeFrame(kText, "hi") == std::string("\x81\x02hi", 4));

  heading("The token");
  const auto dir = std::filesystem::temp_directory_path() / "wormhole-line-test";
  std::filesystem::remove_all(dir);
  const auto file = dir / kTokenFile;
  const auto token = loadOrMakeToken(file);
  check("made where there is none", validToken(token), token);
  check("the same read again", loadOrMakeToken(file) == token);
  { std::ofstream(file) << "nonsense\n"; }
  const auto again = loadOrMakeToken(file);
  check("a malformed one replaced", validToken(again) && again != token);
  std::filesystem::remove_all(dir);

  heading("A give, and here");
  Json give = Json::object({{"type", "give"}, {"relay", "https://wormhole-relay.kp1-wormhole.workers.dev"}, {"room", "piotr"}});
  const auto read = giveOf(give);
  check("a show alone", read && read.value->relay == "wss://wormhole-relay.kp1-wormhole.workers.dev" && read.value->code.empty());
  KeyStore store;
  store.setKey("wss://x.example", BandKey{"0a1b2c3d", "Piotr", "0123456789abcdef0123456789abcdef", true});
  RelayClient::Status status;
  status.relay = "wss://x.example";
  status.room = "piotr";
  const auto here = hereOf("jam-standalone", "0.3.0", status, store, false).dump();
  check("here names the key and that it conducts", here.find("\"id\":\"0a1b2c3d\"") != std::string::npos && here.find("\"conducts\":true") != std::string::npos);
  check("never its secret", here.find("0123456789abcdef0123456789abcdef") == std::string::npos);
}

// ---- the server on a real socket --------------------------------------------------

Socket dial(int port) {
  Socket s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_port = htons(static_cast<unsigned short>(port));
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (::connect(s, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0) {
    closeSocket(s);
    return static_cast<Socket>(-1);
  }
#ifdef _WIN32
  DWORD wait = 50;
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&wait), sizeof wait);
#else
  timeval wait{0, 50000};
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
#endif
  return s;
}

void put(Socket s, const std::string& bytes) { ::send(s, bytes.data(), static_cast<int>(bytes.size()), 0); }

// Polls the server and reads the client until `until` holds of what came, or about a second passes.
template <typename Until>
std::string pump(LocalServer& server, double& now, Socket s, std::vector<LocalServer::Message>& heard, Until until) {
  std::string got;
  for (int i = 0; i < 40 && !until(got); ++i) {
    for (auto& m : server.poll(now += 25)) heard.push_back(m);
    char buffer[4096];
    const auto n = ::recv(s, buffer, sizeof buffer, 0);
    if (n > 0) got.append(buffer, static_cast<std::size_t>(n));
  }
  return got;
}

std::string upgrade(const std::string& origin) {
  return "GET / HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
         "Sec-WebSocket-Key: AQIDBAUGBwgJCgsMDQ4PEA==\r\nSec-WebSocket-Version: 13\r\n" +
         (origin.empty() ? std::string() : "Origin: " + origin + "\r\n") + "\r\n";
}

void socket() {
  heading("The server on 127.0.0.1");
#ifdef _WIN32
  WSADATA data;
  WSAStartup(MAKEWORD(2, 2), &data);
#endif
  const int port = 19899;  // not one of the programs', so a plugin running beside the test is left alone
  const std::string token = "0123456789abcdef0123456789abcdef";
  LocalServer server(port, token);
  double now = 0;
  server.poll(now);
  check("listening", server.listening());
  LocalServer second(port, token);
  second.poll(now);
  check("a second on the same port is not", !second.listening());

  std::vector<LocalServer::Message> heard;
  const auto has = [](const char* text) { return [text](const std::string& got) { return got.find(text) != std::string::npos; }; };

  // A page of the app: upgraded, its hello taken, a give heard.
  Socket page = dial(port);
  put(page, upgrade("http://localhost:8760"));
  auto got = pump(server, now, page, heard, has("\r\n\r\n"));
  check("a page's upgrade answered 101", got.rfind("HTTP/1.1 101", 0) == 0);
  put(page, clientFrame(kText, "{\"type\":\"hello\",\"v\":1}"));
  pump(server, now, page, heard, [&](const std::string&) { return !heard.empty(); });
  check("its hello taken", heard.size() == 1 && heard[0].message["type"].str() == "hello");
  const int pageId = heard.empty() ? 0 : heard[0].client;
  check("and it is sent to", server.send(pageId, "{\"type\":\"here\"}"));
  got = pump(server, now, page, heard, has("here"));
  check("what was sent arrives as a frame", got.find(std::string("\x81\x0f{\"type\":\"here\"}", 17)) != std::string::npos);
  put(page, clientFrame(kText, "{\"type\":\"give\",\"relay\":\"ws://localhost:8787\",\"room\":\"lab\"}"));
  pump(server, now, page, heard, [&](const std::string&) { return heard.size() >= 2; });
  check("its give heard", heard.size() == 2 && heard[1].message["type"].str() == "give" && heard[1].client == pageId);
  put(page, clientFrame(kPing, "p"));
  got = pump(server, now, page, heard, has("p"));
  check("a ping answered", got.find(std::string("\x8a\x01p", 3)) != std::string::npos);

  // Another site's page: refused at the door.
  Socket evil = dial(port);
  put(evil, upgrade("https://evil.example.com"));
  got = pump(server, now, evil, heard, has("\r\n\r\n"));
  check("another site's refused 403", got.rfind("HTTP/1.1 403", 0) == 0);

  // A program with no Origin: only with the token.
  Socket guess = dial(port);
  put(guess, upgrade(""));
  pump(server, now, guess, heard, has("\r\n\r\n"));
  const auto before = heard.size();
  put(guess, clientFrame(kText, "{\"type\":\"hello\",\"v\":1,\"token\":\"ffffffffffffffffffffffffffffffff\"}"));
  got = pump(server, now, guess, heard, has(std::string("\x88\x02\x0f\xa3", 4).c_str()));
  check("a wrong token closed 4003", got.find(std::string("\x88\x02\x0f\xa3", 4)) != std::string::npos && heard.size() == before);
  Socket host = dial(port);
  put(host, upgrade(""));
  pump(server, now, host, heard, has("\r\n\r\n"));
  put(host, clientFrame(kText, "{\"type\":\"hello\",\"v\":1,\"token\":\"" + token + "\"}"));
  pump(server, now, host, heard, [&](const std::string&) { return heard.size() > before; });
  check("the host's token let in", heard.size() == before + 1 && heard.back().message["type"].str() == "hello");

  // A client that says nothing is closed in time.
  Socket quiet = dial(port);
  for (int i = 0; i < 4; ++i) server.poll(now += 2000);
  got = pump(server, now, quiet, heard, [](const std::string& g) { return !g.empty(); });
  check("a silent client closed", got.find(std::string("\x88\x02\x03\xf0", 4)) != std::string::npos, std::to_string(got.size()));

  // A program's line for the host alone (Wormhole Show's): a page of the app refused too.
  LocalServer hostOnly(port + 1, token, false);
  hostOnly.poll(now);
  Socket refused = dial(port + 1);
  put(refused, upgrade("https://wormhole.kp1.dev"));
  got = pump(hostOnly, now, refused, heard, has("\r\n\r\n"));
  check("a host-only line refuses even the app's page", got.rfind("HTTP/1.1 403", 0) == 0);

  for (Socket s : {page, evil, guess, host, quiet, refused}) closeSocket(s);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc == 3 && std::strcmp(argv[1], "--fixture") == 0) return fixture(argv[2]);
  parts();
  socket();
  std::printf(failures ? "\n%d local line check(s) failed\n" : "\nAll local line checks passed\n", failures);
  return failures ? 1 : 0;
}
