#include "JamLinkPanel.h"

#include "JamFeatureTap.h"
#include "JamInvite.h"

namespace wormhole::jam {

LinkPanel::LinkPanel(RelayLink& link, bool offersClipboard) : link_(link) {
  label_.setText("Show", juce::dontSendNotification);
  label_.setColour(juce::Label::textColourId, colours::kDim);
  addAndMakeVisible(label_);
  invite_.setTextToShowWhenEmpty("paste the band key or link the conductor sent", colours::kDim);
  invite_.onReturnKey = [this] { join_.triggerClick(); };
  addAndMakeVisible(invite_);
  join_.onClick = [this] {
    const auto said = link_.join(invite_.getText().trim().toStdString());
    if (said.empty()) invite_.clear();
    note_.setText(juce::String::fromUTF8(said.c_str()), juce::dontSendNotification);
  };
  addAndMakeVisible(join_);
  leave_.onClick = [this] {
    if (link_.status().phase == RelayClient::Phase::Off) link_.rejoin();
    else link_.leave();
  };
  addAndMakeVisible(leave_);
  forget_.onClick = [this] { link_.forgetKey(); };
  addAndMakeVisible(forget_);
  status_.setColour(juce::Label::textColourId, colours::kText);
  status_.setFont(juce::FontOptions(13.0f));
  status_.setMinimumHorizontalScale(1.0f);
  addAndMakeVisible(status_);
  note_.setColour(juce::Label::textColourId, colours::kDim);
  note_.setFont(juce::FontOptions(12.0f));
  addAndMakeVisible(note_);
  offer_.onClick = [this] {
    const auto text = offered_;
    // Taken once: the same copied text is not offered again, whatever the answer.
    lastCopied_ = text;
    offered_.clear();
    offer_.setVisible(false);
    const auto said = link_.join(text);
    note_.setText(juce::String::fromUTF8(said.c_str()), juce::dontSendNotification);
    note_.setVisible(true);
  };
  addChildComponent(offer_);
  refresh();
  if (offersClipboard) startTimer(1000);
}

LinkPanel::~LinkPanel() { stopTimer(); }

std::string LinkPanel::offerOf(const std::string& copied) const {
  if (copied.empty() || copied.size() > 2048 || copied == lastCopied_) return {};
  const auto invite = inviteOf(copied);
  if (!invite) return {};
  const auto s = link_.status();
  // A code alone only joins the show joined last: offered where there is one, as Join would take it.
  if (invite.value->room.empty() && (s.room.empty() || invite.value->code.empty())) return {};
  // Already in that show, with no new key in the link: nothing to offer.
  const bool inShow = s.phase != RelayClient::Phase::Off && s.room == invite.value->room && s.relay == invite.value->relay;
  if (inShow && (invite.value->code.empty() || !s.keyName.empty())) return {};
  return copied;
}

void LinkPanel::timerCallback() {
  if (!isShowing()) return;
  const auto copied = juce::SystemClipboard::getTextFromClipboard().trim().toStdString();
  const auto offer = offerOf(copied);
  if (offer == offered_) return;
  offered_ = offer;
  if (!offer.empty()) {
    const auto invite = inviteOf(offer);
    const auto room = invite ? invite.value->room : std::string();
    const bool key = invite && !invite.value->code.empty();
    offer_.setButtonText(juce::String::fromUTF8((std::string(key ? "Join with the key you copied" : "Join the show you copied") +
                                                 (room.empty() ? "" : ": " + room)).c_str()));
  }
  offer_.setVisible(!offer.empty());
  note_.setVisible(offer.empty());
}

void LinkPanel::refresh() {
  const auto s = link_.status();
  status_.setText(juce::String::fromUTF8(s.words.c_str()), juce::dontSendNotification);
  const bool off = s.phase == RelayClient::Phase::Off;
  leave_.setButtonText(off ? "Join again" : "Leave");
  leave_.setEnabled(!(off && (s.keyName.empty() || s.room.empty())));
  forget_.setEnabled(!s.keyName.empty());
}

void LinkPanel::resized() {
  auto r = getLocalBounds();
  auto paste = r.removeFromTop(26);
  label_.setBounds(paste.removeFromLeft(70));
  invite_.setBounds(paste);
  r.removeFromTop(4);
  auto buttons = r.removeFromTop(28);
  join_.setBounds(buttons.removeFromLeft(80));
  buttons.removeFromLeft(6);
  leave_.setBounds(buttons.removeFromLeft(100));
  buttons.removeFromLeft(6);
  forget_.setBounds(buttons.removeFromLeft(100));
  status_.setBounds(r.removeFromTop(36));
  note_.setBounds(r.removeFromTop(32));
  offer_.setBounds(note_.getBounds().reduced(0, 2));
}

}  // namespace wormhole::jam
