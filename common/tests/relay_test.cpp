// The Jam Plugin joining a show, its plain parts (lib/): the relay's JSON,
// the code or link a player pastes, the key store kept outside the DAW's
// project, the candidates and STUN, and the relay client's steps on a
// scripted relay. The same client against the relay's own code is
// `npm run jamrelay` (tools/jamrelay-check.mjs, CTest's `relay_client`).
//
//   relay_test                      the parts
//   relay_test --invites <file>     every case core/'s `inviteOf` read, read the same here

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "JamInvite.h"
#include "JamJson.h"
#include "JamKeyStore.h"
#include "JamPeers.h"
#include "JamRelayClient.h"
#include "JamWebSocket.h"

using namespace wormhole::jam;

namespace {

int failures = 0;

void check(const std::string& label, bool ok, const std::string& detail = "") {
  std::printf("%s %s%s%s\n", ok ? "  ok  " : " FAIL ", label.c_str(), detail.empty() ? "" : "   ", detail.c_str());
  if (!ok) ++failures;
}

void heading(const char* text) { std::printf("\n%s\n", text); }

int invites(const char* file) {
  std::ifstream in(file, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  const auto doc = Json::parse(text.str());
  if (!doc) {
    std::printf(" FAIL the fixture %s is not JSON\n", file);
    return 1;
  }
  check("core/hostedapp.js's relay, the same here", (*doc)["hostedRelay"].str() == kHostedRelay, (*doc)["hostedRelay"].str());
  const auto& origins = (*doc)["hostedOrigins"].items();
  bool same = origins.size() == kHostedOriginCount;
  for (size_t i = 0; same && i < kHostedOriginCount; ++i) same = origins[i].str() == kHostedOrigins[i];
  check("and its origins", same);
  int cases = 0;
  for (const auto& one : (*doc)["cases"].items()) {
    ++cases;
    const std::string input = one["input"].str();
    const auto got = inviteOf(input);
    if (one.has("error")) {
      check("refused as core/ refuses it: " + input, !got && got.error == one["error"].str(), got ? "read" : got.error);
    } else {
      const bool same = got && got.value->code == one["code"].stringOr("") && got.value->room == one["room"].stringOr("") && got.value->relay == one["relay"].stringOr("");
      check("read as core/ reads it: " + input, same, got ? got.value->code + " | " + got.value->room + " | " + got.value->relay : got.error);
    }
  }
  check("the fixture had cases", cases > 10, std::to_string(cases));
  for (const auto& one : (*doc)["relays"].items()) {
    const auto got = relayBaseOf(one["input"].str());
    if (one.has("error")) check("a relay refused as `relayBaseOf`: " + one["input"].str(), !got && got.error == one["error"].str(), got ? *got.value : got.error);
    else check("a relay as `relayBaseOf`: " + one["input"].str(), got && *got.value == one["relay"].str(), got ? *got.value : got.error);
  }
  std::printf(failures ? "\n%d invite check(s) failed\n" : "\nAll invite checks passed\n", failures);
  return failures ? 1 : 0;
}

void json() {
  heading("JSON");
  const auto doc = Json::parse(R"({"type":"welcome","n":-1.5e3,"ok":true,"none":null,"list":[1,"a\u00e9\ud83c\udfb8",{"x":[]}],"s":"q\"\\/\n"})");
  check("a relay message read", doc && (*doc)["type"].str() == "welcome" && (*doc)["n"].numberOr(0) == -1500 && (*doc)["ok"].boolOr(false) && (*doc)["none"].isNull());
  check("\\u escapes and a surrogate pair as UTF-8", doc && (*doc)["list"].items()[1].str() == "a\xC3\xA9\xF0\x9F\x8E\xB8");
  check("written back as JSON.stringify writes it", doc && doc->dump() == R"({"type":"welcome","n":-1500,"ok":true,"none":null,"list":[1,"aé🎸",{"x":[]}],"s":"q\"\\/\n"})", doc ? doc->dump() : "");
  check("numbers: integers bare, fractions shortest", Json(5).dump() == "5" && Json(0.1).dump() == "0.1" && Json(1765103401234.0).dump() == "1765103401234" && Json(-0.0).dump() == "0");
  check("a control character escaped", Json(std::string("a\x01")).dump() == "\"a\\u0001\"");
  bool strict = true;
  for (const char* bad : {"", "{", "[1,]", "{\"a\":1,}", "01", "1.", "\"\x01\"", "\"\\ud800\"", "\"\\x\"", "nul", "{} x", "{\"a\" 1}"})
    strict = strict && !Json::parse(bad);
  check("not JSON is not read", strict);
  std::string deep(Json::kMaxDepth + 2, '[');
  deep += std::string(Json::kMaxDepth + 2, ']');
  check("nested too deep is not read", !Json::parse(deep));
  check("a missing member is null, a wrong type its fallback", doc && (*doc)["nope"].isNull() && (*doc)["type"].numberOr(7) == 7 && (*doc)["n"].str().empty());
}

