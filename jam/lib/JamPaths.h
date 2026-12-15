// The band's audio, peer to peer: finding the way to each other player's
// plugin over UDP (*The band's audio, peer to peer* in
// docs/design/band-audio.md). Plain C++17, no JUCE, no socket: the plugin's
// link (and `band_udp_test`) sends and receives the bytes on the band's one
// UDP port, the one its candidates name.
//
// The relay hands every plugin the others' candidates (`core/audiopeers.js`):
// their LAN addresses, their public one from STUN. Which of them works is
// only known by trying, so each plugin sends a small probe to every
// candidate of a peer it has no way to yet, and answers every probe; the
// first address an answer or a probe comes back from is the way to that
// peer - its LAN address where both answer early, so two players in one room
// never go out to the internet and back. Sending from the same port the
// other side sends to is what opens most home routers both ways (a "hole
// punch", as ICE does it, without ICE's machinery).
//
// The probes are the transport's business only until a way is found: then
// the audio's own packets keep the routers open, a keep-alive where the audio
// is quiet, and a way not heard from for `kPathLostMs` is tried again.
//
// Not yet: TURN, for two routers that let no punch through (the relay hands
// out no credentials yet); and the probes carry no proof of who sent them, so
// a stranger who knew a peer's relay id could answer in its place - the
// audio's packets are not encrypted either (*Not yet* in the design).

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "JamPeers.h"

namespace wormhole::jam {

// An address on the band's UDP port: an IP literal and a port.
struct UdpAddress {
  std::string ip;
  int port = 0;
  bool operator==(const UdpAddress& o) const { return ip == o.ip && port == o.port; }
  bool operator!=(const UdpAddress& o) const { return !(*this == o); }
  bool operator<(const UdpAddress& o) const { return ip < o.ip || (ip == o.ip && port < o.port); }
};

// Sends one datagram from the band's port. Called on the network thread.
using PacketOut = std::function<void(const std::uint8_t* data, size_t size, const UdpAddress& to)>;

// A peer as the relay names it: its id (as text) and where it says it is.
struct BandPeer {
  std::string id;
  std::string name;
  bool conductor = false;
  std::vector<Candidate> candidates;
};

class Paths {
 public:
  // Probes to a peer with no way yet, this often.
  static constexpr double kProbeEveryMs = 200;
  // A way found keeps being bettered (a LAN address answering after a public
  // one) this long after the peer appears.
  static constexpr double kBetterForMs = 3000;
  // A probe to the way found when nothing else was sent on it for this long.
  static constexpr double kKeepAliveMs = 2000;
  // A way heard nothing from for this long is lost, and tried again.
  static constexpr double kPathLostMs = 8000;

  // The probe's first bytes: never the start of an AOO message ('/') or a
  // STUN one (its first two bits zero).
  static constexpr char kMagic[4] = {'W', 'H', 'J', '1'};

  // This plugin's relay id, said in its probes and answers.
  void setSelf(const std::string& id) { self_ = id; }
  // The other peers, whole, as the relay's last list has them. A peer gone is forgotten.
  void setPeers(const std::vector<BandPeer>& peers, double nowMs);

  // A datagram came from `from`. True where it was a probe or an answer
  // (handled; `out` may be asked to answer); false for anyone else's (AOO's,
  // STUN's). Any datagram from a peer's way counts as hearing from it
  // (`heard`), which the caller does for the audio's packets.
  bool received(const std::uint8_t* data, size_t size, const UdpAddress& from, double nowMs, const PacketOut& out);
  void heard(const UdpAddress& from, double nowMs);
  // Something was sent on the way to `to`: no keep-alive needed for a while.
  void sent(const UdpAddress& to, double nowMs);

  // Probes due, keep-alives due, ways lost.
  void tick(double nowMs, const PacketOut& out);

  // The way to a peer, where one is found.
  std::optional<UdpAddress> way(const std::string& id) const;
  // The peer whose way `from` is, or empty: only a found way's datagrams are let through to the audio.
  std::string peerAt(const UdpAddress& from) const;

  // A probe or an answer's bytes, for the tests.
  static std::vector<std::uint8_t> packet(bool answer, const std::string& id);

 private:
  struct State {
    BandPeer peer;
    double since = 0;        // when it appeared
    double lastProbe = -1e18;
    std::optional<UdpAddress> way;
    int rank = 99;           // the way's kind: host 0, srflx or found 1, relay 2
    double heardAt = 0, sentAt = 0;
  };
  int rankOf(const State& s, const UdpAddress& at) const;
  void found(State& s, const UdpAddress& at, double nowMs);

  std::string self_;
  std::map<std::string, State> peers_;
};

}  // namespace wormhole::jam
