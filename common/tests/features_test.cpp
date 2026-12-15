// The Jam Plugin's feature extractor held to `core/audiofeatures.js`.
//
//   features_test <fixture.json>
//
// The JSON is what `npm run features -- --fixture <file>` writes: the
// definition's own frames of `featureFixture(rate)` at 44.1, 48 and 96 kHz.
// This file makes the same signal (`fixture` below, a line-for-line port of
// `featureFixture`), runs `FeatureExtractor` over it and expects what the
// definition says the plugin must give: the same frames, level and bands
// within 1, the onsets in the same frames. Then the things the plugin's
// audio thread leans on: the cut into buffers changes nothing, float samples
// as a DAW hands them agree too, and several channels are averaged.
//
// No JUCE, no test framework: a check prints ok or FAIL, and any FAIL fails
// the run (CTest reads the exit code).

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "JamFeatures.h"

using namespace wormhole::jam;

namespace {

int failures = 0;

void check(const std::string& label, bool ok, const std::string& detail = "") {
  std::printf("%s %s%s%s\n", ok ? "  ok  " : " FAIL ", label.c_str(), detail.empty() ? "" : "   ", detail.c_str());
  if (!ok) ++failures;
}

// ---- a small JSON reader: enough for the fixture file ---------------------

struct Json {
  enum Kind { null, boolean, number, string, array, object } kind = null;
  double num = 0;
  std::string str;
  std::vector<Json> items;
  std::map<std::string, Json> fields;

  const Json& operator[](const std::string& key) const {
    static const Json none;
    auto it = fields.find(key);
    return it == fields.end() ? none : it->second;
  }
};

class Reader {
 public:
  explicit Reader(const std::string& text) : s_(text) {}
  Json read() {
    Json value = parse();
    space();
    if (i_ != s_.size()) fail("trailing text");
    return value;
  }

 private:
  [[noreturn]] void fail(const char* what) {
    std::fprintf(stderr, "fixture JSON: %s at %zu\n", what, i_);
    std::exit(2);
  }
  void space() {
    while (i_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[i_]))) ++i_;
  }
  bool take(char c) {
    space();
    if (i_ < s_.size() && s_[i_] == c) return ++i_, true;
    return false;
  }
  std::string text() {
    if (!take('"')) fail("a string");
    std::string out;
    while (i_ < s_.size() && s_[i_] != '"') {
      if (s_[i_] == '\\') ++i_;  // the fixture has no escapes worth decoding
      out += s_[i_++];
    }
    if (i_++ >= s_.size()) fail("an unclosed string");
    return out;
  }
  Json parse() {
    space();
    if (i_ >= s_.size()) fail("a value");
    Json v;
    const char c = s_[i_];
    if (c == '{') {
      ++i_;
      v.kind = Json::object;
      if (take('}')) return v;
      do {
        std::string key = text();
        if (!take(':')) fail("a colon");
        v.fields[key] = parse();
      } while (take(','));
      if (!take('}')) fail("a closing brace");
    } else if (c == '[') {
      ++i_;
      v.kind = Json::array;
      if (take(']')) return v;
      do v.items.push_back(parse());
      while (take(','));
      if (!take(']')) fail("a closing bracket");
    } else if (c == '"') {
      v.kind = Json::string;
      v.str = text();
    } else if (s_.compare(i_, 4, "true") == 0 || s_.compare(i_, 5, "false") == 0) {
      v.kind = Json::boolean;
      v.num = s_[i_] == 't';
      i_ += v.num ? 4 : 5;
    } else if (s_.compare(i_, 4, "null") == 0) {
      i_ += 4;
    } else {
      char* end = nullptr;
      v.kind = Json::number;
      v.num = std::strtod(s_.c_str() + i_, &end);
      if (end == s_.c_str() + i_) fail("a number");
      i_ = static_cast<size_t>(end - s_.c_str());
    }
    return v;
  }

  const std::string& s_;
  size_t i_ = 0;
};

// ---- the definition's fixture, ported --------------------------------------

constexpr double kKick = 0.5, kHat = 1.0, kTone = 1.5;  // FIXTURE_HITS