void codes() {
  heading("Codes and links");
  // The check character: a code typed wrong in one place is caught (as `npm run pair` measures for its codes).
  const auto good = readCode("7kq2 m9xd f4ta");
  check("a code read whatever its case and spacing - or caught as a typo", !good || good.value->size() == 15);
  int caught = 0, tried = 0;
  const std::string base = "0123456789AB";
  // A code made the one way, then each place changed.
  std::string made;
  {
    const char* a = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
    int sum = 0;
    for (size_t i = 0; i < base.size(); ++i) sum += static_cast<int>(i + 1) * static_cast<int>(std::strchr(a, base[i]) - a);
    made = base + a[sum % 31];
  }
  const auto read = readCode(made);
  check("a code with its check read, written XXXX-XXXX-XXXXC", read && *read.value == "0123-4567-89AB" + made.substr(12));
  for (size_t i = 0; i < 12; ++i) {
    std::string typo = made;
    typo[i] = typo[i] == '5' ? '6' : '5';
    ++tried;
    if (!readCode(typo)) ++caught;
  }
  check("one character wrong: caught", caught == tried, std::to_string(caught) + " of " + std::to_string(tried));
  check("O read as 0, I and L as 1", readCode(made.substr(0, 1) == "0" ? "o" + made.substr(1) : made).value.has_value());
  check("a link's address for the room", roomAddress("wss://r.example", "show-1") == "wss://r.example/relay/show-1");
  SocketAddress a;
  check("a wss address dialled on 443", socketAddressOf("wss://r.example/relay/x", a) && a.secure && a.port == 443 && a.host == "r.example" && a.path == "/relay/x");
  check("a ws address on its port", socketAddressOf("ws://127.0.0.1:8787/relay/x", a) && !a.secure && a.port == 8787 && a.host == "127.0.0.1");
  check("an IPv6 one without its brackets", socketAddressOf("ws://[::1]:9/relay/x", a) && a.host == "::1" && a.port == 9);
  check("not an http one", !socketAddressOf("https://r.example/relay/x", a));
}

