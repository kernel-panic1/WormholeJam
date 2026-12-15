// Wormhole Jam's window: the track's name for the features, the switch to
// send them, a meter of what is computed and the host's position; this track
// as the player's part in the band and the band heard here; the conductor's
// pick of who mixes for the listeners; and the show (`LinkPanel`, common/juce)
// with the band's other plugins under it. A set saved before the split with
// Live's sound or the notes chosen on this instance says that moved to
// Wormhole Show. Its layout is a placeholder, to be drawn for Piotr before it
// grows (visual questions are decided from drawings).

#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "JamAbout.h"
#include "JamLinkPanel.h"
#include "JamProcessor.h"

namespace wormhole::jam {

class JamEditor : public juce::AudioProcessorEditor, private juce::Timer, private juce::ChangeListener {
 public:
  explicit JamEditor(JamProcessor&);
  ~JamEditor() override;

  void paint(juce::Graphics&) override;
  void resized() override;

 private:
  void timerCallback() override;
  void commit();
  void changeListenerCallback(juce::ChangeBroadcaster*) override;
  void showLink();
  void showBand();
  void showMixer(const RelayClient::Status& s);

  JamProcessor& processor_;
  juce::Label title_, trackLabel_, position_, moved_;
  AboutButton about_;
  juce::TextEditor track_;
  juce::ToggleButton send_{"Send this track's features"};
  FeatureMeter meter_;
  // The band's audio: this track as the player's part, the others heard in it, and what the band says.
  juce::ToggleButton band_{"This track is my part in the band"}, hear_{"Hear the band here"};
  juce::Label bandStatus_;
  // The conductor's own plugin only: who mixes the band for the listeners, Automatic or a player
  // (*The mixer, built* in docs/design/band-audio.md). `mixIds_` the relay's id of each item after Automatic.
  juce::Label mixLabel_, mixNow_;
  juce::ComboBox mix_;
  std::vector<std::string> mixIds_;
  juce::StringArray mixNames_;
  // The show, and the band's other plugins in it.
  LinkPanel link_;
  juce::Label peers_;
  int ticks_ = 0;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(JamEditor)
};

}  // namespace wormhole::jam
