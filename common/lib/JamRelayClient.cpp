#include "JamRelayClient.h"

#include <algorithm>
#include <cmath>

namespace wormhole::jam {

const char* phaseName(RelayClient::Phase phase) {
  switch (phase) {
    case RelayClient::Phase::Off: return "off";
    case RelayClient::Phase::NeedsKey: return "needsKey";
    case RelayClient::Phase::Connecting: return "connecting";
    case RelayClient::Phase::Opening: return "opening";
    case RelayClient::Phase::Joined: return "joined";
    case RelayClient::Phase::Waiting: return "waiting";
    case RelayClient::Phase::Refused: return "refused";
    case RelayClient::Phase::Replaced: return "replaced";
    case RelayClient::Phase::Revoked: return "revoked";
  }
  return "?";
}

namespace {

// The relay's ids are numbers; kept as text.
std::string idText(const Json& id) {
  if (id.isString()) return id.str();
  if (id.isNumber()) return Json(id.numberOr(0)).dump();
  return {};
}

}  // namespace

Read<bool> RelayClient::join(const std::string& pasted, double nowMs) {
  const auto invite = inviteOf(pasted);
  if (!invite) {
    Read<bool> out;
    out.error = invite.error;
    return out;
  }
  return joinInvite(*invite.value, nowMs);
}

Read<bool> RelayClient::joinInvite(const Invite& invite, double nowMs) {
  Read<bool> out;
  std::string relay = invite.relay, room = invite.room;
  if (relay.empty()) {
    // A code alone: the show joined last.
    const RelayEntry* last = store_.find(store_.current);
    if (!last || last->room.empty()) {
      out.error = "A code alone does not say which show: paste the link the conductor sent, or the show's link first.";
      return out;
    }
    relay = store_.current;
    room = last->room;
  }
  leave();
  relay_ = relay;
  room_ = room;
  code_ = invite.code;
  store_.setRoom(relay_, room_);
  store_.current = relay_;
  save();
  const RelayEntry* entry = store_.find(relay_);
  if (code_.empty() && !(entry && entry->key)) {
    setPhase(Phase::NeedsKey, "The show is set. Paste the band key the conductor sent you, to play in it.");
  } else {
    connect(nowMs);
  }
  out.value = true;
  return out;
}

bool RelayClient::rejoin(double nowMs) {
  const RelayEntry* entry = store_.find(store_.current);
  if (!entry || entry->room.empty() || !entry->key) return false;
  leave();
  relay_ = store_.current;
  room_ = entry->room;
  code_.clear();
  connect(nowMs);
  return true;
}

void RelayClient::leave() {
  if (socketOpen_ || phase_ == Phase::Connecting) actions_.push_back({Action::Kind::Close, {}, {}});
  socketOpen_ = false;
  peers_.clear();
  said_.clear();
  saidOnce_ = false;
  samples_.clear();
  retryMs_ = kRetryFirstMs;
  setPhase(Phase::Off, relay_.empty() ? "Not in a show. Paste the band key or link the conductor sent." : "Left the show. Join to play in it again.");
}

void RelayClient::forgetKey() {
  if (relay_.empty()) relay_ = store_.current;
  store_.forgetKey(relay_);
  save();
  leave();
  setPhase(Phase::Off, "The band key is forgotten on this computer.");
}

void RelayClient::connect(double nowMs) {
  (void)nowMs;
  problem_.clear();
  peers_.clear();
  actions_.push_back({Action::Kind::Connect, roomAddress(relay_, room_), {}});
  setPhase(Phase::Connecting, "Connecting to the show \"" + room_ + "\"...");
}

void RelayClient::send(const Json& message) { actions_.push_back({Action::Kind::Send, message.dump(), {}}); }

void RelayClient::save() { actions_.push_back({Action::Kind::Save, {}, {}}); }

void RelayClient::setPhase(Phase p, std::string words) {
  // Out of the show, however: what the players held is let go, and the ask is gone with the socket.
  if (p != Phase::Joined) {
    hearsNotes_ = false;
    letNotesGo(-1);
  }
  phase_ = p;
  words_ = std::move(words);
}

const char* peerKindWire(PeerKind kind) { return kind == PeerKind::Show ? "show" : "audio"; }
const char* peerKindName(PeerKind kind) { return kind == PeerKind::Show ? "Wormhole Show" : "Wormhole Jam"; }

namespace {
// What a plugin replaced by a newer one of its kind with its key says (`PEER_REPLACED` in core/audiopeers.js).
std::string replacedWords(PeerKind kind) {
  return kind == PeerKind::Show ? "This band key opened another Wormhole Show, which takes this one's place: one Show a conductor."
                                : "This band key opened another Wormhole Jam, which takes this one's place: one Jam a player.";
}
}  // namespace

void RelayClient::hello() {
  Json message = Json::object({{"type", "hello"}, {"peer", peerKindWire(kind_)}});
  // A pasted code is opened first, even with a key kept for this relay: said with the kept key,
  // the relay lets the old key in and the new code is never opened (Piotr's test in Live, 2026-12-08).
  const RelayEntry* entry = store_.find(relay_);
  if (code_.empty() && entry && entry->key) message.set("bandKey", entry->key->secret);
  send(message);
}

void RelayClient::opened(double nowMs) {
  (void)nowMs;
  if (phase_ != Phase::Connecting) return;
  socketOpen_ = true;
  setPhase(Phase::Opening, "Connected. Saying hello...");
  hello();
}

void RelayClient::received(const std::string& text, double nowMs) {
  if (!socketOpen_) return;
  const auto parsed = Json::parse(text);
  if (!parsed || !parsed->isObject()) return;
  const Json& m = *parsed;
  const std::string type = m["type"].str();

  if (type == "welcome") {
    if (m["peer"].str() != peerKindWire(kind_)) return;
    samples_.clear();
    if (m["now"].isNumber()) samples_.push_back({1e9, m["now"].numberOr(0) - nowMs / 1000});  // a first guess, until a ping comes back
    if (m["admitted"].boolOr(false)) {
      retryMs_ = kRetryFirstMs;
      const RelayEntry* entry = store_.find(relay_);
      const std::string name = m["key"]["name"].isString() ? m["key"]["name"].str() : entry && entry->key ? entry->key->name : "";
      const bool conductor = m["conductor"].boolOr(false);
      setPhase(Phase::Joined, std::string("In the show \"") + room_ + "\"" + (conductor ? " as the conductor." : name.empty() ? "." : " as " + name + "."));
      peers_.clear();
      for (const auto& one : m["peers"].items()) peers_.push_back({idText(one["id"]), one["name"].str(), one["conductor"].boolOr(false), candidatesFrom(one["candidates"])});
      you_ = idText(m["you"]);
      mixer_ = m["mixer"].isNull() ? std::string() : idText(m["mixer"]);
      pinned_ = m["pinned"].isNull() ? std::string() : idText(m["pinned"]);
      liveBacks_ = m["backing"].str() == "live";
      joinedConductor_ = conductor;
      std::vector<std::string> stun;
      for (const auto& uri : m["stun"].items())
        if (uri.isString()) stun.push_back(uri.str());
      actions_.push_back({Action::Kind::Stun, {}, stun});
      saidOnce_ = false;
      saidAnyLine_ = false;
      if (!candidates_.empty() || mixes_) sayPeer(true);
      lastPing_ = nowMs - kPingEveryMs;  // a ping at the next tick: the clock at once
      // The conductor's plugin hears the players' notes, as the host does: asked on every welcome, a hello forgets it.
      hearsNotes_ = false;
      if (conductor && kind_ == PeerKind::Show) send(Json::object({{"type", "notes"}, {"want", true}}));
      return;
    }
    if (m["keyRefused"].boolOr(false)) {
      // The kept secret is not the relay's any more (revoked while away, or another relay's keyring).
      store_.forgetKey(relay_);
      save();
      if (code_.empty()) {
        setPhase(Phase::Refused, "The relay no longer knows this computer's band key. Ask the conductor for a new one.");
        actions_.push_back({Action::Kind::Close, {}, {}});
        socketOpen_ = false;
        return;
      }
    }
    if (!code_.empty()) {
      send(Json::object({{"type", "key"}, {"code", code_}}));
      setPhase(Phase::Opening, "Opening the band key...");
      return;
    }
    if (m["full"].boolOr(false)) {
      lost(nowMs, std::string("The show has as many ") + (kind_ == PeerKind::Show ? "Wormhole Shows" : "Wormhole Jams") + " as it takes.");
      actions_.push_back({Action::Kind::Close, {}, {}});
      socketOpen_ = false;
      return;
    }
    setPhase(Phase::NeedsKey, "Paste the band key the conductor sent you, to play in the show.");
    actions_.push_back({Action::Kind::Close, {}, {}});
    socketOpen_ = false;
    return;
  }

  if (type == "key") {
    if (m["revoked"].boolOr(false)) {
      store_.forgetKey(relay_);
      save();
      peers_.clear();
      setPhase(Phase::Revoked, "The conductor took this band key back. Ask them for a new one to play.");
      return;
    }
    const std::string id = m["id"].str(), secret = m["secret"].str();
    if (!KeyStore::validId(id) || !KeyStore::validSecret(secret)) return;
    store_.setKey(relay_, {id, m["name"].str(), secret, m["conductor"].boolOr(false)});
    code_.clear();  // spent: never sent again
    save();
    setPhase(Phase::Opening, "Band key opened. Joining...");
    hello();
    return;
  }

  if (type == "refused") {
    const std::string reason = m["reason"].str();
    if (m["replaced"].boolOr(false)) {
      peers_.clear();
      setPhase(Phase::Replaced, replacedWords(kind_));
      return;
    }
    problem_ = reason;
    if (reason.rfind("key:", 0) == 0) {
      // The code was not taken (spent, unknown, tried too often): not tried again by itself.
      code_.clear();
      std::string why = reason.substr(4);
      while (!why.empty() && why[0] == ' ') why.erase(0, 1);
      setPhase(Phase::Refused, "The relay did not take that band key: " + why);
      actions_.push_back({Action::Kind::Close, {}, {}});
      socketOpen_ = false;
    }
    return;
  }

  if (type == "peers") {
    peers_.clear();
    for (const auto& one : m["list"].items()) peers_.push_back({idText(one["id"]), one["name"].str(), one["conductor"].boolOr(false), candidatesFrom(one["candidates"])});
    if (m.has("mixer")) mixer_ = m["mixer"].isNull() ? std::string() : idText(m["mixer"]);
    if (m.has("pinned")) pinned_ = m["pinned"].isNull() ? std::string() : idText(m["pinned"]);
    if (m.has("backing")) liveBacks_ = m["backing"].str() == "live";
    return;
  }

  if (type == "mixer") {
    // The relay's answer to this plugin's own pick (`pinMixer`).
    pinned_ = m["pin"].isNull() ? std::string() : idText(m["pin"]);
    mixer_ = m["mixer"].isNull() ? std::string() : idText(m["mixer"]);
    return;
  }

  if (type == "note") {
    // As the host reads it (`host/relay-notes.ts`): a channel 1-16, a pitch, on or off.
    const double ch = m["ch"].numberOr(NAN), p = m["p"].numberOr(NAN);
    if (phase_ != Phase::Joined || !m["on"].isBool() || !(ch >= 1 && ch <= 16) || !(p >= 0 && p <= 127) || ch != std::floor(ch) || p != std::floor(p)) return;
    const bool on = m["on"].boolOr(false);
    const double v = m["v"].numberOr(100);
    notes_.push_back(NoteEvent::note(static_cast<int>(ch), on, static_cast<int>(p), std::isfinite(v) ? static_cast<int>(v) : 100, nowMs, m["at"].numberOr(NAN)));
    notesOut_ = true;
    ++notesHeard_;
    return;
  }

  if (type == "notes") {
    if (m["hears"].isBool()) {
      hearsNotes_ = m["hears"].boolOr(false);
      return;
    }
    // A player gone: their channel's notes let go.
    const double ch = m["ch"].numberOr(NAN);
    if (m["off"].boolOr(false) && ch >= 1 && ch <= 16 && ch == std::floor(ch)) notes_.push_back(NoteEvent::release(static_cast<int>(ch), nowMs));
    return;
  }

  if (type == "pong") {
    const double sent = m["sent"].numberOr(NAN), relay = m["relay"].numberOr(NAN);
    if (std::isnan(sent) || std::isnan(relay) || sent > nowMs) return;
    const double rtt = nowMs - sent;
    samples_.push_back({rtt, relay - (sent + nowMs) / 2000});
    while (samples_.size() > 8) samples_.pop_front();
    // The line said again where it moved (`sayPeer`), at most every `kLineEveryPongs`, so the
    // room judges the mixer on it and the `peer` cap (a few a minute) is never reached by it.
    if (++pongsSinceLine_ >= kLineEveryPongs || !saidAnyLine_) sayPeer(false);
    return;
  }
}

void RelayClient::lost(double nowMs, const std::string& why) {
  peers_.clear();
  mixer_.clear();
  pinned_.clear();
  liveBacks_ = false;
  joinedConductor_ = false;
  retryAt_ = nowMs + retryMs_;
  const int seconds = static_cast<int>(std::lround(retryMs_ / 1000));
  retryMs_ = std::min(retryMs_ * 2, kRetryLastMs);
  setPhase(Phase::Waiting, why + " Trying again in " + std::to_string(seconds) + " s.");
}

void RelayClient::closed(int code, double nowMs) {
  const bool wasOpen = socketOpen_;
  socketOpen_ = false;
  if (code == kPeerReplacedCode) {
    peers_.clear();
    setPhase(Phase::Replaced, replacedWords(kind_));
    return;
  }
  switch (phase_) {
    case Phase::Connecting:
    case Phase::Opening:
    case Phase::Joined:
      lost(nowMs, wasOpen ? "The connection to the show was lost." : "The show could not be reached.");
      return;
    default:
      return;  // left, refused, replaced, revoked or waiting already: nothing more
  }
}

void RelayClient::tick(double nowMs) {
  if (phase_ == Phase::Waiting && nowMs >= retryAt_) {
    connect(nowMs);
    return;
  }
  if (phase_ == Phase::Joined && nowMs - lastPing_ >= kPingEveryMs) {
    lastPing_ = nowMs;
    send(Json::object({{"type", "ping"}, {"id", ++pingId_}, {"sent", nowMs}}));
  }
}

void RelayClient::setCandidates(const std::vector<Candidate>& list) {
  candidates_ = list;
  sayPeer(false);
}

void RelayClient::setMixes(bool mixes) {
  mixes_ = mixes;
  sayPeer(false);
}

void RelayClient::sayPeer(bool force) {
  if (phase_ != Phase::Joined) return;
  Line now;
  const bool hasLine = line(now);
  const bool lineMoved = hasLine && (pongsSinceLine_ >= kLineEveryPongs || !saidAnyLine_) && (!saidAnyLine_ || std::fabs(now.rtt - saidLine_.rtt) > std::max(5.0, saidLine_.rtt / 4) || std::fabs(now.jitter - saidLine_.jitter) > std::max(5.0, saidLine_.jitter / 4));
  if (!force && saidOnce_ && said_ == candidates_ && saidMixes_ == mixes_ && !lineMoved) return;
  said_ = candidates_;
  saidOnce_ = true;
  saidMixes_ = mixes_;
  Json message = Json::object({{"type", "peer"}, {"candidates", candidatesJson(candidates_)}, {"mixes", mixes_}});
  if (hasLine) {
    pongsSinceLine_ = 0;
    saidLine_ = now;
    saidAnyLine_ = true;
    message.set("line", Json::object({{"rtt", std::round(std::min(now.rtt, 10000.0))}, {"jitter", std::round(std::min(now.jitter, 10000.0))}}));
  }
  send(message);
}

void RelayClient::sendMix(const std::string& text) {
  if (phase_ != Phase::Joined || mixer_.empty() || mixer_ != you_) return;
  actions_.push_back({Action::Kind::Send, text, {}});
}

bool RelayClient::pinMixer(const std::string& id) {
  if (phase_ != Phase::Joined || !joinedConductor_) return false;
  // A peer's id is a number on the wire; anything else is no pick.
  Json pin;
  if (!id.empty()) {
    if (id.find_first_not_of("0123456789") != std::string::npos || id.size() > 15) return false;
    pin = Json(std::stod(id));
  }
  send(Json::object({{"type", "mixer"}, {"pin", pin}}));
  return true;
}

bool RelayClient::line(Line& out) const {
  std::vector<double> rtts;
  for (const auto& sample : samples_)
    if (sample.rtt < 1e8) rtts.push_back(sample.rtt);  // not the welcome's first guess
  if (rtts.size() < 2) return false;
  std::sort(rtts.begin(), rtts.end());
  out.rtt = rtts[rtts.size() / 2];
  out.jitter = rtts.back() - rtts.front();
  return true;
}

void RelayClient::letNotesGo(double nowMs) {
  if (!notesOut_) return;
  notesOut_ = false;
  notes_.push_back(NoteEvent::release(0, nowMs));
}

std::vector<NoteEvent> RelayClient::takeNotes() {
  std::vector<NoteEvent> out;
  out.swap(notes_);
  return out;
}

std::vector<RelayClient::Action> RelayClient::take() {
  std::vector<Action> out;
  out.swap(actions_);
  return out;
}

RelayClient::Status RelayClient::status() const {
  Status s;
  s.phase = phase_;
  s.words = words_;
  s.relay = relay_;
  s.room = room_;
  if (const RelayEntry* entry = store_.find(relay_.empty() ? store_.current : relay_); entry && entry->key) {
    s.keyName = entry->key->name;
    s.conductor = entry->key->conductor;
  }
  s.peers = peers_;
  s.candidates = said_;
  s.problem = problem_;
  s.you = you_;
  s.mixer = phase_ == Phase::Joined ? mixer_ : std::string();
  s.mixing = !s.mixer.empty() && s.mixer == you_;
  s.pinned = phase_ == Phase::Joined ? pinned_ : std::string();
  s.liveBacks = phase_ == Phase::Joined && liveBacks_;
  s.conductor = s.conductor || (phase_ == Phase::Joined && joinedConductor_);
  s.hearsNotes = phase_ == Phase::Joined && hearsNotes_;
  s.notesHeard = notesHeard_;
  return s;
}

bool RelayClient::concertTime(double nowMs, double& seconds) const {
  if (samples_.empty()) return false;
  const Sample* best = &samples_.front();
  for (const auto& sample : samples_)
    if (sample.rtt < best->rtt) best = &sample;
  seconds = nowMs / 1000 + best->offset;
  return true;
}

}  // namespace wormhole::jam
