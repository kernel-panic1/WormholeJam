// Three players' plugins on this machine, over real UDP on 127.0.0.1, each
// with its own socket, network thread and audio thread run at the pace of a
// sound card: the code the plugin runs (`Band`, `Paths`, AOO behind the
// transport, the mixer, the listeners' stream), only the DAW and the relay
// stood in for (*The band's audio, peer to peer* in
// docs/design/band-audio.md).
//
// Ola and Kuba each play a click on every quarter second of concert time;
// Kuba's packets are held back 40 ms more on the way, as a longer line
// would. Ana plays nothing, hears them both, and mixes for the listeners
// until the room hands the mixer on to Ola, two seconds in.
//
// Checked: every player finds its way to the others and hears them; Ana
// hears Ola's clicks soon after they were played and Kuba's 40 ms later; in
// the mix sent to the listeners both clicks are back on concert time,
// together; the hand-over keeps the stream going. The chunks are written to
// `--chunks <file>` for `node tools/jamband-check.mjs --chunks` to read with
// core/'s own `readChunk` and a listener's plan.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <timeapi.h>
using Socket = SOCKET;
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
using Socket = int;
#endif

#include <opus.h>

#include "JamAooTransport.h"
#include "JamBand.h"
#include "JamJson.h"

using namespace wormhole::jam;
using Clock = std::chrono::steady_clock;

namespace {

int failures = 0;

void check(const std::string& label, bool ok, const std::string& detail = "") {
  std::printf("%s %s%s%s\n", ok ? "  ok  " : " FAIL ", label.c_str(), detail.empty() ? "" : "   ", detail.c_str());
  std::fflush(stdout);
  if (!ok) ++failures;
}

constexpr double kRate = 48000;
constexpr int kBlock = 240;  // 5 ms, as a sound card at a small buffer
constexpr double kClickEvery = 0.25;
constexpr double kKubaHeldMs = 40;
constexpr double kRunSeconds = 4.0;
constexpr double kHandOverAt = 2.0;

const Clock::time_point kStart = Clock::now();
// The concert clock every player holds (one machine: the same clock), 100 s in.
double concertNow() { return 100.0 + std::chrono::duration<double>(Clock::now() - kStart).count(); }
double msNow() { return std::chrono::duration<double, std::milli>(Clock::now() - kStart).count(); }

struct Player {
  std::string id, name;
  bool clicks = false;
  double heldMs = 0;  // added to the way out, as a longer line would
  Socket socket{};
  int port = 0;
  std::unique_ptr<Band> band;
  std::atomic<bool> stop{false};
  // The network thread's.
  struct Held {
    double at;
    std::vector<std::uint8_t> bytes;
    UdpAddress to;
  };
  std::deque<Held> held;
  std::vector<std::string> chunks;  // the listeners' stream while mixing
  std::mutex chunksLock;
  std::atomic<bool> wantMixing{false};
  // What this player hears, recorded with the concert time of each block.
  std::vector<float> heard;
  double heardFrom = std::nan("");
};

void sendNow(Player& p, const std::uint8_t* data, size_t size, const UdpAddress& to) {
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(static_cast<unsigned short>(to.port));
  inet_pton(AF_INET, to.ip.c_str(), &addr.sin_addr);
  sendto(p.socket, reinterpret_cast<const char*>(data), static_cast<int>(size), 0, reinterpret_cast<sockaddr*>(&addr), sizeof addr);
}

void network(Player& p) {
  PacketOut out = [&p](const std::uint8_t* data, size_t size, const UdpAddress& to) {
    if (p.heldMs > 0) p.held.push_back({msNow() + p.heldMs, std::vector<std::uint8_t>(data, data + size), to});
    else sendNow(p, data, size, to);
  };
  std::uint8_t buffer[2048];
  double lastTick = 0;
  bool mixing = false;
  while (!p.stop.load()) {
    fd_set read;
    FD_ZERO(&read);
    FD_SET(p.socket, &read);
    timeval wait{0, 1000};
    if (select(static_cast<int>(p.socket) + 1, &read, nullptr, nullptr, &wait) > 0) {
      sockaddr_in from{};
      socklen_t length = sizeof from;
      const int got = static_cast<int>(recvfrom(p.socket, reinterpret_cast<char*>(buffer), sizeof buffer, 0, reinterpret_cast<sockaddr*>(&from), &length));
      if (got > 0) {
        char ip[64];
        inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
        p.band->received(buffer, static_cast<size_t>(got), UdpAddress{ip, ntohs(from.sin_port)}, msNow(), out);
      }
    }
    const double now = msNow();
    while (!p.held.empty() && p.held.front().at <= now) {
      sendNow(p, p.held.front().bytes.data(), p.held.front().bytes.size(), p.held.front().to);
      p.held.pop_front();
    }
    if (now - lastTick >= 2) {
      lastTick = now;
      p.band->tick(now, out);
      const bool want = p.wantMixing.load();
      if (want != mixing) {
        p.band->setMixing(want, concertNow());
        mixing = want;
      }
      std::vector<std::string> chunks;
      p.band->pumpMix(concertNow(), chunks);
      if (!chunks.empty()) {
        std::lock_guard<std::mutex> hold(p.chunksLock);
        p.chunks.insert(p.chunks.end(), chunks.begin(), chunks.end());
      }
    }
  }
}

void audio(Player& p) {
  std::vector<float> left(kBlock), right(kBlock), outL(kBlock), outR(kBlock);
  long long blocks = 0;
  while (!p.stop.load()) {
    // At a sound card's pace: block n due n x 5 ms after the start.
    std::this_thread::sleep_until(kStart + std::chrono::microseconds(static_cast<long long>(blocks * kBlock * 1e6 / kRate)));
    const double stamp = concertNow();
    for (int i = 0; i < kBlock; ++i) {
      const double t = stamp + i / kRate;
      const double into = std::fmod(t, kClickEvery);
      // A click: 1 ms of a 2 kHz burst at each quarter second.
      const float v = p.clicks && into < 0.001 ? static_cast<float>(0.4 * std::sin(2 * 3.14159265358979 * 2000 * into)) + 0.4f : 0.0f;
      left[static_cast<size_t>(i)] = right[static_cast<size_t>(i)] = v;
    }
    std::fill(outL.begin(), outL.end(), 0.0f);
    std::fill(outR.begin(), outR.end(), 0.0f);
    const float* in[2] = {left.data(), right.data()};
    float* out[2] = {outL.data(), outR.data()};
    p.band->process(in, out, 2, kBlock, stamp, true, true);
    if (std::isnan(p.heardFrom)) p.heardFrom = stamp;
    p.heard.insert(p.heard.end(), outL.begin(), outL.end());
    ++blocks;
  }
}

// The onsets in a recording that starts at concert time `from`: for each
// quarter second, the times after it where sound starts, apart by 10 ms at least.
std::vector<std::vector<double>> onsets(const std::vector<float>& samples, double from, double skip) {
  std::vector<std::vector<double>> out;
  for (double grid = std::ceil((from + skip) / kClickEvery) * kClickEvery; grid + kClickEvery < from + samples.size() / kRate; grid += kClickEvery) {
    std::vector<double> found;
    const long long start = std::llround((grid - from) * kRate);
    double lastOn = -1;
    for (long long i = start; i < start + static_cast<long long>(kClickEvery * kRate) && i < static_cast<long long>(samples.size()); ++i) {
      if (std::fabs(samples[static_cast<size_t>(i)]) > 0.1) {
        const double t = (i - start) / kRate;
        if (lastOn < 0 || t - lastOn > 0.01) found.push_back(t);
        lastOn = t;
      }
    }
    out.push_back(found);
  }
  return out;
}

std::vector<std::uint8_t> unbase64(const std::string& data) {
  static const char* table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::vector<std::uint8_t> bytes;
  int bits = 0, value = 0;
  for (char c : data) {
    const char* at = std::strchr(table, c);
    if (c == '=' || !at) break;
    value = (value << 6) | static_cast<int>(at - table);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      bytes.push_back(static_cast<std::uint8_t>((value >> bits) & 0xff));
    }
  }
  return bytes;
}

}  // namespace

