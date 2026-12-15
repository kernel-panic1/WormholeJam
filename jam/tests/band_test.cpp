// The band's audio, its parts on their own, with no network (*The band's
// audio, peer to peer* in docs/design/band-audio.md): the ways found by
// probes, the mixer putting late parts back on concert time and keeping them
// apart, the resampler to 48 kHz, Opus, and the listeners' chunks made byte
// for byte as `core/mixdown.js`'s `chunkText` makes them. Three players over
// real UDP are `band_udp_test`.
//
//   band_test --fixture <file>   the chunks `node tools/jamband-check.mjs --fixture` wrote

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <opus.h>

#include "JamAooTransport.h"
#include "JamJson.h"
#include "JamMixStream.h"
#include "JamMixer.h"
#include "JamPaths.h"

using namespace wormhole::jam;

namespace {

int failures = 0;

void check(const std::string& label, bool ok, const std::string& detail = "") {
  std::printf("%s %s%s%s\n", ok ? "  ok  " : " FAIL ", label.c_str(), detail.empty() ? "" : "   ", detail.c_str());
  if (!ok) ++failures;
}

void heading(const char* text) { std::printf("\n%s\n", text); }

constexpr double kPi = 3.14159265358979323846;

// ---- the ways ----------------------------------------------------------------------

void paths() {
  heading("1. The ways: a probe to every candidate, the first answer the way");
  // Two plugins: A on the LAN at 192.168.1.2:9000 and public 203.0.113.2:50000; B likewise.
  Paths a, b;
  a.setSelf("A");
  b.setSelf("B");
  const BandPeer peerA{"A", "Ola", false, {{"host", "192.168.1.2", 9000}, {"srflx", "203.0.113.2", 50000}}};
  const BandPeer peerB{"B", "Kuba", false, {{"host", "192.168.1.3", 9001}, {"srflx", "203.0.113.3", 50001}}};
  a.setPeers({peerB}, 0);
  b.setPeers({peerA}, 0);
  // What each sends, and to where.
  struct Sent {
    std::vector<std::uint8_t> bytes;
    UdpAddress to;
  };
  std::vector<Sent> fromA, fromB;
  PacketOut outA = [&](const std::uint8_t* d, size_t n, const UdpAddress& to) { fromA.push_back({{d, d + n}, to}); };
  PacketOut outB = [&](const std::uint8_t* d, size_t n, const UdpAddress& to) { fromB.push_back({{d, d + n}, to}); };
  a.tick(0, outA);
  check("A probes both of B's candidates", fromA.size() == 2 && fromA[0].to == UdpAddress{"192.168.1.3", 9001} && fromA[1].to == UdpAddress{"203.0.113.3", 50001});
  check("no way before an answer", !a.way("B"));
  // Only B's public address gets through (another network): B answers from it.
  check("B reads the probe as one", b.received(fromA[1].bytes.data(), fromA[1].bytes.size(), {"203.0.113.2", 50000}, 10, outB));
  check("B answers it, and has its way to A", fromB.size() == 1 && fromB[0].to == UdpAddress{"203.0.113.2", 50000} && b.way("A") && b.way("A")->ip == "203.0.113.2");
  a.received(fromB[0].bytes.data(), fromB[0].bytes.size(), {"203.0.113.3", 50001}, 20, outA);
  check("A has its way to B: the public one", a.way("B") && a.way("B")->port == 50001 && a.peerAt({"203.0.113.3", 50001}) == "B");
  // The LAN answers late, within the first seconds: it takes over.
  const auto answer = Paths::packet(true, "B");
  a.received(answer.data(), answer.size(), {"192.168.1.3", 9001}, 500, outA);
  check("a LAN answer in the first 3 s takes over", a.way("B") && a.way("B")->ip == "192.168.1.3");
  a.received(answer.data(), answer.size(), {"203.0.113.3", 50001}, 600, outA);
  check("and the public one does not take it back", a.way("B")->ip == "192.168.1.3");
  check("a stranger's datagram is not a probe", !a.received(reinterpret_cast<const std::uint8_t*>("/aoo/x"), 6, {"1.2.3.4", 5}, 700, outA));
  const auto stranger = Paths::packet(true, "Z");
  a.received(stranger.data(), stranger.size(), {"1.2.3.4", 5}, 700, outA);
  check("an answer from a peer the relay did not introduce changes nothing", a.peerAt({"1.2.3.4", 5}).empty());
  // Quiet: a keep-alive, then lost.
  fromA.clear();
  a.tick(3100, outA);
  check("a keep-alive on the way after 2 s of nothing sent", fromA.size() == 1 && fromA[0].to.ip == "192.168.1.3");
  a.heard({"192.168.1.3", 9001}, 3100);
  a.tick(11200, outA);
  check("heard nothing for 8 s: lost, and looked for again", !a.way("B"));
  a.setPeers({}, 12000);
  check("a peer gone from the list is forgotten", !a.way("B") && a.peerAt({"192.168.1.3", 9001}).empty());
  check("sink ids: the same for the same id, never the source's", AooTransport::sinkIdOf("17") == AooTransport::sinkIdOf("17") && AooTransport::sinkIdOf("17") != AooTransport::sinkIdOf("18") && AooTransport::sinkIdOf("") > 1);
}

// ---- the mixer ---------------------------------------------------------------------

void mixer() {
  heading("2. The mixer: parts late by different amounts, put back on concert time");
  const double rate = 48000;
  Mixer m;
  check("prepared", m.prepare(rate));
  const int block = 240;
  std::vector<float> click(block, 0.0f), silence(block, 0.0f);
  click[0] = 1.0f;
  const float* clickCh[1] = {click.data()};
  const float* silenceCh[1] = {silence.data()};
  // Written while stopped: dropped.
  m.write(0, clickCh, 1, block, 10.0);
  m.start(10.0);
  // Part 0 played its click at 10.1 and part 1 at 10.1 too; part 1's arrives later, and in two blocks out of order.
  m.write(0, clickCh, 1, block, 10.1);
  m.write(1, silenceCh, 1, block, 10.1 + block / rate);
  m.write(1, clickCh, 1, block, 10.1);
  // Part 2, stereo, a click on the right only at 10.2.
  std::vector<float> left(block, 0.0f), right(block, 0.0f);
  right[0] = 0.5f;
  const float* stereo[2] = {left.data(), right.data()};
  m.write(2, stereo, 2, block, 10.2);
  // This plugin's own.
  m.write(Mixer::kSelf, clickCh, 1, block, 10.3);
  const int n = static_cast<int>(0.4 * rate);
  std::vector<float> mixL(n), mixR(n);
  float* mix[2] = {mixL.data(), mixR.data()};
  std::vector<std::vector<float>> apart(Mixer::kParts * 2, std::vector<float>(n));
  std::vector<float*> partPtrs(Mixer::kParts * 2);
  for (size_t i = 0; i < partPtrs.size(); ++i) partPtrs[i] = apart[i].data();
  std::vector<float* const*> parts(Mixer::kParts);
  for (int p = 0; p < Mixer::kParts; ++p) parts[p] = &partPtrs[static_cast<size_t>(p) * 2];
  const auto heard = m.read(n, mix, parts.data());
  const int at01 = static_cast<int>(std::lround(0.1 * rate)), at02 = static_cast<int>(std::lround(0.2 * rate)), at03 = static_cast<int>(std::lround(0.3 * rate));
  check("two parts' clicks at 10.1 land together, out of order or not", mixL[at01] == 2.0f && mixR[at01] == 2.0f);
  check("a mono part heard on both sides, a stereo one on its own", mixL[at02] == 0.0f && mixR[at02] == 0.5f);
  check("this plugin's own part in the mix", mixL[at03] == 1.0f);
  check("nothing anywhere else", [&] {
    double rest = 0;
    for (int i = 0; i < n; ++i)
      if (i != at01 && i != at02 && i != at03) rest += std::fabs(mixL[i]) + std::fabs(mixR[i]);
    return rest == 0;
  }());
  check("each part apart beside the mix", apart[0][at01] == 1.0f && apart[2][at01] == 1.0f && apart[5][at02] == 0.5f && apart[4][at02] == 0.0f && apart[Mixer::kSelf * 2][at03] == 1.0f);
  check("who had sound: parts 0, 1, 2 and this plugin", heard == ((1u << 0) | (1u << 1) | (1u << 2) | (1u << Mixer::kSelf)));
  check("the head moved on", std::fabs(m.head() - 10.4) < 1e-9);
  // Late: behind the head. Its part already read is dropped, the rest kept.
  m.write(0, clickCh, 1, block, 10.4 - 100 / rate);
  check("a block landing behind the reader counted late", m.late() == 1);
  m.write(0, clickCh, 1, block, 10.4 + 2.0);
  check("one more than half a ring ahead counted ahead, not written", m.ahead() == 1);
  // A block within 2 ms of where its last ended follows on: no gap, no overlap.
  Mixer f;
  f.prepare(rate);
  f.start(0);
  std::vector<float> ones(block, 1.0f);
  const float* onesCh[1] = {ones.data()};
  f.write(0, onesCh, 1, block, 0.01);
  f.write(0, onesCh, 1, block, 0.01 + block / rate + 30 / rate);  // 0.6 ms off
  const int m2 = 2 * block + 1000;
  std::vector<float> l2(static_cast<size_t>(m2)), r2(static_cast<size_t>(m2));
  float* mix2[2] = {l2.data(), r2.data()};
  f.read(m2, mix2);
  int ones2 = 0;
  for (float v : l2) ones2 += v == 1.0f;
  check("a block 0.6 ms off follows on: 480 samples of sound, none lost or doubled", ones2 == 2 * block);
  f.stop();
  check("stopped: no head", !f.running() && std::isnan(f.head()));
}

// ---- 48 kHz, Opus, the chunks -----------------------------------------------------

void stream(const char* fixtureFile) {
  heading("3. The listeners' stream: 48 kHz, Opus, chunks as core/mixdown.js writes them");
  // At 48 kHz the samples are untouched.
  Resampler48 same;
  check("48 kHz frames are 480 samples", same.prepare(48000) && same.inFrame() == 480);
  std::vector<float> l(480), r(480), ol(480), orr(480);
  for (int i = 0; i < 480; ++i) {
    l[static_cast<size_t>(i)] = std::sin(i * 0.01f);
    r[static_cast<size_t>(i)] = -l[static_cast<size_t>(i)];
  }
  const float* in[2] = {l.data(), r.data()};
  float* out[2] = {ol.data(), orr.data()};
  same.process(in, out);
  check("48 kHz: an exact identity", ol == l && orr == r);
  check("a rate with no whole 10 ms refused", !Resampler48().prepare(22050.5));
  // 44.1 kHz: a 1 kHz sine stays 1 kHz, with no seam at the frames' joins.
  for (const double rate : {44100.0, 96000.0}) {
    Resampler48 rs;
    rs.prepare(rate);
    const int nIn = rs.inFrame();
    std::vector<float> a(static_cast<size_t>(nIn)), b(static_cast<size_t>(nIn));
    std::vector<float> all;
    long long k = 0;
    for (int frame = 0; frame < 50; ++frame) {
      for (int i = 0; i < nIn; ++i, ++k) a[static_cast<size_t>(i)] = b[static_cast<size_t>(i)] = static_cast<float>(std::sin(2 * kPi * 1000 * static_cast<double>(k) / rate));
      const float* ins[2] = {a.data(), b.data()};
      std::vector<float> x(480), y(480);
      float* outs[2] = {x.data(), y.data()};
      rs.process(ins, outs);
      all.insert(all.end(), x.begin(), x.end());
    }
    // Against the same sine at 48 kHz, one input sample late (the curve's look-back).
    double worst = 0;
    for (size_t j = 480; j < all.size(); ++j) {
      const double expected = std::sin(2 * kPi * 1000 * (static_cast<double>(j) / 48000 - 1 / rate));
      worst = std::max(worst, std::fabs(all[j] - expected));
    }
    check(std::string("a 1 kHz sine at ") + std::to_string(static_cast<int>(rate)) + " Hz brought to 48 kHz, seams and all", worst < 0.003, "worst " + std::to_string(worst));
  }
  // Opus: what goes in comes back out.
  MixStream ms;
  check("the stream starts at 44.1 kHz", ms.prepare(44100) && ms.frameSamples() == 441);
  check("and at 48", ms.prepare(48000) && ms.frameSamples() == 480);
  ms.restart(41);
  int error = 0;
  OpusDecoder* decoder = opus_decoder_create(48000, 2, &error);
  std::vector<float> decoded;
  long long k = 0;
  std::string first, last;
  for (int frame = 0; frame < 100; ++frame) {
    for (int i = 0; i < 480; ++i, ++k) l[static_cast<size_t>(i)] = r[static_cast<size_t>(i)] = static_cast<float>(0.5 * std::sin(2 * kPi * 440 * static_cast<double>(k) / 48000));
    const float* frameIn[2] = {l.data(), r.data()};
    const auto text = ms.frame(frameIn, 200 + frame * 0.01);
    if (frame == 0) first = text;
    last = text;
    const auto parsed = Json::parse(text);
    // The packet back out of its base64 and its two-byte length.
    const std::string data = parsed ? (*parsed)["data"].str() : std::string();
    std::vector<std::uint8_t> bytes;
    int bits = 0, value = 0;
    for (char c : data) {
      const char* table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
      const char* at = std::strchr(table, c);
      if (c == '=' || !at) break;
      value = (value << 6) | static_cast<int>(at - table);
      bits += 6;
      if (bits >= 8) {
        bits -= 8;
        bytes.push_back(static_cast<std::uint8_t>((value >> bits) & 0xff));
      }
    }
    std::vector<float> pcm(480 * 2);
    const int got = bytes.size() > 2 ? opus_decode_float(decoder, bytes.data() + 2, static_cast<opus_int32>(bytes.size() - 2), pcm.data(), 480, 0) : -1;
    if (got == 480) decoded.insert(decoded.end(), pcm.begin(), pcm.end());
  }
  opus_decoder_destroy(decoder);
  check("100 frames, every one decoded", decoded.size() == 100 * 480 * 2);
  double energy = 0;
  int crossings = 0;
  for (size_t i = 48000; i + 2 < decoded.size(); i += 2) {
    energy += decoded[i] * decoded[i];
    if ((decoded[i] < 0) != (decoded[i + 2] < 0)) ++crossings;
  }
  const double rms = std::sqrt(energy / ((decoded.size() - 48000) / 2));
  check("the sine comes back: its level", std::fabs(rms - 0.5 / std::sqrt(2.0)) < 0.03, std::to_string(rms));
  check("and its pitch: 440 Hz", std::abs(crossings - 2 * 440 / 2) <= 4, std::to_string(crossings) + " crossings in 0.5 s");
  check("chunks numbered from the restart, stamped at the frame", first.find("\"seq\":41,") != std::string::npos && first.find("\"t\":200,") != std::string::npos && last.find("\"seq\":140,") != std::string::npos && last.find("\"t\":200.99,") != std::string::npos);

  if (!fixtureFile) return;
  std::ifstream file(fixtureFile, std::ios::binary);
  std::stringstream text;
  text << file.rdbuf();
  const auto fixture = Json::parse(text.str());
  int same2 = 0, all = 0;
  if (fixture)
    for (const auto& c : (*fixture)["chunks"].items()) {
      std::vector<std::vector<std::uint8_t>> packets;
      for (const auto& p : c["packets"].items()) {
        std::vector<std::uint8_t> bytes;
        for (const auto& b : p.items()) bytes.push_back(static_cast<std::uint8_t>(b.numberOr(0)));
        packets.push_back(bytes);
      }
      const auto made = mixChunkText(static_cast<long long>(c["seq"].numberOr(0)), c["t"].numberOr(0), c["d"].numberOr(0), packets);
      ++all;
      if (made == c["text"].str()) ++same2;
      else std::printf("        made %s\n        core %s\n", made.substr(0, 140).c_str(), c["text"].str().substr(0, 140).c_str());
    }
  check("every chunk of core/'s fixture made byte for byte", all > 0 && same2 == all, std::to_string(same2) + " of " + std::to_string(all));
}

}  // namespace

int main(int argc, char** argv) {
  const char* fixture = nullptr;
  for (int i = 1; i + 1 < argc; ++i)
    if (std::string(argv[i]) == "--fixture") fixture = argv[i + 1];
  paths();
  mixer();
  stream(fixture);
  std::printf(failures ? "\n%d band check(s) failed\n" : "\nAll band checks passed\n", failures);
  return failures ? 1 : 0;
}
