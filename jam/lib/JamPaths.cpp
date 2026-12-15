#include "JamPaths.h"

#include <cstring>

namespace wormhole::jam {

namespace {
constexpr std::uint8_t kProbe = 1, kAnswer = 2;
constexpr size_t kMaxId = 64;
}  // namespace

std::vector<std::uint8_t> Paths::packet(bool answer, const std::string& id) {
  const std::string shortId = id.substr(0, kMaxId);
  std::vector<std::uint8_t> out(kMagic, kMagic + 4);
  out.push_back(answer ? kAnswer : kProbe);
  out.push_back(static_cast<std::uint8_t>(shortId.size()));
  out.insert(out.end(), shortId.begin(), shortId.end());
  return out;
}

void Paths::setPeers(const std::vector<BandPeer>& peers, double nowMs) {
  std::map<std::string, State> next;
  for (const auto& peer : peers) {
    if (peer.id.empty() || peer.id == self_) continue;
    auto was = peers_.find(peer.id);
    State s = was != peers_.end() ? was->second : State{};
    if (was == peers_.end()) {
      s.since = nowMs;
    } else if (!(s.peer.candidates == peer.candidates)) {
      // It moved (a new network, a STUN answer): its way is looked for again, kept meanwhile.
      s.since = nowMs;
      s.lastProbe = -1e18;
    }
    s.peer = peer;
    next[peer.id] = s;
  }
  peers_.swap(next);
}

int Paths::rankOf(const State& s, const UdpAddress& at) const {
  for (const auto& c : s.peer.candidates)
    if (c.ip == at.ip && c.port == at.port) return c.kind == "host" ? 0 : c.kind == "relay" ? 2 : 1;
  return 1;  // an address none of its candidates named: its router's own mapping, as good as STUN's
}

void Paths::found(State& s, const UdpAddress& at, double nowMs) {
  s.heardAt = nowMs;
  const int rank = rankOf(s, at);
  if (!s.way || (rank < s.rank && nowMs - s.since < kBetterForMs)) {
    s.way = at;
    s.rank = rank;
  }
}

bool Paths::received(const std::uint8_t* data, size_t size, const UdpAddress& from, double nowMs, const PacketOut& out) {
  if (size < 6 || std::memcmp(data, kMagic, 4) != 0) {
    heard(from, nowMs);
    return false;
  }
  const std::uint8_t kind = data[4];
  const size_t length = data[5];
  if (6 + length != size || length == 0) return true;  // ours, but broken: dropped
  const std::string id(reinterpret_cast<const char*>(data + 6), length);
  auto it = peers_.find(id);
  if (it == peers_.end()) return true;  // nobody the relay introduced
  if (kind == kProbe) {
    const auto answer = packet(true, self_);
    if (out) out(answer.data(), answer.size(), from);
    it->second.sentAt = nowMs;
    found(it->second, from, nowMs);
  } else if (kind == kAnswer) {
    found(it->second, from, nowMs);
  }
  return true;
}

void Paths::heard(const UdpAddress& from, double nowMs) {
  for (auto& [id, s] : peers_)
    if (s.way && *s.way == from) s.heardAt = nowMs;
}

void Paths::sent(const UdpAddress& to, double nowMs) {
  for (auto& [id, s] : peers_)
    if (s.way && *s.way == to) s.sentAt = nowMs;
}

void Paths::tick(double nowMs, const PacketOut& out) {
  if (!out || self_.empty()) return;
  const auto probe = packet(false, self_);
  for (auto& [id, s] : peers_) {
    if (s.way && nowMs - s.heardAt > kPathLostMs) {
      // Lost: looked for again from every candidate.
      s.way.reset();
      s.rank = 99;
      s.since = nowMs;
    }
    const bool looking = !s.way || (s.rank > 0 && nowMs - s.since < kBetterForMs);
    if (looking && nowMs - s.lastProbe >= kProbeEveryMs) {
      s.lastProbe = nowMs;
      for (const auto& c : s.peer.candidates) out(probe.data(), probe.size(), UdpAddress{c.ip, c.port});
      if (s.way) out(probe.data(), probe.size(), *s.way);
      s.sentAt = nowMs;
    } else if (s.way && nowMs - s.sentAt >= kKeepAliveMs) {
      out(probe.data(), probe.size(), *s.way);
      s.sentAt = nowMs;
    }
  }
}

std::optional<UdpAddress> Paths::way(const std::string& id) const {
  auto it = peers_.find(id);
  if (it == peers_.end()) return std::nullopt;
  return it->second.way;
}

std::string Paths::peerAt(const UdpAddress& from) const {
  for (const auto& [id, s] : peers_)
    if (s.way && *s.way == from) return id;
  return {};
}

}  // namespace wormhole::jam
