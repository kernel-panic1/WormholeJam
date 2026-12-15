// A track's features, as both plugins compute them (*The features, defined*
// in docs/design/band-audio.md): the extractor (`lib/JamFeatures`, held to
// core/'s definition by the tests) run on the audio thread, each frame handed
// off without a lock to the sender, and the newest kept for the window's
// meter (`FeatureMeter`).
//
// Not built yet, a later step: sending the frames through the relay (batched
// by FEATURE_BATCH, stamped in concert time).

#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>

#include <juce_core/juce_core.h>
#include <juce_graphics/juce_graphics.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "JamFeatures.h"

namespace wormhole::jam {

class FeatureTap {
 public:
  // Off the audio thread: a new rate is a new extractor. The definition
  // refuses a rate under 8 kHz; no host runs one, and then nothing is computed.
  void prepare(double sampleRate);

  // The audio thread: this block's sound, where `on`.
  void push(const float* const* in, int numChannels, int numSamples, bool on);

  // The newest frame the audio thread completed, and how many so far: the
  // window's meter reads these; the relay's sender will read `takeFrames`.
  FeatureFrame latestFrame() const;
  std::uint64_t framesDone() const { return framesDone_.load(std::memory_order_acquire); }
  std::uint64_t hitsDone() const { return hitsDone_.load(std::memory_order_relaxed); }

  // Frames waiting for the sender, oldest first, at most `max`, into `out`.
  // One reader only (the sender, a later step); the audio thread writes.
  int takeFrames(FeatureFrame* out, int max);

 private:
  void pushFrame(const FeatureFrame& frame);

  std::unique_ptr<FeatureExtractor> extractor_;
  // Frames handed from the audio thread to the sender: a lock-free single
  // producer, single consumer ring. 128 frames is 2.56 s; the sender drains
  // it every 100 ms; while it is full a new frame is dropped, never waited on.
  static constexpr int kRing = 128;
  juce::AbstractFifo ring_{kRing};
  std::array<FeatureFrame, kRing> frames_{};
  // The newest frame, packed (level, four bands, onset) for the meters.
  std::atomic<std::uint64_t> latest_{0};
  std::atomic<std::uint64_t> framesDone_{0};
  std::atomic<std::uint64_t> hitsDone_{0};
};

// The window's meter of a tap: the level, then the four bands, each a byte of
// `FeatureFrame` (-72 to 0 dBFS, `dbByte`); the onset a flash on the right.
// The window calls `tick` from its timer and repaints.
class FeatureMeter : public juce::Component {
 public:
  explicit FeatureMeter(const FeatureTap& tap) : tap_(tap) {}
  void tick();
  void paint(juce::Graphics&) override;

 private:
  const FeatureTap& tap_;
  FeatureFrame shown_{};
  float flash_ = 0;
  std::uint64_t seen_ = 0;  // hits shown so far
};

// The host's transport as a buffer saw it, for the window and for stamping
// Live's sound (Wormhole Show). `hasPosition` false where the host gives none
// (the standalone).
struct Transport {
  bool hasPosition = false;
  bool playing = false;
  double ppq = 0;
  double bpm = 0;
};
// "Playing at beat 12.00, 120.0 BPM", or that there is no position.
juce::String transportWords(const Transport& t);

// The colours both windows use.
namespace colours {
const juce::Colour kBack{0xff10131a};
const juce::Colour kText{0xffd8dde8};
const juce::Colour kDim{0xff7c8597};
const juce::Colour kBar{0xff35c2b0};
const juce::Colour kHit{0xfff2b134};
}  // namespace colours

}  // namespace wormhole::jam
