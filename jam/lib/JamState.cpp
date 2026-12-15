#include "JamState.h"

#include <sstream>

#include "JamSavedState.h"

namespace wormhole::jam {

bool JamState::validTrack(const std::string& id) { return saved::validTrack(id); }

std::string JamState::write() const {
  std::ostringstream out;
  out << saved::header(kMagic, kVersion);
  if (validTrack(track)) out << "track=" << track << '\n';
  out << "sendFeatures=" << (sendFeatures ? 1 : 0) << '\n';
  out << "band=" << (band ? 1 : 0) << '\n';
  out << "hearBand=" << (hearBand ? 1 : 0) << '\n';
  return out.str();
}

JamState JamState::read(const std::string& text) {
  JamState state;
  saved::readLines(text, kMagic, [&state](const std::string& name, const std::string& value) {
    if (name == "track") {
      if (validTrack(value)) state.track = value;
    } else if (name == "sendFeatures") {
      saved::readSwitch(value, state.sendFeatures);
    } else if (name == "band") {
      saved::readSwitch(value, state.band);
    } else if (name == "hearBand") {
      saved::readSwitch(value, state.hearBand);
    } else if (name == "sendToHost") {
      // Version 1's: Wormhole Show's job now (docs/design/plugin-split.md).
      bool on = false;
      if (saved::readSwitch(value, on) && on) state.movedToShow = true;
    } else if (name == "notes") {
      // Version 1's, every channel by default: only a channel chosen, or off, was a choice made.
      int notes = -1;
      if (saved::readNotes(value, notes) && notes != -1) state.movedToShow = true;
    }
    // Anything else - a key, a code, a token, a field of a later version -
    // is dropped here and so never written back.
  });
  return state;
}

}  // namespace wormhole::jam
