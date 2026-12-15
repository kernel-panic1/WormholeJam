#include "JamNotes.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace wormhole::jam {

NoteEvent NoteEvent::note(int ch, bool on, int p, int v, double heardMs, double at) {
  NoteEvent e;
  e.kind = Kind::Note;
  e.ch = std::clamp(ch, 1, 16);
  e.p = std::clamp(p, 0, 127);
  e.on = on;
  e.v = on ? std::clamp(v, 1, 127) : 0;
  e.heardMs = heardMs;
  e.at = at;
  return e;
}

NoteEvent NoteEvent::release(int ch, double heardMs) {
  NoteEvent e;
  e.kind = Kind::Release;
  e.ch = std::clamp(ch, 0, 16);
  e.heardMs = heardMs;
  e.at = std::numeric_limits<double>::quiet_NaN();
  return e;
}

// The board -----------------------------------------------------------------

namespace {

constexpr std::uint64_t kNone = ~0ull;

std::uint64_t pack(const NoteEvent& e) {
  return static_cast<std::uint64_t>(e.kind == NoteEvent::Kind::Release ? 1 : 0) | static_cast<std::uint64_t>(e.ch & 0x1F) << 1 |
         static_cast<std::uint64_t>(e.p & 0x7F) << 6 | static_cast<std::uint64_t>(e.on ? 1 : 0) << 13 | static_cast<std::uint64_t>(e.v & 0x7F) << 14;
}

NoteEvent unpack(std::uint64_t v, double heardMs) {
  NoteEvent e;
  e.kind = (v & 1) ? NoteEvent::Kind::Release : NoteEvent::Kind::Note;
  e.ch = static_cast<int>(v >> 1 & 0x1F);
  e.p = static_cast<int>(v >> 6 & 0x7F);
  e.on = (v >> 13 & 1) != 0;
  e.v = static_cast<int>(v >> 14 & 0x7F);
  e.heardMs = heardMs;
  e.at = std::numeric_limits<double>::quiet_NaN();
  return e;
}

}  // namespace

void NoteBoard::write(const NoteEvent& e) {
  const std::uint64_t n = written_.load(std::memory_order_relaxed);
  Slot& slot = slots_[n % kSlots];
  // A seqlock: the slot marked as being written, then filled, then stamped with its number.
  slot.seq.store(kNone, std::memory_order_relaxed);
  std::atomic_thread_fence(std::memory_order_release);
  slot.packed.store(pack(e), std::memory_order_relaxed);
  slot.heardMs.store(e.heardMs, std::memory_order_relaxed);
  slot.seq.store(n, std::memory_order_release);
  written_.store(n + 1, std::memory_order_release);
}

int NoteBoard::read(std::uint64_t& cursor, NoteEvent* out, int max, bool& skipped) const {
  skipped = false;
  const std::uint64_t end = written_.load(std::memory_order_acquire);
  if (cursor > end) cursor = end;  // a board this reader never saw (cannot happen, but never read ahead)
  if (end - cursor > kSlots) {
    cursor = end;
    skipped = true;
    return 0;
  }
  int n = 0;
  while (cursor < end && n < max) {
    const Slot& slot = slots_[cursor % kSlots];
    if (slot.seq.load(std::memory_order_acquire) != cursor) {
      cursor = written_.load(std::memory_order_acquire);
      skipped = true;
      return n;
    }
    const std::uint64_t packed = slot.packed.load(std::memory_order_relaxed);
    const double heard = slot.heardMs.load(std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_acquire);
    if (slot.seq.load(std::memory_order_relaxed) != cursor) {
      cursor = written_.load(std::memory_order_acquire);
      skipped = true;
      return n;
    }
    out[n++] = unpack(packed, heard);
    ++cursor;
  }
  return n;
}

// One instance's MIDI out -----------------------------------------------------

void NoteOut::setFilter(NoteFilter filter) {
  if (filter.value == (changed_ ? pending_.value : filter_.value)) return;
  pending_ = filter;
  changed_ = true;
}

void NoteOut::releaseChannel(int ch, int sample, std::vector<MidiOut>& out) {
  auto& held = held_[static_cast<size_t>(ch - 1)];
  if (held.none()) return;
  for (int p = 0; p < 128; ++p) {
    if (!held.test(static_cast<size_t>(p))) continue;
    MidiOut m;
    m.sample = sample;
    m.bytes[0] = static_cast<std::uint8_t>(0x80 | (ch - 1));
    m.bytes[1] = static_cast<std::uint8_t>(p);
    m.bytes[2] = 0;
    out.push_back(m);
  }
  held.reset();
}

void NoteOut::releaseAll(std::vector<MidiOut>& out, int sample) {
  for (int ch = 1; ch <= 16; ++ch) releaseChannel(ch, sample, out);
}

int NoteOut::held() const {
  int n = 0;
  for (const auto& h : held_) n += static_cast<int>(h.count());
  return n;
}

void NoteOut::block(const NoteEvent* events, int count, bool skipped, double blockMs, double rate, int samples, std::vector<MidiOut>& out) {
  if (samples <= 0) return;
  if (changed_) {
    releaseAll(out);
    filter_ = pending_;
    changed_ = false;
  }
  if (skipped) releaseAll(out);
  int last = 0;
  for (int i = 0; i < count; ++i) {
    const NoteEvent& e = events[i];
    // Where it was heard in the last block's span, placed as far into this one: one block late,
    // each note's spacing kept; never before the one before it.
    int sample = 0;
    if (lastBlockMs_ >= 0 && rate > 0) {
      const double at = std::round((e.heardMs - lastBlockMs_) * rate / 1000.0);
      sample = static_cast<int>(std::clamp(at, 0.0, static_cast<double>(samples - 1)));
    }
    sample = std::max(sample, last);
    last = sample;
    if (e.kind == NoteEvent::Kind::Release) {
      if (e.ch == 0) releaseAll(out, sample);
      else if (e.ch >= 1 && e.ch <= 16) releaseChannel(e.ch, sample, out);
      continue;
    }
    if (filter_.value == NoteFilter::kOff || !filter_.passes(e.ch) || e.ch < 1 || e.ch > 16) continue;
    auto& held = held_[static_cast<size_t>(e.ch - 1)];
    const auto p = static_cast<size_t>(e.p);
    // An off for a note this out never started (heard before it was loaded, or before its filter took it) is dropped.
    if (!e.on && !held.test(p)) continue;
    MidiOut m;
    m.sample = sample;
    m.bytes[0] = static_cast<std::uint8_t>((e.on ? 0x90 : 0x80) | (e.ch - 1));
    m.bytes[1] = static_cast<std::uint8_t>(e.p);
    m.bytes[2] = static_cast<std::uint8_t>(e.on ? e.v : 0);
    out.push_back(m);
    held.set(p, e.on);
  }
  lastBlockMs_ = blockMs;
}

}  // namespace wormhole::jam
