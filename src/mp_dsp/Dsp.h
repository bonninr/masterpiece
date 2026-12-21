// Full DSP (ADR-005): wind solver + tremulant + enclosure + voicing.
//
// DSP always ships. It is disabled two ways, neither of which is "absent":
//   - config time: MP_ENABLE_DSP=OFF drops the whole path for slow machines,
//   - run time:    EngineSwitch (simpleWavOnly / enableWindModel / ... ) takes
//                  the fast path per feature, per organ, while the engine runs.
// Every kernel below must honour the runtime switches in its own hot path.
//
// JUCE (ADR-012): the filters are JUCE's, not hand-rolled. The enclosure is a
// pair of juce::dsp::IIR shelf biquads, one per channel, whose coefficients
// move with the swell shoe — placed once per block from the block's end
// position, so a sweep is a series of short shelves rather than a
// per-sample coefficient recalculation. Hot kernels vectorise through
// juce::dsp; the tremulant reads a juce::dsp::LookupTableTransform rather
// than calling std::sin per sample. Because this TU includes juce_dsp,
// mp_dsp is built and tested in the full CMake build (RunPod / CI), not in
// the JUCE-free WSL fast loop, which now covers mp_core / mp_sampler /
// mp_control only.
//
#pragma once
#include "../mp_core/OrganModel.h"

#include <atomic>
#include <cmath>
#include <vector>

#include <juce_dsp/juce_dsp.h>

namespace mp::dsp {

// The wind solver moved to mp_control/WindSolver.h. It turned out to be
// control-rate state rather than an audio process — it advances pressures once
// a block and never touches a sample — so it belongs where the JUCE-free fast
// loop can test it.

class TremulantLfo {
public:
  void prepare(const juce::dsp::ProcessSpec& spec);
  void reset(double sampleRate); // convenience wrapper over prepare()

  // The band-limited sine table below; a recorded waveform's shape is read at
  // this LFO's phase by the processor (#805). Rate morphs
  // engaged<->disengaged; depth envelopes in and out over the start/stop %
  // ramps.
  float nextSample(const Tremulant& t, bool engaged, const EngineSwitch& sw);
  // `frames` calls of nextSample at once, answering what the last would
  // have: the same phase and ramps frame by frame, the sine only at the end.
  float advance(const Tremulant& t, bool engaged, const EngineSwitch& sw, int frames);
  // Jump straight to the steady state for `engaged` (registration recall, or
  // starting a render with the tremulant already drawn).
  void snapTo(const Tremulant& t, bool engaged);
  // The player's own rate while drawn (D#1780), 0 for the file's. The rate
  // glides there, and the slower one of a tremulant dying away keeps its
  // proportion to it.
  void setPlayerRate(double hz) { playerHz_ = hz > 0.0 ? hz : 0.0; }

  float currentDepth() const { return depthEnv_.getCurrentValue() * depthMul_; }
  // The slow drift of the rate and the depth the set states (#806), moved on
  // once a block before the block's samples. A tremulant without one never
  // calls it, and its multipliers stay at exactly 1.
  void drift(const Tremulant& t, int numFrames);
  double currentRateHz() const { return rateHz_.getCurrentValue(); }
  // Where in its cycle the LFO is, one cycle per unit: what a recorded
  // waveform's shape is read at (#805).
  double phase01() const { return phase_ * (1.0 / 6.283185307179586); }

private:
  static float depthRampSeconds(double percent);
  // The ramps re-armed when the request or the file's ramp settings change.
  void rearm(const Tremulant& t, bool engaged);
  double targetHz(const Tremulant& t, bool engaged) const {
    if (playerHz_ <= 0.0) return engaged ? t.engagedHz : t.disengagedHz;
    return engaged || t.engagedHz <= 0.0 ? playerHz_ : playerHz_ * t.disengagedHz / t.engagedHz;
  }
  // The phase moved on a frame at `hz`.
  void step(double hz) {
    phase_ += kTwoPi * hz / sampleRate_;
    if (phase_ >= kTwoPi) phase_ -= kTwoPi * std::floor(phase_ / kTwoPi);
  }
  static constexpr double kTwoPi = juce::MathConstants<double>::twoPi;