void store() {
  heading("The key store");
  KeyStore s;
  s.current = "wss://wormhole-relay.kp1-wormhole.workers.dev";
  s.setRoom(s.current, "piotr-show");
  s.setKey(s.current, {"abcdef01", "Ola", std::string(32, 'a'), false});
  s.setRoom("ws://localhost:8787", "lab-test");
  const KeyStore back = KeyStore::read(s.write());
  check("written and read back", back.current == s.current && back.find(s.current) && back.find(s.current)->room == "piotr-show" && back.find(s.current)->key == s.find(s.current)->key && back.find("ws://localhost:8787"));
  const auto bad = KeyStore::read(R"({"wormhole":"jam-keys","version":1,"current":"x","relays":{
    "wss://ok.example":{"room":"bad room!","key":{"id":"ABCDEF01","name":"X","secret":"aa"}},
    "https://not-a-base.example":{"room":"r"},
    "wss://good.example":{"room":"r","key":{"id":"abcdef02","name":"Kuba","secret":")" + std::string(32, 'b') + R"("}}}})");
  check("malformed keys, rooms and relays dropped", !bad.find("wss://ok.example") && !bad.find("https://not-a-base.example") && bad.find("wss://good.example") && bad.find("wss://good.example")->key->name == "Kuba");
  check("a current relay not kept is no current", bad.current.empty());
  const auto old = KeyStore::read(R"({"wormhole":"jam-keys","version":1,"current":"wss://old.example","relays":{
    "wss://old.example":{"room":"r","key":{"id":"abcdef03","name":"P","secret":")" + std::string(32, 'c') + R"(","performer":true}}}})");
  check("a file from before the conductor was named: its performer key read as the conductor's, written so",
        old.find("wss://old.example") && old.find("wss://old.example")->key->conductor && old.write().find("\"conductor\":true") != std::string::npos && old.write().find("performer") == std::string::npos);
  check("not the store's file: empty", KeyStore::read("{\"relays\":{}}").relays.empty() && KeyStore::read("nonsense").relays.empty());
  const auto dir = std::filesystem::temp_directory_path() / "wormhole-jam-store-test";
  std::filesystem::remove_all(dir);
  const auto file = dir / "Wormhole" / KeyStore::kFileName;
  check("saved, its folder made", s.save(file) && std::filesystem::exists(file) && !std::filesystem::exists(file.string() + ".tmp"));
  check("loaded back", KeyStore::load(file).find(s.current)->key->secret == std::string(32, 'a'));
  check("a missing file is an empty store", KeyStore::load(dir / "none.json").relays.empty());
  KeyStore f = back;
  f.forgetKey(f.current);
  check("a key forgotten, its show kept", f.find(f.current) && !f.find(f.current)->key && f.find(f.current)->room == "piotr-show");
  std::filesystem::remove_all(dir);
  // And never in the DAW's project: each plugin's saved state drops a key
  // smuggled into it (jam/tests/state_test.cpp, show/tests/show_state_test.cpp).
}

