// Where this Jam Plugin can be reached, said to the relay as its candidates
// (`{ type: "peer", candidates }`, `core/audiopeers.js`), and its public
// address asked of a STUN server (RFC 8489's Binding). Plain C++17, no JUCE,
// no socket: the plugin sends and receives the bytes (*The Jam Plugin joins
// the show* in docs/design/band-audio.md).

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "JamJson.h"

namespace wormhole::jam {

// As `core/audiopeers.js`: at most this many candidates a peer.
constexpr size_t kMaxCandidates = 4;
// Of them, at most this many of the plugin's own LAN addresses.
constexpr size_t kMaxHostCandidates = 2;

struct Candidate {
  std::string kind;  // "host" (its LAN), "srflx" (its public address, from STUN), "relay" (TURN; not yet)
  std::string ip;    // an IP literal, as `candidateIp` writes it
  int port = 0;
  bool operator==(const Candidate& o) const { return kind == o.kind && ip == o.ip && port == o.port; }
};

// An IP literal as `candidateIp` takes one (IPv6 in lower case), or nothing.
std::optional<std::string> candidateIp(const std::string& ip);

// The candidates to say: this machine's LAN addresses on the band's UDP port
// (`port`) - private IPv4 first, then other IPv4, then global IPv6, never a
// loopback or link-local one, at most `kMaxHostCandidates` - then the public
// address STUN saw, unless it is one of them. At most `kMaxCandidates`.
std::vector<Candidate> candidatesOf(const std::vector<std::string>& lanIps, int port, const std::optional<Candidate>& mapped);

// The `peer` message for them, and a peer's list read from a `peers` message.
Json candidatesJson(const std::vector<Candidate>& list);
std::vector<Candidate> candidatesFrom(const Json& list);

// A STUN server named in the welcome's `stun` (`stun:host:port`, port 3478 if none).
struct StunServer {
  std::string host;
  int port = 3478;
};
std::optional<StunServer> stunServerOf(const std::string& uri);

using StunId = std::array<std::uint8_t, 12>;

// A Binding request with transaction id `id`: 20 bytes, no attributes.
std::vector<std::uint8_t> stunRequest(const StunId& id);

// The public address in a Binding success response to `id` (XOR-MAPPED-ADDRESS,
// else MAPPED-ADDRESS), as an `srflx` candidate; nothing where `bytes` is not one.
std::optional<Candidate> stunMapped(const std::uint8_t* bytes, size_t size, const StunId& id);

}  // namespace wormhole::jam
