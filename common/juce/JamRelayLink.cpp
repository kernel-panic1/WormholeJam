#include "JamRelayLink.h"

#include <cmath>
#include <future>

#include "JamInvite.h"
#include "JamLocalLine.h"

namespace wormhole::jam {

juce::File RelayLink::keyFileNamed(const char* name, const char* env) {
  const auto given = juce::SystemStats::getEnvironmentVariable(env, {});
  if (given.isNotEmpty()) return juce::File(given);
#if JUCE_WINDOWS
  const auto base = juce::File::getSpecialLocation(juce::File::windowsLocalAppData);
#else
  const auto base = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory);
#endif
  return base.getChildFile("Wormhole").getChildFile(name);
}

RelayLink::RelayLink(const Options& options)
    : juce::Thread(options.threadName),
      keys_(options.keys),
      client_(KeyStore::load(keys_.getFullPathName().toStdString()), options.kind),
      program_(options.program ? options.program : "") {
  if (!program_.empty() && options.linePort > 0) {
    // The token beside the key files: the host reads it to be let in with no browser's `Origin`.
    const auto token = line::loadOrMakeToken(keys_.getParentDirectory().getChildFile(line::kTokenFile).getFullPathName().toStdString());
    line_ = std::make_unique<line::LocalServer>(options.linePort, token, options.linePages);
  }
  std::lock_guard<std::mutex> hold(lock_);
  published_ = client_.status();
}

void RelayLink::start() {
  if (WebSocket::available()) {
    // A kept key and show: joined as the plugin loads.
    post([this] { client_.rejoin(now()); });
  }
  startThread();
}

void RelayLink::stop() {
  signalThreadShouldExit();
  notify();
  stopThread(4000);
  if (socket_) socket_->close();
  socket_.reset();
}

RelayLink::~RelayLink() { stop(); }

double RelayLink::now() const { return juce::Time::getMillisecondCounterHiRes() - start_; }

void RelayLink::post(std::function<void()> work) {
  {
    std::lock_guard<std::mutex> hold(lock_);
    work_.push_back(std::move(work));
  }
  notify();
}

std::string RelayLink::join(const std::string& pasted) {
  if (!WebSocket::available()) return "Joining a show is built for Windows so far.";
  // Read here first, so a typo is said at once; the client reads it again on its thread.
  const auto invite = inviteOf(pasted);
  if (!invite) return invite.error;
  std::string error;
  auto answer = std::make_shared<std::promise<std::string>>();
  auto said = answer->get_future();
  post([this, pasted, answer] {
    left_ = false;
    const auto joined = client_.join(pasted, now());
    answer->set_value(joined ? std::string() : joined.error);
  });
  // The link's thread answers within a tick; the window waits that long at most.
  if (said.wait_for(std::chrono::seconds(2)) == std::future_status::ready) error = said.get();
  return error;
}

void RelayLink::rejoin() {
  post([this] {
    left_ = false;
    client_.rejoin(now());
  });
}

void RelayLink::leave() {
  post([this] {
    left_ = true;
    client_.leave();
  });
}

void RelayLink::forgetKey() {
  post([this] { client_.forgetKey(); });
}

void RelayLink::pinMixer(const std::string& id) {
  post([this, id] { client_.pinMixer(id); });
}

RelayClient::Status RelayLink::status() const {
  std::lock_guard<std::mutex> hold(lock_);
  return published_;
}

double RelayLink::concertNow() const {
  const double offset = concertOffset_.load();
  return std::isfinite(offset) ? juce::Time::getMillisecondCounterHiRes() / 1000.0 + offset : offset;
}

void RelayLink::readClock() {
  // The concert's time less the link's, for any thread.
  double seconds = 0;
  const double at = juce::Time::getMillisecondCounterHiRes();
  if (client_.concertTime(at - start_, seconds)) concertOffset_.store(seconds - at / 1000.0);
  else concertOffset_.store(std::numeric_limits<double>::quiet_NaN());
}

