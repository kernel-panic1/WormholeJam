#include "JamAooTransport.h"

#include <cstring>
#include <limits>
#include <map>
#include <mutex>
#include <thread>

#include "aoo.h"
#include "aoo_sink.hpp"
#include "aoo_source.hpp"
#include "codec/aoo_opus.h"

namespace wormhole::jam {

namespace {

std::once_flag aooStarted;

// A stamp in a stream message: "WT", then the concert time as a little-endian IEEE double.
constexpr std::uint8_t kStampTag[2] = {'W', 'T'};

struct Address {
  AooSockAddrStorage storage{};
  AooAddrSize length = 0;
};

bool toSockAddr(const UdpAddress& at, Address& out) {
  out.length = sizeof(out.storage);
  const AooSocketFlags type = at.ip.find(':') != std::string::npos ? kAooSocketIPv6 : kAooSocketIPv4;
  return aoo_ipEndpointToSockAddr(at.ip.c_str(), static_cast<AooUInt16>(at.port), type, &out.storage, &out.length) == kAooOk;
}

bool fromSockAddr(const void* address, AooAddrSize length, UdpAddress& out) {
  char ip[64];
  AooSize size = sizeof(ip);
  AooUInt16 port = 0;
  if (aoo_sockAddrToIpEndpoint(address, length, ip, &size, &port, nullptr) != kAooOk) return false;
  out.ip.assign(ip, size);
  out.port = port;
  return true;
}

}  // namespace

struct AooTransport::Impl {
  // A peer's sink, handed from the network thread to the audio thread: the
  // audio thread marks `inUse` before reading `sink`, and the network thread
  // swaps `sink` out and waits for `inUse` to clear before deleting it.
  struct Slot {
    std::atomic<AooSink*> sink{nullptr};
    std::atomic<bool> inUse{false};
    // Network thread's own: who it is and where.
    std::string id;
    bool hasWay = false;
    UdpAddress way;
    Address address;
    // Audio thread's own: the last stamp and how many samples since.
    double stamp = std::numeric_limits<double>::quiet_NaN();
    long long since = 0;
  };

  AooSource::Ptr source;
  std::array<Slot, kMaxBandPeers> slots;
  std::string selfId;
  double rate = 0;
  int maxBlock = 0;
  bool prepared = false;
  // The audio thread's buffers, sized by `prepare`.
  std::vector<float> in, out;
  std::array<float*, kMaxPartChannels> inPtr{}, outPtr{};
  long long sinceStamp = 0;  // samples since the source last said its time
  // The sinks this plugin's source sends to, by slot: added and removed on the network thread.
  std::map<int, Address> sending;
  // The sink a message just handled by `stampOf` belongs to, during `receive`.
  struct Heard {
    Slot* slot;
    double rate;
  };

  ~Impl() {
    for (auto& s : slots) drop(s);
  }

  static void drop(Slot& s) {
    AooSink* gone = s.sink.exchange(nullptr);
    while (s.inUse.load()) std::this_thread::yield();
    if (gone) AooSink_free(gone);
    s.stamp = std::numeric_limits<double>::quiet_NaN();
  }

  AooSink* makeSink(const std::string& peerId) const {
    AooSink* sink = AooSink_new(AooTransport::sinkIdOf(peerId));
    if (!sink) return nullptr;
    sink->setup(kMaxPartChannels, rate, maxBlock, 0);
    sink->setLatency(kSinkLatency);
    return sink;
  }

  static void AOO_CALL onMessage(void* user, const AooStreamMessage* message, const AooEndpoint*) {
    auto* heard = static_cast<Heard*>(user);
    if (message->size != 10 || std::memcmp(message->data, kStampTag, 2) != 0) return;
    double t;
    std::memcpy(&t, message->data + 2, sizeof t);
    if (!std::isfinite(t)) return;
    // The stamp of this block's sample `sampleOffset`: as the count since it, from 0.
    heard->slot->stamp = t;
    heard->slot->since = -static_cast<long long>(message->sampleOffset);
  }

