#include "Dsp.h"

#include <algorithm>
#include <cmath>

namespace mp::dsp {
namespace {

// Shared band-limited sine table for every tremulant LFO. Built once; reading
// it is a lerp instead of a std::sin call per sample per tremulant.
const juce::dsp::LookupTableTransform<float>& sineTable() {
  static const juce::dsp::LookupTableTransform<float> table(
      [](float x) { return std::sin(x); }, 0.0f,
      juce::MathConstants<float>::twoPi, 2048);
  return table;
}

// Shutter inertia: how long the shades take to follow the shoe. Slow enough to
// kill zipper noise, fast enough that the swell still feels immediate.
constexpr double kShutterRampSeconds = 0.05;
// Tremulant rate glide when the stop is drawn or cancelled.
constexpr double kRateRampSeconds = 0.25;

double clamp01(double v) { return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v); }

} // namespace

// ------------------------------------------------------------ tremulant

// How long the tremulant takes to reach full depth, from the ODF's start/stop
// rate percentages. Hauptwerk states them as a RATE — a bigger percentage
// means the tremulant arrives sooner — so this is an inverse, not a scale.
// 100% is as fast as a tremulant plausibly starts; the floor keeps a file that
// says 0 from asking for an instantaneous jump, which clicks.
float TremulantLfo::depthRampSeconds(double percent) {
  constexpr double kFastest = 0.05; // seconds, at 100%
  constexpr double kSlowest = 1.0;  // seconds, at nothing at all
  const double p = std::clamp(percent, 0.0, 100.0) / 100.0;
  return static_cast<float>(kSlowest + (kFastest - kSlowest) * p);
}

void TremulantLfo::prepare(const juce::dsp::ProcessSpec& spec) {
  sampleRate_ = spec.sampleRate > 0.0 ? spec.sampleRate : 48000.0;
  phase_ = 0.0;
  rateHz_.reset(sampleRate_, kRateRampSeconds);
  rateHz_.setCurrentAndTargetValue(6.0);
  depthEnv_.reset(sampleRate_, 0.03);
  depthEnv_.setCurrentAndTargetValue(0.0f);
  lastStartPercent_ = lastStopPercent_ = -1.0;
  lastEngaged_ = false;
  walksStarted_ = false;
  rateMul_ = 1.0;
  depthMul_ = 1.0f;
  sineTable(); // build the shared table off the audio thread
}

void TremulantLfo::reset(double sampleRate) {
  prepare({sampleRate, 512u, 1u});
}

void TremulantLfo::snapTo(const Tremulant& t, bool engaged) {
  rateHz_.setCurrentAndTargetValue(targetHz(t, engaged));
  lastPlayerHz_ = playerHz_;
  depthEnv_.setCurrentAndTargetValue(engaged ? 1.0f : 0.0f);
  lastEngaged_ = engaged;
}

void TremulantLfo::drift(const Tremulant& t, int numFrames) {
  if (!walksStarted_) {
    const auto id = static_cast<uint64_t>(t.tremulantId);
    rateWalk_.start(t.rateRandom, id * 2u);
    depthWalk_.start(t.depthRandom, id * 2u + 1u);
    walksStarted_ = true;
  }
  const double dt = static_cast<double>(std::max(0, numFrames)) / sampleRate_;
  rateMul_ = rateWalk_.step(dt);
  depthMul_ = static_cast<float>(depthWalk_.step(dt));
}

void TremulantLfo::rearm(const Tremulant& t, bool engaged) {
  // Re-arm the ramps only when the request or the file's ramp settings change;
  // SmoothedValue does the per-sample work.
  if (engaged != lastEngaged_ || t.startPercent != lastStartPercent_ ||
      t.stopPercent != lastStopPercent_) {
    rateHz_.setTargetValue(targetHz(t, engaged));
    lastPlayerHz_ = playerHz_;
    depthEnv_.reset(sampleRate_,
                    depthRampSeconds(engaged ? t.startPercent : t.stopPercent));
    depthEnv_.setTargetValue(engaged ? 1.0f : 0.0f);
    lastEngaged_ = engaged;
    lastStartPercent_ = t.startPercent;
    lastStopPercent_ = t.stopPercent;
  } else if (playerHz_ != lastPlayerHz_) {
    rateHz_.setTargetValue(targetHz(t, engaged));
    lastPlayerHz_ = playerHz_;
  }
}