void RelayLink::run() {
  while (!threadShouldExit()) {
    wait(waitMs());
    std::deque<std::function<void()>> work;
    {
      std::lock_guard<std::mutex> hold(lock_);
      work.swap(work_);
    }
    for (auto& w : work) {
      w();
      carryOut();
    }
    client_.tick(now());
    carryOut();
    readClock();
    step(client_.status());
    serveLine();
  }
  line_.reset();
}

void RelayLink::serveLine() {
  if (!line_) return;
#ifdef JucePlugin_VersionString
  static const std::string version = JucePlugin_VersionString;
#else
  static const std::string version;
#endif
  const auto here = [&] { return line::hereOf(program_, version, client_.status(), client_.store(), left_).dump(); };
  for (const auto& m : line_->poll(now())) {
    const auto type = m.message["type"].str();
    if (type == "hello") {
      line_->send(m.client, here());
    } else if (type == "give") {
      // A code with its show, or a show alone: joined as a pasted link would be. The answer goes to the one who gave.
      const auto give = line::giveOf(m.message);
      std::string error = give ? std::string() : give.error;
      if (give) {
        left_ = false;
        const auto joined = client_.joinInvite(Invite{give.value->code, give.value->room, give.value->relay}, now());
        if (!joined) error = joined.error;
        carryOut();
      }
      line_->send(m.client, Json::object({{"type", "given"}, {"ok", error.empty()}, {"words", error}}).dump());
    }
  }
  lineUp_.store(line_->listening());
  const auto current = here();
  if (current != saidHere_) {
    saidHere_ = current;
    line_->broadcast(current);
  }
}

void RelayLink::carryOut() {
  // Until nothing is left: carrying one out can ask for another (the STUN answer's
  // candidates are a Send), which would otherwise wait for the next pass.
  for (auto actions = client_.take(); !actions.empty(); actions = client_.take())
  for (const auto& a : actions) {
    switch (a.kind) {
      case RelayClient::Action::Kind::Connect: {
        if (socket_) socket_->close();
        const int mine = ++generation_;
        WebSocket::Events on;
        // From the socket's thread to the link's, and only while this is the newest socket.
        on.opened = [this, mine] { post([this, mine] { if (mine == generation_) client_.opened(now()); }); };
        on.text = [this, mine](const std::string& text) { post([this, mine, text] { if (mine == generation_) client_.received(text, now()); }); };
        on.closed = [this, mine](int code) { post([this, mine, code] { if (mine == generation_) client_.closed(code, now()); }); };
        socket_ = WebSocket::open(a.text, on);
        if (!socket_) post([this, mine] { if (mine == generation_) client_.closed(1006, now()); });
        break;
      }
      case RelayClient::Action::Kind::Send:
        if (socket_) socket_->send(a.text);
        break;
      case RelayClient::Action::Kind::Close:
        ++generation_;
        if (socket_) socket_->close();
        socket_.reset();
        break;
      case RelayClient::Action::Kind::Save:
        client_.store().save(keys_.getFullPathName().toStdString());
        break;
      case RelayClient::Action::Kind::Stun:
        onStun(a.stun);
        break;
    }
  }
  // The players' notes the client heard, on to every instance's MIDI out.
  for (const auto& note : client_.takeNotes()) notes_.write(note);
  const auto s = client_.status();
  // Published, and the windows told, only when something a window shows changed: who mixes and the
  // conductor's pick too, which a pin from People or another window changes with nothing else.
  std::string shown = s.words + "|" + s.problem + "|" + candidatesJson(s.candidates).dump() + (s.hearsNotes ? "|notes" : "") +
                      (s.conductor ? "|conductor" : "") + "|you " + s.you + "|mixer " + s.mixer + "|pinned " + s.pinned +
                      (s.liveBacks ? "|live" : "") + "|" + shownExtra(s);
  for (const auto& p : s.peers) shown += "|" + p.id + " " + p.name + candidatesJson(p.candidates).dump();
  bool changed = false;
  {
    std::lock_guard<std::mutex> hold(lock_);
    published_ = s;
    if (shown != shown_) {
      shown_ = shown;
      changed = true;
    }
  }
  if (changed) sendChangeMessage();
}

}  // namespace wormhole::jam
