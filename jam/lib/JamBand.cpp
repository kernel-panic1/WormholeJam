#include "JamBand.h"

#include <cmath>
#include <random>

namespace wormhole::jam {

Band::Band(std::unique_ptr<BandTransport> transport) : transport_(std::move(transport)) {
  for (auto& h : heardAt_) h.store(-1);
}

std::string Band::transportName() const { return transport_ ? transport_->name() : std::string(); }

bool Band::prepare(double sampleRate, int channels, int maxBlock) {
  prepared_.store(false);
  if (!transport_ || !transport_->prepare(sampleRate, channels, maxBlock)) return false;
  if (!mixer_.prepare(sampleRate)) return false;
  // A rate the listeners' stream cannot take (no whole 10 ms) still plays in the band; it cannot mix.
  const bool streams = stream_.prepare(sampleRate);
  for (auto& m : mix_) m.assign(static_cast<size_t>(streams ? stream_.frameSamples() : 0), 0.0f);
  rate_ = sampleRate;
  channels_ = channels;
  prepared_.store(true);
  return true;
}

void Band::setSelf(const std::string& id) {
  if (id == self_) return;
  self_ = id;
  paths_.setSelf(id);
  pushRemotes(true);
}

void Band::setPeers(const std::vector<BandPeer>& peers, double nowMs) {
  paths_.setPeers(peers, nowMs);
  // Slots kept for those still here; a free one for each newcomer.
  std::map<std::string, int> next;
  std::array<bool, kMaxBandPeers> taken{};
  for (const auto& p : peers) {
    auto was = slotOf_.find(p.id);
    if (was != slotOf_.end()) {
      next[p.id] = was->second;
      taken[static_cast<size_t>(was->second)] = true;
    }
  }
  for (const auto& p : peers) {
    if (p.id == self_ || next.count(p.id)) continue;
    for (int s = 0; s < kMaxBandPeers; ++s)
      if (!taken[static_cast<size_t>(s)]) {
        next[p.id] = s;
        taken[static_cast<size_t>(s)] = true;
        heardAt_[static_cast<size_t>(s)].store(-1);
        break;
      }
  }
  slotOf_.swap(next);
  {
    std::lock_guard<std::mutex> hold(shown_);
    peerStates_.clear();
    for (const auto& p : peers)
      if (p.id != self_ && slotOf_.count(p.id)) peerStates_.push_back({p.id, p.name, slotOf_[p.id], false, false});
  }
  pushRemotes(true);
}

void Band::pushRemotes(bool force) {
  std::vector<Remote> remotes;
  for (const auto& [id, slot] : slotOf_) {
    Remote r;
    r.slot = slot;
    r.id = id;
    if (const auto way = paths_.way(id)) {
      r.hasWay = true;
      r.way = *way;
    }
    remotes.push_back(r);
  }
  bool same = !force && remotes.size() == pushed_.size();
  for (size_t i = 0; same && i < remotes.size(); ++i)
    same = remotes[i].slot == pushed_[i].slot && remotes[i].id == pushed_[i].id && remotes[i].hasWay == pushed_[i].hasWay && remotes[i].way == pushed_[i].way;
  if (same) return;
  pushed_ = remotes;
  if (transport_) transport_->setRemotes(self_, remotes);
  std::lock_guard<std::mutex> hold(shown_);
  for (auto& s : peerStates_) s.way = paths_.way(s.id).has_value();
}

bool Band::received(const std::uint8_t* data, size_t size, const UdpAddress& from, double nowMs, const PacketOut& out) {
  if (paths_.received(data, size, from, nowMs, out)) {
    pushRemotes(false);
    return true;
  }
  const std::string peer = paths_.peerAt(from);
  auto slot = slotOf_.find(peer);
  if (peer.empty() || slot == slotOf_.end() || !transport_) return false;
  return transport_->handle(data, size, from, slot->second);
}

void Band::tick(double nowMs, const PacketOut& out) {
  if (!out) return;
  paths_.tick(nowMs, out);
  pushRemotes(false);
  if (!transport_) return;
  // What the transport sends goes on the found ways, so the probes' keep-alive is not needed there.
  PacketOut counted = [&](const std::uint8_t* data, size_t size, const UdpAddress& to) {
    out(data, size, to);
    paths_.sent(to, nowMs);
  };
  transport_->flush(counted);
}

void Band::setMixing(bool on, double t) {
  if (on == mixing_.load()) return;
  if (on && (!prepared_.load() || mix_[0].empty() || !std::isfinite(t))) return;
  if (on) {
    mixer_.start(t - Mixer::kHold);
    static std::mt19937 random{std::random_device{}()};
    stream_.restart(random() & 0xFFFFFF);
  } else {
    mixer_.stop();
  }
  mixing_.store(on);
}

void Band::pumpMix(double t, std::vector<std::string>& chunks) {
  if (!mixing_.load() || !std::isfinite(t)) return;
  const int frame = stream_.frameSamples();
  const double until = t - Mixer::kHold;
  // A reader left far behind (the link's thread held up) starts again at now: the listeners hear a gap, not a backlog.
  if (mixer_.head() < until - 1.0) mixer_.start(until);
  float* mix[2] = {mix_[0].data(), mix_[1].data()};
  while (mixer_.head() + frame / rate_ <= until) {
    const double head = mixer_.head();
    mixer_.read(frame, mix);
    auto text = stream_.frame(mix, head);
    if (!text.empty()) chunks.push_back(std::move(text));
  }
}

void Band::process(const float* const* in, float* const* out, int numChannels, int numSamples, double stamp, bool send, bool hear) {
  if (!prepared_.load() || numSamples <= 0) return;
  const bool mixing = mixing_.load();
  // This plugin's own part into the mix before anything is added to `out`, which may be `in`.
  if (send && mixing) mixer_.write(Mixer::kSelf, in, numChannels, numSamples, stamp);
  if (send && std::isfinite(stamp)) transport_->send(in, numChannels, numSamples, stamp);
  out_ = out;
  outChannels_ = numChannels;
  hear_ = hear;
  transport_->receive(numSamples, *this);
  clock_.fetch_add(numSamples);
}

void Band::part(int slot, const float* const* channels, int numChannels, int numSamples, double stamp) {
  bool sound = false;
  for (int c = 0; c < numChannels && !sound; ++c)
    for (int i = 0; i < numSamples; ++i)
      if (channels[c][i] != 0.0f) {
        sound = true;
        break;
      }
  if (sound) heardAt_[static_cast<size_t>(slot)].store(clock_.load());
  if (mixing_.load()) mixer_.write(slot, channels, numChannels, numSamples, stamp);
  if (!hear_) return;
  for (int c = 0; c < outChannels_; ++c) {
    // A stereo part into a mono track: both sides, halved.
    const bool fold = outChannels_ == 1 && numChannels > 1;
    for (int i = 0; i < numSamples; ++i) out_[c][i] += fold ? 0.5f * (channels[0][i] + channels[1][i]) : channels[c < numChannels ? c : 0][i];
  }
}

std::vector<Band::PeerState> Band::peers() const {
  std::vector<PeerState> out;
  {
    std::lock_guard<std::mutex> hold(shown_);
    out = peerStates_;
  }
  const long long now = clock_.load();
  for (auto& p : out) {
    const long long at = p.slot >= 0 ? heardAt_[static_cast<size_t>(p.slot)].load() : -1;
    p.heard = at >= 0 && static_cast<double>(now - at) < rate_;
  }
  return out;
}

}  // namespace wormhole::jam