  static AooInt32 AOO_CALL sendOut(void* user, const AooByte* data, AooInt32 size, const void* address, AooAddrSize length, AooFlag) {
    const auto& out = *static_cast<const PacketOut*>(user);
    UdpAddress to;
    if (!fromSockAddr(address, length, to)) return 0;
    out(reinterpret_cast<const std::uint8_t*>(data), static_cast<size_t>(size), to);
    return size;
  }
};

AooTransport::AooTransport() : impl_(std::make_unique<Impl>()) {
  std::call_once(aooStarted, [] { aoo_initialize(nullptr); });
  impl_->source = AooSource::create(kSourceId);
}

AooTransport::~AooTransport() = default;

std::string AooTransport::name() const { return std::string("AOO ") + aoo_getVersionString() + ", Opus"; }

int AooTransport::sinkIdOf(const std::string& relayId) {
  std::uint32_t h = 2166136261u;
  for (unsigned char c : relayId) {
    h ^= c;
    h *= 16777619u;
  }
  int id = static_cast<int>(h & 0x7fffffff);
  if (id <= kSourceId) id += 2;
  return id;
}

bool AooTransport::prepare(double sampleRate, int channels, int maxBlock) {
  auto& m = *impl_;
  if (sampleRate <= 0 || maxBlock <= 0 || channels < 1 || channels > kMaxPartChannels || !m.source) return false;
  m.rate = sampleRate;
  m.maxBlock = maxBlock;
  // Always two channels on the wire: a mono track sent in both, so every part comes out the same shape.
  if (m.source->setup(kMaxPartChannels, sampleRate, maxBlock, 0) != kAooOk) return false;
  m.source->setBufferSize(kSourceQueue);
  AooFormatOpus format;
  AooFormatOpus_init(&format, kMaxPartChannels, 48000, kOpusBlock, OPUS_APPLICATION_RESTRICTED_LOWDELAY);
  if (m.source->setFormat(format.header) != kAooOk) return false;
  m.source->startStream(0, nullptr);
  m.in.assign(static_cast<size_t>(kMaxPartChannels * maxBlock), 0.0f);
  m.out.assign(static_cast<size_t>(kMaxPartChannels * maxBlock), 0.0f);
  for (int c = 0; c < kMaxPartChannels; ++c) {
    m.inPtr[c] = m.in.data() + c * maxBlock;
    m.outPtr[c] = m.out.data() + c * maxBlock;
  }
  // Sinks made for another rate are made again.
  for (auto& s : m.slots) {
    if (s.id.empty()) continue;
    Impl::drop(s);
    s.sink.store(m.makeSink(s.id));
  }
  m.sinceStamp = static_cast<long long>(kStampEvery * sampleRate);  // a stamp with the first block
  m.prepared = true;
  return true;
}

void AooTransport::setRemotes(const std::string& selfId, const std::vector<Remote>& remotes) {
  auto& m = *impl_;
  if (selfId != m.selfId) {
    // A new id from the relay (a hello again): every peer's sink for this plugin has another id now.
    m.source->removeAll();
    m.sending.clear();
    m.selfId = selfId;
  }
  std::array<const Remote*, kMaxBandPeers> bySlot{};
  for (const auto& r : remotes)
    if (r.slot >= 0 && r.slot < kMaxBandPeers) bySlot[r.slot] = &r;
  for (int i = 0; i < kMaxBandPeers; ++i) {
    auto& s = m.slots[i];
    const Remote* r = bySlot[i];
    const std::string id = r ? r->id : std::string();
    if (id != s.id) {
      Impl::drop(s);
      s.id = id;
      s.hasWay = false;
      if (!id.empty() && m.prepared) s.sink.store(m.makeSink(id));
    }
    const bool hasWay = r && r->hasWay;
    if (hasWay != s.hasWay || (hasWay && r->way != s.way)) {
      s.hasWay = hasWay;
      s.way = hasWay ? r->way : UdpAddress{};
      if (!hasWay || !toSockAddr(s.way, s.address)) s.hasWay = false;
    }
    // This plugin's source sends to the peer's sink for it, at its way.
    auto was = m.sending.find(i);
    if (was != m.sending.end()) {
      AooEndpoint old{&was->second.storage, was->second.length, sinkIdOf(m.selfId)};
      m.source->removeSink(old);
      m.sending.erase(was);
    }
    if (s.hasWay && !m.selfId.empty()) {
      Address& a = m.sending[i];
      a = s.address;
      AooEndpoint ep{&a.storage, a.length, sinkIdOf(m.selfId)};
      m.source->addSink(ep, kAooTrue);
    }
  }
}

bool AooTransport::handle(const std::uint8_t* data, size_t size, const UdpAddress&, int slot) {
  auto& m = *impl_;
  if (slot < 0 || slot >= kMaxBandPeers || size == 0) return false;
  AooMsgType type;
  AooId id = 0;
  AooInt32 offset = 0;
  if (aoo_parsePattern(reinterpret_cast<const AooByte*>(data), static_cast<AooInt32>(size), &type, &id, &offset) != kAooOk) return false;
  auto& s = m.slots[slot];
  if (!s.hasWay) return false;
  if (type == kAooMsgTypeSource && id == kSourceId) {
    m.source->handleMessage(reinterpret_cast<const AooByte*>(data), static_cast<AooInt32>(size), &s.address.storage, s.address.length);
    return true;
  }
  if (type == kAooMsgTypeSink && id == sinkIdOf(s.id)) {
    if (AooSink* sink = s.sink.load()) sink->handleMessage(reinterpret_cast<const AooByte*>(data), static_cast<AooInt32>(size), &s.address.storage, s.address.length);
    return true;
  }
  return false;
}

void AooTransport::flush(const PacketOut& out) {
  auto& m = *impl_;
  if (!out) return;
  void* user = const_cast<PacketOut*>(&out);
  m.source->send(&Impl::sendOut, user);
  for (auto& s : m.slots)
    if (AooSink* sink = s.sink.load()) sink->send(&Impl::sendOut, user);
}

void AooTransport::send(const float* const* channels, int numChannels, int numSamples, double stamp) {
  auto& m = *impl_;
  if (!m.prepared || numSamples <= 0 || numSamples > m.maxBlock || numChannels < 1) return;
  for (int c = 0; c < kMaxPartChannels; ++c) {
    const float* from = channels[c < numChannels ? c : numChannels - 1];
    std::memcpy(m.inPtr[c], from, sizeof(float) * static_cast<size_t>(numSamples));
  }
  if (std::isfinite(stamp) && m.sinceStamp >= static_cast<long long>(kStampEvery * m.rate)) {
    AooByte bytes[10];
    std::memcpy(bytes, kStampTag, 2);
    std::memcpy(bytes + 2, &stamp, sizeof stamp);
    AooStreamMessage message{0, 0, kAooDataBinary, sizeof bytes, bytes};
    m.source->addStreamMessage(message);
    m.sinceStamp = 0;
  }
  m.sinceStamp += numSamples;
  m.source->process(m.inPtr.data(), numSamples, aoo_getCurrentNtpTime());
}

void AooTransport::receive(int numSamples, PartListener& listener) {
  auto& m = *impl_;
  if (!m.prepared || numSamples <= 0 || numSamples > m.maxBlock) return;
  const AooNtpTime now = aoo_getCurrentNtpTime();
  for (int i = 0; i < kMaxBandPeers; ++i) {
    auto& s = m.slots[i];
    s.inUse.store(true);
    AooSink* sink = s.sink.load();
    if (sink) {
      std::memset(m.out.data(), 0, sizeof(float) * m.out.size());
      Impl::Heard heard{&s, m.rate};
      sink->process(m.outPtr.data(), numSamples, now, &Impl::onMessage, &heard);
      const bool fresh = std::isfinite(s.stamp) && static_cast<double>(s.since) < kStampStale * m.rate;
      if (fresh) listener.part(i, m.outPtr.data(), kMaxPartChannels, numSamples, s.stamp + static_cast<double>(s.since) / m.rate);
      if (std::isfinite(s.stamp)) s.since += numSamples;
    }
    s.inUse.store(false);
  }
}

}  // namespace wormhole::jam
