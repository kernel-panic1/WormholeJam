// Joining the show, in both plugins' windows: a field for the band key or
// link the conductor sent, Join, Leave (or Join again), Forget key, what the
// link says and, under it, the sentence for anything pasted wrong. A key is
// pasted, joined and cleared: the field never holds one for long, and nothing
// in it is saved with the set. Its layout is a placeholder, as the windows'.
//
// Where it offers the clipboard (Wormhole Jam's; *The Jam offers a copied
// link* in docs/design/jam-start.md, Piotr's D): while the window is open, a
// band key's link or a show's link the person copied - from a page on a Quest,
// a chat - is offered with one press in the note's place, never joined
// unasked. Read here alone, nothing of it kept.

#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "JamRelayLink.h"

namespace wormhole::jam {

class LinkPanel : public juce::Component, private juce::Timer {
 public:
  explicit LinkPanel(RelayLink& link, bool offersClipboard = false);
  ~LinkPanel() override;
  // What the link says now: the window calls it on the link's change message.
  void refresh();
  void resized() override;
  // Its height as laid out.
  static constexpr int kHeight = 26 + 4 + 28 + 36 + 32;

 private:
  void timerCallback() override;
  // The clipboard's text, where it is a link or code this plugin is not already in, to offer; else empty.
  std::string offerOf(const std::string& copied) const;

  RelayLink& link_;
  juce::Label label_, status_, note_;
  juce::TextEditor invite_;
  juce::TextButton join_{"Join"}, leave_{"Leave"}, forget_{"Forget key"}, offer_;
  std::string offered_, lastCopied_;
};

}  // namespace wormhole::jam