int main(int argc, char** argv) {
  const char* chunksFile = nullptr;
  for (int i = 1; i + 1 < argc; ++i)
    if (std::string(argv[i]) == "--chunks") chunksFile = argv[i + 1];
#ifdef _WIN32
  WSADATA wsa;
  WSAStartup(MAKEWORD(2, 2), &wsa);
  // Windows wakes a sleep or a select every 15.6 ms unless asked for 1 ms: the
  // players' sound cards would come in bursts of three blocks, which no sound
  // card does (a DAW's audio thread is driven by its driver, block by block).
  timeBeginPeriod(1);
#endif
  std::printf("Three players over UDP on 127.0.0.1\n");
  Player players[3];
  players[0].id = "1"; players[0].name = "Ana";
  players[1].id = "2"; players[1].name = "Ola"; players[1].clicks = true;
  players[2].id = "3"; players[2].name = "Kuba"; players[2].clicks = true; players[2].heldMs = kKubaHeldMs;
  for (auto& p : players) {
    p.socket = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = 0;
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    bind(p.socket, reinterpret_cast<sockaddr*>(&addr), sizeof addr);
    socklen_t length = sizeof addr;
    getsockname(p.socket, reinterpret_cast<sockaddr*>(&addr), &length);
    p.port = ntohs(addr.sin_port);
    p.band = std::make_unique<Band>(std::make_unique<AooTransport>());
    if (!p.band->prepare(kRate, 2, kBlock)) check(p.name + " prepared", false);
  }
  std::printf("  the transport: %s\n", players[0].band->transportName().c_str());
  // The relay's list, as each is told it.
  std::vector<BandPeer> list;
  for (auto& p : players) list.push_back({p.id, p.name, false, {{"host", "127.0.0.1", p.port}}});
  for (auto& p : players) {
    p.band->setSelf(p.id);
    p.band->setPeers(list, msNow());
  }
  players[0].wantMixing = true;
  std::vector<std::thread> threads;
  for (auto& p : players) {
    threads.emplace_back(network, std::ref(p));
    threads.emplace_back(audio, std::ref(p));
  }
  std::this_thread::sleep_for(std::chrono::duration<double>(kHandOverAt));
  // The room hands the mixer on: Ana stops, Ola starts.
  players[0].wantMixing = false;
  players[1].wantMixing = true;
  std::this_thread::sleep_for(std::chrono::duration<double>(kRunSeconds - kHandOverAt));
  bool allWays = true, allHeard = true;
  std::string ways;
  for (auto& p : players)
    for (const auto& s : p.band->peers()) {
      allWays = allWays && s.way;
      ways += p.name + (s.way ? " has " : " lacks ") + "a way to " + s.name + "; ";
      // Ana plays nothing: nobody hears her, which is right.
      if (s.name != "Ana") allHeard = allHeard && s.heard;
    }
  for (auto& p : players) p.stop = true;
  for (auto& t : threads) t.join();

  check("every player found its way to the other two", allWays, allWays ? "" : ways);
  check("and hears the ones who play", allHeard);

  // What Ana heard: Ola's click soon after it was played, Kuba's 40 ms after that.
  const auto heard = onsets(players[0].heard, players[0].heardFrom, 1.0);
  std::vector<double> ola, kuba;
  for (const auto& found : heard)
    if (found.size() == 2) {
      ola.push_back(found[0]);
      kuba.push_back(found[1]);
    }
  auto median = [](std::vector<double> v) {
    if (v.empty()) return std::nan("");
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
  };
  const double olaLate = median(ola), kubaLate = median(kuba);
  char words[160];
  std::snprintf(words, sizeof words, "Ola %.1f ms, Kuba %.1f ms after playing, in %zu of %zu quarters", olaLate * 1000, kubaLate * 1000, ola.size(), heard.size());
  check("Ana hears both clicks, apart", ola.size() + 2 >= heard.size() && !heard.empty(), words);
  check("Ola's soon: under 60 ms on this machine", olaLate > 0 && olaLate < 0.06, words);
  check("Kuba's 40 ms later, as his line holds it", std::fabs((kubaLate - olaLate) - kKubaHeldMs / 1000) < 0.012, words);

  // The mix the listeners get: decoded, both clicks back together on concert time.
  int error = 0;
  OpusDecoder* decoder = opus_decoder_create(48000, 2, &error);
  std::vector<float> mixed;
  double mixFrom = std::nan("");
  std::ofstream file;
  if (chunksFile) file.open(chunksFile, std::ios::binary);
  size_t anaChunks = 0, olaChunks = 0;
  for (int who : {0, 1}) {
    auto& p = players[who];
    (who == 0 ? anaChunks : olaChunks) = p.chunks.size();
    for (const auto& text : p.chunks) {
      if (file) file << p.name << ' ' << text << '\n';
      if (who != 0) continue;  // the alignment is read from Ana's stream
      const auto parsed = Json::parse(text);
      if (!parsed) continue;
      if (std::isnan(mixFrom)) mixFrom = (*parsed)["t"].numberOr(0);
      const auto bytes = unbase64((*parsed)["data"].str());
      std::vector<float> pcm(480 * 2);
      if (bytes.size() > 2 && opus_decode_float(decoder, bytes.data() + 2, static_cast<opus_int32>(bytes.size() - 2), pcm.data(), 480, 0) == 480)
        for (int i = 0; i < 480; ++i) mixed.push_back(pcm[static_cast<size_t>(i) * 2]);
    }
  }
  opus_decoder_destroy(decoder);
  check("Ana mixed until the hand-over, Ola after it", anaChunks > 100 && olaChunks > 100, std::to_string(anaChunks) + " and " + std::to_string(olaChunks) + " chunks");
  const auto inMix = onsets(mixed, mixFrom, 0.6);
  int together = 0, onTime = 0;
  std::vector<double> where;
  for (const auto& found : inMix) {
    if (found.size() == 1) ++together;
    if (!found.empty()) where.push_back(found[0]);
    if (!found.empty() && found[0] < 0.008) ++onTime;
  }
  std::snprintf(words, sizeof words, "one onset in %d of %zu quarters, at %.1f ms (Opus's own delay), %d within 8 ms", together, inMix.size(), median(where) * 1000, onTime);
  check("in the mix, the two clicks are one: back on concert time together", !inMix.empty() && together + 1 >= static_cast<int>(inMix.size()), words);
  check("and on the quarter second, give or take Opus's few ms", onTime + 1 >= static_cast<int>(inMix.size()), words);
  check("nothing dropped as late at the mixer", players[0].band->mixer().late() == 0, std::to_string(players[0].band->mixer().late()));

  for (auto& p : players) {
#ifdef _WIN32
    closesocket(p.socket);
#else
    close(p.socket);
#endif
  }
  std::printf(failures ? "\n%d band UDP check(s) failed\n" : "\nAll band UDP checks passed\n", failures);
  return failures ? 1 : 0;
}