  double sampleRate_ = 48000.0;
  double phase_ = 0.0; // radians, wrapped to [0, 2pi)
  juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> rateHz_{6.0};
  juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> depthEnv_{0.0f};
  double lastStartPercent_ = -1.0, lastStopPercent_ = -1.0;
  bool lastEngaged_ = false;
  double playerHz_ = 0.0, lastPlayerHz_ = 0.0;
  RandomWalkState rateWalk_, depthWalk_;
  bool walksStarted_ = false;
  double rateMul_ = 1.0;
  float depthMul_ = 1.0f;
};

// Swell-shade filter. A shelf whose corner morphs geometrically and whose
// level moves linearly in dB between the enclosure's closed and open
// settings, driven by a smoothed shutter position so there is no zipper
// noise. The shelf is the format's own model: loudest at one frequency and
// quieter towards another, the difference fading to nothing as the shades
// open.
class EnclosureFilter {
public:
  void prepare(const juce::dsp::ProcessSpec& spec);
  void reset(double sampleRate); // convenience wrapper over prepare()

  // shutter01: 0 = fully closed, 1 = fully open.
  float process(float x, const Enclosure& e, double shutter01, const EngineSwitch& sw);
  // Block form — this is the path the audio graph should call. Processes in
  // place; honours the same runtime switches as process().
  void processBlock(juce::dsp::AudioBlock<float> block, const Enclosure& e,
                    double shutter01, const EngineSwitch& sw);
  // One block of a box that several outputs play through: lead() moves the
  // shutter, the shelf and the level once, on the first output's filter, and
  // follow() applies them to each output's own signal. An output that was
  // silent while the shoe moved is right at its next note.
  void lead(const Enclosure& e, double shutter01, int numSamples);
  void follow(const EnclosureFilter& leader, juce::dsp::AudioBlock<float> block);
  // Jump the smoother without a ramp (used when recalling a registration).
  void snapTo(double shutter01);

  // Tests only: the skip of settings that did not change off, to compare the
  // output with and without it.
  static void setSkipsForTest(bool on) { skipSwitch().store(on, std::memory_order_relaxed); }

  // The shelf's corner, in hertz, at the shutter's current position.
  double cutoffHz() const { return cutoffHz_; }
  // The level the shades let through now, as a gain: where the last block
  // left it.
  float level() const { return gain_.getCurrentValue(); }

private:
  // Where one end of the shoe's travel puts the shelf, and which way round
  // the shelf faces.
  struct Shelf {
    double octaves = 0.0; // the corner, on the octave scale
    bool lowPass = false; // the format's low-pass: the treble is dulled
  };
  static Shelf keyOf(double maxHz, double minHz);

  // Recompute the corner, depth and gain from the smoothed shutter. Cheap
  // enough to run once per block; the filter itself interpolates within the
  // block.
  void updateFor(const Enclosure& e);

  static std::atomic<bool>& skipSwitch() {
    static std::atomic<bool> on{true};
    return on;
  }
  std::vector<juce::dsp::IIR::Filter<float>> shelf_;
  juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smoothShutter_{1.0};
  juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> gain_{1.0f};
  double sampleRate_ = 48000.0;
  double cutoffHz_ = 0.0;
  double shelfHz_ = 0.0;
  double shelfDb_ = -1.0;
  bool shelfLowPass_ = false;
  // What updateFor() last worked from: with the same figures again it would
  // set the same corner, the same gain target and no new shelf.
  struct Key {
    double s = 0.0, sampleRate = 0.0;
    double closedMaxHz = 0.0, closedMinHz = 0.0, closedShelfDb = 0.0;
    double openMaxHz = 0.0, openMinHz = 0.0, closedAttnDb = 0.0, openAttnDb = 0.0;
    bool linearAmplitude = false;
    bool operator==(const Key& o) const {
      return s == o.s && sampleRate == o.sampleRate && closedMaxHz == o.closedMaxHz &&
             closedMinHz == o.closedMinHz && closedShelfDb == o.closedShelfDb && openMaxHz == o.openMaxHz &&
             openMinHz == o.openMinHz && closedAttnDb == o.closedAttnDb && openAttnDb == o.openAttnDb &&
             linearAmplitude == o.linearAmplitude;
    }
  };
  Key lastKey_;
  bool lastKeyValid_ = false;
  // lead(): this block's level, sample by sample while it moves, and how
  // many shelves were made, so a follower copies only a new one.
  std::vector<float> ramp_;
  bool ramping_ = false;
  float still_ = 1.0f;
  // kOwnShelf: processBlock() made its own, so the next follow() copies.
  static constexpr unsigned kOwnShelf = ~0u;
  unsigned shelfMade_ = 0, shelfTaken_ = 0;
};

} // namespace mp::dsp
