#include "JamMixStream.h"

#include <algorithm>
#include <cmath>

#include <opus.h>

#include "JamJson.h"

namespace wormhole::jam {

std::string base64(const std::uint8_t* data, size_t size) {
  static const char* table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve((size + 2) / 3 * 4);
  for (size_t i = 0; i < size; i += 3) {
    const std::uint32_t n = (std::uint32_t(data[i]) << 16) | (i + 1 < size ? std::uint32_t(data[i + 1]) << 8 : 0) | (i + 2 < size ? data[i + 2] : 0);
    out += table[(n >> 18) & 63];
    out += table[(n >> 12) & 63];
    out += i + 1 < size ? table[(n >> 6) & 63] : '=';
    out += i + 2 < size ? table[n & 63] : '=';
  }
  return out;
}

std::string mixChunkText(long long seq, double t, double d, const std::vector<std::vector<std::uint8_t>>& packets) {
  // `packPackets`: each a two-byte length, big-endian, then its bytes.
  std::vector<std::uint8_t> body;
  for (const auto& p : packets) {
    body.push_back(static_cast<std::uint8_t>(p.size() >> 8));
    body.push_back(static_cast<std::uint8_t>(p.size() & 0xff));
    body.insert(body.end(), p.begin(), p.end());
  }
  // In `chunkText`'s order: type, then `mixHeader`'s seq, t, d, rate, ch, app, then data.
  return Json::object({{"type", "mix"}, {"seq", static_cast<double>(seq)}, {"t", t}, {"d", d}, {"rate", kMixRate}, {"ch", kMixChannels}, {"app", "lowdelay"}, {"data", base64(body.data(), body.size())}}).dump();
}

bool Resampler48::prepare(double rate) {
  const double frame = rate * kMixFrame;
  if (!(rate > 0) || std::fabs(frame - std::round(frame)) > 1e-9) return false;
  rate_ = rate;
  inFrame_ = static_cast<int>(std::lround(frame));
  step_ = rate / kMixRate;
  phase_ = 0;
  for (auto& h : history_) h.fill(0.0f);
  return true;
}

void Resampler48::process(const float* const* in, float* const* out) {
  if (inFrame_ == kMixFrameSamples) {
    // 48 kHz already: the samples as they are, an exact identity.
    for (int c = 0; c < kMixChannels; ++c) std::copy(in[c], in[c] + kMixFrameSamples, out[c]);
    return;
  }
  for (int c = 0; c < kMixChannels; ++c) {
    const auto& h = history_[c];
    // Sample k of this frame; k from -3 reads the history.
    auto sample = [&](int k) -> float { return k < 0 ? h[static_cast<size_t>(3 + k)] : k < inFrame_ ? in[c][k] : in[c][inFrame_ - 1]; };
    for (int j = 0; j < kMixFrameSamples; ++j) {
      // The output sample's place among the inputs, one sample behind so the curve has a point either side.
      const double x = phase_ + j * step_ - 1.0;
      const int i = static_cast<int>(std::floor(x));
      const float f = static_cast<float>(x - i);
      const float y0 = sample(i - 1), y1 = sample(i), y2 = sample(i + 1), y3 = sample(i + 2);
      const float c1 = 0.5f * (y2 - y0);
      const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
      const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
      out[c][j] = ((c3 * f + c2) * f + c1) * f + y1;
    }
  }
  for (int c = 0; c < kMixChannels; ++c)
    for (int k = 0; k < 3; ++k) history_[c][static_cast<size_t>(k)] = in[c][inFrame_ - 3 + k];
  // Exactly a frame's worth each time (rate / 100 in, 480 out), so the phase stays where it was.
  phase_ = phase_ + kMixFrameSamples * step_ - inFrame_;
}

MixStream::~MixStream() {
  if (encoder_) opus_encoder_destroy(encoder_);
}

bool MixStream::prepare(double rate) {
  if (!resampler_.prepare(rate)) return false;
  if (!encoder_) {
    int error = 0;
    encoder_ = opus_encoder_create(kMixRate, kMixChannels, OPUS_APPLICATION_RESTRICTED_LOWDELAY, &error);
    if (error != OPUS_OK || !encoder_) {
      encoder_ = nullptr;
      return false;
    }
    opus_encoder_ctl(encoder_, OPUS_SET_BITRATE(kMixBitrate));
  }
  for (auto& v : at48_) v.assign(kMixFrameSamples, 0.0f);
  return true;
}

void MixStream::restart(long long seq) {
  seq_ = seq;
  resampler_.prepare(resampler_.inFrame() * 100.0);
  if (encoder_) opus_encoder_ctl(encoder_, OPUS_RESET_STATE);
}

std::string MixStream::frame(const float* const* mix, double t) {
  if (!encoder_) return {};
  float* out[kMixChannels] = {at48_[0].data(), at48_[1].data()};
  resampler_.process(mix, out);
  for (int i = 0; i < kMixFrameSamples; ++i)
    for (int c = 0; c < kMixChannels; ++c) interleaved_[static_cast<size_t>(i * kMixChannels + c)] = std::clamp(out[c][i], -1.0f, 1.0f);
  std::vector<std::uint8_t> packet(1500);
  const int bytes = opus_encode_float(encoder_, interleaved_.data(), kMixFrameSamples, packet.data(), static_cast<opus_int32>(packet.size()));
  if (bytes <= 0) return {};
  packet.resize(static_cast<size_t>(bytes));
  // The stamp to the microsecond: the listeners' plan snaps within 5 ms.
  const double stamp = std::round(t * 1e6) / 1e6;
  return mixChunkText(seq_++, stamp, kMixFrame, {packet});
}

}  // namespace wormhole::jam
