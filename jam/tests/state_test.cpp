// Wormhole Jam's saved state: what a DAW keeps in its project (Live's `.als`)
// is only the closed list in JamState.h, and a secret can never ride along.
// See JamState.h; Wormhole Show's is show/tests/show_state_test.cpp.

#include <cstdio>
#include <string>

#include "JamState.h"

using wormhole::jam::JamState;

namespace {

int failures = 0;

void check(const char* label, bool ok, const std::string& detail = "") {
  std::printf("%s %s%s%s\n", ok ? "  ok  " : " FAIL ", label, detail.empty() ? "" : "   ", detail.c_str());
  if (!ok) ++failures;
}

bool has(const std::string& text, const char* word) { return text.find(word) != std::string::npos; }

}  // namespace

int main() {
  JamState s;
  s.track = "Bassist";
  s.sendFeatures = false;
  s.band = true;
  s.hearBand = false;
  const std::string saved = s.write();
  check("written and read back, the same", JamState::read(saved) == s, saved);
  check("the default state reads back as itself", JamState::read(JamState{}.write()) == JamState{});

  // A state from a later version or edited by hand, carrying secrets.
  const std::string smuggled =
      "wormhole-jam 7\n"
      "track=Drummer\n"
      "bandKey=5f2c9e\n"
      "key=ABCD-EFGH\n"
      "secret=deadbeef\n"
      "creator=hunter2\n"
      "token=xyz\n"
      "room=my-show\n"
      "sendFeatures=1\n";
  const JamState read = JamState::read(smuggled);
  const std::string rewritten = read.write();
  check("what it knows is read", read.track == "Drummer" && read.sendFeatures);
  check("no key, code, secret, creator key, token or room survives a save",
        !has(rewritten, "5f2c9e") && !has(rewritten, "ABCD") && !has(rewritten, "deadbeef") && !has(rewritten, "hunter2") &&
            !has(rewritten, "xyz") && !has(rewritten, "my-show"),
        rewritten);
  check("a written state holds only its header, track, sendFeatures, band and hearBand", [&] {
    size_t lines = 0, at = 0;
    while ((at = rewritten.find('\n', at)) != std::string::npos) ++lines, ++at;
    return lines == 5 && rewritten == "wormhole-jam 2\ntrack=Drummer\nsendFeatures=1\nband=0\nhearBand=1\n";
  }());
  // The split (docs/design/plugin-split.md): Live's sound to the host and the notes out are Wormhole Show's.
  check("a state from before the split with Live's sound to the host on says it moved to Show",
        JamState::read("wormhole-jam 1\ntrack=Master\nsendToHost=1\n").movedToShow);
  check("or with a channel of the notes chosen, or off", JamState::read("wormhole-jam 1\nnotes=3\n").movedToShow && JamState::read("wormhole-jam 1\nnotes=off\n").movedToShow);
  check("but not with the old defaults, every channel and nothing sent", [] {
    return !JamState::read("wormhole-jam 1\ntrack=Keys\nsendFeatures=1\nband=1\nhearBand=1\nnotes=all\nsendToHost=0\n").movedToShow;
  }());
  check("and moved-to-Show is never written back", [] {
    const JamState old = JamState::read("wormhole-jam 1\ntrack=Master\nsendToHost=1\n");
    const std::string w = old.write();
    return !has(w, "sendToHost") && !has(w, "notes") && !JamState::read(w).movedToShow;
  }());
  check("a version 1 state keeps its own choices", [] {
    const JamState old = JamState::read("wormhole-jam 1\ntrack=Keys\nsendFeatures=0\nband=1\nhearBand=0\nnotes=all\nsendToHost=0\n");
    return old.track == "Keys" && !old.sendFeatures && old.band && !old.hearBand;
  }());
  check("Wormhole Show's state is not Jam's", JamState::read("wormhole-show 1\ntrack=Keys\n") == JamState{} &&
        JamState::read("wormhole-jamx 1\ntrack=Keys\n") == JamState{});
  check("the band is off and heard by default; a state from before reads so", [] {
    const JamState old = JamState::read("wormhole-jam 1\ntrack=Keys\nsendFeatures=1\n");
    return !old.band && old.hearBand;
  }());
  check("band=2 is not a value", JamState::read("wormhole-jam 1\nband=2\n").band == false);

  check("a track of 32 characters is kept, 33 is not", JamState::validTrack(std::string(32, 'a')) && !JamState::validTrack(std::string(33, 'a')));
  check("32 code points of UTF-8 are 32, not their bytes", JamState::validTrack([] {
          std::string s;
          for (int i = 0; i < 32; ++i) s += "\xC3\xA9";  // é
          return s;
        }()));
  check("a control character or malformed UTF-8 is refused",
        !JamState::validTrack("Bass\nist") && !JamState::validTrack("a\x7f") && !JamState::validTrack("\xC3") && !JamState::validTrack(""));
  check("a track with a newline cannot add a line of its own", [] {
    JamState t;
    t.track = "Bass\nkey=leak";
    const std::string w = t.write();
    return !has(w, "leak") && JamState::read(w).track.empty();
  }());
  check("not a state at all reads as the default", JamState::read("garbage\ntrack=x\n") == JamState{});
  check("a state too long to be one reads as the default", JamState::read("wormhole-jam 1\ntrack=a\n" + std::string(5000, ' ')) == JamState{});
  check("Windows line ends are read", JamState::read("wormhole-jam 1\r\ntrack=Keys\r\nsendFeatures=0\r\n").track == "Keys");

  std::printf("\n%s\n", failures ? (std::to_string(failures) + " failed").c_str() : "All passed.");
  return failures ? 1 : 0;
}
