// What Wormhole Jam saves into a DAW's project - and, by its shape, what it
// never can.
//
// A DAW keeps a plugin's state inside the project: in Live, inside the `.als`,
// which a player shares with the band. So the state is a short, closed list
// of plain choices, read and written through `JamSavedState` (common/), and
// **no band key, no code, no secret the relay hands back, no creator key and
// no token** can be one of them (*Decided before any code* in
// docs/design/band-audio.md). Those are kept per user beside Wormhole's own
// files (`%LOCALAPPDATA%\Wormhole`), by the key store.
//
// Version 2 since the split (*Splitting the Jam Plugin in two* in
// docs/design/plugin-split.md): Live's sound to the host and the players'
// notes out are Wormhole Show's now. A state saved before, with either on,
// reads with `movedToShow` set, never written back, so the window can say so
// once. Plain C++17, no JUCE, so `state_test` runs it anywhere.

#pragma once

#include <string>

namespace wormhole::jam {

struct JamState {
  // The state's own version: a reader of an older one fills in the rest.
  static constexpr int kVersion = 2;
  static constexpr const char* kMagic = "wormhole-jam";

  // The track's id for the features, as the world names it: a player's plugin
  // by its part's class. Empty: not chosen yet. 1 to 32 characters, no control
  // characters (`TRACK_ID` in core/audiofeatures.js); anything else is read as empty.
  std::string track;

  // Whether this plugin sends its track's features while in a show.
  bool sendFeatures = true;

  // Whether this track is the player's part in the band's audio: sent to the
  // other players' plugins, peer to peer (*The band's audio, peer to peer*).
  // One instance in a DAW at a time (the link refuses a second). Off until
  // chosen in a DAW; the standalone build turns it on (one track, its own).
  bool band = false;

  // Whether the other players are heard in this track's output, where `band` is on.
  bool hearBand = true;

  // Read only, never written: a state saved before the split had Live's sound
  // to the host on, or a channel of the players' notes chosen - Wormhole Show's
  // jobs now. Not compared by `==`: it is no choice of this plugin's.
  bool movedToShow = false;

  // The state as the DAW saves it: UTF-8 lines of `name=value`.
  std::string write() const;

  // A saved state read back. Unknown lines, a value out of range and a
  // missing line each leave that field at its default; nothing throws.
  static JamState read(const std::string& saved);

  // `track` as the relay accepts it: 1 to 32 code points, none a control.
  static bool validTrack(const std::string& id);

  bool operator==(const JamState& o) const { return track == o.track && sendFeatures == o.sendFeatures && band == o.band && hearBand == o.hearBand; }
};

}  // namespace wormhole::jam
