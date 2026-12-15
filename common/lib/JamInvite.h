// What a player pastes into the Jam Plugin to join a show: a band key's code,
// or a link - the key's (`#key=<code>`) or the show's share link (`?room=`).
// Port of `inviteOf`, `readCode` and `relayBaseOf` in core/ (`core/bandkey.js`,
// `core/relaybase.js`), held to them by `npm run jamrelay -- --fixture`, so the
// plugin reads a link as the page it opens would (*The Jam Plugin joins the
// show* in docs/design/band-audio.md). Plain C++17, no JUCE.

#pragma once

#include <cstddef>
#include <optional>
#include <string>

namespace wormhole::jam {

// The deployed relay and the published app's origins, as `core/hostedapp.js`
// has them (`HOSTED_RELAY`, `HOSTED_ORIGINS`); the fixture holds these to it.
extern const char* const kHostedRelay;
constexpr size_t kHostedOriginCount = 3;
extern const char* const kHostedOrigins[kHostedOriginCount];

struct Invite {
  std::string code;   // a band key's code, written the one way, or empty
  std::string room;   // the show's room, or empty (a code alone)
  std::string relay;  // the relay as a WebSocket base (`wss://host`), or empty (a code alone)
};

// Either a value or the sentence saying what is wrong, as core/'s Error.
template <typename T>
struct Read {
  std::optional<T> value;
  std::string error;
  explicit operator bool() const { return value.has_value(); }
};

// Typed text as a band key's code (`XXXX-XXXX-XXXXC`), as `readCode`.
Read<std::string> readCode(const std::string& input);

// A relay's address as a WebSocket base, as `relayBaseOf`; "" for "".
Read<std::string> relayBaseOf(const std::string& given);

// What was pasted, as `inviteOf`.
Read<Invite> inviteOf(const std::string& input);

// The relay's room address: `<relay>/relay/<room>`.
std::string roomAddress(const std::string& relay, const std::string& room);

// A room's name as the relay takes one (`ROOM_NAME`): letters, digits, - and _, up to 64.
bool validRoom(const std::string& room);

}  // namespace wormhole::jam
