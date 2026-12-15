// About, in both plugins' windows: a small "About" button at the title's end
// opening a box that says who made the plugin, its version and copyright,
// under which licence it is given and where its source is - for Wormhole Jam
// the notice AGPLv3 asks an interactive program to show (section 13 and the
// "Appropriate Legal Notices" of GPLv3's section 0). What each plugin says is
// its own (`AboutText`); the box is shared. *About, in both windows* in
// docs/design/plugin-split.md.

#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <string>

namespace wormhole::jam {

// What a plugin's About says. `source` empty: no source link (Show, closed).
struct AboutText {
  std::string product;    // "Wormhole Jam"
  std::string version;    // "0.1.0"
  std::string licence;    // a few lines: the licence and what is built in
  std::string source;     // the source's address, shown as a link
};

// The maker as the About names it: the business's full name (Piotr, 2026-12-09).
// A DAW's maker column shows the short one, CMake's COMPANY_NAME.
inline constexpr const char* kMakerFull = "Kernel Panic! Piotr Lenarcik";
inline constexpr const char* kCopyright = "Copyright (c) 2026 Piotr Lenarcik";

// The button to put beside the title; it opens the box over the window.
class AboutButton : public juce::TextButton {
 public:
  explicit AboutButton(AboutText about);

 private:
  AboutText text_;
};

}  // namespace wormhole::jam