float TremulantLfo::nextSample(const Tremulant& t, bool engaged,
                               const EngineSwitch& sw) {
  if (sw.simpleWavOnly || !sw.enableTremulant) return 0.0f;
  rearm(t, engaged);

  // A rate of zero or a nonsense rate from a malformed ODF must not spin the
  // phase accumulator out of range; clamp to something an organ can produce.
  const double hz = std::clamp(rateHz_.getNextValue() * rateMul_, 0.0, 40.0);
  const float depth = std::clamp(depthEnv_.getNextValue(), 0.0f, 1.0f);

  step(hz);

  return depth * depthMul_ * sineTable()(static_cast<float>(phase_));
}

float TremulantLfo::advance(const Tremulant& t, bool engaged, const EngineSwitch& sw,
                            int frames) {
  if (sw.simpleWavOnly || !sw.enableTremulant || frames <= 0) return 0.0f;
  rearm(t, engaged);

  // The rate at rest, the usual case: the same step every frame, worked out
  // once. Gliding, it moves a frame at a time as in nextSample.
  if (rateHz_.isSmoothing()) {
    for (int f = 0; f < frames; ++f) step(std::clamp(rateHz_.getNextValue() * rateMul_, 0.0, 40.0));
  } else {
    const double hz = std::clamp(rateHz_.getTargetValue() * rateMul_, 0.0, 40.0);
    const double inc = kTwoPi * hz / sampleRate_;
    for (int f = 0; f < frames; ++f) {
      phase_ += inc;
      if (phase_ >= kTwoPi) phase_ -= kTwoPi * std::floor(phase_ / kTwoPi);
    }
  }
  float depth = depthEnv_.getTargetValue();
  if (depthEnv_.isSmoothing())
    for (int f = 0; f < frames; ++f) depth = depthEnv_.getNextValue();
  depth = std::clamp(depth, 0.0f, 1.0f);

  return depth * depthMul_ * sineTable()(static_cast<float>(phase_));
}

// ----------------------------------------------------------- enclosure

void EnclosureFilter::prepare(const juce::dsp::ProcessSpec& spec) {
  sampleRate_ = spec.sampleRate > 0.0 ? spec.sampleRate : 48000.0;
  // One biquad per channel: a shelf holds state, and two channels sharing it
  // would leak one into the other.
  const size_t channels = std::max<size_t>(2, spec.numChannels);
  shelf_.resize(channels);
  for (auto& f : shelf_) {
    // Each its own biquad's worth of coefficients, made here so the audio
    // thread only ever writes into them.
    f.coefficients = new juce::dsp::IIR::Coefficients<float>(1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f);
    f.prepare(spec);
    f.reset();
  }
  smoothShutter_.reset(sampleRate_, kShutterRampSeconds);
  smoothShutter_.setCurrentAndTargetValue(1.0);
  gain_.reset(sampleRate_, kShutterRampSeconds);
  gain_.setCurrentAndTargetValue(1.0f);
  cutoffHz_ = 0.0;
  shelfDb_ = -1.0;   // forces the first updateFor to place the filter
  lastKeyValid_ = false;
  shelfLowPass_ = false;
  ramp_.assign(std::max<size_t>(512, spec.maximumBlockSize), 1.0f);
  shelfMade_ = shelfTaken_ = 0;
}

void EnclosureFilter::reset(double sampleRate) {
  prepare({sampleRate, 512u, 1u});
}

void EnclosureFilter::snapTo(double shutter01) {
  smoothShutter_.setCurrentAndTargetValue(clamp01(shutter01));
}

EnclosureFilter::Shelf EnclosureFilter::keyOf(double maxHz, double minHz) {
  // Guard the logs — a malformed ODF can carry a zero or negative frequency —
  // and keep both ends inside hearing, where the format's figures live.
  const double hi = std::clamp(maxHz > 0.0 ? maxHz : kOpenEnclosureHz, 20.0, 20000.0);
  const double lo = std::clamp(minHz > 0.0 ? minHz : hi, 20.0, 20000.0);
  // A MinFreqHz above MaxFreqHz is the format's low-pass: the loudest point
  // is the lower one and the response falls towards the higher. Below it,
  // a high-pass. The two frequencies span the shelf's transition, so its
  // corner sits between them on the octave scale, where they are stated.
  return Shelf{0.5 * (std::log2(hi) + std::log2(lo)), lo > hi};
}

