// The crossfade into a release (#1411): a definition that gives none swaps
// to the release at once, and a release recorded louder than the held sound
// steps there, a click. The player's minimum length takes the step away, and
// each curve keeps its shape.
#include "MpTest.h"

#include "../src/mp_sampler/VoiceEngine.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace {

constexpr double kRate = 48000.0;
constexpr double kHz = 200.0;
constexpr double kPi = 3.141592653589793;

mp::SampleBuffer tone(int frames, double level, bool loops) {
  mp::SampleBuffer b;
  b.numChannels = 1;
  b.sampleRate = kRate;
  b.numFrames = frames;
  b.frames.resize(static_cast<size_t>(frames));
  for (int i = 0; i < frames; ++i) {
    const double fall = loops ? 1.0 : std::exp(-i / (0.4 * kRate));
    b.frames[static_cast<size_t>(i)] = static_cast<float>(level * fall * std::sin(2.0 * kPi * kHz * i / kRate));
  }
  if (loops) {
    b.loopStart = frames / 2;
    b.loopEnd = frames;  // whole periods: 240 frames each
  }
  return b;
}

struct Result {
  // The largest second difference after the note-off, and what the louder
  // tone's own curve gives: a step shows as a spike far above it.
  double jump = 0.0;
  double steady = 0.0;
  double crossfadeMs = -1.0;
};

Result play(float minMs, mp::VoiceEngine::ReleaseCurve curve) {
  const mp::SampleBuffer attack = tone(48000, 0.3, true);
  const mp::SampleBuffer tail = tone(48000, 0.9, false);  // recorded three times louder
  mp::Pipe pipe;
  pipe.pipeId = 100;
  pipe.midiNote = 55;
  mp::PipeLayer layer;
  layer.layerId = 1;
  mp::AttackSample a;
  a.id = 11;
  a.sample.sampleId = 1;
  a.sample.resolvedPitchHz = kHz;
  layer.attacks.push_back(a);
  mp::ReleaseSample r;
  r.id = 21;
  r.sample.sampleId = 2;
  r.sample.resolvedPitchHz = kHz;
  r.releaseCrossfadeMs = 0.0;  // the definition gives none
  layer.releases.push_back(r);
  pipe.layers.push_back(std::move(layer));
  auto provider = [&](mp::Id id) -> const mp::SampleBuffer* {
    return id == 1 ? &attack : id == 2 ? &tail : nullptr;
  };

  mp::VoiceEngine eng;
  eng.prepare(kRate, 4, 1);
  eng.setSampleProvider(provider);
  eng.setReleaseLogging(true);
  eng.setReleaseCrossfade(minMs, curve);
  mp::VoiceStart start;
  start.pipe = &pipe;
  start.layer = &pipe.layers[0];
  start.velocity = 90;
  start.ratio = 1.0;
  start.gain = 1.0f;
  Result res;
  if (eng.startVoice(start, 7) < 0) return res;
  const int64_t at = 36000 + 60;  // a quarter period past a zero crossing
  std::vector<float> y(static_cast<size_t>(at + 24000), 0.0f);
  auto render = [&](int64_t from, int64_t to) {
    while (from < to) {
      const int n = static_cast<int>(std::min<int64_t>(256, to - from));
      float* out[1] = {y.data() + from};
      eng.render(out, 1, n);
      from += n;
    }
  };
  render(0, at);
  mp::NoteRelease rel;
  rel.velocity = 64;
  eng.noteOff(7, rel);
  std::vector<mp::VoiceEngine::ReleaseEvent> events;
  eng.takeReleaseEvents(events);
  if (!events.empty()) res.crossfadeMs = events.back().crossfadeMs;
  render(at, static_cast<int64_t>(y.size()));
  const double w = 2.0 * kPi * kHz / kRate;
  res.steady = 0.9 * w * w;
  for (int64_t i = at; i < at + 4800; ++i) {
    const auto k = static_cast<size_t>(i);
    res.jump = std::max(res.jump, static_cast<double>(std::fabs(y[k] - 2.0f * y[k - 1] + y[k - 2])));
  }
  return res;
}

}  // namespace

class ReleaseCrossfadeTest final : public mp::test::Test {
public:
  ReleaseCrossfadeTest() : Test("functional.voice.release-crossfade", mp::test::Category::Functional) {}

  void run() override {
    using Curve = mp::VoiceEngine::ReleaseCurve;
    // The curves: each starts on the held sound and ends on the release.
    for (const auto c : {Curve::Linear, Curve::EqualPower, Curve::Exponential}) {
      float in = 0, out = 0;
      mp::VoiceEngine::releaseXfadeGains(static_cast<uint8_t>(c), 0.0f, in, out);
      MP_CHECK(in < 1e-4f && out > 0.9999f, "every curve starts on the held sound");
      mp::VoiceEngine::releaseXfadeGains(static_cast<uint8_t>(c), 1.0f, in, out);
      MP_CHECK(in > 0.9999f && out < 1e-4f, "and ends on the release");
    }
    float in = 0, out = 0;
    mp::VoiceEngine::releaseXfadeGains(static_cast<uint8_t>(Curve::Linear), 0.5f, in, out);
    MP_CHECK(std::fabs(in - 0.5f) < 1e-5f && std::fabs(out - 0.5f) < 1e-5f, "straight: halfway, half each");
    mp::VoiceEngine::releaseXfadeGains(static_cast<uint8_t>(Curve::EqualPower), 0.5f, in, out);
    MP_CHECK(std::fabs(in * in + out * out - 1.0f) < 1e-4f, "equal power: the power stays whole");
    mp::VoiceEngine::releaseXfadeGains(static_cast<uint8_t>(Curve::Exponential), 0.2f, in, out);
    MP_CHECK(out < 0.4f && std::fabs(in + out - 1.0f) < 1e-5f, "exponential: the held sound mostly gone a fifth of the way in");

    // A release with no crossfade steps; a 50 ms minimum takes the step away.
    const Result sharp = play(0.0f, Curve::Linear);
    const Result soft = play(50.0f, Curve::Linear);
    MP_CHECK(sharp.crossfadeMs == 0.0 && soft.crossfadeMs == 50.0,
             "the release takes the longer of the organ's and the player's: " + std::to_string(soft.crossfadeMs) + " ms");
    MP_CHECK(sharp.jump > 20.0 * sharp.steady,
             "at once, a step: " + std::to_string(sharp.jump) + " against " + std::to_string(sharp.steady) + " of the tone itself");
    MP_CHECK(soft.jump < 2.0 * soft.steady,
             "over 50 ms, no step: " + std::to_string(soft.jump) + " against " + std::to_string(soft.steady) + " of the tone itself");
    for (const auto c : {Curve::EqualPower, Curve::Exponential}) {
      const Result r = play(50.0f, c);
      MP_CHECK(r.jump < 2.0 * r.steady, "no step with the other curves either: " + std::to_string(r.jump));
    }
  }
};
static ReleaseCrossfadeTest g_releaseCrossfade;
