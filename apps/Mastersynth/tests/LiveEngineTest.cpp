// Live pipes through Masterpiece's own voice engine (the overlay's copy):
// a pipe of the live organ sounds at its pitch and level while held, follows
// the voice's ratio, dies away after its release, and a pipe outside the live
// organ still plays its sample. Exit code 0 when every check holds.
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

#include "LiveVoices.h"
#include "VoiceEngine.h"

namespace {

constexpr double kRate = 48000.0;
constexpr int kBlock = 256;
int failures = 0;

void check(bool ok, const char* what, double value) {
  std::printf("%s %s: %.4f\n", ok ? "ok  " : "FAIL", what, value);
  if (!ok) ++failures;
}

// Renders `seconds` and returns the left channel.
std::vector<float> run(mp::VoiceEngine& eng, double seconds) {
  const int frames = static_cast<int>(seconds * kRate);
  std::vector<float> left(static_cast<size_t>(frames)), right(static_cast<size_t>(frames));
  for (int done = 0; done < frames; done += kBlock) {
    const int n = std::min(kBlock, frames - done);
    float* out[2] = {left.data() + done, right.data() + done};
    eng.render(out, 2, n);
  }
  return left;
}

double rms(const std::vector<float>& x, size_t from) {
  double s = 0;
  for (size_t i = from; i < x.size(); ++i) s += static_cast<double>(x[i]) * x[i];
  return std::sqrt(s / static_cast<double>(x.size() - from));
}

// Pitch from upward zero crossings, interpolated.
double pitch(const std::vector<float>& x, size_t from) {
  double first = -1, last = -1;
  int count = 0;
  for (size_t i = from + 1; i < x.size(); ++i)
    if (x[i - 1] < 0.0f && x[i] >= 0.0f) {
      const double t = static_cast<double>(i - 1) + x[i - 1] / (x[i - 1] - x[i]);
      if (first < 0) first = t;
      else ++count;
      last = t;
    }
  return count > 0 ? count * kRate / (last - first) : 0.0;
}

}  // namespace

int main() {
  // The sample every pipe names: silent and short, as the live ranks' files are.
  mp::SampleBuffer silent;
  silent.frames.assign(16, 0.0f);
  silent.numFrames = 16;
  silent.sampleRate = kRate;
  // A recorded pipe: a looped 220 Hz sine.
  mp::SampleBuffer sine;
  sine.numFrames = static_cast<int64_t>(kRate);
  sine.sampleRate = kRate;
  for (int64_t i = 0; i < sine.numFrames; ++i)
    sine.frames.push_back(0.25f * static_cast<float>(std::sin(2.0 * 3.14159265358979323846 * 220.0 * i / kRate)));
  sine.loopStart = 0;
  sine.loopEnd = static_cast<int64_t>(kRate);  // 220 whole cycles

  mp::VoiceEngine eng;
  eng.setSampleProvider([&](mp::Id id) -> const mp::SampleBuffer* { return id == 1 ? &silent : id == 2 ? &sine : nullptr; });
  eng.prepare(kRate, 64, 2, kBlock);

  auto organ = std::make_shared<mastersynth::live::Organ>();
  ms::PipeParams p;
  p.f0 = 440.0f;
  p.harmonics = 8;
  for (int i = 0; i < p.harmonics; ++i) p.hDb[static_cast<size_t>(i)] = -6.0f * static_cast<float>(i);
  p.tau1 = 0.02f;
  p.ovDb = 0.0f;
  p.chiffDb = -90.0f;
  p.windDb = -90.0f;
  p.releaseSeconds = 0.1f;
  organ->pipes[7].params = p;
  mastersynth::live::normalise(*organ);
  mastersynth::live::setOrgan(organ);

  mp::Pipe livePipe, sampledPipe;
  livePipe.pipeId = 7;
  livePipe.midiNote = 69;
  sampledPipe.pipeId = 8;
  sampledPipe.midiNote = 57;
  mp::PipeLayer liveLayer, sampledLayer;
  mp::AttackSample a;
  a.sample.sampleId = 1;
  liveLayer.attacks.push_back(a);
  a.sample.sampleId = 2;
  sampledLayer.attacks.push_back(a);

  // 1. A live pipe held: its pitch and its level.
  mp::VoiceStart st;
  st.pipe = &livePipe;
  st.layer = &liveLayer;
  st.ratio = 1.0;
  st.gain = 1.0f;
  st.joinSpeaking = true;
  check(eng.startVoice(st, 1) >= 0, "live voice started", 1);
  auto held = run(eng, 1.0);
  const size_t half = held.size() / 2;
  check(std::fabs(pitch(held, half) - 440.0) < 0.5, "live pitch Hz", pitch(held, half));
  check(std::fabs(20.0 * std::log10(rms(held, half)) + 20.0) < 1.0, "live level dBFS", 20.0 * std::log10(rms(held, half)));

  // 2. Let go: it dies away and its slot comes free.
  eng.noteOff(1, mp::NoteRelease{});
  auto after = run(eng, 1.5);
  check(rms(after, after.size() / 2) < 1.0e-4, "released rms", rms(after, after.size() / 2));
  check(eng.activeVoiceCount() == 0, "voices left", eng.activeVoiceCount());

  // 3. The voice's ratio (temperament, wind) moves the live pitch.
  st.ratio = std::pow(2.0, 1.0 / 12.0);
  eng.startVoice(st, 2);
  auto raised = run(eng, 1.0);
  check(std::fabs(pitch(raised, raised.size() / 2) - 440.0 * st.ratio) < 0.5, "ratio pitch Hz", pitch(raised, raised.size() / 2));
  eng.noteOff(2, mp::NoteRelease{});
  run(eng, 1.5);

  // 4. A pipe outside the live organ plays its recording.
  mp::VoiceStart ss = st;
  ss.pipe = &sampledPipe;
  ss.layer = &sampledLayer;
  ss.ratio = 1.0;
  eng.startVoice(ss, 3);
  auto rec = run(eng, 1.0);
  check(std::fabs(pitch(rec, rec.size() / 2) - 220.0) < 0.5, "sampled pitch Hz", pitch(rec, rec.size() / 2));
  check(std::fabs(rms(rec, rec.size() / 2) - 0.25 / std::sqrt(2.0)) < 0.01, "sampled rms", rms(rec, rec.size() / 2));

  std::printf("%s\n", failures == 0 ? "all passed" : "FAILED");
  return failures == 0 ? 0 : 1;
}
