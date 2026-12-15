// The mixer: the band's parts put back on concert time (*The mixer, built*
// in docs/design/band-audio.md). In a show no Live carries, the room chooses
// one player's plugin to mix the band for the listeners (*Who mixes for the
// listeners without Live*); that plugin already hears every other player's
// part, each apart (`BandTransport::receive`), and its own.
//
// Each part arrives as late as its network made it, so they are not in time
// with each other as they come. Each block carries the concert time it was
// played at, so the mixer writes it at that place in a ring of its own, and
// reads every ring `hold` behind concert time - by then every part has
// landed - into one mix, and each part apart beside it: a listener's page
// may one day take the parts and place each on its musician (*Kept for
// later: the parts apart*), and the mixer forwards them as readily as it
// sums them.
//
// Threads: `write` on the audio thread (one writer, real-time safe: atomic
// floats, nothing locked or allocated); `start`, `read` and `stop` on one
// other thread, the link's. `prepare` with neither running. Plain C++17.

#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

#include "JamTransport.h"

namespace wormhole::jam {

class Mixer {
 public:
  // The parts: one a remote slot, and this plugin's own last.
  static constexpr int kSelf = kMaxBandPeers;
  static constexpr int kParts = kMaxBandPeers + 1;
  // Each ring's length: a part may be written up to half of it ahead of the
  // reader, and the other half is swept clean ahead of the writers.
  static constexpr double kRingSeconds = 2.0;
  // A block that starts within this of where the part's last one ended follows
  // on from it, so a stamp's rounding or a little drift makes no click.
  static constexpr double kSnapSeconds = 0.002;
  // The mix is read this far behind concert time: parts later than this are
  // lost. 0.2 s covers a part's network, its jitter buffer and the DAW's
  // blocks, and leaves the listeners' 0.5 s (`LISTEN_DELAY`) room for the
  // relay.
  static constexpr double kHold = 0.2;

  Mixer() = default;

  // The DAW's rate. False for none.
  bool prepare(double sampleRate);
  double rate() const { return rate_; }

  // Audio thread: a part's block (one or two channels; one is heard in both),
  // `stamp` the concert time its first sample was played at. Dropped while
  // the mixer is stopped, and where it lands behind the reader (too late) or
  // too far ahead of it.
  void write(int part, const float* const* channels, int numChannels, int numSamples, double stamp);

  // The reader, at concert time `t` (rounded to a sample): from here on parts are kept.
  void start(double t);
  void stop();
  bool running() const { return head_.load() != kStopped; }
  // The concert time the next read starts at.
  double head() const;

  // `numSamples` from the head: the mix into `mix[0..1]`, and each part apart
  // into `parts[p][0..1]` where `parts` is not null. Returns a bit a part
  // that had any sound in it. The head moves on.
  std::uint32_t read(int numSamples, float* const* mix, float* const* const* parts = nullptr);

  // What was dropped, in blocks, for the window and the tests.
  long long late() const { return late_.load(); }
  long long ahead() const { return ahead_.load(); }

 private:
  static constexpr long long kStopped = INT64_MIN;
  std::atomic<float>& at(int part, int channel, long long index);

  double rate_ = 0;
  long long ring_ = 0;
  std::unique_ptr<std::atomic<float>[]> samples_;  // kParts x 2 x ring_
  std::atomic<long long> head_{kStopped};
  // The writer's own: where each part's last block ended.
  long long next_[kParts] = {};
  bool following_[kParts] = {};
  std::atomic<long long> late_{0}, ahead_{0};
};

}  // namespace wormhole::jam
