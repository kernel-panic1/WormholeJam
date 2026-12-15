#include "JamLink.h"

#include <cmath>
#include <random>

#include "JamAooTransport.h"
#include "JamLocalLine.h"

namespace {
// Named here, outside JamLink: inside it, juce::Thread is RelayLink's private
// base, and MSVC refuses its members by that name (GCC allows them).
constexpr auto kReceiverPriority = juce::Thread::Priority::high;
}  // namespace

namespace wormhole::jam {

juce::File JamLink::keyFile() {
  // The standalone app and the plugin in a DAW each keep their own key: one shared file had the standalone open the
  // DAW's key and replace its plugin in the show, and a link pasted into one overwrite the other's.
  const bool standalone = juce::PluginHostType::getPluginLoadedAs() == juce::AudioProcessor::wrapperType_Standalone;
  return keyFileNamed(standalone ? KeyStore::kStandaloneFileName : KeyStore::kFileName, "WORMHOLE_JAM_KEYS");
}

std::pair<const char*, int> JamLink::linePrograms() {
  // Each program its own line, as its own key: a page hands the standalone a show without touching the DAW's plugin.
  const bool standalone = juce::PluginHostType::getPluginLoadedAs() == juce::AudioProcessor::wrapperType_Standalone;
  return standalone ? std::pair<const char*, int>{"jam-standalone", line::kPortJamStandalone} : std::pair<const char*, int>{"jam", line::kPortJam};
}

JamLink::JamLink()
    : RelayLink({"Wormhole Jam link", keyFile(), PeerKind::Jam, linePrograms().first, linePrograms().second}),
      band_(std::make_unique<Band>(std::make_unique<AooTransport>())) {
  // The band's port: any free one, kept while the plugin is loaded.
  if (udp_.bindToPort(0)) bandPort_ = udp_.getBoundPort();
  start();
  if (bandPort_ != 0) receiver_.startThread(kReceiverPriority);
}

JamLink::~JamLink() {
  stop();
  receiver_.signalThreadShouldExit();
  receiver_.stopThread(2000);
  udp_.shutdown();
}

void JamLink::onStun(const std::vector<std::string>& stun) {
  askStun(stun);
  client().setCandidates(candidatesOf(lanAddresses(), bandPort_, mapped_));
}

void JamLink::step(const RelayClient::Status& s) {
  tellBand(s);
  pumpBand(s);
}

std::vector<std::string> JamLink::lanAddresses() const {
  std::vector<std::string> out;
  for (const bool v6 : {false, true})
    for (const auto& ip : juce::IPAddress::getAllAddresses(v6)) out.push_back(ip.toString().toStdString());
  return out;
}

void JamLink::askStun(const std::vector<std::string>& servers) {
  if (bandPort_ == 0) return;
  std::random_device random;
  for (const auto& uri : servers) {
    const auto server = stunServerOf(uri);
    if (!server) continue;
    for (int attempt = 0; attempt < 2 && !stopping(); ++attempt) {
      StunId id{};
      for (auto& b : id) b = static_cast<std::uint8_t>(random() & 0xFF);
      const auto request = stunRequest(id);
      std::unique_lock<std::mutex> hold(stunLock_);
      stunAsked_ = id;
      stunAnswer_.reset();
      hold.unlock();
      if (udp_.write(juce::String(server->host), server->port, request.data(), static_cast<int>(request.size())) < 0) break;
      // Answers within 0.8 s, or the next try; the receive thread reads the band's port and hands it over.
      hold.lock();
      stunHeard_.wait_for(hold, std::chrono::milliseconds(800), [this] { return stunAnswer_.has_value(); });
      stunAsked_.reset();
      if (stunAnswer_) {
        mapped_ = stunAnswer_;
        return;
      }
    }
  }
}

// The band ----------------------------------------------------------------

PacketOut JamLink::bandOut() {
  return [this](const std::uint8_t* data, size_t size, const UdpAddress& to) {
    udp_.write(juce::String(to.ip), to.port, data, static_cast<int>(size));
  };
}

void JamLink::receive() {
  const PacketOut out = bandOut();
  std::uint8_t buffer[2048];
  double lastTick = 0;
  while (!receiver_.threadShouldExit()) {
    if (udp_.waitUntilReady(true, 1) == 1) {
      juce::String ip;
      int port = 0;
      const int got = udp_.read(buffer, sizeof buffer, false, ip, port);
      if (got > 0) {
        bool band = false;
        {
          std::lock_guard<std::mutex> hold(bandLock_);
          band = band_->received(buffer, static_cast<size_t>(got), UdpAddress{ip.toStdString(), port}, now(), out);
        }
        if (!band) {
          // Not the band's: STUN's answer, where one is awaited; anything else dropped.
          std::lock_guard<std::mutex> hold(stunLock_);
          if (stunAsked_ && !stunAnswer_) {
            if (auto mapped = stunMapped(buffer, static_cast<size_t>(got), *stunAsked_)) {
              stunAnswer_ = mapped;
              stunHeard_.notify_all();
            }
          }
        }
      }
    }
    const double t = now();
    if (t - lastTick >= 2) {
      lastTick = t;
      std::lock_guard<std::mutex> hold(bandLock_);
      band_->tick(t, out);
    }
  }
}

void JamLink::tellBand(const RelayClient::Status& s) {
  // Who is in the room, said to the band only when it changed.
  const bool joined = s.phase == RelayClient::Phase::Joined;
  std::string said = joined ? s.you : std::string();
  std::vector<BandPeer> peers;
  if (joined)
    for (const auto& p : s.peers) {
      peers.push_back(BandPeer{p.id, p.name, p.conductor, p.candidates});
      said += "|" + p.id + candidatesJson(p.candidates).dump();
    }
  if (said != bandPeersSaid_) {
    bandPeersSaid_ = said;
    std::lock_guard<std::mutex> hold(bandLock_);
    band_->setSelf(joined ? s.you : std::string());
    band_->setPeers(peers, now());
  }

  // This plugin may mix for the listeners while the band is prepared and its
  // holder played in the last second (a DAW stopped or the track removed may not).
  const bool playing = bandReady_.load() && bandOwner_.load() != nullptr && now() - bandHeardAt_.load() < 1000;
  client().setMixes(playing);
  carryOut();
}

void JamLink::pumpBand(const RelayClient::Status& s) {
  const double t = concertNow();
  const bool want = s.mixing && std::isfinite(t) && bandReady_.load();
  if (want != bandMixingSaid_) {
    bandMixingSaid_ = want;
    band_->setMixing(want, std::isfinite(t) ? t : 0);
  }
  if (!want) return;
  std::vector<std::string> chunks;
  band_->pumpMix(t, chunks);
  for (const auto& c : chunks) client().sendMix(c);
  if (!chunks.empty()) carryOut();
}

bool JamLink::claimBand(const void* who) {
  const void* free = nullptr;
  return bandOwner_.compare_exchange_strong(free, who) || free == who;
}

void JamLink::releaseBand(const void* who) {
  const void* mine = who;
  if (!bandOwner_.compare_exchange_strong(mine, nullptr)) return;
  bandReady_.store(false);
  while (bandBusy_.load()) std::this_thread::yield();
}

bool JamLink::prepareBand(const void* who, double sampleRate, int maxBlock) {
  if (!holdsBand(who)) return false;
  bandReady_.store(false);
  // A buffer the holder's audio thread may be in finishes first.
  while (bandBusy_.load()) std::this_thread::yield();
  bool ok = false;
  {
    std::lock_guard<std::mutex> hold(bandLock_);
    ok = band_->prepare(sampleRate, kMaxPartChannels, maxBlock);
  }
  bandRate_ = sampleRate;
  bandBlock_ = juce::jmax(1, maxBlock);
  anchored_ = false;
  bandReady_.store(ok);
  return ok;
}

void JamLink::processBand(const void* who, const float* const* in, float* const* out, int numChannels, int numSamples, bool send, bool hear) {
  // Busy first, then the checks: `releaseBand` and `prepareBand` clear ready and then wait out a busy buffer.
  bandBusy_.store(true);
  if (bandOwner_.load() == who && bandReady_.load()) {
    // The stamp: the concert's time counted in samples from an anchor, so it
    // runs at the sound card's pace; anchored again where it strays 10 ms from
    // the clock (a stall, the clock first known or corrected).
    const double clock = concertNow();
    double stamp = std::numeric_limits<double>::quiet_NaN();
    if (std::isfinite(clock)) {
      if (!anchored_) {
        anchor_ = clock;
        counted_ = 0;
        anchored_ = true;
      }
      stamp = anchor_ + static_cast<double>(counted_) / bandRate_;
      if (std::abs(stamp - clock) > 0.01) {
        anchor_ = stamp = clock;
        counted_ = 0;
      }
      counted_ += numSamples;
    } else {
      anchored_ = false;
    }
    // A host may hand a block longer than it said: carried in pieces the band was prepared for.
    const float* inAt[kMaxPartChannels]{};
    float* outAt[kMaxPartChannels]{};
    const int channels = juce::jmin(numChannels, kMaxPartChannels);
    for (int done = 0; done < numSamples;) {
      const int n = juce::jmin(numSamples - done, bandBlock_);
      for (int c = 0; c < channels; ++c) {
        inAt[c] = in[c] + done;
        outAt[c] = out[c] + done;
      }
      band_->process(inAt, outAt, channels, n, std::isfinite(stamp) ? stamp + done / bandRate_ : stamp, send, hear);
      done += n;
    }
    bandHeardAt_.store(now());
  }
  bandBusy_.store(false);
}

}  // namespace wormhole::jam
