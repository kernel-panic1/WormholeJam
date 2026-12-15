// The mix sent to the listeners: what the mixer reads, as the listeners'
// stream already is (`core/mixdown.js`) - Opus at 48 kHz, stereo, 96 kbit/s,
// the `lowdelay` application, one 10 ms packet a chunk, each chunk a text
// `{ type: "mix", seq, t, d, rate, ch, app, data }` stamped with the concert
// time its sound was played at (*The mixer, built* in
// docs/design/band-audio.md). The relay passes it to the listeners only from
// the room's mixer (`relay/mixdown.js`), and each listener plays it at its
// stamp, `LISTEN_DELAY` behind.
//
// A DAW at 44.1 or 96 kHz is brought to 48 by a four-point Hermite curve,
// carried from frame to frame; at 48 kHz nothing touches the samples. Any
// rate whose 10 ms is a whole number of samples is taken (44.1, 48, 88.2,
// 96 kHz and the rest of the usual ones).
//
// Opus is BSD-licensed and fetched by plugin/CMakeLists.txt beside AOO,
// so the listeners' stream does not depend on AOO's licence. Plain C++17.

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

struct OpusEncoder;

namespace wormhole::jam {

// As `core/mixdown.js`.
constexpr int kMixRate = 48000;
constexpr int kMixChannels = 2;
constexpr int kMixBitrate = 96000;
constexpr double kMixFrame = 0.01;
constexpr int kMixFrameSamples = 480;

// A chunk's text as `chunkText` writes it, for the packets given.
std::string mixChunkText(long long seq, double t, double d, const std::vector<std::vector<std::uint8_t>>& packets);
std::string base64(const std::uint8_t* data, size_t size);

// Brings 10 ms frames of `rate` to 48 kHz, frame by frame with nothing lost at the seams.
class Resampler48 {
 public:
  bool prepare(double rate);
  int inFrame() const { return inFrame_; }
  // `inFrame()` samples a channel in, 480 out.
  void process(const float* const* in, float* const* out);

 private:
  double rate_ = 0, step_ = 1, phase_ = 0;
  int inFrame_ = 0;
  std::array<std::array<float, 3>, kMixChannels> history_{};  // the last three samples before this frame
};

class MixStream {
 public:
  MixStream() = default;
  ~MixStream();
  MixStream(const MixStream&) = delete;
  MixStream& operator=(const MixStream&) = delete;

  // False where the rate's 10 ms is not whole samples, or Opus would not start.
  bool prepare(double rate);
  // How many samples a frame of the DAW's rate is.
  int frameSamples() const { return resampler_.inFrame(); }
  // A new stream: the next chunk's seq is `seq`, the resampler's past forgotten.
  void restart(long long seq);
  // One 10 ms frame of the mix at the DAW's rate (`frameSamples()` a channel),
  // `t` the concert time of its first sample: its chunk's text, empty where
  // Opus failed.
  std::string frame(const float* const* mix, double t);

 private:
  Resampler48 resampler_;
  OpusEncoder* encoder_ = nullptr;
  long long seq_ = 0;
  std::array<float, kMixFrameSamples * kMixChannels> interleaved_{};
  std::array<std::vector<float>, kMixChannels> at48_;
};

}  // namespace wormhole::jam
