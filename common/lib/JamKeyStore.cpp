#include "JamKeyStore.h"

#include <cctype>
#include <fstream>
#include <sstream>
#include <system_error>

#include "JamInvite.h"
#include "JamJson.h"

namespace wormhole::jam {

namespace {

bool lowerHex(const std::string& s, size_t n) {
  if (s.size() != n) return false;
  for (const char c : s)
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  return true;
}

constexpr size_t kMaxFile = 64 * 1024;  // a few relays' keys; more is not this file

// A relay as kept: what `relayBaseOf` writes, which is what `relayKeyOf` keeps a page's keys under.
bool validRelay(const std::string& relay) {
  const auto read = relayBaseOf(relay);
  return read && !read.value->empty() && *read.value == relay;
}

}  // namespace

bool KeyStore::validId(const std::string& id) { return lowerHex(id, 8); }
bool KeyStore::validSecret(const std::string& secret) { return lowerHex(secret, 32); }

std::string KeyStore::write() const {
  Json relaysJson = Json::object();
  for (const auto& [relay, entry] : relays) {
    Json one = Json::object();
    if (!entry.room.empty()) one.set("room", entry.room);
    if (entry.key) {
      Json key = Json::object({{"id", entry.key->id}, {"name", entry.key->name}, {"secret", entry.key->secret}});
      if (entry.key->conductor) key.set("conductor", true);
      one.set("key", key);
    }
    relaysJson.set(relay, one);
  }
  Json doc = Json::object({{"wormhole", "jam-keys"}, {"version", kVersion}});
  if (!current.empty()) doc.set("current", current);
  doc.set("relays", relaysJson);
  return doc.dump() + "\n";
}

KeyStore KeyStore::read(const std::string& text) {
  KeyStore store;
  if (text.size() > kMaxFile) return store;
  const auto doc = Json::parse(text);
  if (!doc || (*doc)["wormhole"].str() != "jam-keys") return store;
  for (const auto& [relay, one] : (*doc)["relays"].members()) {
    if (!validRelay(relay)) continue;
    RelayEntry entry;
    if (validRoom(one["room"].str())) entry.room = one["room"].str();
    const Json& key = one["key"];
    const std::string name = key["name"].str();
    // A file written before the performer was named the conductor (2026-12-09) says "performer"; written as "conductor" next.
    const bool conductor = key["conductor"].boolOr(key["performer"].boolOr(false));
    if (validId(key["id"].str()) && validSecret(key["secret"].str()) && name.size() <= 128)
      entry.key = BandKey{key["id"].str(), name, key["secret"].str(), conductor};
    if (entry.room.empty() && !entry.key) continue;
    store.relays[relay] = entry;
  }
  const std::string cur = (*doc)["current"].str();
  if (store.relays.count(cur)) store.current = cur;
  return store;
}

KeyStore KeyStore::load(const std::filesystem::path& file) {
  std::ifstream in(file, std::ios::binary);
  if (!in) return {};
  std::ostringstream text;
  text << in.rdbuf();
  return read(text.str());
}

bool KeyStore::save(const std::filesystem::path& file) const {
  std::error_code error;
  if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), error);
  auto tmp = file;
  tmp += ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << write();
    if (!out.flush()) return false;
  }
  std::filesystem::rename(tmp, file, error);
  if (error) {
    std::filesystem::remove(tmp, error);
    return false;
  }
  return true;
}

const RelayEntry* KeyStore::find(const std::string& relay) const {
  const auto it = relays.find(relay);
  return it == relays.end() ? nullptr : &it->second;
}

void KeyStore::setRoom(const std::string& relay, const std::string& room) { relays[relay].room = room; }

void KeyStore::setKey(const std::string& relay, const BandKey& key) { relays[relay].key = key; }

void KeyStore::forgetKey(const std::string& relay) {
  const auto it = relays.find(relay);
  if (it == relays.end()) return;
  it->second.key.reset();
  if (it->second.room.empty()) {
    relays.erase(it);
    if (current == relay) current.clear();
  }
}

}  // namespace wormhole::jam
