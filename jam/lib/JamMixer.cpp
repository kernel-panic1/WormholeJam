#include "JamMixer.h"

#include <algorithm>
#include <cmath>

namespace wormhole::jam {

bool Mixer::prepare(double sampleRate) {
  if (!(sampleRate > 0)) return false;
  stop();
  rate_ = sampleRate;
  ring_ = static_cast<long long>(std::ceil(kRingSeconds * sampleRate));
  const size_t total = static_cast<size_t>(kParts) * 2 * static_cast<size_t>(ring_);
  samples_ = std::make_unique<std::atomic<float>[]>(total);
  for (size_t i = 0; i < total; ++i) samples_[i].store(0.0f, std::memory_order_relaxed);
  for (int p = 0; p < kParts; ++p) following_[p] = false;
  return true;
}

std::atomic<float>& Mixer::at(int part, int channel, long long index) {
  long long i = index % ring_;
  if (i < 0) i += ring_;
  return samples_[(static_cast<size_t>(part) * 2 + static_cast<size_t>(channel)) * static_cast<size_t>(ring_) + static_cast<size_t>(i)];
}

void Mixer::start(double t) {
  if (!samples_) return;
  // Whatever was left from a mix before is old: cleared.
  const size_t total = static_cast<size_t>(kParts) * 2 * static_cast<size_t>(ring_);
  for (size_t i = 0; i < total; ++i) samples_[i].store(0.0f, std::memory_order_relaxed);
  head_.store(std::llround(t * rate_));
}

void Mixer::stop() { head_.store(kStopped); }

double Mixer::head() const {
  const long long h = head_.load();
  return h == kStopped || rate_ <= 0 ? std::nan("") : static_cast<double>(h) / rate_;
}

void Mixer::write(int part, const float* const* channels, int numChannels, int numSamples, double stamp) {
  if (part < 0 || part >= kParts || numSamples <= 0 || numChannels < 1 || !std::isfinite(stamp) || !samples_) return;
  const long long head = head_.load();
  if (head == kStopped) {
    following_[part] = false;
    return;
  }
  long long pos = std::llround(stamp * rate_);
  if (following_[part] && std::llabs(pos - next_[part]) <= std::llround(kSnapSeconds * rate_)) pos = next_[part];
  next_[part] = pos + numSamples;
  following_[part] = true;
  if (pos + numSamples > head + ring_ / 2) {
    ahead_.fetch_add(1);
    return;
  }
  int from = 0;
  if (pos < head) {
    late_.fetch_add(1);
    from = static_cast<int>(std::min<long long>(head - pos, numSamples));
  }
  for (int c = 0; c < 2; ++c) {
    const float* in = channels[c < numChannels ? c : 0];
    for (int i = from; i < numSamples; ++i) at(part, c, pos + i).store(in[i], std::memory_order_relaxed);
  }
}

std::uint32_t Mixer::read(int numSamples, float* const* mix, float* const* const* parts) {
  std::uint32_t heard = 0;
  const long long head = head_.load();
  if (head == kStopped || numSamples <= 0 || !samples_) return 0;
  for (int c = 0; c < 2; ++c) std::fill(mix[c], mix[c] + numSamples, 0.0f);
  for (int p = 0; p < kParts; ++p) {
    for (int c = 0; c < 2; ++c) {
      float* apart = parts && parts[p] ? parts[p][c] : nullptr;
      for (int i = 0; i < numSamples; ++i) {
        // Read and cleared, so a part that stops is silence here a ring later, not its last sound.
        const float v = at(p, c, head + i).exchange(0.0f, std::memory_order_relaxed);
        mix[c][i] += v;
        if (apart) apart[i] = v;
        if (v != 0.0f) heard |= 1u << p;
      }
      // Half a ring ahead, swept clean: a block that landed just behind the reader is gone before the reader comes round to it.
      for (int i = 0; i < numSamples; ++i) at(p, c, head + ring_ / 2 + i).store(0.0f, std::memory_order_relaxed);
    }
  }
  head_.store(head + numSamples);
  return heard;
}

}  // namespace wormhole::jam
