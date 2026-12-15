// What both plugins save into a DAW's project is read and written here, and
// by its shape can never be a secret (*Decided before any code* in
// docs/design/band-audio.md): UTF-8 lines of `name=value` under one first
// line naming the plugin and its version, a few kilobytes at most. Each
// plugin's own state - `JamState` (Wormhole Jam), `ShowState` (Wormhole Show)
// - is a short closed list of plain choices on top of this; a line its reader
// does not know is dropped, never carried over, so a state written by a later
// version, or by hand, cannot smuggle a key back into the next save.
// Plain C++17, no JUCE.

#pragma once

#include <functional>
#include <string>

namespace wormhole::jam::saved {

// A state is a few short lines; more is not one.
constexpr size_t kMaxSaved = 4096;

// The first line: the plugin's word and its state's version.
std::string header(const char* magic, int version);

// `saved`'s `name=value` lines handed to `field`, in order, where its first
// line starts with `magic` and it is not longer than `kMaxSaved`. False (and
// nothing handed) where it is not such a state.
bool readLines(const std::string& saved, const char* magic, const std::function<void(const std::string& name, const std::string& value)>& field);

// A switch saved as `0` or `1`: false where `value` is neither (`out` kept).
bool readSwitch(const std::string& value, bool& out);

// A track's id for the features as the relay accepts it: 1 to 32 code points,
// none a control (`TRACK_ID` in core/audiofeatures.js).
bool validTrack(const std::string& id);

// The MIDI out's channel choice (`NoteFilter`): `all`, `off` or 1-16.
std::string notesText(int notes);
bool readNotes(const std::string& value, int& out);

}  // namespace wormhole::jam::saved
