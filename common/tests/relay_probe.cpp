// The Jam Plugin's relay client, driven from outside for `npm run jamrelay`
// (tools/jamrelay-check.mjs), which runs the relay's own code behind it.
// The same `RelayClient` and `KeyStore` the plugin runs (lib/); only the
// driver here is the test's.
//
//   jam_relay_probe --store <file> [--show]
//     `--show` drives Wormhole Show's client (`PeerKind::Show`), else Wormhole Jam's.
//     Piped: one JSON command a line on stdin - {"do":"join","text"}, "rejoin",
//     "leave", "forget", "open", {"do":"text","text"}, {"do":"close","code"},
//     "tick", {"do":"candidates","list"}, "quit" - each with its time `t` (ms);
//     after each, one line on stdout: {"actions":[...],"notes":[...],"status":{...}}. A
//     `save` action is carried out at once, into the store's file.
//
//   jam_relay_probe --store <file> --socket --join <text> --candidates <json>
//                   --until <phase> [--peers <n>] [--timeout <ms>]
//     Through the real socket (lib/JamWebSocket.h; Windows only): joins, and
//     answers STUN with the given candidates; exits 0 once the client is in
//     `phase` with at least `n` peers, 1 at the timeout. Each status a line.

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "JamJson.h"
#include "JamRelayClient.h"
#include "JamWebSocket.h"

using namespace wormhole::jam;

namespace {

Json statusJson(const RelayClient& client) {
  const auto s = client.status();
  Json peers = Json::array();
  for (const auto& p : s.peers) peers.push(Json::object({{"id", p.id}, {"name", p.name}, {"conductor", p.conductor}, {"candidates", candidatesJson(p.candidates)}}));
  return Json::object({{"phase", phaseName(s.phase)}, {"words", s.words}, {"relay", s.relay}, {"room", s.room}, {"keyName", s.keyName},
                       {"conductor", s.conductor}, {"peers", peers}, {"candidates", candidatesJson(s.candidates)}, {"problem", s.problem},
                       {"hearsNotes", s.hearsNotes}});
}

const char* kindName(RelayClient::Action::Kind kind) {
  switch (kind) {
    case RelayClient::Action::Kind::Connect: return "connect";
    case RelayClient::Action::Kind::Send: return "send";
    case RelayClient::Action::Kind::Close: return "close";
    case RelayClient::Action::Kind::Save: return "save";
    case RelayClient::Action::Kind::Stun: return "stun";
  }
  return "?";
}

Json actionJson(const RelayClient::Action& a) {
  Json one = Json::object({{"kind", kindName(a.kind)}});
  if (!a.text.empty()) one.set("text", a.text);
  if (a.kind == RelayClient::Action::Kind::Stun) {
    Json stun = Json::array();
    for (const auto& s : a.stun) stun.push(s);
    one.set("stun", stun);
  }
  return one;
}

std::string arg(int argc, char** argv, const char* name, const char* fallback = "") {
  for (int i = 1; i + 1 < argc; ++i)
    if (std::strcmp(argv[i], name) == 0) return argv[i + 1];
  return fallback;
}

bool flag(int argc, char** argv, const char* name) {
  for (int i = 1; i < argc; ++i)
    if (std::strcmp(argv[i], name) == 0) return true;
  return false;
}

int piped(const std::string& storeFile, PeerKind kind) {
  RelayClient client(KeyStore::load(storeFile), kind);
  std::string line;
  while (std::getline(std::cin, line)) {
    const auto command = Json::parse(line);
    if (!command) {
      std::printf("{\"error\":\"not JSON\"}\n");
      std::fflush(stdout);
      continue;
    }
    const std::string what = (*command)["do"].str();
    const double t = (*command)["t"].numberOr(0);
    Json reply = Json::object();
    if (what == "quit") break;
    if (what == "join") {
      const auto joined = client.join((*command)["text"].str(), t);
      if (!joined) reply.set("error", joined.error);
    } else if (what == "rejoin") {
      reply.set("rejoined", client.rejoin(t));
    } else if (what == "leave") {
      client.leave();
    } else if (what == "forget") {
      client.forgetKey();
    } else if (what == "open") {
      client.opened(t);
    } else if (what == "text") {
      client.received((*command)["text"].str(), t);
    } else if (what == "close") {
      client.closed(static_cast<int>((*command)["code"].numberOr(1006)), t);
    } else if (what == "tick") {
      client.tick(t);
    } else if (what == "candidates") {
      client.setCandidates(candidatesFrom((*command)["list"]));
    }
    Json actions = Json::array();
    for (const auto& a : client.take()) {
      if (a.kind == RelayClient::Action::Kind::Save && !client.store().save(storeFile)) reply.set("error", "could not save the key store");
      actions.push(actionJson(a));
    }
    reply.set("actions", actions);
    // The players' notes the client read, as the plugin's link hands them to its board.
    Json notes = Json::array();
    for (const auto& n : client.takeNotes()) {
      if (n.kind == NoteEvent::Kind::Release) notes.push(Json::object({{"release", n.ch}}));
      else notes.push(Json::object({{"ch", n.ch}, {"on", n.on}, {"p", n.p}, {"v", n.v}}));
    }
    reply.set("notes", notes);
    reply.set("status", statusJson(client));
    double concert = 0;
    if (client.concertTime(t, concert)) reply.set("concert", concert);
    std::printf("%s\n", reply.dump().c_str());
    std::fflush(stdout);
  }
  return 0;
}

int socketed(int argc, char** argv, const std::string& storeFile) {
  if (!WebSocket::available()) {
    std::printf("{\"error\":\"no socket in this build\"}\n");
    return 2;
  }
  const auto given = Json::parse(arg(argc, argv, "--candidates", "[]"));
  const auto candidates = given ? candidatesFrom(*given) : std::vector<Candidate>{};
  const std::string until = arg(argc, argv, "--until", "joined");
  const size_t peers = static_cast<size_t>(std::stoul(arg(argc, argv, "--peers", "0")));
  const double timeoutMs = std::stod(arg(argc, argv, "--timeout", "15000"));

  struct Event { int kind; std::string text; int code; int generation; };  // 0 opened, 1 text, 2 closed
  std::mutex lock;
  std::condition_variable wake;
  std::deque<Event> events;
  auto push = [&](Event e) {
    {
      std::lock_guard<std::mutex> hold(lock);
      events.push_back(std::move(e));
    }
    wake.notify_one();
  };

  const auto start = std::chrono::steady_clock::now();
  auto now = [&] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(); };

