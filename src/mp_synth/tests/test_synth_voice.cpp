// The synthetic pipe by itself, and as the voice engine plays it.
#include "MpTest.h"

#if defined(MP_SYNTH)

#include "mp_sampler/VoiceEngine.h"
#include "mp_synth/StopTypes.h"
#include "mp_synth/SynthSource.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace mp;
using namespace mp::synth;
using mp::test::Category;

namespace {

struct Case : mp::test::Test {
  std::function<void()> body;
  Case(const char* name, Category c, std::function<void()> fn) : Test(name, c), body(std::move(fn)) {}
  void run() override { body(); }
};

double rmsOf(const std::vector<float>& x, size_t from, size_t to) {
  double s = 0.0;
  for (size_t i = from; i < to; ++i) s += static_cast<double>(x[i]) * x[i];
  return std::sqrt(s / static_cast<double>(to - from));
}

// The level of one frequency in x.
double toneOf(const std::vector<float>& x, size_t from, size_t to, double hz, double rate) {
  double re = 0.0, im = 0.0;
  const double w = 6.283185307179586 * hz / rate;
  for (size_t i = from; i < to; ++i) {
    // A Hann window, so neighbours stay out.
    const double t = static_cast<double>(i - from) / static_cast<double>(to - from);
    const double h = 1.0 - std::cos(6.283185307179586 * t);
    re += h * x[i] * std::cos(w * static_cast<double>(i));
    im += h * x[i] * std::sin(w * static_cast<double>(i));
  }
  return 2.0 * std::sqrt(re * re + im * im) / static_cast<double>(to - from);
}

std::string at(const std::string& type, double feet, int key) {
  return type + " " + std::to_string(feet) + "' key " + std::to_string(key);
}

// An organ of one rank for the engine: a stop's pipes from MIDI 36 up.
struct OneRank {
  mp::Rank rank;
  SynthSource source;
  explicit OneRank(const std::string& type, double feet = 8.0, int keys = 61) {
    rank.rankId = 7;
    rank.generated = true;
    VoicedRank voiced;
    voiced.firstPipe = 5000;
    for (int k = 0; k < keys; ++k) {
      mp::Pipe p;
      p.pipeId = 5000 + k;
      p.midiNote = 36 + k;
      p.basePitch64ftHarmonicNum = harmonicOf(feet);
      PipeLayer layer;
      layer.generated = true;
      layer.attacks.emplace_back();
      layer.attacks.back().sample.resolvedPitchHz = 440.0 * std::exp2((p.midiNote - 69) / 12.0) * 8.0 / feet;
      p.layers.push_back(layer);
      rank.pipes.push_back(p);
      VoicedPipe v;
      float level = 0.0f;
      MP_CHECK(StopTypes::get().pipe(type, feet, p.midiNote, "", {}, v.params, level), "the type is known: " + type);
      v.gain = 0.1f / PipeVoice::sustainRms(v.params, 48000.0);
      voiced.pipes.push_back(v);
    }
    source.setRanks({voiced});
  }
  VoiceStart start(int key) const {
    VoiceStart s;
    s.pipe = &rank.pipes[static_cast<size_t>(key - 36)];
    s.layer = &s.pipe->layers[0];
    s.attackIndex = 0;
    return s;
  }
};

struct Out {
  std::vector<float> l, r;
  float* ch[2];
  explicit Out(int n) : l(static_cast<size_t>(n), 0.0f), r(static_cast<size_t>(n), 0.0f) {
    ch[0] = l.data();
    ch[1] = r.data();
  }
};

void playBlocks(VoiceEngine& e, Out& out, int from, int frames, int block) {
  for (int done = 0; done < frames; done += block) {
    float* ch[2] = {out.l.data() + from + done, out.r.data() + from + done};
    e.render(ch, 2, std::min(block, frames - done));
  }
}

const Case sums{"functional.synth.harmonics-agree", Category::Functional, [] {
  // Every kind of processor sums the harmonics to the same sound as sines do.
  const double step = 65.4 / 48000.0, phase = 0.3712;
  float re[16], im[16], from[kMaxHarmonics], to[kMaxHarmonics], c8[kMaxHarmonics];
  for (int j = 0; j < 16; ++j) {
    re[j] = static_cast<float>(std::cos(6.283185307179586 * step * j));
    im[j] = static_cast<float>(std::sin(6.283185307179586 * step * j));
  }
  for (int k = 0; k < kMaxHarmonics; ++k) {
    from[k] = 0.02f * static_cast<float>(k % 5);
    to[k] = k % 3 == 0 ? from[k] : 0.01f * static_cast<float>((k + 2) % 7);
    c8[k] = static_cast<float>(2.0 * std::cos(8.0 * 6.283185307179586 * step * (k + 1)));
  }
  for (int isa : {0, 1, 2}) {
    std::array<float, 64> out{};
    addHarmonics(out.data(), from, to, c8, kMaxHarmonics, phase, re, im, isa);
    double worst = 0.0;
    for (int j = 0; j < 64; ++j) {
      double want = 0.0;
      for (int k = 0; k < kMaxHarmonics; ++k)
        want += (from[k] + (to[k] - from[k]) * j / 64.0) * std::sin(6.283185307179586 * (k + 1) * (phase + step * j));
      worst = std::max(worst, std::fabs(want - out[static_cast<size_t>(j)]));
    }
    MP_CHECK(worst < 2.0e-4, "instructions " + std::to_string(isa) + " are " + std::to_string(worst) + " off");
  }
}};

const Case everyPipe{"functional.synth.every-pipe-speaks", Category::Functional, [] {
  const auto& types = StopTypes::get();
  MP_CHECK(types.names().size() > 60, "the stop types are there: " + std::to_string(types.names().size()));
  WindNoise wind;
  wind.prepare(48000.0);
  PipeVoice v;
  v.prepare(48000.0, &wind);
  std::vector<float> x(48000);
  int n = 0;
  for (const auto& type : types.names())
    for (const double feet : {32.0, 16.0, 8.0, 2.0 + 2.0 / 3.0, 2.0, 0.5})
      for (const int key : {36, 60, 84, 96}) {
        // Nothing sounds above hearing.
        if (440.0 * std::exp2((key - 69) / 12.0) * 8.0 / feet > 16000.0) continue;
        PipeParams p;
        float level = 0.0f;
        MP_CHECK(types.pipe(type, feet, key, "french-symphonic", {}, p, level), at(type, feet, key) + " is known");
        const float rms = PipeVoice::sustainRms(p, 48000.0);
        MP_CHECK(rms > 0.0f, at(type, feet, key) + " has a level");
        v.start(p, 0.1f / rms, static_cast<uint32_t>(++n));
        v.render(x.data(), 48000);
        const double db = 20.0 * std::log10(rmsOf(x, 36000, 48000) + 1e-12);
        MP_CHECK(db > -24.0 && db < -17.0, at(type, feet, key) + " settles at " + std::to_string(db) + " dB, not -20");
        float peak = 0.0f;
        for (float f : x) peak = std::max(peak, std::fabs(f));
        MP_CHECK(peak < 1.0f, at(type, feet, key) + " stays under full scale: " + std::to_string(peak));
        v.release();
        int left = 0;
        while (v.render(x.data(), 4800) && left < 100) ++left;
        MP_CHECK(left < 100, at(type, feet, key) + " dies away");
      }
}};

const Case blocks{"functional.synth.any-block-size", Category::Functional, [] {
  // The same sound whatever block the device asks for.
  PipeParams p;
  float level = 0.0f;
  StopTypes::get().pipe("Principal", 8.0, 60, "", {}, p, level);
  WindNoise wind;
  wind.prepare(48000.0);
  std::vector<float> a(24000), b(24000);
  PipeVoice v;
  v.prepare(48000.0, &wind);
  v.start(p, 0.1f, 9);
  v.render(a.data(), 24000);
  v.start(p, 0.1f, 9);
  for (int done = 0, i = 0; done < 24000; ++i) {
    const int n = std::min(24000 - done, 1 + (i * 37) % 200);
    v.render(b.data() + done, n);
    done += n;
  }
  MP_CHECK(a == b, "blocks of any size give the same frames");
}};

const Case inEngine{"functional.synth.in-the-engine", Category::Functional, [] {
  OneRank organ("Principal");
  VoiceEngine e;
  e.setPipeSource(&organ.source);
  e.prepare(48000.0, 64, 2, 512);
  Out out(48000 * 3);
  MP_CHECK(e.startVoice(organ.start(69), 1) >= 0, "the pipe starts");
  playBlocks(e, out, 0, 48000, 512);
  const double rms = 20.0 * std::log10(rmsOf(out.l, 24000, 48000));
  MP_CHECK(std::fabs(rms + 20.0) < 2.0, "it sounds at its level: " + std::to_string(rms) + " dB");
  const double tone = toneOf(out.l, 24000, 48000, 440.0, 48000.0);
  MP_CHECK(tone > 0.02, "at its own pitch: " + std::to_string(tone));
  MP_CHECK(organ.source.sounding() == 1, "one synthetic pipe sounds");
  e.noteOff(1, NoteRelease{});
  playBlocks(e, out, 48000, 96000, 512);
  MP_CHECK(rmsOf(out.l, 120000, 144000) == 0.0, "it is silent after its release");
  MP_CHECK(e.activeVoiceCount() == 0 && organ.source.sounding() == 0, "and its voices are free again");

  // An octave higher asked of the engine is an octave higher heard.
  auto s = organ.start(57);
  s.ratio = 2.0;
  Out up(48000);
  e.startVoice(s, 2);
  playBlocks(e, up, 0, 48000, 512);
  MP_CHECK(toneOf(up.l, 24000, 48000, 440.0, 48000.0) > 5.0 * toneOf(up.l, 24000, 48000, 220.0, 48000.0),
           "the engine's pitch reaches the pipe");
  e.reset();
  MP_CHECK(organ.source.sounding() == 0, "a reset ends every synthetic pipe");

  // Without a source such a pipe is silent, and nothing falls over.
  e.setPipeSource(nullptr);
  MP_CHECK(e.startVoice(organ.start(69), 3) < 0, "no source, no voice");
}};

const Case editor{"functional.synth.revoice-while-held", Category::Functional, [] {
  OneRank organ("Principal");
  VoiceEngine e;
  e.setPipeSource(&organ.source);
  e.prepare(48000.0, 64, 2, 512);
  Out out(96000);
  e.startVoice(organ.start(60), 1);
  playBlocks(e, out, 0, 48000, 512);
  // The same pipes 12 dB down.
  VoicedRank softer;
  softer.firstPipe = 5000;
  for (int k = 0; k < 61; ++k) {
    VoicedPipe v;
    float level = 0.0f;
    StopTypes::get().pipe("Principal", 8.0, 36 + k, "", {}, v.params, level);
    v.gain = 0.025f / PipeVoice::sustainRms(v.params, 48000.0);
    softer.pipes.push_back(v);
  }
  organ.source.revoice({softer});
  playBlocks(e, out, 48000, 48000, 512);
  const double change = 20.0 * std::log10(rmsOf(out.l, 72000, 96000) / rmsOf(out.l, 24000, 48000));
  MP_CHECK(std::fabs(change + 12.0) < 1.0, "the held key is heard " + std::to_string(change) + " dB softer");
  // No click on the way: the largest step stays that of the sound itself.
  double step = 0.0, usual = 0.0;
  for (size_t i = 24001; i < 47000; ++i) usual = std::max(usual, static_cast<double>(std::fabs(out.l[i] - out.l[i - 1])));
  for (size_t i = 47900; i < 50000; ++i) step = std::max(step, static_cast<double>(std::fabs(out.l[i] - out.l[i - 1])));
  MP_CHECK(step < 1.2 * usual, "no click: " + std::to_string(step) + " against " + std::to_string(usual));
}};

const Case speed{"perf.synth.voices", Category::Perf, [] {
  WindNoise wind;
  wind.prepare(48000.0);
  float x[64];
  for (const char* type : {"Bourdon", "Principal", "Trompette", "Fourniture"})
    for (const int key : {36, 60, 84}) {
      PipeParams p;
      float level = 0.0f;
      StopTypes::get().pipe(type, 8.0, key, "", {}, p, level);
      std::vector<PipeVoice> v(64);
      for (size_t i = 0; i < v.size(); ++i) {
        v[i].prepare(48000.0, &wind);
        v[i].start(p, 0.1f, static_cast<uint32_t>(i + 1));
      }
      const int blocks = 750;  // one second
      double sum = 0.0;
      for (int b = 0; b < blocks; ++b)
        for (auto& one : v) one.render(x, 64);
      const auto t = mp::test::measure([&] {
        for (int b = 0; b < blocks; ++b)
          for (auto& one : v) {
            one.render(x, 64);
            sum += x[0];
          }
      });
      std::printf("    %-10s key %d: %5.0f voices at 48 kHz fill one core%s\n", type, key, 64.0 / t.wallSeconds,
                  sum == 1.0 ? "!" : "");
    }
}};

}  // namespace

#endif