// `featureFixture(rate)`: 2.2 s, a kick at 0.5, a hat at 1.0, a 1 kHz tone
// from 1.5 to 1.8. The noise is the same LCG, as unsigned 32-bit arithmetic
// (`Math.imul` and `>>> 0`).
std::vector<double> fixture(double rate) {
  const double pi = 3.14159265358979323846;
  std::vector<double> out(static_cast<size_t>(std::floor(rate * 2.2 + 0.5)));
  std::uint32_t seed = 0x2f6e2b1;
  auto noise = [&] {
    seed = seed * 1664525u + 1013904223u;
    return seed / 2147483648.0 - 1;
  };
  double last = 0;
  for (size_t n = 0; n < out.size(); ++n) {
    const double t = n / rate;
    double x = 0;
    const double kick = t - kKick;
    if (kick >= 0 && kick < 0.3) x += 0.8 * std::exp(-kick * 12) * std::sin(2 * pi * 60 * kick);
    const double hat = t - kHat;
    if (hat >= 0 && hat < 0.12) {
      const double white = noise();
      x += 0.5 * std::exp(-hat * 30) * (white - last);
      last = white;
    }
    const double tone = t - kTone;
    if (tone >= 0 && tone < 0.3) x += 0.3 * std::sin(2 * pi * 1000 * tone);
    out[n] = x;
  }
  return out;
}

// ---- running the extractor ---------------------------------------------------

// The frames of `samples` pushed in buffers of `block` samples (0: all at once).
template <typename Sample>
std::vector<FeatureFrame> framesOf(const std::vector<Sample>& samples, double rate, int block = 0) {
  FeatureExtractor ex(rate);
  std::vector<FeatureFrame> frames;
  const int total = static_cast<int>(samples.size());
  const int step = block > 0 ? block : total;
  for (int at = 0; at < total; at += step) {
    ex.pushMono(samples.data() + at, std::min(step, total - at), [&](const FeatureFrame& f) { frames.push_back(f); });
  }
  return frames;
}

bool sameFrames(const std::vector<FeatureFrame>& a, const std::vector<FeatureFrame>& b) {
  if (a.size() != b.size()) return false;
  for (size_t k = 0; k < a.size(); ++k) {
    if (a[k].level != b[k].level || a[k].bands != b[k].bands || a[k].onset != b[k].onset) return false;
  }
  return true;
}

// How the plugin's frames compare with the definition's: the largest level or
// band difference, and whether the hits fall in the same frames.
struct Compare {
  int worst = 0;
  bool hitsAlike = true;
  std::string detail;
};

Compare compare(const std::vector<FeatureFrame>& ours, const Json& theirs) {
  Compare c;
  if (ours.size() != theirs.items.size()) {
    c.worst = 999;
    c.hitsAlike = false;
    c.detail = std::to_string(ours.size()) + " frames against " + std::to_string(theirs.items.size());
    return c;
  }
  for (size_t k = 0; k < ours.size(); ++k) {
    const Json& f = theirs.items[k];
    c.worst = std::max(c.worst, std::abs(ours[k].level - static_cast<int>(f["level"].num)));
    for (int i = 0; i < kBandCount; ++i) {
      c.worst = std::max(c.worst, std::abs(ours[k].bands[i] - static_cast<int>(f["bands"].items[i].num)));
    }
    const bool hitOurs = ours[k].onset > 0, hitTheirs = f["onset"].num > 0;
    if (hitOurs != hitTheirs) {
      c.hitsAlike = false;
      c.detail += "frame " + std::to_string(k) + (hitOurs ? " hit here only; " : " hit there only; ");
    }
  }
  return c;
}

std::vector<int> hitFrames(const std::vector<FeatureFrame>& frames) {
  std::vector<int> out;
  for (size_t k = 0; k < frames.size(); ++k)
    if (frames[k].onset) out.push_back(static_cast<int>(k));
  return out;
}