  RelayClient client(KeyStore::load(storeFile), flag(argc, argv, "--show") ? PeerKind::Show : PeerKind::Jam);
  std::unique_ptr<WebSocket> socket;
  int generation = 0;
  std::string last;

  auto carryOut = [&] {
    // Until nothing is left: carrying one out can ask for another (the STUN answer's
    // candidates are a Send), which would otherwise wait for the next pass.
    for (auto actions = client.take(); !actions.empty(); actions = client.take())
    for (const auto& a : actions) {
      switch (a.kind) {
        case RelayClient::Action::Kind::Connect: {
          if (socket) socket->close();
          const int mine = ++generation;
          WebSocket::Events on;
          on.opened = [&, mine] { push({0, {}, 0, mine}); };
          on.text = [&, mine](const std::string& text) { push({1, text, 0, mine}); };
          on.closed = [&, mine](int code) { push({2, {}, code, mine}); };
          socket = WebSocket::open(a.text, on);
          if (!socket) push({2, {}, 1006, mine});
          break;
        }
        case RelayClient::Action::Kind::Send:
          if (socket) socket->send(a.text);
          break;
        case RelayClient::Action::Kind::Close:
          if (socket) socket->close();
          socket.reset();
          break;
        case RelayClient::Action::Kind::Save:
          client.store().save(storeFile);
          break;
        case RelayClient::Action::Kind::Stun:
          client.setCandidates(candidates);  // the test's answer, in place of a STUN server
          break;
      }
    }
    const std::string shown = statusJson(client).dump();
    if (shown != last) {
      std::printf("%s\n", shown.c_str());
      std::fflush(stdout);
      last = shown;
    }
  };

  const auto joined = client.join(arg(argc, argv, "--join"), now());
  if (!joined) {
    std::printf("{\"error\":%s}\n", Json(joined.error).dump().c_str());
    return 1;
  }
  carryOut();
  int result = 1;
  while (now() < timeoutMs) {
    std::deque<Event> got;
    {
      std::unique_lock<std::mutex> hold(lock);
      wake.wait_for(hold, std::chrono::milliseconds(100), [&] { return !events.empty(); });
      got.swap(events);
    }
    for (const auto& e : got) {
      if (e.generation != generation) continue;  // an older socket's
      if (e.kind == 0) client.opened(now());
      else if (e.kind == 1) client.received(e.text, now());
      else client.closed(e.code, now());
      carryOut();
    }
    client.tick(now());
    carryOut();
    if (std::string(phaseName(client.phase())) == until && client.status().peers.size() >= peers) {
      result = 0;
      break;
    }
  }
  if (socket) socket->close();
  return result;
}

}  // namespace

int main(int argc, char** argv) {
  const std::string storeFile = arg(argc, argv, "--store");
  if (storeFile.empty()) {
    std::fprintf(stderr, "jam_relay_probe --store <file> [--socket ...]\n");
    return 2;
  }
  return flag(argc, argv, "--socket") ? socketed(argc, argv, storeFile) : piped(storeFile, flag(argc, argv, "--show") ? PeerKind::Show : PeerKind::Jam);
}
