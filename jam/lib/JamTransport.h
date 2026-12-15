// What carries the band's audio between the players' plugins, behind one
// shape (*The transport, behind one shape* in docs/design/band-audio.md).
//
// AOO is the transport today (`JamAooTransport`): its Opus streams, its
// jitter buffers, its clock drift taken up by resampling. AOO's licence is
// not yet confirmed (its licence file says BSD, its site GPLv2+), and a GPL
// AOO could not be linked into a closed plugin on JUCE's Starter tier
// (*JUCE's licence, read for the skeleton*), so nothing outside its one
// file knows AOO is there: a transport of our own on Opus and UDP could take
// its place without the rest of the plugin changing.
//
// What a transport is handed and owes:
//
// - **The band's one UDP port is not its own.** The plugin's link owns the
//   socket (its candidates name it, STUN asked from it); the transport is
//   handed the datagrams that are not a probe's or STUN's (`handle`) and asks
//   the link to send its own (`flush`'s `PacketOut`).
// - **The way to each peer is found for it** (`Paths`): `setRemotes` names
//   each peer's slot and address, a peer with no way yet having none.
// - **Each part apart**: `receive` hands every peer's sound on its own, never
//   summed, with the concert time its first sample was played at - the mixer
//   lines them up by it, and a listener's page may one day place each part on
//   its musician (*Kept for later: the parts apart*).
// - **Threads**: `prepare` with the audio stopped; `setRemotes`, `handle`
//   and `flush` on the link's network thread; `send` and `receive` on the
//   audio thread, real-time safe - no lock, no allocation, no system call.
//
// Plain C++17, no JUCE.

#pragma once

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "JamPaths.h"

namespace wormhole::jam {

// A band's players heard at once, at most: as many as the relay introduces
// (`MAX_PEERS` in `core/audiopeers.js`).
constexpr int kMaxBandPeers = 12;
// Channels a part is sent in, at most: a stereo track.
constexpr int kMaxPartChannels = 2;

// A remote peer as the transport keeps it: the slot its sound comes out on
// (0 to `kMaxBandPeers - 1`, the same while it stays), its relay id, and the
// way to it - empty where none is found yet.
struct Remote {
  int slot = -1;
  std::string id;
  std::string name;
  bool hasWay = false;
  UdpAddress way;
};

// Where `receive` hands each part: called on the audio thread, once a part
// a block. `stamp` is the concert time its first sample was played at, NaN
// where the sender has said none yet.
class PartListener {
 public:
  virtual ~PartListener() = default;
  virtual void part(int slot, const float* const* channels, int numChannels, int numSamples, double stamp) = 0;
};

class BandTransport {
 public:
  virtual ~BandTransport() = default;

  // What it is, for the window and the docs: "AOO 2.0-pre4, Opus", say.
  virtual std::string name() const = 0;

  // The DAW's rate, this plugin's channels (1 or 2) and its largest block.
  // With the audio stopped. False where it cannot run so.
  virtual bool prepare(double sampleRate, int channels, int maxBlock) = 0;

  // Network thread. This plugin's relay id, and the other peers as their slots have them.
  virtual void setRemotes(const std::string& selfId, const std::vector<Remote>& remotes) = 0;
  // A datagram from the peer in `slot` (its way's address, `from`). True where it was the transport's.
  virtual bool handle(const std::uint8_t* data, size_t size, const UdpAddress& from, int slot) = 0;
  // What the transport has to send, sent.
  virtual void flush(const PacketOut& out) = 0;

  // Audio thread. This plugin's own sound, `stamp` the concert time its first sample was played at.
  virtual void send(const float* const* channels, int numChannels, int numSamples, double stamp) = 0;
  // Every peer's sound for the next `numSamples`, one part at a time.
  virtual void receive(int numSamples, PartListener& listener) = 0;
};

}  // namespace wormhole::jam