void EnclosureFilter::updateFor(const Enclosure& e) {
  const double s = clamp01(smoothShutter_.getCurrentValue());

  // The same figures as the last block: the corner, the gain target and the
  // shelf's test would all come out as they did, so none is worked out again.
  const bool caching = skipSwitch().load(std::memory_order_relaxed);
  const Key key{s,
                sampleRate_,
                e.closedMaxHz,
                e.closedMinHz,
                e.closedShelfDb,
                e.openMaxHz,
                e.openMinHz,
                e.closedAttnDb,
                e.openAttnDb,
                e.linearAmplitude};
  if (caching && lastKeyValid_ && key == lastKey_) return;
  lastKey_ = key;
  lastKeyValid_ = true;

  // The shelf's corner moves geometrically between the closed and open
  // figures: shades are heard in octaves, not hertz, so a linear sweep would
  // spend most of its travel doing nothing audible. The shape is the closed
  // end's: a box that dulls the treble closed does not go the other way part
  // way open.
  const Shelf closed = keyOf(e.closedMaxHz, e.closedMinHz);
  const Shelf open = keyOf(e.openMaxHz, e.openMinHz);
  const double octaves = closed.octaves + s * (open.octaves - closed.octaves);
  cutoffHz_ = std::clamp(std::exp2(octaves), 20.0, sampleRate_ * 0.45);

  // Gain interpolates linearly in dB — that is how the attenuations are
  // specified, and it is what the ear tracks. A GrandOrgue box interpolates
  // its amplitude instead, and its sets are voiced to that (#774).
  if (e.linearAmplitude) {
    const double closed = juce::Decibels::decibelsToGain(e.closedAttnDb, -100.0);
    const double open = juce::Decibels::decibelsToGain(e.openAttnDb, -100.0);
    gain_.setTargetValue(static_cast<float>(closed + s * (open - closed)));
  } else {
    const double db = e.closedAttnDb + s * (e.openAttnDb - e.closedAttnDb);
    gain_.setTargetValue(juce::Decibels::decibelsToGain(static_cast<float>(db), -100.0f));
  }

  // The shelf's depth, from the set's own figure, shallower as the shades
  // open and gone when open: the shape the format describes, and an open box
  // filtering nothing (#205).
  const double depthDb = std::max(0.0, e.closedShelfDb) * (1.0 - s);

  // Rebuilt only when something moved: four biquads a block cost nothing,
  // but a player holding the shoe still is the common case.
  if (std::abs(depthDb - shelfDb_) < 0.01 && closed.lowPass == shelfLowPass_ &&
      std::abs(cutoffHz_ - shelfHz_) < 1.0)
    return;
  shelfDb_ = depthDb;
  shelfLowPass_ = closed.lowPass;
  shelfHz_ = cutoffHz_;

  const float depthGain =
      juce::Decibels::decibelsToGain(static_cast<float>(-depthDb), -100.0f);
  const auto hz = static_cast<float>(cutoffHz_);
  const auto q = static_cast<float>(juce::MathConstants<double>::sqrt2 / 2.0);
  // A shelf that cuts the treble is JUCE's high shelf — it passes the lows
  // and takes the highs down — and the format's high-pass is its low shelf.
  // Written into the coefficients prepare() made: this runs on the audio
  // thread whenever the shoe moves, and a new set each time would allocate.
  using Shelves = juce::dsp::IIR::ArrayCoefficients<float>;
  const auto c = shelfLowPass_ ? Shelves::makeHighShelf(sampleRate_, hz, q, depthGain)
                               : Shelves::makeLowShelf(sampleRate_, hz, q, depthGain);
  for (auto& f : shelf_) *f.coefficients = c;
  ++shelfMade_;
}

