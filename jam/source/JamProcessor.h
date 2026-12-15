// Wormhole Jam's processor (*Splitting the Jam Plugin in two* in
// docs/design/plugin-split.md): a player's track in the band.
//
// The sound passes through; the track's features are computed on the audio
// thread (`FeatureTap`, common/juce) and handed off without a lock; the saved
// state is `lib/JamState`, which cannot hold a secret.
//
// Joining the show is JamLink: one connection per DAW, by the band key kept
// on this computer, outside the saved state.
//
// The band's audio: where JamState's `band` is on and no other instance in
// this DAW holds it, this track is the player's part - sent to the other
// players' plugins, peer to peer, and the others heard in its output where
// `hearBand` is on (JamLink's `processBand`, lib/JamBand).
//
// Its MIDI input is declared for good (a DAW reads a plugin's buses once): a
// player's own notes, sent to the show in a later step. Today what comes in
// is not passed on. Live's sound to the host and the players' notes out are
// Wormhole Show's.

#pragma once

#include <atomic>
#include <mutex>

#include <juce_audio_processors/juce_audio_processors.h>

#include "JamFeatureTap.h"
#include "JamLink.h"
#include "JamState.h"

namespace wormhole::jam {

class JamProcessor : public juce::AudioProcessor {
 public:
  JamProcessor();
  ~JamProcessor() override;

  void prepareToPlay(double sampleRate, int samplesPerBlock) override;
  void releaseResources() override;
  bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
  void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
  using AudioProcessor::processBlock;

  juce::AudioProcessorEditor* createEditor() override;
  bool hasEditor() const override { return true; }

  const juce::String getName() const override { return JucePlugin_Name; }
  bool acceptsMidi() const override { return true; }
  bool producesMidi() const override { return false; }
  bool isMidiEffect() const override { return false; }
  double getTailLengthSeconds() const override { return 0; }

  int getNumPrograms() override { return 1; }
  int getCurrentProgram() override { return 0; }
  void setCurrentProgram(int) override {}
  const juce::String getProgramName(int) override { return {}; }
  void changeProgramName(int, const juce::String&) override {}

  // The state a DAW saves into its project: JamState's lines, nothing else.
  void getStateInformation(juce::MemoryBlock& destData) override;
  void setStateInformation(const void* data, int sizeInBytes) override;

  // For the editor, on the message thread.
  JamState state() const;
  void setState(const JamState& next);

  // This track's features (the meter's, and the sender's in a later step).
  const FeatureTap& features() const { return features_; }
  FeatureTap& features() { return features_; }

  // The host's transport as the last buffer saw it.
  Transport transport() const;

  // The show: this DAW's one connection to the relay, shared by every
  // instance (JamLink.h). Joined as the first instance loads, where a key and
  // show are kept on this computer.
  JamLink& link() { return *link_; }

  // This instance's part in the band: off, holding it, or wanting it while
  // another track in this DAW holds it.
  enum class BandPart { Off, Holds, Taken };
  BandPart bandPart() const;

 private:
  void applyBand();

  mutable std::mutex stateLock_;
  JamState state_;
  std::atomic<bool> sendFeatures_{true};
  std::atomic<bool> hearBand_{true};
  double rate_ = 0;
  int maxBlock_ = 0;

  FeatureTap features_;

  std::atomic<bool> hasPosition_{false};
  std::atomic<bool> playing_{false};
  std::atomic<double> ppq_{0};
  std::atomic<double> bpm_{0};

  juce::SharedResourcePointer<JamLink> link_;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(JamProcessor)
};

}  // namespace wormhole::jam
