// One plugin's connection to the show, shared by both plugins' links
// (*Splitting the Jam Plugin in two* in docs/design/plugin-split.md): one per
// DAW process for each plugin, shared by every instance of it
// (`juce::SharedResourcePointer` of its subclass), since the relay admits one
// plugin a band key and replaces the older for good (*The Jam Plugin joins
// the show* in docs/design/band-audio.md). Wormhole Jam's `JamLink` adds the
// band's audio; Wormhole Show's `ShowLink` adds nothing but its key file.
//
// Its own thread drives `RelayClient` (common/lib): the socket's events, the
// window's commands and a tick go in; what the client asks - dial, send,
// close, save the key store - is carried out there. A subclass is asked, on
// that thread, how long to wait between passes, for its candidates where the
// welcome names STUN servers, and to step its own part each pass.
//
// The players' notes (*Bandmates' notes as the MIDI out*): where the relay
// sends them, the link's thread writes them to a board every instance reads on
// its own audio thread (`NoteBoard`).
//
// The local line (*Starting and joining a Jam show* in docs/design/jam-start.md):
// where a subclass names its program and port, the link's thread also serves a
// WebSocket on 127.0.0.1 (`line::LocalServer`, common/lib) through which a page
// of the show on this PC, or the host, hands this plugin a band key's code with
// its show, or a show alone - no pasting - and is told what it holds (`here`),
// never a secret.
//
// The subclass starts the thread at the end of its own constructor (`start`)
// and stops it first in its destructor (`stop`), so no hook runs on a part
// not yet made or already gone.

#pragma once

#include <atomic>
#include <deque>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>

#include "JamLocalServer.h"
#include "JamNotes.h"
#include "JamPeers.h"
#include "JamRelayClient.h"
#include "JamWebSocket.h"

namespace wormhole::jam {

class RelayLink : private juce::Thread, public juce::ChangeBroadcaster {
 public:
  ~RelayLink() override;

  // From the window, on the message thread; carried out on the link's thread.
  // `join` answers at once with the sentence where what was pasted is not a
  // code or a show's link (nothing changes then), else empty.
  std::string join(const std::string& pasted);
  void rejoin();
  void leave();
  void forgetKey();
  // The conductor's pick of who mixes for the listeners: a peer's id, or empty
  // for the room to choose (`RelayClient::pinMixer`).
  void pinMixer(const std::string& id);

  // Whether the local line is up: false where its port is another program's (a
  // second DAW with the same plugin) or the program has none. Any thread.
  bool lineListening() const { return lineUp_.load(); }

  // The client's status as last published. A change message follows each new one.
  RelayClient::Status status() const;

  // The concert's time now, in seconds, or NaN before the clock is known. Any thread.
  double concertNow() const;

  // The players' notes as heard, for every instance's MIDI out; and the link's
  // clock (ms) their `heardMs` is on. Any thread.
  const NoteBoard& notes() const { return notes_; }
  double clockMs() const { return now(); }

  // `%LOCALAPPDATA%\Wormhole\<name>` (the user's application data elsewhere),
  // or the file the environment variable `env` names, for the tests.
  static juce::File keyFileNamed(const char* name, const char* env);

 protected:
  struct Options {
    const char* threadName = "Wormhole link";
    juce::File keys;
    PeerKind kind = PeerKind::Jam;  // `RelayClient`'s: which plugin says hello, and so whether it asks for the notes
    // The local line's program (`LINE_PORTS` in core/localline.js) and port; none where null.
    const char* program = nullptr;
    int linePort = 0;
    bool linePages = true;  // whether a browser's page may use the line, or only the host by its token
  };
  explicit RelayLink(const Options& options);

  void start();
  void stop();

  // The hooks, on the link's thread.
  // How long to wait between passes, in milliseconds.
  virtual int waitMs() const { return 100; }
  // The welcome named these STUN servers: a plugin with somewhere to be
  // reached (Wormhole Jam's band port) asks them and says its candidates
  // (`client().setCandidates`); Wormhole Show has none and says nothing.
  virtual void onStun(const std::vector<std::string>& stun) { (void)stun; }
  // A pass: the client ticked and its asks carried out. The subclass's own part.
  virtual void step(const RelayClient::Status& s) { (void)s; }
  // Anything a subclass shows beside the status, for the change signature: a
  // window is told only when what it shows changed.
  virtual std::string shownExtra(const RelayClient::Status& s) const {
    (void)s;
    return {};
  }

  // For the subclass's `step`, on the link's thread.
  RelayClient& client() { return client_; }
  void carryOut();
  double now() const;
  bool stopping() const { return threadShouldExit(); }

 private:
  void run() override;
  void post(std::function<void()> work);
  void readClock();
  // The local line's pass: hellos answered with `here`, gives joined, a changed `here` said to everyone.
  void serveLine();

  const juce::File keys_;
  RelayClient client_;
  const std::string program_;
  std::unique_ptr<line::LocalServer> line_;
  std::string saidHere_;
  bool left_ = false;  // the person pressed Leave here: a page offers this plugin a show, never presses one on it
  std::atomic<bool> lineUp_{false};
  std::unique_ptr<WebSocket> socket_;
  int generation_ = 0;

  // Written by the link's thread alone (`carryOut`), read by every instance.
  NoteBoard notes_;
  // The concert's time less the link's clock (seconds), NaN until known.
  std::atomic<double> concertOffset_{std::numeric_limits<double>::quiet_NaN()};

  mutable std::mutex lock_;
  std::deque<std::function<void()>> work_;
  RelayClient::Status published_;
  std::string shown_;
  const double start_ = juce::Time::getMillisecondCounterHiRes();

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(RelayLink)
};

}  // namespace wormhole::jam
