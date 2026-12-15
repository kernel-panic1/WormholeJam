// Wormhole Jam's one connection to the show (`RelayLink`, common/juce) and
// the band's audio on it: one per DAW process, shared by every instance of
// the plugin in it (`juce::SharedResourcePointer`).
//
// The band's UDP port is bound here, its first use asking STUN for its public
// address; the band's audio is on it too (`lib/JamBand`, AOO and Opus behind
// `BandTransport`, *The band's audio, peer to peer* in band-audio.md).
//
// The band's threads: a receive thread reads the band's port, hands each
// datagram to the band (or, while one is asked, to STUN) and ticks the band
// every 2 ms, so its packets go out at once; the link's thread tells the band
// who is in the room and, where the room chose this plugin, pumps the
// listeners' mix out through the relay every 10 ms; one instance of the
// plugin in this DAW - the track that is the player's part - runs the band's
// audio on its audio thread (`claimBand`, `processBand`).
//
// Jam never asks for the players' notes: Wormhole Show plays them into Live
// (*What each plugin does* in docs/design/plugin-split.md).
//
// The key store is `%LOCALAPPDATA%\Wormhole\jam-keys.json`, the standalone's
// `jam-keys-standalone.json` (beside the app's own storage,
// docs/design/distribution.md), never the plugin's saved state; the
// environment's `WORMHOLE_JAM_KEYS` names another file, for the tests.

#pragma once

#include <utility>

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

#include <juce_audio_processors/juce_audio_processors.h>

#include "JamBand.h"
#include "JamRelayLink.h"

namespace wormhole::jam {

class JamLink : public RelayLink {
 public:
  JamLink();
  ~JamLink() override;

  int bandPort() const { return bandPort_; }
  static juce::File keyFile();
  // The local line's program and port: the standalone's, or the plugin's in a DAW.
  static std::pair<const char*, int> linePrograms();

  // The band's part: one instance of the plugin in this DAW at a time. True
  // where `who` holds it now (it was free, or already its); `release` frees it.
  bool claimBand(const void* who);
  void releaseBand(const void* who);
  bool holdsBand(const void* who) const { return bandOwner_.load() == who; }
  bool bandTaken() const { return bandOwner_.load() != nullptr; }
  // The holder's rate and largest block, with its audio stopped or not: the
  // band is prepared again while its `processBand` waits.
  bool prepareBand(const void* who, double sampleRate, int maxBlock);
  // The holder's audio thread: `in` its sound, sent where `send`; the others
  // added into `out` where `hear`. Does nothing for any other instance.
  void processBand(const void* who, const float* const* in, float* const* out, int numChannels, int numSamples, bool send, bool hear);
  // For the window: the band's peers, and the transport's name.
  std::vector<Band::PeerState> bandPeers() const { return band_->peers(); }
  std::string bandTransport() const { return band_->transportName(); }
  bool bandMixing() const { return band_->mixing(); }

 protected:
  // Every 10 ms while this plugin mixes for the listeners (a chunk is 10 ms), else 100.
  int waitMs() const override { return band_->mixing() ? 10 : 100; }
  void onStun(const std::vector<std::string>& stun) override;
  void step(const RelayClient::Status& s) override;

 private:
  class Receiver : public juce::Thread {
   public:
    explicit Receiver(JamLink& link) : juce::Thread("Wormhole Jam band"), link_(link) {}
    void run() override { link_.receive(); }

   private:
    JamLink& link_;
  };
  void askStun(const std::vector<std::string>& servers);
  void receive();
  void tellBand(const RelayClient::Status& s);
  void pumpBand(const RelayClient::Status& s);
  PacketOut bandOut();
  std::vector<std::string> lanAddresses() const;

  juce::DatagramSocket udp_{false};
  int bandPort_ = 0;
  std::optional<Candidate> mapped_;

  // STUN's answer, read by the receive thread for the link's, which waits on it.
  std::mutex stunLock_;
  std::condition_variable stunHeard_;
  std::optional<StunId> stunAsked_;
  std::optional<Candidate> stunAnswer_;

  // The band: its network calls under `bandLock_` (the receive thread's and
  // the link's), its audio from the holder's audio thread alone.
  std::unique_ptr<Band> band_;
  std::mutex bandLock_;
  Receiver receiver_{*this};
  std::atomic<const void*> bandOwner_{nullptr};
  std::atomic<bool> bandReady_{false}, bandBusy_{false};
  std::atomic<double> bandHeardAt_{-1e9};  // when the holder last processed (the link's clock, ms)
  std::string bandPeersSaid_;
  bool bandMixingSaid_ = false;
  // The holder's own clock, counted in samples from an anchor (audio thread).
  double bandRate_ = 0, anchor_ = 0;
  int bandBlock_ = 1;
  long long counted_ = 0;
  bool anchored_ = false;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(JamLink)
};

}  // namespace wormhole::jam