std::string list(const std::vector<int>& v) {
  std::ostringstream s;
  for (size_t i = 0; i < v.size(); ++i) s << (i ? "," : "") << v[i];
  return s.str();
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: features_test <fixture.json>  (npm run features -- --fixture <file>)\n");
    return 2;
  }
  std::ifstream in(argv[1]);
  if (!in) {
    std::fprintf(stderr, "cannot read %s\n", argv[1]);
    return 2;
  }
  std::stringstream buffer;
  buffer << in.rdbuf();
  const std::string text = buffer.str();
  const Json fx = Reader(text).read();

  std::printf("\n1. The constants, as the definition states them\n");
  check("the frame is the definition's", std::abs(fx["frame"].num - kFeatureFrame) < 1e-12);
  check("the floor is the definition's", fx["floorDb"].num == kFeatureFloorDb);
  bool bandsAlike = fx["bands"].items.size() == kBandCount;
  for (int i = 0; bandsAlike && i < kBandCount; ++i) {
    const Json& b = fx["bands"].items[i];
    const FeatureBand& ours = kFeatureBands[i];
    bandsAlike = b["name"].str == ours.name && (ours.kind == BandKind::bandpass ? b["lo"].num == ours.lo && b["hi"].num == ours.hi : b["hz"].num == ours.hz);
  }
  check("the four bands are the definition's, in order", bandsAlike);
  check("the hits are where the port puts them", fx["hits"]["kick"].num == kKick && fx["hits"]["hat"].num == kHat && fx["hits"]["tone"].num == kTone);
  check("dbByte: 0 dB 255, the floor 0, NaN 0, above 0 held", dbByte(0) == 255 && dbByte(kFeatureFloorDb) == 0 && dbByte(NAN) == 0 && dbByte(6) == 255);

  std::printf("\n2. The fixture's frames, against the definition's\n");
  for (const auto& [key, at] : fx["rates"].fields) {
    const double rate = std::stod(key);
    check(key + " Hz: a frame is " + std::to_string(frameSamples(rate)) + " samples", frameSamples(rate) == static_cast<int>(at["samples"].num));
    const std::vector<double> signal = fixture(rate);
    const std::vector<FeatureFrame> ours = framesOf(signal, rate);
    const Compare c = compare(ours, at["frames"]);
    check(key + " Hz: levels and bands within 1 of the definition", c.worst <= 1, "largest difference " + std::to_string(c.worst) + (c.detail.empty() ? "" : "; " + c.detail));
    check(key + " Hz: hits in the same frames", c.hitsAlike, list(hitFrames(ours)) + (c.detail.empty() ? "" : "; " + c.detail));
    check(key + " Hz: three hits, the kick, the hat and the tone", hitFrames(ours).size() == 3, list(hitFrames(ours)));

    std::printf("\n3. %s Hz: what the audio thread leans on\n", key.c_str());
    bool cutAlike = true;
    for (int block : {1, 64, 441, 512, 960, 4096}) cutAlike = cutAlike && sameFrames(framesOf(signal, rate, block), ours);
    check("the cut into buffers changes nothing (1 to 4096)", cutAlike);

    std::vector<float> floats(signal.begin(), signal.end());
    const Compare cf = compare(framesOf(floats, rate, 512), at["frames"]);
    check("float samples, as a DAW hands them, within 1 and the same hits", cf.worst <= 1 && cf.hitsAlike, "largest difference " + std::to_string(cf.worst));

    // Two channels averaged: the fixture on the left, silence on the right, is
    // the fixture at half its amplitude - 6 dB down, so about 21 bytes lower.
    std::vector<double> silent(signal.size(), 0.0);
    const double* both[2] = {signal.data(), silent.data()};
    FeatureExtractor stereo(rate);
    std::vector<FeatureFrame> halves;
    stereo.push(both, 2, static_cast<int>(signal.size()), [&](const FeatureFrame& f) { halves.push_back(f); });
    int loudest = 0, halfLoudest = 0;
    for (size_t k = 0; k < ours.size(); ++k) loudest = std::max<int>(loudest, ours[k].level), halfLoudest = std::max<int>(halfLoudest, halves[k].level);
    check("two channels averaged: half the amplitude, 6 dB down", halves.size() == ours.size() && std::abs((loudest - halfLoudest) - 21) <= 1, std::to_string(loudest) + " against " + std::to_string(halfLoudest));

    // Three samples that are not numbers, then the fixture: the same frames as
    // three zeros then the fixture, so nothing of them stayed in the filters.
    std::vector<double> broken{NAN, INFINITY, -INFINITY};
    std::vector<double> zeros{0, 0, 0};
    broken.insert(broken.end(), signal.begin(), signal.end());
    zeros.insert(zeros.end(), signal.begin(), signal.end());
    check("a NaN or infinity reads as silence, never poisons the filters", sameFrames(framesOf(broken, rate, 512), framesOf(zeros, rate, 512)));
  }

  bool refused = false;
  try {
    FeatureExtractor low(4000);
  } catch (const std::invalid_argument&) {
    refused = true;
  }
  check("a rate under 8 kHz is refused", refused);

  std::printf("\n%s\n", failures ? (std::to_string(failures) + " failed").c_str() : "All passed.");
  return failures ? 1 : 0;
}
