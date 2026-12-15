// The band's audio in one place, the same code in the plugin and in the
// tests (*The band's audio, peer to peer* in docs/design/band-audio.md):
// the ways to the other players (`Paths`), what carries the sound
// (`BandTransport`, AOO today), and - where the room chose this plugin - the
// mixer and the listeners' stream (`Mixer`, `MixStream`). The plugin's link
// owns the socket and the threads and hands this the datagrams and the
// clock; `band_udp_test` does the same with plain sockets, three players on
// one machine.
//
// Each peer keeps one slot (0 to `kMaxBandPeers - 1`) while it is in the
// room's list, so its sound comes out of the same slot and the mixer's ring
// for it stays its own.
//
// Threads, as the transport's: `prepare` with the audio stopped; `setSelf`,
// `setPeers`, `received`, `tick` on the network thread; `setMixing` and
// `pumpMix` on one thread (the link's: the network thread in the plugin);
// `process` on the audio thread. `peers()` from anywhere.

#pragma once

#include <array>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "JamMixStream.h"
#include "JamMixer.h"
#include "JamPaths.h"
#include "JamTransport.h"

namespace wormhole::jam {

class Band : private PartListener {
 public:
  explicit Band(std::unique_ptr<BandTransport> transport);

  std::string transportName() const;

  // The DAW's rate, this plugin's channels and largest block, with the audio stopped.
  bool prepare(double sampleRate, int channels, int maxBlock);
  bool prepared() const { return prepared_.load(); }

  // Network thread: this plugin's relay id, the room's list of the others.
  void setSelf(const std::string& id);
  void setPeers(const std::vector<BandPeer>& peers, double nowMs);
  // A datagram on the band's port; false where it was none of the band's (a STUN answer, a stranger's).
  bool received(const std::uint8_t* data, size_t size, const UdpAddress& from, double nowMs, const PacketOut& out);
  // Probes and keep-alives due, and what the transport has to send.
  void tick(double nowMs, const PacketOut& out);

  // The link's thread: the room chose this plugin to mix (or not), at concert time `t`.
  void setMixing(bool on, double t);
  bool mixing() const { return mixing_.load(); }
  // The listeners' stream's chunks due by concert time `t`: every 10 ms frame
  // that ends `Mixer::kHold` or more behind it. Appended to `chunks`.
  void pumpMix(double t, std::vector<std::string>& chunks);

  // Audio thread. `in` this plugin's sound and `out` where the band is heard
  // (they may be the same buffers), `stamp` the concert time `in`'s first
  // sample was played at (NaN while the clock is not known: then nothing is
  // sent). `send`: this track is the player's part, sent to the band. `hear`:
  // the other parts added into `out`.
  void process(const float* const* in, float* const* out, int numChannels, int numSamples, double stamp, bool send, bool hear);

  // For the window: each peer in the room's list, whether a way to it is
  // found, and whether its sound came in the last second.
  struct PeerState {
    std::string id, name;
    int slot = -1;
    bool way = false, heard = false;
  };
  std::vector<PeerState> peers() const;

  // The mixer, for the tests.
  const Mixer& mixer() const { return mixer_; }

 private:
  void part(int slot, const float* const* channels, int numChannels, int numSamples, double stamp) override;
  void pushRemotes(bool force);

  std::unique_ptr<BandTransport> transport_;
  Paths paths_;
  Mixer mixer_;
  MixStream stream_;
  std::atomic<bool> prepared_{false}, mixing_{false};
  double rate_ = 0;
  int channels_ = 0;

  // Network thread's own.
  std::string self_;
  std::map<std::string, int> slotOf_;
  std::vector<Remote> pushed_;

  // For the window.
  mutable std::mutex shown_;
  std::vector<PeerState> peerStates_;
  // Audio thread: samples processed, and when each slot was last heard by that count.
  std::atomic<long long> clock_{0};
  std::array<std::atomic<long long>, kMaxBandPeers> heardAt_{};
  // The audio thread's state for this block.
  float* const* out_ = nullptr;
  int outChannels_ = 0;
  bool hear_ = false;

  // The mix thread's buffers.
  std::array<std::vector<float>, 2> mix_;
};

}  // namespace wormhole::jam
