// The players' notes as the Jam Plugin's MIDI out, its plain parts (lib/):
// the relay client asking for them and reading them as the host does, the
// board every instance reads, and one instance's out - its channel filter,
// the notes it holds, each placed at the sample where it was heard. The same
// client against the relay's own code is `npm run jamrelay` (CTest's
// `relay_client`), where a player's page plays a note into it.

#include <cmath>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#include "JamNotes.h"
#include "JamRelayClient.h"

using namespace wormhole::jam;

namespace {

int failures = 0;

void check(const std::string& label, bool ok, const std::string& detail = "") {
  std::printf("%s %s%s%s\n", ok ? "  ok  " : " FAIL ", label.c_str(), detail.empty() ? "" : "   ", detail.c_str());
  if (!ok) ++failures;
}

void heading(const char* text) { std::printf("\n%s\n", text); }

bool sent(const std::vector<RelayClient::Action>& actions, const std::string& fragment) {
  for (const auto& a : actions)
    if (a.kind == RelayClient::Action::Kind::Send && a.text.find(fragment) != std::string::npos) return true;
  return false;
}

std::string describe(const std::vector<MidiOut>& out) {
  std::string s;
  char one[48];
  for (const auto& m : out) {
    std::snprintf(one, sizeof one, "%s%02X %d %d @%d", s.empty() ? "" : ", ", m.bytes[0], m.bytes[1], m.bytes[2], m.sample);
    s += one;
  }
  return s;
}

// A joined client of `kind`: `conductor` as the welcome says. Only Wormhole Show asks for the notes.
RelayClient joined(bool conductor, std::vector<RelayClient::Action>& actions, PeerKind kind = PeerKind::Show) {
  KeyStore store;
  store.setRoom("wss://relay.example", "show");
  store.current = "wss://relay.example";
  store.setKey("wss://relay.example", {"abcdef01", conductor ? "Piotr's PC" : "Ola", std::string(32, 'c'), conductor});
  RelayClient client(store, kind);
  client.rejoin(0);
  client.take();
  client.opened(10);
  client.take();
  client.received(std::string(R"({"type":"welcome","peer":")") + peerKindWire(kind) + R"(","you":4,"now":1,"admitted":true,"conductor":)" + (conductor ? "true" : "false") +
                      R"(,"key":{"id":"abcdef01"},"stun":[],"peers":[]})",
                  20);
  actions = client.take();
  return client;
}

void clientSide() {
  heading("The relay client: the conductor's Show asks, and reads each note as the host does");
  std::vector<RelayClient::Action> actions;
  RelayClient player = joined(false, actions, PeerKind::Jam);
  check("a player's Jam does not ask for the notes", !sent(actions, R"("type":"notes")") && !player.status().hearsNotes);
  RelayClient conductorsJam = joined(true, actions, PeerKind::Jam);
  check("nor does the conductor's Jam: its Show plays them", !sent(actions, R"("type":"notes")") && conductorsJam.status().conductor);

  RelayClient perf = joined(true, actions);
  check("the conductor's Show asks on its welcome", sent(actions, R"({"type":"notes","want":true})"));
  check("and is not hearing them until the relay says so", !perf.status().hearsNotes);
  perf.received(R"({"type":"notes","hears":true})", 30);
  check("the relay says it hears", perf.status().hearsNotes);

  perf.received(R"({"type":"note","ch":2,"on":true,"p":60,"v":100,"seq":1,"at":12.5})", 40);
  perf.received(R"({"type":"note","ch":2,"on":false,"p":60,"v":0,"seq":2,"at":12.75})", 41);
  perf.received(R"({"type":"note","ch":9,"on":true,"p":64,"v":300,"seq":3,"at":13})", 42);
  perf.received(R"({"type":"note","ch":0,"on":true,"p":64,"v":90})", 43);
  perf.received(R"({"type":"note","ch":3,"on":"yes","p":64,"v":90})", 44);
  perf.received(R"({"type":"note","ch":3,"on":true,"p":128,"v":90})", 45);
  perf.received(R"({"type":"note","ch":2.5,"on":true,"p":60,"v":90})", 46);
  auto notes = perf.takeNotes();
  check("three notes read, the bad ones dropped (a channel 0, an `on` not a switch, a pitch 128, a channel 2.5)", notes.size() == 3, std::to_string(notes.size()));
  check("each as it came: its channel, on or off, pitch, velocity, when heard and the relay's time",
        notes.size() == 3 && notes[0].ch == 2 && notes[0].on && notes[0].p == 60 && notes[0].v == 100 && notes[0].heardMs == 40 && notes[0].at == 12.5 &&
            !notes[1].on && notes[1].v == 0 && notes[2].ch == 9 && notes[2].v == 127);
  check("taken once", perf.takeNotes().empty() && perf.status().notesHeard == 3);

  perf.received(R"({"type":"notes","ch":2,"off":true})", 50);
  notes = perf.takeNotes();
  check("a player gone: their channel let go", notes.size() == 1 && notes[0].kind == NoteEvent::Kind::Release && notes[0].ch == 2);

  perf.closed(1006, 60);
  notes = perf.takeNotes();
  check("the connection lost: every channel let go, and not hearing", notes.size() == 1 && notes[0].kind == NoteEvent::Kind::Release && notes[0].ch == 0 && !perf.status().hearsNotes);
  perf.leave();
  check("let go once, not again on leaving", perf.takeNotes().empty());

  RelayClient quiet = joined(true, actions);
  quiet.leave();
  check("left with no note ever heard: nothing to let go", quiet.takeNotes().empty());

  RelayClient late = joined(true, actions);
  late.received(R"({"type":"note","ch":1,"on":true,"p":60,"v":100})", 30);
  late.take();
  late.closed(1006, 40);
  late.takeNotes();
  late.received(R"({"type":"note","ch":1,"on":true,"p":61,"v":100})", 50);
  check("a note after the socket closed is not read", late.takeNotes().empty());
}

void board() {
  heading("The board: one writer, every instance reading at its own pace");
  static NoteBoard b;
  std::uint64_t a = b.end(), c = b.end();
  for (int i = 0; i < 5; ++i) b.write(NoteEvent::note(1, true, 60 + i, 100, i, 0));
  NoteEvent got[8];
  bool skipped = true;
  int n = b.read(a, got, 8, skipped);
  check("one reader reads the five, in order", n == 5 && !skipped && got[0].p == 60 && got[4].p == 64 && got[4].heardMs == 4);
  check("and has none left", b.read(a, got, 8, skipped) == 0);
  n = b.read(c, got, 3, skipped);
  int m = b.read(c, got + 3, 8, skipped);
  check("another reads them too, a few at a time", n == 3 && m == 2 && got[3].p == 63);

  std::uint64_t fresh = b.end();
  check("a reader loaded later starts after what was written", b.read(fresh, got, 8, skipped) == 0);

  std::uint64_t behind = b.end();
  for (std::uint64_t i = 0; i < NoteBoard::kSlots + 5; ++i) b.write(NoteEvent::note(1, true, 60, 100, 0, 0));
  n = b.read(behind, got, 8, skipped);
  check("a reader more than the board behind skips to the newest, and says so", n == 0 && skipped && behind == b.end());
  b.write(NoteEvent::release(3, 9));
  n = b.read(behind, got, 8, skipped);
  check("a release comes through as one", n == 1 && !skipped && got[0].kind == NoteEvent::Kind::Release && got[0].ch == 3);

  // Two threads: what a reader reads is whole, in order, or it says it skipped.
  static NoteBoard live;
  std::uint64_t at = live.end();
  bool ordered = true;
  std::thread writer([] {
    for (int i = 0; i < 200000; ++i) live.write(NoteEvent::note(1 + i % 16, i % 2 == 0, i % 128, 1 + i % 127, i, 0));
  });
  int last = -1, reads = 0;
  while (reads < 200000) {
    NoteEvent chunk[64];
    bool skip = false;
    const int k = live.read(at, chunk, 64, skip);
    for (int i = 0; i < k; ++i) {
      const int index = static_cast<int>(chunk[i].heardMs);
      if ((last >= 0 && index != last + 1) || chunk[i].ch != 1 + index % 16 || chunk[i].p != index % 128 || chunk[i].v != (index % 2 == 0 ? 1 + index % 127 : 0)) ordered = false;
      last = index;
    }
    // A skip comes after the events read before it: the next read starts past a gap.
    if (skip) last = -1;
    reads += k;
    if (k == 0 && at >= 200000) break;
  }
  writer.join();
  check("read while written, from another thread: every event whole and in order", ordered);
}

void out() {
  heading("One instance's MIDI out: its filter, its held notes, the samples");
  const double rate = 48000;
  std::vector<MidiOut> midi;
  NoteOut all;
  std::vector<NoteEvent> e = {NoteEvent::note(2, true, 60, 100, 0, 0)};
  all.block(e.data(), 1, false, 0, rate, 480, midi);
  check("the first block: at its start", describe(midi) == "91 60 100 @0", describe(midi));
  midi.clear();
  // Heard 2.5 ms and 7.5 ms after the last block began: placed as far into this one.
  e = {NoteEvent::note(2, false, 60, 0, 2.5, 0), NoteEvent::note(3, true, 64, 90, 7.5, 0)};
  all.block(e.data(), 2, false, 10, rate, 480, midi);
  check("each at the sample it was heard, one block late", describe(midi) == "81 60 0 @120, 92 64 90 @360", describe(midi));
  midi.clear();
  e = {NoteEvent::note(3, false, 64, 0, 30, 0), NoteEvent::note(3, true, 65, 90, 12, 0)};
  all.block(e.data(), 2, false, 20, rate, 480, midi);
  check("never past the block's end, never before the one before", describe(midi) == "82 64 0 @479, 92 65 90 @479", describe(midi));
  midi.clear();
  e = {NoteEvent::note(4, false, 70, 0, 21, 0)};
  all.block(e.data(), 1, false, 30, rate, 480, midi);
  check("an off for a note it never started: dropped", midi.empty() && all.held() == 1);

  NoteOut one;
  one.setFilter({5});
  e = {NoteEvent::note(4, true, 60, 100, 0, 0), NoteEvent::note(5, true, 62, 100, 0, 0), NoteEvent::note(5, true, 64, 100, 0, 0)};
  midi.clear();
  one.block(e.data(), 3, false, 0, rate, 480, midi);
  check("set to channel 5: only channel 5's notes", describe(midi) == "94 62 100 @0, 94 64 100 @0", describe(midi));
  midi.clear();
  e = {NoteEvent::release(5, 1)};
  one.block(e.data(), 1, false, 10, rate, 480, midi);
  check("its player gone: what it held let go", describe(midi) == "84 62 0 @48, 84 64 0 @48" && one.held() == 0, describe(midi));

  midi.clear();
  e = {NoteEvent::note(5, true, 67, 100, 11, 0)};
  one.block(e.data(), 1, false, 20, rate, 480, midi);
  midi.clear();
  one.setFilter({NoteFilter::kOff});
  e = {NoteEvent::note(5, true, 69, 100, 21, 0)};
  one.block(e.data(), 1, false, 30, rate, 480, midi);
  check("turned off: what it held let go first, nothing more sent", describe(midi) == "84 67 0 @0" && one.held() == 0, describe(midi));
  midi.clear();
  one.setFilter({NoteFilter::kAll});
  e = {NoteEvent::note(5, false, 69, 0, 31, 0)};
  one.block(e.data(), 1, false, 40, rate, 480, midi);
  check("on again: an off for a note started while it was off is dropped", midi.empty());

  midi.clear();
  NoteOut lost;
  e = {NoteEvent::note(1, true, 60, 100, 0, 0), NoteEvent::note(7, true, 40, 100, 0, 0)};
  lost.block(e.data(), 2, false, 0, rate, 64, midi);
  midi.clear();
  lost.block(nullptr, 0, true, 10, rate, 64, midi);
  check("a reader that skipped: everything held let go", describe(midi) == "80 60 0 @0, 86 40 0 @0", describe(midi));
  midi.clear();
  e = {NoteEvent::note(1, true, 60, 100, 0, 0), NoteEvent::release(0, 12)};
  lost.block(e.data(), 2, false, 20, rate, 64, midi);
  check("the show left: every channel let go", describe(midi) == "90 60 100 @0, 80 60 0 @63" && lost.held() == 0, describe(midi));
}

}  // namespace

int main() {
  clientSide();
  board();
  out();
  std::printf("\n%s\n", failures ? (std::to_string(failures) + " failed").c_str() : "All passed.");
  return failures ? 1 : 0;
}
