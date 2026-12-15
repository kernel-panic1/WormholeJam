// The band's audio carried by AOO (*The transport, behind one shape* in
// docs/design/band-audio.md): one AOO source sending this plugin's sound to
// every peer, one AOO sink a peer so each part comes out apart, Opus at
// 48 kHz in 5 ms packets, AOO's own jitter buffer and drift resampling. AOO
// is built with its networking off (`AOO_NET`): the plugin's link owns the
// socket and the way to each peer (`Paths`), AOO only reads and writes the
// datagrams handed to it.
//
// **The only file that knows AOO is there** (AOO's licence is not confirmed:
// its file says BSD, its site GPLv2+). Pinned in plugin/CMakeLists.txt
// (`JAM_AOO_TAG`), its Opus fetched there too, never AOO's own copy.
//
// Which sink a peer's source sends to needs no invitation: a peer's sink in
// this plugin has the id `sinkIdOf(peer's relay id)`, and every source sends
// to `sinkIdOf(its own relay id)` at each peer's way - both sides know both
// ids from the relay's list.

#pragma once

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

#include "JamTransport.h"

namespace wormhole::jam {

class AooTransport : public BandTransport {
 public:
  // Opus's packets, in samples at 48 kHz: 5 ms, so a packet waits no longer than that.
  static constexpr int kOpusBlock = 240;
  // How long a sink holds a peer's sound before playing it: its jitter buffer.
  static constexpr double kSinkLatency = 0.025;
  // The source's queue of encoded-to-be blocks, drained whole by every `flush`:
  // room for a network thread that wakes late (Windows' 15.6 ms timer), not a delay.
  static constexpr double kSourceQueue = 0.1;
  // How often the source says the concert time of its sound, in seconds.
  static constexpr double kStampEvery = 0.02;
  // A part with no stamp for this long is no longer heard (its player stopped sending).
  static constexpr double kStampStale = 1.0;
  // The source's id in every plugin: one source a plugin.
  static constexpr int kSourceId = 1;

  AooTransport();
  ~AooTransport() override;

  std::string name() const override;
  bool prepare(double sampleRate, int channels, int maxBlock) override;
  void setRemotes(const std::string& selfId, const std::vector<Remote>& remotes) override;
  bool handle(const std::uint8_t* data, size_t size, const UdpAddress& from, int slot) override;
  void flush(const PacketOut& out) override;
  void send(const float* const* channels, int numChannels, int numSamples, double stamp) override;
  void receive(int numSamples, PartListener& listener) override;

  // A relay id's sink id: FNV-1a of its text, never 0 or the source's, and positive.
  static int sinkIdOf(const std::string& relayId);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace wormhole::jam