void peers() {
  heading("Candidates and STUN");
  check("IP literals as core/ takes them", candidateIp("10.0.0.1") && candidateIp("2001:DB8::1").value() == "2001:db8::1" && candidateIp("fe80:0:0:0:0:0:0:1"));
  bool refused = true;
  for (const char* bad : {"relay.example.com", "256.1.1.1", "1.2.3", "1:2:3", "1::2::3", "12345::1", "::ffff:1.2.3.4", "01.2.3.4", ""})
    refused = refused && !candidateIp(bad);
  check("not a name, nor a broken address", refused);
  const auto list = candidatesOf({"127.0.0.1", "169.254.3.4", "203.0.113.9", "fe80::1", "192.168.1.20", "2001:db8::5", "10.0.0.7"}, 50123, Candidate{"srflx", "198.51.100.4", 61000});
  const bool order = list.size() == 3 && list[0] == Candidate{"host", "192.168.1.20", 50123} && list[1] == Candidate{"host", "10.0.0.7", 50123} && list[2] == Candidate{"srflx", "198.51.100.4", 61000};
  check("private LAN first, two at most, then the public one; no loopback or link-local", order, candidatesJson(list).dump());
  check("the public one dropped where it is a LAN one", candidatesOf({"203.0.113.9"}, 9000, Candidate{"srflx", "203.0.113.9", 9000}).size() == 1);
  check("at most four", candidatesOf({"10.0.0.1", "10.0.0.2", "10.0.0.3"}, 1, Candidate{"srflx", "1.2.3.4", 2}).size() <= kMaxCandidates);
  check("no port, no candidates", candidatesOf({"10.0.0.1"}, 0, std::nullopt).empty());
  check("read back from a peers list, a bad one dropped", candidatesFrom(*Json::parse(R"([{"kind":"host","ip":"10.0.0.1","port":9},{"kind":"host","ip":"x","port":9},{"kind":"tcp","ip":"10.0.0.1","port":9},{"kind":"srflx","ip":"1.2.3.4","port":70000}])")).size() == 1);

  const auto server = stunServerOf("stun:stun.cloudflare.com:3478");
  check("a STUN server from the welcome", server && server->host == "stun.cloudflare.com" && server->port == 3478);
  check("its port 3478 when none is said; an IPv6 one in brackets", stunServerOf("stun:example.net")->port == 3478 && stunServerOf("stun:[2001:db8::1]:5349")->host == "2001:db8::1");
  check("not a turn: one", !stunServerOf("turn:example.net"));

  // RFC 5769, 2.2: the sample IPv4 response (its MESSAGE-INTEGRITY's 20 bytes zeroed: not checked here, as a plain Binding has none to check).
  const StunId id = {0xb7, 0xe7, 0xa7, 0x01, 0xbc, 0x34, 0xd6, 0x86, 0xfa, 0x87, 0xdf, 0xae};
  const auto request = stunRequest(id);
  check("a Binding request: 20 bytes, the cookie, the id", request.size() == 20 && request[0] == 0 && request[1] == 1 && request[4] == 0x21 && request[7] == 0x42 && request[8] == 0xb7 && request[19] == 0xae);
  std::uint8_t v4[] = {0x01, 0x01, 0x00, 0x3c, 0x21, 0x12, 0xa4, 0x42, 0xb7, 0xe7, 0xa7, 0x01, 0xbc, 0x34, 0xd6, 0x86, 0xfa, 0x87, 0xdf, 0xae,
                       0x80, 0x22, 0x00, 0x0b, 0x74, 0x65, 0x73, 0x74, 0x20, 0x76, 0x65, 0x63, 0x74, 0x6f, 0x72, 0x20,
                       0x00, 0x20, 0x00, 0x08, 0x00, 0x01, 0xa1, 0x47, 0xe1, 0x12, 0xa6, 0x43,
                       0x00, 0x08, 0x00, 0x14, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                       0x80, 0x28, 0x00, 0x04, 0xc0, 0x7d, 0x4c, 0x96};
  const auto mapped = stunMapped(v4, sizeof v4, id);
  check("RFC 5769's IPv4 sample: 192.0.2.1 port 32853", mapped && mapped->ip == "192.0.2.1" && mapped->port == 32853 && mapped->kind == "srflx", mapped ? mapped->ip + ":" + std::to_string(mapped->port) : "none");
  StunId other = id;
  other[0] ^= 1;
  check("another transaction's answer is not this one's", !stunMapped(v4, sizeof v4, other));
  check("cut short, not read", !stunMapped(v4, 30, id));
  // RFC 5769, 2.3's address, IPv6: 2001:db8:1234:5678:11:2233:4455:6677 port 32853, made by xoring.
  const std::uint8_t addr[16] = {0x20, 0x01, 0x0d, 0xb8, 0x12, 0x34, 0x56, 0x78, 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77};
  std::vector<std::uint8_t> v6 = {0x01, 0x01, 0x00, 0x18, 0x21, 0x12, 0xa4, 0x42};
  v6.insert(v6.end(), id.begin(), id.end());
  const std::vector<std::uint8_t> attr = {0x00, 0x20, 0x00, 0x14, 0x00, 0x02, static_cast<std::uint8_t>(0x80 ^ 0x21), static_cast<std::uint8_t>(0x55 ^ 0x12)};
  v6.insert(v6.end(), attr.begin(), attr.end());
  for (int i = 0; i < 16; ++i) v6.push_back(static_cast<std::uint8_t>(addr[i] ^ v6[static_cast<size_t>(4 + i)]));
  const auto mapped6 = stunMapped(v6.data(), v6.size(), id);
  check("RFC 5769's IPv6 address, written short", mapped6 && mapped6->ip == "2001:db8:1234:5678:11:2233:4455:6677" && mapped6->port == 32853, mapped6 ? mapped6->ip : "none");
}

// A scripted relay: what the client sends, and the relay's answers by hand.
struct Script {
  RelayClient client;
  std::vector<RelayClient::Action> last;
  explicit Script(KeyStore s = {}, PeerKind kind = PeerKind::Jam) : client(std::move(s), kind) {}
  const std::vector<RelayClient::Action>& run() { return last = client.take(); }
  bool sent(const std::string& fragment) const {
    for (const auto& a : last)
      if (a.kind == RelayClient::Action::Kind::Send && a.text.find(fragment) != std::string::npos) return true;
    return false;
  }
  bool did(RelayClient::Action::Kind kind) const {
    for (const auto& a : last)
      if (a.kind == kind) return true;
    return false;
  }
};

