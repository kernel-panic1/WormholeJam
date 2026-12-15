// Where the Jam Plugin keeps a band key's secret: a file per user beside
// Wormhole's own (`%LOCALAPPDATA%\Wormhole\jam-keys.json` on Windows), by
// relay, as a page keeps its own in its browser (`bandkeys` in `link/store.js`,
// by `relayKeyOf`). **Never** in the state a DAW saves into its project
// (JamState), which a set shared with the band would leak (*Decided before any
// code* in docs/design/band-audio.md).
//
// Beside each relay's key, the show last joined on it (`room`), so a player
// who was sent a new show's link with no key in it, or a code alone, joins the
// right room; and which relay was joined last (`current`). Plain C++17, no
// JUCE; the file is written whole and renamed into place.

#pragma once

#include <filesystem>
#include <map>
#include <optional>
#include <string>

namespace wormhole::jam {

struct BandKey {
  std::string id;      // the key's id (`KEY_ID`, 8 hex digits): not a secret
  std::string name;    // the player's name, as the conductor typed it
  std::string secret;  // what the relay handed for the code (`KEY_SECRET`, 32 hex digits)
  bool conductor = false;  // a conductor's device key: conducts rather than plays
  bool operator==(const BandKey& o) const { return id == o.id && name == o.name && secret == o.secret && conductor == o.conductor; }
};

struct RelayEntry {
  std::string room;             // the show last joined on this relay, or empty
  std::optional<BandKey> key;   // the key opened on this relay, if any
};

class KeyStore {
 public:
  static constexpr int kVersion = 1;
  static constexpr const char* kFileName = "jam-keys.json";
  // The standalone app's own: a key it opens never pushes the DAW's plugin out of the show, which the relay would
  // do for a second Jam Plugin on one key, nor does it start with the DAW's key (*Each program its own key*).
  static constexpr const char* kStandaloneFileName = "jam-keys-standalone.json";
  // Wormhole Show's own, the conductor's on Live's Master: its key never the Jam Plugin's beside it in the same Live
  // (*Two connections from one PC* in docs/design/plugin-split.md).
  static constexpr const char* kShowFileName = "show-keys.json";

  // The file as text, and read back. Anything malformed is dropped: a key
  // whose id or secret is not of its form, a room the relay would not take.
  std::string write() const;
  static KeyStore read(const std::string& text);

  // From and to a file. A missing or unreadable file is an empty store.
  // `save` writes a sibling `.tmp` and renames it over, creating the folder.
  static KeyStore load(const std::filesystem::path& file);
  bool save(const std::filesystem::path& file) const;

  const RelayEntry* find(const std::string& relay) const;
  void setRoom(const std::string& relay, const std::string& room);
  void setKey(const std::string& relay, const BandKey& key);
  void forgetKey(const std::string& relay);

  std::string current;  // the relay joined last, or empty
  std::map<std::string, RelayEntry> relays;

  static bool validId(const std::string& id);
  static bool validSecret(const std::string& secret);
};

}  // namespace wormhole::jam
