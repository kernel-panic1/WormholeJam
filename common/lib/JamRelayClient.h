// The Jam Plugin's side of the relay (*The Jam Plugin joins the show* in
// docs/design/band-audio.md; the words are `core/audiopeers.js` and
// `core/bandkey.js`): open the band key's code once and keep the secret,
// say hello as an audio peer, say where it can be reached, hear the other
// peers - and never come back by itself once a newer plugin with its key has
// taken its place (`PEER_REPLACED_CODE`).
//
// Pure: no socket, no clock, no thread. Its driver - the plugin's link, or
// `jam_relay_probe` in the tests - hands it what happened (`opened`,
// `received`, `closed`, `tick`, with the time) and carries out what it asks
// (`take`): open a socket, send a text, close it, save the key store, ask
// STUN. So the tests drive the very code the plugin runs against the relay's
// own (`npm run jamrelay`). Plain C++17, no JUCE.
//
// Each `Connect` is a new socket: the driver closes the one before and hands
// on the events of the newest only, so a late close of an old socket is not
// read as the new one lost.

#pragma once

#include <deque>
#include <string>
#include <vector>

#include "JamInvite.h"
#include "JamKeyStore.h"
#include "JamNotes.h"
#include "JamPeers.h"

namespace wormhole::jam {

// As `core/audiopeers.js`.
constexpr int kPeerReplacedCode = 4009;

struct Peer {
  std::string id;  // the relay's id for its socket, as text
  std::string name;
  bool conductor = false;
  std::vector<Candidate> candidates;
};

// Which plugin says hello (`PEER_KINDS` in core/audiopeers.js, *Two connections
// from one PC* in docs/design/plugin-split.md): Wormhole Jam, the band's audio
// (`audio`), or Wormhole Show on the conductor's Live (`show`). A Jam replaces
// only a Jam with its key, a Show only a Show; only a Show asks for the notes.
enum class PeerKind { Jam, Show };

// The kind's word on the wire, and its name in the window's words.
const char* peerKindWire(PeerKind kind);
const char* peerKindName(PeerKind kind);

class RelayClient {
 public:
  enum class Phase {
    Off,         // not joining a show
    NeedsKey,    // a show, but no band key for its relay: paste the code or link
    Connecting,  // the socket opening
    Opening,     // said hello, or opening the code; waiting for the relay
    Joined,      // admitted: the other peers heard
    Waiting,     // the connection lost; trying again at `retryAt`
    Refused,     // the relay did not take the code or the key: a new one needed
    Replaced,    // this key opened another plugin of this kind, which took this one's place
    Revoked,     // the conductor took the key back
  };

  struct Action {
    enum class Kind { Connect, Send, Close, Save, Stun } kind;
    std::string text;  // Connect: the room's address; Send: the message
    std::vector<std::string> stun;  // Stun: the servers the welcome named
  };

  struct Status {
    Phase phase = Phase::Off;
    std::string words;   // one sentence for the window
    std::string relay, room, keyName;
    bool conductor = false;
    std::vector<Peer> peers;
    std::vector<Candidate> candidates;  // this plugin's, as last said
    std::string problem;  // the relay's last refusal, if any
    std::string you;      // this plugin's id in the room, as text; empty before a welcome
    std::string mixer;    // the peer the room chose to mix the band for the listeners, or empty
    bool mixing = false;  // that peer is this plugin
    std::string pinned;   // the peer the conductor pinned as the mixer, or empty: left to the room
    bool liveBacks = false;  // Live backs the show: Live's own stream carries the band, and no plugin mixes
    bool hearsNotes = false;     // the relay sends this plugin the players' notes (the conductor's alone)
    std::uint64_t notesHeard = 0;  // notes heard since loaded
  };

  // This plugin's line to the relay, as its pings measured it: the median
  // round trip and how far the round trips spread, in milliseconds.
  struct Line {
    double rtt = 0, jitter = 0;
  };

  // How long to wait before trying again, doubling from the first to the last.
  static constexpr double kRetryFirstMs = 1000;
  static constexpr double kRetryLastMs = 30000;
  // How often a joined plugin pings: the concert clock, and the socket kept warm.
  static constexpr double kPingEveryMs = 5000;

  // `kind`: which plugin this is. Wormhole Show asks for the players' notes
  // once the welcome says it is the conductor's (*Bandmates' notes as the MIDI
  // out*); Wormhole Jam never does - Show plays the notes into Live, and the
  // relay refuses a Jam's ask (*What each plugin does* in
  // docs/design/plugin-split.md).
  explicit RelayClient(KeyStore store = {}, PeerKind kind = PeerKind::Jam) : store_(std::move(store)), kind_(kind) {}
  PeerKind kind() const { return kind_; }