void EnclosureFilter::lead(const Enclosure& e, double shutter01, int numSamples) {
  numSamples = std::min(numSamples, static_cast<int>(ramp_.size()));
  smoothShutter_.setTargetValue(clamp01(shutter01));
  smoothShutter_.skip(numSamples);
  updateFor(e);
  shelfTaken_ = shelfMade_;
  ramping_ = gain_.isSmoothing();
  if (ramping_)
    for (int i = 0; i < numSamples; ++i) ramp_[static_cast<size_t>(i)] = gain_.getNextValue();
  still_ = gain_.getTargetValue();
}

void EnclosureFilter::follow(const EnclosureFilter& leader, juce::dsp::AudioBlock<float> block) {
  if (this != &leader && shelfTaken_ != leader.shelfMade_) {
    for (size_t i = 0; i < std::min(shelf_.size(), leader.shelf_.size()); ++i)
      *shelf_[i].coefficients = *leader.shelf_[i].coefficients;
    shelfTaken_ = leader.shelfMade_;
  }
  const int n = std::min(static_cast<int>(block.getNumSamples()), static_cast<int>(leader.ramp_.size()));
  for (size_t ch = 0; ch < block.getNumChannels(); ++ch) {
    if (ch < shelf_.size()) {
      auto one = block.getSingleChannelBlock(ch);
      shelf_[ch].process(juce::dsp::ProcessContextReplacing<float>(one));
    }
    if (leader.ramping_)
      juce::FloatVectorOperations::multiply(block.getChannelPointer(ch), leader.ramp_.data(), n);
    else if (leader.still_ != 1.0f)
      juce::FloatVectorOperations::multiply(block.getChannelPointer(ch), leader.still_, n);
  }
  for (auto& f : shelf_) f.snapToZero();
}

float EnclosureFilter::process(float x, const Enclosure& e, double shutter01,
                               const EngineSwitch& sw) {
  if (sw.simpleWavOnly || !sw.enableEnclosure) return x;

  smoothShutter_.setTargetValue(clamp01(shutter01));
  smoothShutter_.getNextValue();
  updateFor(e);
  return shelf_[0].processSample(x) * gain_.getNextValue();
}

void EnclosureFilter::processBlock(juce::dsp::AudioBlock<float> block,
                                   const Enclosure& e, double shutter01,
                                   const EngineSwitch& sw) {
  if (sw.simpleWavOnly || !sw.enableEnclosure) return;

  const auto numSamples = static_cast<int>(block.getNumSamples());
  if (numSamples <= 0) return;

  // Advance the shutter smoother across the block and set the filter from the
  // block's end position: the biquad and the gain smoother each interpolate
  // within the block, so per-sample coefficient recalculation buys nothing.
  smoothShutter_.setTargetValue(clamp01(shutter01));
  smoothShutter_.skip(numSamples);
  updateFor(e);
  shelfTaken_ = kOwnShelf;

  const auto numCh = block.getNumChannels();
  // Channels beyond those prepared take the level alone: the audio thread
  // never allocates, and prepare() sizes the shelves for every output.
  const size_t filtered = std::min(numCh, shelf_.size());
  // Each channel's shelf over the whole block, then the level: the biquad's
  // state stays in registers for the block, where a sample at a time across
  // the channels stored and reloaded it every sample. The same arithmetic
  // in the same order, the result the same to the bit.
  for (size_t ch = 0; ch < filtered; ++ch) {
    auto one = block.getSingleChannelBlock(ch);
    shelf_[ch].process(juce::dsp::ProcessContextReplacing<float>(one));
  }
  if (!gain_.isSmoothing()) {
    // A level at rest: one multiply a sample, none at unity.
    const float g = gain_.getTargetValue();
    if (g != 1.0f)
      for (size_t ch = 0; ch < numCh; ++ch)
        juce::FloatVectorOperations::multiply(block.getChannelPointer(ch), g, numSamples);
  } else {
    constexpr int kChunk = 256;
    float gains[kChunk];
    for (int from = 0; from < numSamples; from += kChunk) {
      const int n = std::min(kChunk, numSamples - from);
      for (int i = 0; i < n; ++i) gains[i] = gain_.getNextValue();
      for (size_t ch = 0; ch < numCh; ++ch)
        juce::FloatVectorOperations::multiply(block.getChannelPointer(ch) + from, gains, n);
    }
  }
  for (auto& f : shelf_) f.snapToZero();
}


} // namespace mp::dsp
