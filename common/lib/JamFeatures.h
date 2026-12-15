// Visuals from audio: the Jam Plugin's half of the features' one definition.
//
// `core/audiofeatures.js` is the definition; this follows it line by line and
// is held to it by `tests/features_test.cpp`, which runs this extractor on the
// definition's own fixture and expects the bytes `npm run features --
// --fixture` wrote (level and bands within 1, the hits in the same frames).
// A change to one side is a change to the other in the same commit.
//
// Plain C++17, no JUCE: the tests build without the framework, and the audio
// thread's part allocates nothing (`push` hands each completed frame to a sink
// the caller gives it). See *The Jam Plugin's skeleton* in
// `docs/design/band-audio.md`.

#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <utility>

namespace wormhole::jam {

// The constants, as `core/audiofeatures.js` exports them.
constexpr double kFeatureFrame = 0.02;   // FEATURE_FRAME, seconds
constexpr int kFeatureBatch = 5;         // FEATURE_BATCH, frames
constexpr int kFeatureMaxFrames = 10;    // FEATURE_MAX_FRAMES
constexpr int kMaxFeatureTracks = 16;    // MAX_FEATURE_TRACKS
constexpr double kFeatureFloorDb = -72;  // FEATURE_FLOOR_DB
constexpr double kOnsetRiseDb = 9;       // ONSET_RISE_DB
constexpr double kOnsetFullDb = 36;      // ONSET_FULL_DB
constexpr double kOnsetGateDb = -48;     // ONSET_GATE_DB
constexpr double kOnsetGap = 0.06;       // ONSET_GAP, seconds
constexpr int kBandCount = 4;

enum class BandKind { lowpass, bandpass, highpass };

// FEATURE_BANDS: a filter's kind and its frequencies in hertz (`hz` for the
// low-pass and high-pass, `lo` and `hi` for a band-pass).
struct FeatureBand {
  const char* name;
  BandKind kind;
  double hz;
  double lo;
  double hi;
};

constexpr std::array<FeatureBand, kBandCount> kFeatureBands{{
    {"low", BandKind::lowpass, 150, 0, 0},
    {"lowmid", BandKind::bandpass, 0, 150, 600},
    {"highmid", BandKind::bandpass, 0, 600, 2500},
    {"high", BandKind::highpass, 2500, 0, 0},
}};

// One frame's features, each a byte: what one entry of `push`'s frames is.
struct FeatureFrame {
  std::uint8_t level = 0;
  std::array<std::uint8_t, kBandCount> bands{};
  std::uint8_t onset = 0;
};

// RBJ cookbook coefficients normalised by a0, as `bandFilter` gives them.
struct Biquad {
  double b0 = 0, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
};

// A level in dBFS as a byte, the floor to 0 dB as 0 to 255 (`dbByte`).
std::uint8_t dbByte(double db);
// A byte back as dBFS (`byteDb`).
double byteDb(int byte);
// The samples in one frame at `rate` (`frameSamples`).
int frameSamples(double rate);
// One band's filter at `rate` (`bandFilter`).
Biquad bandFilter(const FeatureBand& band, double rate);

// A track's analysis at one rate (`createFeatureExtractor`). Construct it off
// the audio thread (a new rate is a new extractor); `push` is real-time safe.
class FeatureExtractor {
 public:
  // A rate under 8000 Hz is refused, as the definition refuses it.
  explicit FeatureExtractor(double rate);

  double rate() const { return rate_; }
  int size() const { return size_; }

  // The next `count` samples of `channels` channels, averaged to one sample
  // by sample as `mono` does; every frame completed goes to `sink(frame)`.
  // State carries across calls, so how the sound is cut changes nothing.
  // Returns how many frames were completed.
  template <typename Sample, typename Sink>
  int push(const Sample* const* channels, int channelCount, int count, Sink&& sink) {
    int frames = 0;
    if (channelCount <= 0) return 0;
    for (int n = 0; n < count; ++n) {
      double x = 0;
      if (channelCount == 1) {
        x = static_cast<double>(channels[0][n]);
      } else {
        for (int c = 0; c < channelCount; ++c) x += static_cast<double>(channels[c][n]) / channelCount;
      }
      if (!std::isfinite(x)) x = 0;  // `Number(samples[n]) || 0`
      if (step(x)) {
        sink(static_cast<const FeatureFrame&>(last_));
        ++frames;
      }
    }
    return frames;
  }

  // One channel, for the tests and the standalone's input.
  template <typename Sample, typename Sink>
  int pushMono(const Sample* samples, int count, Sink&& sink) {
    const Sample* channels[1] = {samples};
    return push(channels, 1, count, std::forward<Sink>(sink));
  }

 private:
  struct Filter {
    Biquad c;
    double z1 = 0, z2 = 0;
  };

  // One sample in; true when it closed a frame (now in `last_`).
  bool step(double x);
  void close();

  double rate_;
  int size_;
  int gap_;
  std::array<Filter, kBandCount> filters_{};
  int filled_ = 0;
  double sum_ = 0;
  std::array<double, kBandCount> sums_{};
  std::array<double, kBandCount> before_{};
  int sinceHit_;
  FeatureFrame last_{};
};

}  // namespace wormhole::jam