  // What was pasted - a code or a link (`inviteOf`) - joined: the room and relay
  // kept, the code opened once connected. A code alone joins the show joined
  // last. The error is the sentence for the window; nothing changes on one.
  Read<bool> join(const std::string& pasted, double nowMs);
  // The same, from an invite already read: what the local line hands (*Starting
  // and joining a Jam show* in docs/design/jam-start.md) - a code with its show,
  // or a show alone.
  Read<bool> joinInvite(const Invite& invite, double nowMs);
  // The show joined last, with its kept key: what the plugin does as it loads.
  // False where there is none to join.
  bool rejoin(double nowMs);
  // Out of the show, the key kept.
  void leave();
  // Forget this relay's key (the window's "Forget key"), and leave.
  void forgetKey();

  // The socket opened; a text came; it closed with `code` (0 where it never opened).
  void opened(double nowMs);
  void received(const std::string& text, double nowMs);
  void closed(int code, double nowMs);
  // Time passing: a retry due, a ping due.
  void tick(double nowMs);
  // Where this plugin can be reached now (`candidatesOf`): said to the relay
  // when joined and changed.
  void setCandidates(const std::vector<Candidate>& list);

  // Whether this plugin can mix the band for the listeners now - its band's
  // audio running (`mixes` in its `peer` message, `chooseMixer` in
  // `core/audiopeers.js`). Said to the relay when joined and changed.
  void setMixes(bool mixes);
  // A chunk of the listeners' stream (`core/mixdown.js`'s text), sent only
  // while joined and the room's mixer.
  void sendMix(const std::string& text);
  // The conductor's pick of who mixes for the listeners: a peer's id (this
  // plugin's own `you` too), or empty to leave it to the room (`pin` in
  // `relay/peers.js`). Sent only while joined as the conductor; false otherwise.
  bool pinMixer(const std::string& id);
  // The line as the pings measured it; false before two came back.
  bool line(Line& out) const;

  // What to do, oldest first; emptied.
  std::vector<Action> take();

  // The players' notes heard, and their channels let go, oldest first; emptied
  // (*Bandmates' notes as the MIDI out*). Only the conductor's plugin asks for
  // them, as the host does (`relay/notes.js`); leaving the show, or losing it,
  // lets every channel go.
  std::vector<NoteEvent> takeNotes();

  Status status() const;
  Phase phase() const { return phase_; }
  const KeyStore& store() const { return store_; }
  double retryAt() const { return retryAt_; }

  // The concert's time (seconds, the relay's `timeAt`) at `nowMs` of the
  // driver's clock, from the ping that came back quickest; false before one.
  bool concertTime(double nowMs, double& seconds) const;

 private:
  void connect(double nowMs);
  void hello();
  void send(const Json& message);
  void save();
  void setPhase(Phase p, std::string words);
  void lost(double nowMs, const std::string& why);
  // The `peer` message - candidates, whether it mixes, its line - said where any changed.
  void sayPeer(bool force);

  KeyStore store_;
  std::string relay_, room_, code_;
  Phase phase_ = Phase::Off;
  std::string words_ = "Not in a show. Paste the band key or link the conductor sent.";
  std::string problem_;
  bool socketOpen_ = false;
  double retryAt_ = 0, retryMs_ = kRetryFirstMs;
  double lastPing_ = 0;
  int pingId_ = 0;
  std::vector<Peer> peers_;
  std::vector<Candidate> candidates_, said_;
  bool saidOnce_ = false;
  std::string you_, mixer_, pinned_;
  bool joinedConductor_ = false;  // the welcome said this plugin is the conductor's
  bool liveBacks_ = false;        // the relay said the show's backing is Live's
  PeerKind kind_ = PeerKind::Jam;
  bool hearsNotes_ = false;
  std::uint64_t notesHeard_ = 0;
  bool notesOut_ = false;  // a note handed out since every channel was last let go
  std::vector<NoteEvent> notes_;
  void letNotesGo(double nowMs);
  bool mixes_ = false, saidMixes_ = false;
  Line saidLine_;
  bool saidAnyLine_ = false;
  int pongsSinceLine_ = 0;
  // A line's change is said at most once in this many pongs (6: 30 s).
  static constexpr int kLineEveryPongs = 6;
  // Pings out, and the quickest answer's offset.
  struct Sample { double rtt, offset; };
  std::deque<Sample> samples_;
  std::vector<Action> actions_;
};

const char* phaseName(RelayClient::Phase phase);

}  // namespace wormhole::jam
