#include "JamProcessor.h"

#include "JamEditor.h"

namespace wormhole::jam {

JamProcessor::JamProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)) {
  // The standalone is one player's one sound: its part in the band from the start.
  if (wrapperType == wrapperType_Standalone) state_.band = true;
}

JamProcessor::~JamProcessor() { link_->releaseBand(this); }

void JamProcessor::applyBand() {
  const JamState s = state();
  if (!s.band) {
    link_->releaseBand(this);
    return;
  }
  if (link_->claimBand(this) && rate_ > 0) link_->prepareBand(this, rate_, maxBlock_);
}

JamProcessor::BandPart JamProcessor::bandPart() const {
  if (!state().band) return BandPart::Off;
  return link_->holdsBand(this) ? BandPart::Holds : BandPart::Taken;
}

void JamProcessor::prepareToPlay(double sampleRate, int samplesPerBlock) {
  features_.prepare(sampleRate);
  rate_ = sampleRate;
  maxBlock_ = samplesPerBlock;
  applyBand();
}

void JamProcessor::releaseResources() {}

bool JamProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
  // Mono or stereo, the same in as out: the sound passes through.
  const auto out = layouts.getMainOutputChannelSet();
  if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo()) return false;
  return layouts.getMainInputChannelSet() == out;
}

void JamProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) {
  juce::ScopedNoDenormals noDenormals;
  const int ins = getTotalNumInputChannels();
  for (int c = ins; c < getTotalNumOutputChannels(); ++c) buffer.clear(c, 0, buffer.getNumSamples());

  // The player's notes come in here; sending them is a later step. Nothing goes out.
  midi.clear();

  if (auto* head = getPlayHead()) {
    if (auto pos = head->getPosition()) {
      const auto ppq = pos->getPpqPosition();
      hasPosition_.store(ppq.hasValue(), std::memory_order_relaxed);
      ppq_.store(ppq.orFallback(0.0), std::memory_order_relaxed);
      bpm_.store(pos->getBpm().orFallback(0.0), std::memory_order_relaxed);
      playing_.store(pos->getIsPlaying(), std::memory_order_relaxed);
    }
  }

  if (ins > 0) features_.push(buffer.getArrayOfReadPointers(), ins, buffer.getNumSamples(), sendFeatures_.load(std::memory_order_relaxed));

  // The band, after the features (they are this track's own sound): this
  // track sent as the player's part, the others added into it where heard.
  if (ins > 0)
    link_->processBand(this, buffer.getArrayOfReadPointers(), buffer.getArrayOfWritePointers(), ins, buffer.getNumSamples(), true,
                       hearBand_.load(std::memory_order_relaxed));
}

Transport JamProcessor::transport() const {
  return {hasPosition_.load(std::memory_order_relaxed), playing_.load(std::memory_order_relaxed),
          ppq_.load(std::memory_order_relaxed), bpm_.load(std::memory_order_relaxed)};
}

JamState JamProcessor::state() const {
  std::lock_guard<std::mutex> lock(stateLock_);
  return state_;
}

void JamProcessor::setState(const JamState& next) {
  // Through the writer and back, so the state held is only ever what a save
  // could hold (an invalid track read as none); `movedToShow`, never written, kept as read.
  JamState clean = JamState::read(next.write());
  clean.movedToShow = next.movedToShow;
  {
    std::lock_guard<std::mutex> lock(stateLock_);
    state_ = clean;
  }
  sendFeatures_.store(clean.sendFeatures, std::memory_order_relaxed);
  hearBand_.store(clean.hearBand, std::memory_order_relaxed);
  applyBand();
}

void JamProcessor::getStateInformation(juce::MemoryBlock& destData) {
  // Only JamState's lines: no band key, code, secret or token, ever
  // (*Decided before any code* in band-audio.md; state_test checks it).
  const std::string saved = state().write();
  destData.replaceAll(saved.data(), saved.size());
}

void JamProcessor::setStateInformation(const void* data, int sizeInBytes) {
  if (data == nullptr || sizeInBytes <= 0) return;
  setState(JamState::read(std::string(static_cast<const char*>(data), static_cast<size_t>(sizeInBytes))));
}

juce::AudioProcessorEditor* JamProcessor::createEditor() { return new JamEditor(*this); }

}  // namespace wormhole::jam

// JUCE's entry point: every format's wrapper makes the processor here.
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new wormhole::jam::JamProcessor(); }
