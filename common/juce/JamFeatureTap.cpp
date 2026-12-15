#include "JamFeatureTap.h"

namespace wormhole::jam {

namespace {

std::uint64_t pack(const FeatureFrame& f) {
  std::uint64_t v = f.level;
  for (int i = 0; i < kBandCount; ++i) v |= static_cast<std::uint64_t>(f.bands[static_cast<size_t>(i)]) << (8 * (i + 1));
  return v | static_cast<std::uint64_t>(f.onset) << 40;
}

FeatureFrame unpack(std::uint64_t v) {
  FeatureFrame f;
  f.level = static_cast<std::uint8_t>(v);
  for (int i = 0; i < kBandCount; ++i) f.bands[static_cast<size_t>(i)] = static_cast<std::uint8_t>(v >> (8 * (i + 1)));
  f.onset = static_cast<std::uint8_t>(v >> 40);
  return f;
}

}  // namespace

void FeatureTap::prepare(double sampleRate) {
  extractor_.reset();
  if (sampleRate >= 8000) extractor_ = std::make_unique<FeatureExtractor>(sampleRate);
  ring_.reset();
}

void FeatureTap::push(const float* const* in, int numChannels, int numSamples, bool on) {
  if (!extractor_ || numChannels <= 0 || !on) return;
  extractor_->push(in, numChannels, numSamples, [this](const FeatureFrame& frame) { pushFrame(frame); });
}

void FeatureTap::pushFrame(const FeatureFrame& frame) {
  latest_.store(pack(frame), std::memory_order_relaxed);
  framesDone_.fetch_add(1, std::memory_order_release);
  if (frame.onset > 0) hitsDone_.fetch_add(1, std::memory_order_relaxed);
  const auto scope = ring_.write(1);
  if (scope.blockSize1 > 0) frames_[static_cast<size_t>(scope.startIndex1)] = frame;
}

int FeatureTap::takeFrames(FeatureFrame* out, int max) {
  const auto scope = ring_.read(juce::jmin(max, ring_.getNumReady()));
  int n = 0;
  for (int i = 0; i < scope.blockSize1; ++i) out[n++] = frames_[static_cast<size_t>(scope.startIndex1 + i)];
  for (int i = 0; i < scope.blockSize2; ++i) out[n++] = frames_[static_cast<size_t>(scope.startIndex2 + i)];
  return n;
}

FeatureFrame FeatureTap::latestFrame() const { return unpack(latest_.load(std::memory_order_relaxed)); }

void FeatureMeter::tick() {
  shown_ = tap_.latestFrame();
  const std::uint64_t hits = tap_.hitsDone();
  if (hits != seen_) flash_ = 1;
  seen_ = hits;
  flash_ = juce::jmax(0.0f, flash_ - 0.08f);
  repaint();
}

void FeatureMeter::paint(juce::Graphics& g) {
  auto area = getLocalBounds().withTrimmedRight(20);
  const int rows = 1 + kBandCount;
  const int rowH = area.getHeight() / rows;
  const char* names[] = {"Level", "Low", "Low mid", "High mid", "High"};
  for (int r = 0; r < rows; ++r) {
    auto row = area.removeFromTop(rowH).reduced(0, 2);
    g.setColour(colours::kDim);
    g.drawText(names[r], row.removeFromLeft(70), juce::Justification::centredLeft);
    const int byte = r == 0 ? shown_.level : shown_.bands[static_cast<size_t>(r - 1)];
    g.setColour(colours::kBar.withAlpha(0.2f));
    g.fillRect(row);
    g.setColour(colours::kBar);
    g.fillRect(row.withWidth(row.getWidth() * byte / 255));
  }
  g.setColour(colours::kHit.withAlpha(flash_));
  g.fillEllipse(getLocalBounds().withLeft(getWidth() - 14).withHeight(14).toFloat());
}

juce::String transportWords(const Transport& t) {
  if (!t.hasPosition) return "No song position from the host";
  juce::String where = juce::String(t.playing ? "Playing" : "Stopped") + " at beat " + juce::String(t.ppq, 2);
  if (t.bpm > 0) where << ", " << juce::String(t.bpm, 1) << " BPM";
  return where;
}

}  // namespace wormhole::jam
