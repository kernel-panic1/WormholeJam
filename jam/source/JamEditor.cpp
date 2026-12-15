#include "JamEditor.h"

namespace wormhole::jam {

using namespace colours;

namespace {

AboutText jamAbout() {
#ifdef JucePlugin_VersionString
  const char* version = JucePlugin_VersionString;
#else
  const char* version = "(test)";
#endif
  return {"Wormhole Jam", version,
          "Free software under the GNU Affero General Public License, version 3: you may share and change it, "
          "and anyone you give it to may ask for its source. It comes with no warranty.\n"
          "Built with JUCE (AGPLv3), AOO and Opus; its shared code is MIT.",
          JAM_SOURCE_URL};
}

}  // namespace

JamEditor::JamEditor(JamProcessor& p)
    : AudioProcessorEditor(&p), processor_(p), about_(jamAbout()), meter_(p.features()), link_(p.link(), true) {
  title_.setText("Wormhole Jam", juce::dontSendNotification);
  title_.setFont(juce::FontOptions(20.0f, juce::Font::bold));
  title_.setColour(juce::Label::textColourId, kText);
  addAndMakeVisible(title_);
  addAndMakeVisible(about_);

  trackLabel_.setText("Track", juce::dontSendNotification);
  trackLabel_.setColour(juce::Label::textColourId, kDim);
  addAndMakeVisible(trackLabel_);

  const JamState state = processor_.state();
  track_.setInputRestrictions(32);
  track_.setTextToShowWhenEmpty("your part", kDim);
  track_.setText(juce::String::fromUTF8(state.track.c_str()), false);
  track_.onReturnKey = [this] { commit(); };
  track_.onFocusLost = [this] { commit(); };
  addAndMakeVisible(track_);

  send_.setToggleState(state.sendFeatures, juce::dontSendNotification);
  send_.setColour(juce::ToggleButton::textColourId, kText);
  send_.onClick = [this] { commit(); };
  addAndMakeVisible(send_);
  addAndMakeVisible(meter_);

  band_.setToggleState(state.band, juce::dontSendNotification);
  band_.setColour(juce::ToggleButton::textColourId, kText);
  band_.onClick = [this] { commit(); };
  addAndMakeVisible(band_);
  hear_.setToggleState(state.hearBand, juce::dontSendNotification);
  hear_.setColour(juce::ToggleButton::textColourId, kText);
  hear_.onClick = [this] { commit(); };
  addAndMakeVisible(hear_);
  bandStatus_.setColour(juce::Label::textColourId, kDim);
  bandStatus_.setFont(juce::FontOptions(12.0f));
  addAndMakeVisible(bandStatus_);

  mixLabel_.setText("Mixes", juce::dontSendNotification);
  mixLabel_.setColour(juce::Label::textColourId, kDim);
  addChildComponent(mixLabel_);
  mix_.setTooltip("Which player's Jam Plugin mixes the band for the listeners. Automatic: the room chooses.");
  mix_.onChange = [this] {
    const int item = mix_.getSelectedId();
    if (item <= 0) return;
    processor_.link().pinMixer(item == 1 ? std::string() : mixIds_[static_cast<size_t>(item - 2)]);
  };
  addChildComponent(mix_);
  mixNow_.setColour(juce::Label::textColourId, kDim);
  mixNow_.setFont(juce::FontOptions(12.0f));
  addChildComponent(mixNow_);

  // A set saved before the split, with this instance sending Live's sound or the notes: said once, never saved.
  moved_.setText("Live's sound to Wormhole and the players' notes out are Wormhole Show's now: put Wormhole Show "
                 "where this was.",
                 juce::dontSendNotification);
  moved_.setColour(juce::Label::textColourId, kHit);
  moved_.setFont(juce::FontOptions(12.0f));
  moved_.setVisible(state.movedToShow);
  addChildComponent(moved_);

  position_.setColour(juce::Label::textColourId, kDim);
  addAndMakeVisible(position_);

  addAndMakeVisible(link_);
  peers_.setColour(juce::Label::textColourId, kDim);
  peers_.setFont(juce::FontOptions(12.0f));
  addAndMakeVisible(peers_);
  processor_.link().addChangeListener(this);
  showLink();
  showBand();

  setSize(440, 540);
  startTimerHz(30);
}

JamEditor::~JamEditor() { processor_.link().removeChangeListener(this); }

void JamEditor::changeListenerCallback(juce::ChangeBroadcaster*) {
  showLink();
  showBand();
}

void JamEditor::showLink() {
  link_.refresh();
  const auto s = processor_.link().status();
  juce::StringArray names;
  for (const auto& p : s.peers) names.add(juce::String::fromUTF8(p.name.c_str()) + (p.candidates.empty() ? " (not reachable yet)" : ""));
  juce::String band;
  if (s.phase == RelayClient::Phase::Joined)
    band = names.isEmpty() ? juce::String("No other Jam Plugin in the show yet.") : "With: " + names.joinIntoString(", ");
  if (s.phase == RelayClient::Phase::Joined && s.candidates.empty()) band << (band.isEmpty() ? "" : "  ") << "Finding this computer's address...";
  peers_.setText(band, juce::dontSendNotification);
  showMixer(s);
}

void JamEditor::showMixer(const RelayClient::Status& s) {
  // Only the conductor's plugin picks, and only in a show; every plugin's window says who mixes in its band line.
  const bool shown = s.phase == RelayClient::Phase::Joined && s.conductor;
  mixLabel_.setVisible(shown);
  mix_.setVisible(shown);
  mixNow_.setVisible(shown);
  if (!shown) return;
  std::vector<std::string> ids;
  juce::StringArray names;
  if (!s.you.empty()) {
    ids.push_back(s.you);
    names.add("This plugin");
  }
  for (const auto& p : s.peers) {
    ids.push_back(p.id);
    names.add(juce::String::fromUTF8(p.name.c_str()));
  }
  // The list rebuilt only when the band changed, so an open menu is not pulled from under the mouse.
  if (ids != mixIds_ || names != mixNames_) {
    mixIds_ = ids;
    mixNames_ = names;
    mix_.clear(juce::dontSendNotification);
    mix_.addItem("Automatic", 1);
    for (int i = 0; i < names.size(); ++i) mix_.addItem(names[i], i + 2);
  }
  int selected = 1;
  for (size_t i = 0; i < mixIds_.size(); ++i)
    if (mixIds_[i] == s.pinned) selected = static_cast<int>(i) + 2;
  mix_.setSelectedId(selected, juce::dontSendNotification);
  // Where Live backs the show its own stream carries the band and nobody ever mixes: said so, the pick
  // kept for a show without Live (`chooseMixer` in core/audiopeers.js).
  juce::String now = s.liveBacks       ? juce::String("Live's own stream carries the band while Live backs the show: no plugin mixes.")
                     : s.pinned.empty() ? juce::String("Nobody mixes yet: one does once its part plays.")
                                        : juce::String("Nobody mixes yet: your pick does once its part plays.");
  for (size_t i = 0; i < mixIds_.size() && !s.liveBacks; ++i)
    if (mixIds_[i] == s.mixer) now = "Mixing now: " + mixNames_[static_cast<int>(i)] + (s.pinned.empty() || s.pinned == s.mixer ? "" : " (your pick's part is not playing)");
  mixNow_.setText(now, juce::dontSendNotification);
}

void JamEditor::commit() {
  JamState next = processor_.state();
  next.track = track_.getText().trim().toStdString();
  next.sendFeatures = send_.getToggleState();
  next.band = band_.getToggleState();
  next.hearBand = hear_.getToggleState();
  processor_.setState(next);
  showBand();
  // A name the relay would refuse is read as none: show what is kept.
  track_.setText(juce::String::fromUTF8(processor_.state().track.c_str()), false);
}

void JamEditor::timerCallback() {
  meter_.tick();
  position_.setText(transportWords(processor_.transport()), juce::dontSendNotification);
  // Who is heard changes by the second: read four times a second.
  if (++ticks_ % 8 == 0) showBand();
}

void JamEditor::showBand() {
  hear_.setEnabled(band_.getToggleState());
  juce::String said;
  switch (processor_.bandPart()) {
    case JamProcessor::BandPart::Off:
      said = "Not in the band's audio.";
      break;
    case JamProcessor::BandPart::Taken:
      said = "Another track in this DAW is your part in the band.";
      break;
    case JamProcessor::BandPart::Holds: {
      auto& link = processor_.link();
      juce::StringArray each;
      for (const auto& p : link.bandPeers())
        each.add(juce::String::fromUTF8(p.name.c_str()) + (p.heard ? " heard" : p.way ? " (no sound)" : " (finding a way)"));
      said = each.isEmpty() ? juce::String("Your part, sent once others join.") : each.joinIntoString(", ");
      if (link.bandMixing()) said << ". Mixing the band for the listeners.";
      break;
    }
  }
  bandStatus_.setText(said, juce::dontSendNotification);
}

void JamEditor::paint(juce::Graphics& g) { g.fillAll(kBack); }

void JamEditor::resized() {
  auto r = getLocalBounds().reduced(14);
  auto head = r.removeFromTop(28);
  about_.setBounds(head.removeFromRight(64).reduced(0, 3));
  title_.setBounds(head);
  r.removeFromTop(6);
  auto line = r.removeFromTop(26);
  trackLabel_.setBounds(line.removeFromLeft(70));
  track_.setBounds(line);
  r.removeFromTop(4);
  send_.setBounds(r.removeFromTop(24));
  band_.setBounds(r.removeFromTop(24));
  hear_.setBounds(r.removeFromTop(24));
  bandStatus_.setBounds(r.removeFromTop(20));
  auto mixLine = r.removeFromTop(24);
  mixLabel_.setBounds(mixLine.removeFromLeft(70));
  mix_.setBounds(mixLine.removeFromLeft(200));
  mixNow_.setBounds(r.removeFromTop(18).withTrimmedLeft(70));
  peers_.setBounds(r.removeFromBottom(20));
  link_.setBounds(r.removeFromBottom(LinkPanel::kHeight));
  r.removeFromBottom(8);
  moved_.setBounds(r.removeFromBottom(moved_.isVisible() ? 32 : 0));
  position_.setBounds(r.removeFromBottom(22));
  r.removeFromTop(6);
  meter_.setBounds(r);
}

}  // namespace wormhole::jam
