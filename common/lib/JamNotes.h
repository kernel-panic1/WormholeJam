// The band's notes as the Jam Plugin's MIDI out (*Bandmates' notes as the MIDI
// out* in docs/design/band-audio.md): the players' notes the relay sends the
// conductor's plugin, as it sends the host (`relay/notes.js`), played out of
// the plugin's MIDI output so a Live track takes them by *MIDI From* - no
// loopback port (loopMIDI) between.
//
// Three parts, plain C++17, no JUCE, so `notes_test` runs them anywhere:
//
// - `NoteEvent`: one note, or a channel's notes let go, as the relay said it,
//   stamped with when the link heard it (the link's clock, ms).
// - `NoteBoard`: the link's thread writes; every instance of the plugin in the
//   DAW reads, each at its own pace, on its audio thread. A ring of atomics:
//   no lock, no allocation, a reader too far behind skips ahead (and lets go
//   what it held) rather than reading a slot being written.
// - `NoteOut`: one instance's MIDI out - its channel filter (`JamState`'s
//   `notes`), the notes it holds, and each block's events placed at the
//   sample where they were heard, one block late (as JUCE's
//   `MidiMessageCollector` places a live input), so notes heard between two
//   blocks keep their spacing.
//
// **Played as heard, not at the relay's `at`**: as the host plays them into
// loopMIDI. A player already plays to what reached them late; holding each
// note to its concert time plus a margin would add the margin to every note
// to even out only the relay's leg. Kept open: the client reads `at`; the
// board carries only when the link heard each note.

#pragma once

#include <array>
#include <atomic>
#include <bitset>
#include <cstdint>
#include <vector>

namespace wormhole::jam {

struct NoteEvent {
  enum class Kind : std::uint8_t { Note, Release };
  Kind kind = Kind::Note;
  int ch = 1;         // 1-16; for Release, 0 lets every channel go
  int p = 0;          // 0-127
  bool on = false;
  int v = 0;          // 1-127 for an on, 0 for an off
  double heardMs = 0; // when the link heard it, on the link's clock
  double at = 0;      // the relay's concert time when it heard it (seconds); NaN for a Release and once through the board

  static NoteEvent note(int ch, bool on, int p, int v, double heardMs, double at);
  static NoteEvent release(int ch, double heardMs);
};

// One writer (the link's thread), any number of readers (each instance's audio thread).
class NoteBoard {
 public:
  static constexpr std::uint64_t kSlots = 1024;

  void write(const NoteEvent& e);
  // Where a new reader starts: after everything written so far.
  std::uint64_t end() const { return written_.load(std::memory_order_acquire); }

  // Events from `cursor` on, at most `max`, into `out`; the cursor moved past
  // them. `skipped` true where the reader had fallen more than `kSlots` behind
  // or a slot changed under it: it is moved to the newest, and should let go
  // what it holds (a note-off may have been lost).
  int read(std::uint64_t& cursor, NoteEvent* out, int max, bool& skipped) const;

 private:
  struct Slot {
    std::atomic<std::uint64_t> seq{~0ull};  // the event's number, written last
    std::atomic<std::uint64_t> packed{0};
    std::atomic<double> heardMs{0};
  };
  std::array<Slot, kSlots> slots_{};
  std::atomic<std::uint64_t> written_{0};
};

// The MIDI out's choice, as `JamState` keeps it: off, every channel, or one.
struct NoteFilter {
  static constexpr int kOff = 0;
  static constexpr int kAll = -1;
  int value = kAll;  // kOff, kAll, or a channel 1-16
  bool passes(int ch) const { return value == kAll || value == ch; }
};

// A MIDI message for the block: three bytes at a sample.
struct MidiOut {
  int sample = 0;
  std::uint8_t bytes[3]{};
};

class NoteOut {
 public:
  // Where this instance's filter is now; a change lets go what it held.
  void setFilter(NoteFilter filter);

  // One block: `blockMs` when it started on the link's clock, `rate` and
  // `samples` its own. The events read for it, in order; what to send out,
  // in sample order, appended to `out`. `skipped` (from the board) lets
  // everything held go first.
  void block(const NoteEvent* events, int count, bool skipped, double blockMs, double rate, int samples, std::vector<MidiOut>& out);

  // Every held note let go at the block's first sample (the plugin stopped,
  // its filter changed, the show left).
  void releaseAll(std::vector<MidiOut>& out, int sample = 0);

  int held() const;

 private:
  void releaseChannel(int ch, int sample, std::vector<MidiOut>& out);
  NoteFilter filter_;
  NoteFilter pending_;
  bool changed_ = false;
  std::array<std::bitset<128>, 16> held_{};
  double lastBlockMs_ = -1;
};

}  // namespace wormhole::jam
