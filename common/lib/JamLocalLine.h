// The local line's words (*Starting and joining a Jam show* in
// docs/design/jam-start.md): a page or the host on this PC handing the plugin
// a band key's code with its show, or only a show to go to, over a WebSocket
// the plugin serves on 127.0.0.1 - one port a program, `kLinePorts` as
// `LINE_PORTS` in core/localline.js. Port of that module's `lineOriginAllowed`
// and `giveCommand`, held to them by `npm run localline -- --fixture`; and the
// WebSocket's own handshake and frames, a server's side, so the line needs no
// library. The line carries codes into the plugin and never a secret out:
// `hereOf` writes a key's id, name and whether it conducts. Plain C++17.

#pragma once

#include <cstddef>
#include <filesystem>
#include <string>

#include "JamInvite.h"
#include "JamJson.h"
#include "JamKeyStore.h"
#include "JamRelayClient.h"

namespace wormhole::jam::line {

constexpr int kVersion = 1;

// Each program's port: the standalone, the Jam Plugin in a DAW, Wormhole Show.
constexpr int kPortJamStandalone = 19850;
constexpr int kPortJam = 19851;
constexpr int kPortShow = 19852;

// The token's file beside the key files, and its form (32 hex digits).
constexpr const char* kTokenFile = "line-token";
bool validToken(const std::string& token);
// The token in `file`, or a new one written there where it has none or a malformed one; empty where it cannot be
// written. Only this user's programs can read Wormhole's folder: the host reads it to be let in with no `Origin`.
std::string loadOrMakeToken(const std::filesystem::path& file);

// A browser page's `Origin` the line lets in, as `lineOriginAllowed`.
bool originAllowed(const std::string& origin);

// `Sec-WebSocket-Accept` for a client's `Sec-WebSocket-Key` (SHA-1, base64).
std::string acceptOf(const std::string& key);

// An HTTP upgrade request read from what came so far.
struct Upgrade {
  enum class State { Need, Ok, Refused } state = State::Need;
  std::size_t used = 0;     // the request's bytes, headers and blank line
  std::string origin;       // empty where the request had none (a program, not a browser)
  std::string response;     // what to write back: the 101, or a refusal
};
// `kMaxRequest` bytes with no end of headers is refused, as is any request but a
// GET upgrade with a key, or a browser's from an origin not let in.
constexpr std::size_t kMaxRequest = 8192;
Upgrade readUpgrade(const std::string& bytes);

// A frame, read from a client (masked, as RFC 6455 has a client's) or written to one (not).
enum Opcode : int { kText = 1, kBinary = 2, kClose = 8, kPing = 9, kPong = 10 };
struct Frame {
  int opcode = 0;
  bool fin = true;
  std::string payload;
};
enum class FrameRead { Need, Got, Bad };
// A message on the line is small: a frame past this, or a fragmented one, is Bad.
constexpr std::size_t kMaxPayload = 65536;
// Takes one frame off the front of `buffer` into `out` where a whole one is there.
FrameRead readFrame(std::string& buffer, Frame& out);
std::string writeFrame(int opcode, const std::string& payload);
std::string writeClose(int code);

// A `give`: the relay as a WebSocket base, the room, the code written the one
// way or empty for a show alone; as `giveCommand`.
struct Give {
  std::string relay, room, code;
};
Read<Give> giveOf(const Json& message);

// What a program says of itself (`readHere` in core/): its program's name,
// version, phase and words, the show it is in or joining, whether the person
// left by its own Leave, and its keys by relay - id, name, conducts - never a secret.
Json hereOf(const std::string& program, const std::string& version, const RelayClient::Status& status, const KeyStore& store,
            bool left);

}  // namespace wormhole::jam::line