void client() {
  heading("The relay client, on a scripted relay");
  const std::string code = *readCode("0123456789AB" + std::string(1, "0123456789ABCDEFGHJKMNPQRSTVWXYZ"[(1 * 0 + 2 * 1 + 3 * 2 + 4 * 3 + 5 * 4 + 6 * 5 + 7 * 6 + 8 * 7 + 9 * 8 + 10 * 9 + 11 * 10 + 12 * 11) % 31])).value;
  const std::string link = "https://wormhole.kp1.dev/app/?room=piotr-show#key=" + code;
  const std::string secret(32, 'c');
  Script s;

  check("a code alone with no show joined before: said, nothing done", !s.client.join(code, 0) && s.run().empty());
  check("a link with a typo: refused before anything is sent", !s.client.join("https://wormhole.kp1.dev/app/?room=x#key=0123-4567-89AB0", 0) && s.run().empty());
  check("the key's link joined: the show's address dialled, the show kept", s.client.join(link, 0) && s.run().size() == 2 && s.last[0].kind == RelayClient::Action::Kind::Save && s.last[1].text == "wss://wormhole-relay.kp1-wormhole.workers.dev/relay/piotr-show");
  s.client.opened(10);
  s.run();
  check("opened: hello as an audio peer, no key yet", s.sent(R"({"type":"hello","peer":"audio"})"));
  s.client.received(R"({"type":"welcome","peer":"audio","you":7,"now":12.5,"admitted":false,"conductor":false,"key":null,"stun":[],"peers":[]})", 20);
  s.run();
  check("not admitted: the code opened", s.sent(R"({"type":"key","code":")" + code + "\"}") && s.client.phase() == RelayClient::Phase::Opening);
  s.client.received(R"({"type":"key","id":"abcdef01","name":"Ola","secret":")" + secret + "\"}", 30);
  s.run();
  check("the secret kept, saved, and hello again with it", s.did(RelayClient::Action::Kind::Save) && s.sent(R"("bandKey":")" + secret) && s.client.store().find(s.client.status().relay)->key->secret == secret);
  s.client.received(R"({"type":"welcome","peer":"audio","you":7,"now":13,"admitted":true,"conductor":false,"key":{"id":"abcdef01","name":"Ola"},"stun":["stun:stun.cloudflare.com:3478"],"peers":[{"id":3,"name":"Conductor","conductor":true,"candidates":[{"kind":"host","ip":"10.0.0.2","port":9000}]}]})", 40);
  s.run();
  check("admitted: joined as Ola, the conductor's plugin heard", s.client.phase() == RelayClient::Phase::Joined && s.client.status().keyName == "Ola" && s.client.status().peers.size() == 1 && s.client.status().peers[0].candidates[0].port == 9000, s.client.status().words);
  check("STUN asked of the welcome's server", s.did(RelayClient::Action::Kind::Stun) && s.last.back().stun.at(0) == "stun:stun.cloudflare.com:3478");
  check("no empty candidates said before STUN answers", !s.sent("\"peer\""));
  const std::vector<Candidate> here = {{"host", "192.168.1.20", 50123}, {"srflx", "198.51.100.4", 61000}};
  s.client.setCandidates(here);
  s.run();
  check("its candidates said, and that it does not mix yet", s.sent(R"({"type":"peer","candidates":[{"kind":"host","ip":"192.168.1.20","port":50123},{"kind":"srflx","ip":"198.51.100.4","port":61000}],"mixes":false})"));
  s.client.setCandidates(here);
  check("the same again: not said twice", s.run().empty());
  s.client.tick(41);
  s.run();
  check("a ping at once, for the clock", s.sent(R"({"type":"ping","id":1,"sent":41})"));
  s.client.received(R"({"type":"pong","id":1,"sent":41,"relay":100.25})", 61);
  double t = 0;
  check("the concert's time from the pong: its middle", s.client.concertTime(61, t) && std::fabs(t - (100.25 + 0.010)) < 1e-9, std::to_string(t));
  s.client.tick(1000);
  check("no ping again before 5 s", s.run().empty());
  s.client.received(R"({"type":"peers","list":[{"id":3,"name":"Conductor","conductor":true,"candidates":[]},{"id":9,"name":"Kuba","conductor":false,"candidates":[{"kind":"srflx","ip":"203.0.113.5","port":4000}]}]})", 1100);
  check("a new peers list replaces the old", s.client.status().peers.size() == 2 && s.client.status().peers[1].name == "Kuba");

  // The mixer (*Who mixes for the listeners without Live*): the room names it in every list.
  check("its id in the room from the welcome; nobody mixes yet", s.client.status().you == "7" && s.client.status().mixer.empty() && !s.client.status().mixing);
  s.client.sendMix(R"({"type":"mix"})");
  check("no chunk sent while not the mixer", s.run().empty());
  s.client.setMixes(true);
  s.run();
  check("its band's audio running: it says it can mix", s.sent(R"("mixes":true)"));
  s.client.tick(6000);
  s.run();
  s.client.received(R"({"type":"pong","id":2,"sent":6000,"relay":106.2})", 6030);
  s.run();
  check("two pongs back: its line said, round trip and spread in ms", s.sent(R"("line":{"rtt":30,"jitter":10})"));
  s.client.received(R"({"type":"peers","list":[{"id":9,"name":"Kuba","conductor":false,"candidates":[]}],"mixer":7})", 6100);
  check("the room chose it: it mixes", s.client.status().mixing && s.client.status().mixer == "7");
  s.client.sendMix(R"({"type":"mix","seq":1})");
  s.run();
  check("its chunks go to the relay as they are", s.sent(R"({"type":"mix","seq":1})"));
  s.client.received(R"({"type":"peers","list":[{"id":9,"name":"Kuba","conductor":false,"candidates":[]}],"mixer":9})", 6200);
  s.client.sendMix(R"({"type":"mix","seq":2})");
  check("handed on to Kuba: it stops", !s.client.status().mixing && s.run().empty());
  check("no backing said: not Live's", !s.client.status().liveBacks);
  s.client.received(R"({"type":"peers","list":[],"mixer":null,"backing":"live"})", 6300);
  check("nobody mixes, and Live carries the band: said so", s.client.status().mixer.empty() && s.client.status().liveBacks);
  // The conductor's pick (*The mixer, built*): heard by every plugin, made only by the conductor's.
  s.client.received(R"({"type":"peers","list":[{"id":9,"name":"Kuba","conductor":false,"candidates":[]}],"mixer":9,"pinned":9})", 6400);
  check("the conductor's pick heard; a list with no backing keeps the last one said", s.client.status().pinned == "9" && s.client.status().mixer == "9" && s.client.status().liveBacks);
  s.client.received(R"({"type":"peers","list":[{"id":9,"name":"Kuba","conductor":false,"candidates":[]}],"mixer":9,"pinned":9,"backing":"stems"})", 6450);
  check("the backing back to the stems: Live no longer carries the band", !s.client.status().liveBacks);
  check("a band member's plugin cannot pick", !s.client.pinMixer("7") && s.run().empty());

  // The conductor's own plugin picks.
  Script lead;
  lead.client.join(link, 0);
  lead.client.opened(1);
  lead.client.received(R"({"type":"welcome","peer":"audio","you":3,"now":1,"admitted":true,"conductor":true,"key":null,"stun":[],"peers":[{"id":9,"name":"Kuba","conductor":false,"candidates":[]}],"mixer":9,"pinned":null})", 2);
  lead.run();
  check("the conductor's plugin: told so, nothing pinned", lead.client.status().conductor && lead.client.status().pinned.empty() && lead.client.status().mixer == "9");
  check("it pins itself: the id as a number", lead.client.pinMixer("3") && lead.run().size() == 1 && lead.sent(R"({"type":"mixer","pin":3})"));
  lead.client.received(R"({"type":"mixer","pin":3,"mixer":3})", 3);
  check("the relay's answer: pinned, and it mixes", lead.client.status().pinned == "3" && lead.client.status().mixing);
  check("left to the room again: null", lead.client.pinMixer("") && lead.run().size() == 1 && lead.sent(R"({"type":"mixer","pin":null})"));
  check("not an id: nothing sent", !lead.client.pinMixer("3x") && lead.run().empty());
  lead.client.closed(1006, 4);
  check("lost: the pick forgotten until the next welcome", lead.client.status().pinned.empty() && !lead.client.pinMixer("3"));

  // Lost, and back.
  s.client.closed(1006, 2000);
  s.run();
  check("lost: waiting, trying again in 1 s", s.client.phase() == RelayClient::Phase::Waiting && s.client.retryAt() == 3000 && s.client.status().peers.empty());
  s.client.tick(2999);
  check("not before", s.run().empty());
  s.client.tick(3000);
  s.run();
  check("then dialled again", s.did(RelayClient::Action::Kind::Connect));
  s.client.closed(1006, 3100);
  s.client.tick(5100);
  s.run();
  check("never reached: the wait doubles", s.client.phase() == RelayClient::Phase::Connecting);
  s.client.opened(5200);
  s.run();
  check("back: hello with the kept key, no code", s.sent(R"("bandKey":")" + secret) && !s.sent("\"key\",\"code\""));
  s.client.received(R"({"type":"welcome","peer":"audio","you":11,"now":20,"admitted":true,"conductor":false,"key":{"id":"abcdef01","name":"Ola"},"stun":[],"peers":[]})", 5300);
  s.run();
  check("candidates said again on a new socket", s.sent("\"type\":\"peer\""));

  // Replaced by another plugin with the key.
  s.client.received(R"({"type":"refused","reason":"This band key opened another Wormhole Jam, which takes its place: one Jam a player.","replaced":true})", 6000);
  s.client.closed(kPeerReplacedCode, 6001);
  s.client.tick(60000);
  check("replaced: not back by itself, however long", s.run().empty() && s.client.phase() == RelayClient::Phase::Replaced);
  check("nor on a close 4009 alone", [&] {
    Script r(s.client.store());
    r.client.rejoin(0);
    r.client.opened(1);
    r.run();
    r.client.closed(kPeerReplacedCode, 2);
    r.client.tick(100000);
    r.run();
    return r.client.phase() == RelayClient::Phase::Replaced && !r.did(RelayClient::Action::Kind::Connect);
  }());

  // A new start: the kept key, straight in.
  Script again(s.client.store());
  check("loaded again: rejoins the kept show with the kept key", again.client.rejoin(0) && again.run().size() == 1);
  again.client.opened(1);
  again.run();
  check("hello with the key, no code", again.sent(R"("bandKey":")" + secret));
  again.client.received(R"({"type":"key","revoked":true})", 2);
  again.run();
  again.client.closed(1000, 3);
  again.client.tick(100000);
  check("revoked: the key forgotten, saved, not back by itself", again.client.phase() == RelayClient::Phase::Revoked && !again.client.store().find(again.client.status().relay)->key && again.did(RelayClient::Action::Kind::Save) && again.run().empty());

  // A code the relay will not take.
  Script spent;
  spent.client.join(link, 0);
  spent.client.opened(1);
  spent.client.received(R"({"type":"welcome","peer":"audio","you":1,"now":1,"admitted":false,"conductor":false,"key":null,"stun":[],"peers":[]})", 2);
  spent.run();
  spent.client.received(R"({"type":"refused","reason":"key: this band key was already opened on another device"})", 3);
  spent.run();
  check("a spent code: said, the socket closed, not tried again", spent.client.phase() == RelayClient::Phase::Refused && spent.did(RelayClient::Action::Kind::Close) && spent.client.status().words.find("already opened") != std::string::npos);
  spent.client.closed(1000, 4);
  spent.client.tick(100000);
  check("and nothing more", spent.run().empty());

  // A kept key the relay no longer knows.
  KeyStore stale;
  stale.current = "wss://r.example";
  stale.setRoom("wss://r.example", "show");
  stale.setKey("wss://r.example", {"abcdef09", "Ola", std::string(32, 'd'), false});
  Script gone(stale);
  gone.client.rejoin(0);
  gone.client.opened(1);
  gone.client.received(R"({"type":"welcome","peer":"audio","you":1,"now":1,"admitted":false,"conductor":false,"key":null,"keyRefused":true,"stun":[],"peers":[]})", 2);
  gone.run();
  check("a kept key refused: forgotten, saved, said, closed", gone.client.phase() == RelayClient::Phase::Refused && !gone.client.store().find("wss://r.example")->key && gone.did(RelayClient::Action::Kind::Save) && gone.did(RelayClient::Action::Kind::Close));

  // A new code pasted with a key already kept for the relay: the code opened, not the old key.
  KeyStore kept;
  kept.current = "wss://wormhole-relay.kp1-wormhole.workers.dev";
  kept.setRoom(kept.current, "piotr-show");
  kept.setKey(kept.current, {"abcdef02", "Live", std::string(32, 'e'), false});
  Script newer(kept);
  newer.client.join(link, 0);
  newer.client.opened(1);
  newer.run();
  check("a code pasted over a kept key: hello without the kept key", newer.sent(R"({"type":"hello","peer":"audio"})") && !newer.sent(std::string(32, 'e')));
  newer.client.received(R"({"type":"welcome","peer":"audio","you":1,"now":1,"admitted":false,"conductor":false,"key":null,"stun":[],"peers":[]})", 2);
  newer.run();
  check("and the new code opened", newer.sent(R"({"type":"key","code":")" + code + "\"}"));
  newer.client.received(R"({"type":"key","id":"abcdef03","name":"Standalone","secret":")" + std::string(32, 'f') + "\"}", 3);
  newer.run();
  check("its key replacing the kept one, said in the next hello", newer.sent(R"("bandKey":")" + std::string(32, 'f')) && newer.client.store().find(kept.current)->key->name == "Standalone");

  // The show's link alone, then a code alone.
  Script two;
  two.client.join("https://wormhole.kp1.dev/app/?room=sunday", 0);
  two.run();
  check("the show's link with no key: the show set, a key asked for", two.client.phase() == RelayClient::Phase::NeedsKey && two.client.status().room == "sunday" && !two.did(RelayClient::Action::Kind::Connect));
  check("then the code alone joins that show", two.client.join(code, 1) && two.run().back().text == "wss://wormhole-relay.kp1-wormhole.workers.dev/relay/sunday");
  two.client.leave();
  two.run();
  check("left: the socket closed, the show and key kept", two.did(RelayClient::Action::Kind::Close) && two.client.phase() == RelayClient::Phase::Off && two.client.store().find(two.client.store().current)->room == "sunday");
  two.client.closed(1000, 5);
  two.client.tick(100000);
  check("and a close after leaving brings nothing back", two.run().empty());

  // Wormhole Show (*Two connections from one PC* in docs/design/plugin-split.md): a kind of its own.
  Script show({}, PeerKind::Show);
  show.client.join(link, 0);
  show.run();
  show.client.opened(1);
  show.run();
  check("a Show says hello as a show peer", show.sent(R"({"type":"hello","peer":"show"})") && show.client.kind() == PeerKind::Show);
  show.client.received(R"({"type":"welcome","peer":"audio","you":1,"now":1,"admitted":true,"conductor":true,"key":null,"stun":[],"peers":[]})", 2);
  check("a welcome for a Jam is not its own", show.client.phase() == RelayClient::Phase::Opening);
  show.client.received(R"({"type":"welcome","peer":"show","you":1,"now":1,"admitted":true,"conductor":true,"key":null,"stun":[],"peers":[]})", 3);
  show.run();
  check("its own: joined, the notes asked for", show.client.phase() == RelayClient::Phase::Joined && show.sent(R"({"type":"notes","want":true})"));
  show.client.closed(kPeerReplacedCode, 4);
  check("replaced: said as a Show, by a Show", show.client.phase() == RelayClient::Phase::Replaced && show.client.status().words.find("another Wormhole Show") != std::string::npos, show.client.status().words);
  check("the kinds' words as core/audiopeers.js says them", std::string(peerKindWire(PeerKind::Jam)) == "audio" && std::string(peerKindWire(PeerKind::Show)) == "show");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc == 3 && std::strcmp(argv[1], "--invites") == 0) return invites(argv[2]);
  json();
  codes();
  store();
  peers();
  client();
  std::printf(failures ? "\n%d relay check(s) failed\n" : "\nAll relay checks passed\n", failures);
  return failures ? 1 : 0;
}
