// See JamFeatures.h. Each function names its counterpart in
// `core/audiofeatures.js`; keep the arithmetic in the same order as there, so
// the two agree to a rounding.

#include "JamFeatures.h"

#include <algorithm>
#include <stdexcept>

namespace wormhole::jam {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kSqrtHalf = 0.70710678118654752440;

// `meanSquareDb`: a mean square as dBFS, the floor for silence.
double meanSquareDb(double ms) {
  return ms > 0 ? std::max(kFeatureFloorDb, 10 * std::log10(ms)) : kFeatureFloorDb;
}

// JavaScript's Math.round for the non-negative values used here: half up.
long roundHalfUp(double v) { return static_cast<long>(std::floor(v + 0.5)); }

}  // namespace

std::uint8_t dbByte(double db) {
  const double held = std::min(0.0, std::max(kFeatureFloorDb, std::isfinite(db) ? db : kFeatureFloorDb));
  return static_cast<std::uint8_t>(roundHalfUp(((held - kFeatureFloorDb) / -kFeatureFloorDb) * 255));
}

double byteDb(int byte) {
  return kFeatureFloorDb + (std::min(255, std::max(0, byte)) / 255.0) * -kFeatureFloorDb;
}

int frameSamples(double rate) { return static_cast<int>(roundHalfUp(rate * kFeatureFrame)); }

Biquad bandFilter(const FeatureBand& band, double rate) {
  const bool pass = band.kind == BandKind::bandpass;
  const double f0 = pass ? std::sqrt(band.lo * band.hi) : band.hz;
  const double q = pass ? f0 / (band.hi - band.lo) : kSqrtHalf;
  const double w0 = (2 * kPi * f0) / rate;
  const double cos = std::cos(w0);
  const double alpha = std::sin(w0) / (2 * q);
  const double a0 = 1 + alpha;
  double b[3];
  if (band.kind == BandKind::lowpass) {
    b[0] = (1 - cos) / 2, b[1] = 1 - cos, b[2] = (1 - cos) / 2;
  } else if (band.kind == BandKind::highpass) {
    b[0] = (1 + cos) / 2, b[1] = -(1 + cos), b[2] = (1 + cos) / 2;
  } else {
    b[0] = alpha, b[1] = 0, b[2] = -alpha;
  }
  return {b[0] / a0, b[1] / a0, b[2] / a0, (-2 * cos) / a0, (1 - alpha) / a0};
}

FeatureExtractor::FeatureExtractor(double rate)
    : rate_(rate),
      size_(0),
      gap_(static_cast<int>(roundHalfUp(kOnsetGap / kFeatureFrame))),
      sinceHit_(0) {
  if (!std::isfinite(rate) || rate < 8000) throw std::invalid_argument("features: a rate of 8000 Hz or more");
  size_ = frameSamples(rate);
  sinceHit_ = gap_;
  for (int i = 0; i < kBandCount; ++i) filters_[i].c = bandFilter(kFeatureBands[i], rate);
  before_.fill(kFeatureFloorDb);
}

bool FeatureExtractor::step(double x) {
  sum_ += x * x;
  for (int i = 0; i < kBandCount; ++i) {
    Filter& f = filters_[i];
    const double y = f.c.b0 * x + f.z1;
    f.z1 = f.c.b1 * x - f.c.a1 * y + f.z2;
    f.z2 = f.c.b2 * x - f.c.a2 * y;
    sums_[i] += y * y;
  }
  filled_ += 1;
  if (filled_ != size_) return false;
  close();
  return true;
}

void FeatureExtractor::close() {
  const double levelDb = meanSquareDb(sum_ / size_);
  std::array<double, kBandCount> bandDb{};
  double rise = 0;
  for (int i = 0; i < kBandCount; ++i) {
    bandDb[i] = meanSquareDb(sums_[i] / size_);
    rise += std::max(0.0, bandDb[i] - before_[i]);
  }
  before_ = bandDb;
  sinceHit_ += 1;
  std::uint8_t onset = 0;
  if (rise >= kOnsetRiseDb && levelDb >= kOnsetGateDb && sinceHit_ >= gap_) {
    onset = static_cast<std::uint8_t>(std::max(1L, roundHalfUp(std::min(1.0, rise / kOnsetFullDb) * 255)));
    sinceHit_ = 0;
  }
  filled_ = 0;
  sum_ = 0;
  sums_.fill(0);
  last_.level = dbByte(levelDb);
  for (int i = 0; i < kBandCount; ++i) last_.bands[i] = dbByte(bandDb[i]);
  last_.onset = onset;
}

}  // namespace wormhole::jam
