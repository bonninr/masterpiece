// The church the synthetic stops stand in, and the level and the church heard in
// the organ's own samples.
#include "MpTest.h"

#if defined(MP_SYNTH)

#include "SynthTestOrgan.h"

#include "mp_audio/MasterpieceProcessor.h"
#include "mp_control/PedalCoupling.h"
#include "mp_control/Registration.h"
#include "mp_sampler/VoiceEngine.h"
#include "mp_synth/OrganEar.h"
#include "mp_synth/StopTypes.h"
#include "mp_synth/SynthExtension.h"
#include "mp_synth/SynthSource.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <map>
#include <random>
#include <set>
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

double db(double power) { return 10.0 * std::log10(std::max(1e-14, power)); }

double powerOf(const std::vector<float>& x, size_t from, size_t to) {
  double s = 0.0;
  for (size_t i = from; i < to; ++i) s += static_cast<double>(x[i]) * x[i];
  return s / static_cast<double>(to - from);
}

// The time to fall 60 dB, from the level between two moments.
double fallTime(const std::vector<float>& x, double rate, double from, double to) {
  const auto w = static_cast<size_t>(0.15 * rate);
  const auto a = static_cast<size_t>(from * rate), b = static_cast<size_t>(to * rate);
  return -60.0 * (to - from) / (db(powerOf(x, b, b + w)) - db(powerOf(x, a, a + w)));
}

const Case response{"functional.synth.room-response", Category::Functional, [] {
  for (const auto& [seconds, kRate] : {std::pair{1.0, 48000.0}, std::pair{3.0, 48000.0}, std::pair{7.0, 48000.0}, std::pair{1.0, 44100.0}, std::pair{1.0, 96000.0}}) {
    const RoomResponse r = RoomResponse::make(seconds, kRate);
    MP_CHECK(r.left.size() == r.right.size() && static_cast<double>(r.left.size()) > seconds * kRate, "a room holds its whole fall");
    // The middle of the keyboard, 250 Hz to 1 kHz: heard through tones, whose
    // powers in the room average to that of the room.
    double power = 0.0, together = 0.0, right = 0.0;
    constexpr int kTones = 160;
    for (int t = 0; t < kTones; ++t) {
      const double w = 6.283185307179586 * (300.0 + 4.0 * t + 0.37 * (t % 7)) / kRate;
      // One rotating pointer instead of a sine a frame.
      const double cr = std::cos(w), ci = std::sin(w);
      double c = 1.0, s = 0.0, lr = 0.0, li = 0.0, rr = 0.0, ri = 0.0;
      for (size_t i = 0; i < r.left.size(); ++i) {
        lr += c * r.left[i];
        li += s * r.left[i];
        rr += c * r.right[i];
        ri += s * r.right[i];
        const double n = c * cr - s * ci;
        s = s * cr + c * ci;
        c = n;
      }
      power += (lr * lr + li * li) / kTones;
      right += (rr * rr + ri * ri) / kTones;
      together += (lr * rr + li * ri) / kTones;
    }
    MP_CHECK(std::fabs(db(power)) < 1.5 && std::fabs(db(right)) < 1.5,
             "a tone comes out of a room of " + std::to_string(seconds) + " s as loud as it went in: " + std::to_string(db(power)) + ", " +
                 std::to_string(db(right)) + " dB");
    MP_CHECK(std::fabs(together) < 0.35 * std::sqrt(power * right), "its two sides have little in common");
    // Low and middle bands carry most of the noise's fall late on; the high
    // ones are gone.
    const double time = fallTime(r.left, kRate, 0.25 * seconds, 0.75 * seconds);
    MP_CHECK(time > 0.75 * seconds && time < 1.25 * seconds, "it falls 60 dB in " + std::to_string(time) + " s, asked " + std::to_string(seconds));
  }
}};

// A tone given two sides, once its last echo is in: hz in whole tens.
struct Sides {
  double power = 0.0, likeness = 0.0, louder = 0.0;  // left over right, dB
};
Sides sidesOf(Widener& wide, double hz, double rate, float likeness) {
  wide.reset();
  const int lead = static_cast<int>(Widener::kSeconds * rate) + 64, held = static_cast<int>(rate / 10.0);
  std::vector<float> m(static_cast<size_t>(lead + held)), d(m.size(), 0.0f);
  for (size_t i = 0; i < m.size(); ++i) m[i] = static_cast<float>(std::sin(6.283185307179586 * hz * static_cast<double>(i) / rate));
  wide.play(m.data(), d.data(), static_cast<int>(m.size()), likeness);
  double ll = 0.0, rr = 0.0, lr = 0.0;
  for (size_t i = static_cast<size_t>(lead); i < m.size(); ++i) {
    const double l = m[i] + d[i], r = m[i] - d[i];
    ll += l * l;
    rr += r * r;
    lr += l * r;
  }
  // Of a tone's own power, 1/2, on each side.
  return {(ll + rr) / held, 2.0 * lr / (ll + rr), db(ll) - db(rr)};
}

const Case sides{"functional.synth.two-sides", Category::Functional, [] {
  for (const double rate : {44100.0, 48000.0, 96000.0}) {
    Widener wide;
    wide.prepare(rate);
    for (const float likeness : {1.0f, 0.5f, 0.1f}) {
      sidesOf(wide, 100, rate, likeness);  // the block that takes it up
      const std::string where = std::to_string(static_cast<int>(rate)) + " Hz, likeness " + std::to_string(likeness) + ": ";
      double mean = 0.0, worst = 0.0;
      std::vector<double> louder;
      for (int hz = 250; hz < 8000; hz += 70) {
        const Sides s = sidesOf(wide, hz, rate, likeness);
        worst = std::max(worst, std::fabs(db(s.power)));
        mean += s.likeness;
        louder.push_back(std::fabs(s.louder));
      }
      mean /= static_cast<double>(louder.size());
      std::nth_element(louder.begin(), louder.begin() + static_cast<std::ptrdiff_t>(louder.size() / 2), louder.end());
      const double middle = louder[louder.size() / 2];
      MP_CHECK(worst < 0.02, where + "every tone is as loud as it was, to " + std::to_string(worst) + " dB");
      MP_CHECK(std::fabs(mean - likeness) < 0.1, where + "the sides have " + std::to_string(mean) + " in common");
      // Recorded pipes: 3.7 to 5.7 dB.
      MP_CHECK(likeness == 1.0f ? middle < 1e-3 : middle > 3.0 && middle < 7.0, where + "a harmonic is " + std::to_string(middle) + " dB louder on one side");
      for (const int hz : {20, 30, 40, 60})
        MP_CHECK(sidesOf(wide, hz, rate, likeness).likeness > 0.8,
                 where + "the bass is in the middle: " + std::to_string(sidesOf(wide, hz, rate, likeness).likeness) + " at " + std::to_string(hz));
    }
  }
  Widener wide;
  wide.prepare(48000.0);
  // It begins at once, on both sides.
  std::vector<float> m(64, 0.0f), d(64, 0.0f);
  m[0] = 1.0f;
  wide.play(m.data(), d.data(), 64, 0.1f);
  MP_CHECK(std::fabs(m[0] + d[0]) > 0.3f && std::fabs(m[0] - d[0]) > 0.3f, "nothing comes late: " + std::to_string(m[0] + d[0]) + ", " + std::to_string(m[0] - d[0]));
  // And is the same in blocks of any length.
  std::mt19937 rng(3);
  std::vector<float> noise(20000), long1(noise), longSide(noise.size(), 0.0f), side(noise.size(), 0.0f);
  for (float& x : noise) x = static_cast<float>(rng()) / 4294967296.0f - 0.5f;
  long1 = noise;
  wide.reset();
  for (int at = 0; at < 20000; at += 500) wide.play(long1.data() + at, longSide.data() + at, 500, 0.1f);
  wide.reset();
  for (int at = 0; at < 20000; at += 37) wide.play(noise.data() + at, side.data() + at, std::min(37, 20000 - at), 0.1f);
  MP_CHECK(noise == long1 && side == longSide, "short blocks give what long ones do");
}};

// A Principal 8 for the engine, with a share of church.
struct Pipes {
  mp::Rank rank;
  SynthSource source;
  VoicedRank voiced;
  Pipes(float share, double seconds, float width = 0.8f) {
    rank.rankId = 7;
    rank.generated = true;
    voiced.firstPipe = 5000;
    for (int k = 0; k < 61; ++k) {
      mp::Pipe p;
      p.pipeId = 5000 + k;
      p.midiNote = 36 + k;
      p.basePitch64ftHarmonicNum = 8;
      PipeLayer layer;
      layer.generated = true;
      layer.attacks.emplace_back();
      layer.attacks.back().sample.resolvedPitchHz = 440.0 * std::exp2((p.midiNote - 69) / 12.0);
      p.layers.push_back(layer);
      rank.pipes.push_back(p);
      VoicedPipe v;
      float level = 0.0f;
      StopTypes::get().pipe("Principal", 8.0, p.midiNote, "", {}, v.params, level);
      v.gain = 0.05f / PipeVoice::sustainRms(v.params, 48000.0);
      v.reverb = share;
      voiced.pipes.push_back(v);
    }
    source.setReverbSeconds(seconds);
    source.setWidth(width);
    source.setRanks({voiced});
  }
  void setShare(float share) {
    for (auto& v : voiced.pipes) v.reverb = share;
    source.revoice({voiced});
  }
  VoiceStart start(int key) const {
    VoiceStart s;
    s.pipe = &rank.pipes[static_cast<size_t>(key - 36)];
    s.layer = &s.pipe->layers[0];
    s.attackIndex = 0;
    return s;
  }
};

struct Take {
  std::vector<float> l, r;
};
void play(VoiceEngine& e, Take& t, int frames, int block) {
  size_t at = t.l.size();
  t.l.resize(at + static_cast<size_t>(frames), 0.0f);
  t.r.resize(at + static_cast<size_t>(frames), 0.0f);
  for (int done = 0; done < frames; done += block) {
    float* ch[2] = {t.l.data() + at + static_cast<size_t>(done), t.r.data() + at + static_cast<size_t>(done)};
    e.render(ch, 2, std::min(block, frames - done));
  }
}
// The largest difference of two takes, as a part of the first one's peak.
double apart(const std::vector<float>& a, const std::vector<float>& b, size_t to = 1u << 30, size_t shift = 0) {
  double most = 1e-9, worst = 0.0;
  for (size_t i = 0; i + shift < b.size() && i < std::min(to, a.size()); ++i) {
    most = std::max(most, static_cast<double>(std::fabs(a[i])));
    worst = std::max(worst, static_cast<double>(std::fabs(a[i] - b[i + shift])));
  }
  return worst / most;
}

struct Playing {
  int block = 512, threads = 1, after = 48000;
  int late = 0;        // frames into its block each pipe starts
  float bright = 0.0f; // the voicing's treble for each pipe
};
// Three seconds of a chord, and what follows it.
Take chord(float share, double seconds, const Playing& how, int* left = nullptr) {
  Pipes organ(share, seconds);
  VoiceEngine e;
  e.setPipeSource(&organ.source);
  e.prepare(48000.0, 256, 2, 1024);
  if (how.threads > 1) e.setRenderThreads(how.threads, 4);
  Take t;
  uint64_t note = 1;
  for (int key = 48; key < 78; key += 1) {
    VoiceStart s = organ.start(key);
    s.startOffset = how.late;
    s.pipeBrightDb = how.bright;
    e.startVoice(s, note++);
  }
  play(e, t, 48000 * 3, how.block);
  for (uint64_t n = 1; n < note; ++n) e.noteOff(n, NoteRelease{});
  play(e, t, how.after, how.block);
  if (left != nullptr) *left = e.activeVoiceCount() + organ.source.sounding();
  return t;
}

const Case inEngine{"functional.synth.room", Category::Functional, [] {
  constexpr double kSeconds = 1.5;
  int left = 0;
  const Take dry = chord(0.0f, kSeconds, {512, 1, 96000});
  const Take wet = chord(0.5f, kSeconds, {512, 1, 48000 * 6}, &left);
  MP_CHECK(left == 0, "every voice is free once its pipe is silent: " + std::to_string(left) + " left");
  const double held = db(powerOf(wet.l, 96000, 144000) + powerOf(wet.r, 96000, 144000)),
               dryHeld = db(powerOf(dry.l, 96000, 144000) + powerOf(dry.r, 96000, 144000));
  MP_CHECK(std::fabs(held - dryHeld) < 2.0, "a chord is as loud with the church as without: " + std::to_string(held - dryHeld) + " dB");
  const double stopped = db(powerOf(dry.l, 144000 + 48000, 144000 + 96000)) - db(powerOf(dry.l, 96000, 144000));
  MP_CHECK(stopped < -80.0, "without it the pipes stop: " + std::to_string(stopped) + " dB");
  const std::vector<float> tail(wet.l.begin() + 144000, wet.l.end());
  const double time = fallTime(tail, 48000.0, 0.3, 1.0);
  MP_CHECK(std::fabs(time - kSeconds) < 0.35, "with it they ring on, 60 dB in " + std::to_string(time) + " s");
  MP_CHECK(powerOf(tail, tail.size() - 48000, tail.size()) == 0.0, "and end");

  // The same whatever the length of a block and the number of threads.
  const Take small = chord(0.5f, kSeconds, {128});
  const Take many = chord(0.5f, kSeconds, {512, 4}), again = chord(0.5f, kSeconds, {512, 4});
  MP_CHECK(apart(wet.l, small.l) < 1e-3, "short blocks play what long ones do: " + std::to_string(apart(wet.l, small.l)));
  MP_CHECK(apart(wet.l, many.l) < 1e-5 && apart(wet.r, many.r) < 1e-5, "four threads play what one does: " + std::to_string(apart(wet.l, many.l)));
  MP_CHECK(many.l == again.l && many.r == again.r, "and to the last bit what they played before");

  // Struck in the middle of a block, each pipe and its room begin there.
  const Take late = chord(0.5f, kSeconds, {512, 1, 48000, 256});
  MP_CHECK(apart(wet.l, late.l, 140000, 256) < 1e-3, "a key struck in the middle of a block plays the same, that much later: " + std::to_string(apart(wet.l, late.l, 140000, 256)));
  double before = 0.0;
  for (size_t i = 0; i < 256; ++i) before = std::max(before, static_cast<double>(std::fabs(late.l[i])));
  MP_CHECK(before == 0.0, "nothing is heard before the key");
  // A pipe with a treble of its own is rendered in pieces: its room is whole.
  const Take level = chord(0.5f, kSeconds, {512, 1, 48000, 0, 0.001f});
  MP_CHECK(apart(wet.l, level.l) < 2e-3, "a treble voiced by a hair changes nothing: " + std::to_string(apart(wet.l, level.l)));
}};

const Case wide{"functional.synth.room-width", Category::Functional, [] {
  // A held chord: what its sides have in common, and how loud it is.
  const auto take = [](float width, int channels, float share = 0.0f) {
    Pipes organ(share, 1.0, width);
    VoiceEngine e;
    e.setPipeSource(&organ.source);
    e.prepare(48000.0, 256, 2, 512);
    uint64_t note = 1;
    for (int key = 48; key < 78; key += 2) e.startVoice(organ.start(key), note++);
    Take t;
    t.l.assign(96000, 0.0f);
    t.r.assign(96000, 0.0f);
    for (int at = 0; at + 512 <= 96000; at += 512) {
      float* out[2] = {t.l.data() + at, t.r.data() + at};
      e.render(out, channels, 512);
    }
    return t;
  };
  const auto likeness = [](const Take& t) {
    double lr = 0.0;
    for (size_t i = 48000; i < 95000; ++i) lr += static_cast<double>(t.l[i]) * t.r[i];
    return lr / 47000.0 / std::sqrt(powerOf(t.l, 48000, 95000) * powerOf(t.r, 48000, 95000));
  };
  const auto power = [](const Take& t) { return powerOf(t.l, 48000, 95000) + powerOf(t.r, 48000, 95000); };
  const Take narrow = take(0.0f, 2), half = take(0.5f, 2), full = take(1.0f, 2), one = take(1.0f, 1);
  MP_CHECK(narrow.l == narrow.r && power(narrow) > 0.0, "with no width a chord is in the middle");
  MP_CHECK(std::fabs(likeness(half) - 0.525) < 0.15 && std::fabs(likeness(full)) < 0.25,
           "the sides have " + std::to_string(likeness(half)) + " in common at half the width and " + std::to_string(likeness(full)) + " at all of it");
  MP_CHECK(std::fabs(db(power(half)) - db(power(narrow))) < 0.1 && std::fabs(db(power(full)) - db(power(narrow))) < 0.1,
           "it is as loud at any width: " + std::to_string(db(power(half)) - db(power(narrow))) + ", " + std::to_string(db(power(full)) - db(power(narrow))) + " dB");
  MP_CHECK(powerOf(one.l, 0, 95000) == powerOf(narrow.l, 0, 95000), "on one output the width changes nothing");
  // The church goes with the pipes: nine tenths of these are church.
  const Take mono = take(0.0f, 2, 0.9f), between = take(0.5f, 2, 0.9f), around = take(1.0f, 2, 0.9f);
  MP_CHECK(mono.l == mono.r, "with no width the church is in the middle too");
  MP_CHECK(std::fabs(likeness(between) - 0.525) < 0.2 && std::fabs(likeness(around)) < 0.25,
           "its sides have " + std::to_string(likeness(between)) + " and " + std::to_string(likeness(around)) + " in common");
  MP_CHECK(std::fabs(db(power(around)) - db(power(mono))) < 1.5, "at the same level: " + std::to_string(db(power(around)) - db(power(mono))) + " dB");

  // The slider moved under a held chord.
  Pipes organ(0.2f, 1.0, 0.2f);
  VoiceEngine e;
  e.setPipeSource(&organ.source);
  e.prepare(48000.0, 256, 2, 512);
  Take t;
  for (int key = 48; key < 72; key += 4) e.startVoice(organ.start(key), static_cast<uint64_t>(key));
  play(e, t, 96000, 512);
  const auto steepest = [&t](size_t from, size_t to) {
    double most = 0.0;
    for (size_t i = from; i < to; ++i) most = std::max(most, static_cast<double>(std::fabs(t.l[i] - t.l[i - 1])));
    return most;
  };
  organ.source.setWidth(0.9f);
  play(e, t, 96000, 512);
  const double usual = std::max(steepest(48000, 95000), steepest(130000, 190000)), step = steepest(96000, 100000);
  MP_CHECK(step < 1.5 * usual, "it moves with no click: " + std::to_string(step) + " against " + std::to_string(usual));
}};

const Case voicing{"functional.synth.room-voicing", Category::Functional, [] {
  // What the engine filters and measures of a recorded pipe it does of a
  // synthetic one, in a church or without.
  struct Figures {
    double low = 0.0, all = 0.0, high = 0.0;  // the power below 100 Hz, all of it, and above 5 kHz
    double peak = 0.0, metered = 0.0;
  };
  const auto take = [](int key, float share, float bassDb, float brightDb, float chest, bool meter) {
    Pipes organ(share, 1.0, 0.0f);
    VoiceEngine e;
    e.setPipeSource(&organ.source);
    e.prepare(48000.0, 256, 2, 512);
    VoiceEngine::WindMod wind;
    wind.ampMul = chest;
    e.setWindMods(&wind, 1);
    e.setWindBrightness(1.5f);
    if (meter) e.setMetering(0, 1);
    VoiceStart s = organ.start(key);
    s.windIndex = 0;
    s.pipeBassDb = bassDb;
    s.pipeBrightDb = brightDb;
    e.startVoice(s, 1);
    Take t;
    Figures f;
    for (int k = 0; k < 188; ++k) {
      play(e, t, 512, 512);
      e.takeMeterPeaks([&](int, int, float peak) { if (k >= 94) f.metered = std::max(f.metered, static_cast<double>(peak)); });
    }
    double lp = 0.0, hp[4] = {};
    for (size_t i = 48128; i < t.l.size(); ++i) {
      const double x = t.l[i];
      lp += 0.0130 * (x - lp);
      double top = x;
      for (double& h : hp) {
        h += 0.4800 * (top - h);
        top -= h;
      }
      f.low += lp * lp;
      f.high += top * top;
      f.all += x * x;
      f.peak = std::max(f.peak, std::fabs(x));
    }
    return f;
  };
  for (const float share : {0.0f, 0.5f}) {
    const std::string where = share == 0.0f ? "without a church: " : "in a church: ";
    const Figures own = take(72, share, 0.0f, 0.0f, 1.0f, false);
    const double bass = db(take(36, share, -12.0f, 0.0f, 1.0f, false).low / take(36, share, 0.0f, 0.0f, 1.0f, false).low);
    const double bright = db(take(72, share, 0.0f, 12.0f, 1.0f, false).high / own.high);
    MP_CHECK(bass < -8.0 && bass > -13.0, where + "a bass voiced 12 dB down is " + std::to_string(bass) + " dB");
    MP_CHECK(bright > 5.0 && bright < 13.0, where + "a treble voiced 12 dB up is " + std::to_string(bright) + " dB");
    const Figures weak = take(72, share, 0.0f, 0.0f, 0.8f, false);
    const double duller = db(weak.high / weak.all) - db(own.high / own.all);
    MP_CHECK(duller < -1.0, where + "a chest short of wind takes " + std::to_string(duller) + " dB off the upper harmonics");
    const Figures measured = take(72, share, 0.0f, 0.0f, 1.0f, true);
    MP_CHECK(std::fabs(measured.all / own.all - 1.0) < 1e-3, where + "the meters change nothing");
    if (share == 0.0f) MP_CHECK(std::fabs(measured.metered / measured.peak - 1.0) < 0.05, "they show the pipe's own peak: " + std::to_string(measured.metered) + ", " + std::to_string(measured.peak));
    else MP_CHECK(measured.metered > 0.0, "they show the pipe in the church too");
  }
}};

const Case tremulant{"functional.synth.tremulant-blocks", Category::Functional, [] {
  // Under a tremulant, long blocks play what short ones do. Its swing goes from
  // one end to the other in 2048 frames and back in the next.
  const auto shaken = [](int block, float depth) {
    Pipes organ(0.3f, 1.0, 0.5f);
    VoiceEngine e;
    e.setPipeSource(&organ.source);
    e.prepare(48000.0, 256, 2, 2048);
    VoiceStart s = organ.start(60);
    s.tremIndex = 0;
    s.tremAmpDepth = depth;
    s.tremPitchDepth = 0.5 * depth;
    e.startVoice(s, 1);
    Take t;
    for (int at = 0; at < 40 * 2048; at += block) {
      const double way = (at / 2048) % 2 == 0 ? 1.0 : -1.0, step = way / 1024.0;
      VoiceEngine::TremMod mod;
      mod.pitchStart = -way + step * (at % 2048);
      mod.pitchStep = step;
      mod.ampStart = static_cast<float>(mod.pitchStart);
      mod.ampStep = static_cast<float>(step);
      e.setTremMods(&mod, 1);
      play(e, t, block, block);
    }
    return t;
  };
  const Take fine = shaken(128, 0.4f), still = shaken(128, 0.0f);
  MP_CHECK(apart(fine.l, still.l) > 0.1, "the tremulant is heard: " + std::to_string(apart(fine.l, still.l)));
  for (const int block : {256, 512, 1024, 2048}) {
    const Take t = shaken(block, 0.4f);
    const double off = std::max(apart(fine.l, t.l), apart(fine.r, t.r));
    MP_CHECK(off < 0.02, "blocks of " + std::to_string(block) + " frames follow it: " + std::to_string(off));
  }
}};

const Case buses{"functional.synth.room-buses", Category::Functional, [] {
  constexpr int kFrames = 256;
  // One pipe in a swell box on the first outputs, one outside it on the
  // second: four buses, each with what is its own.
  const auto take = [](bool together, int only) {
    Pipes organ(0.5f, 1.0);
    VoiceEngine e;
    e.setPipeSource(&organ.source);
    e.prepare(48000.0, 64, 2, kFrames);
    e.setBusCount(4);
    VoiceStart a = organ.start(60), b = organ.start(67);
    a.busIndex = 0;
    a.mixBus = 0;
    b.busIndex = 1;
    b.mixBus = 1;
    if (only != 1) e.startVoice(a, 1);
    if (only != 0) e.startVoice(b, 2);
    std::vector<std::vector<float>> bus(4);
    size_t rings[4] = {0, 0, 0, 0};
    for (int n = 0; n < 900; ++n) {
      if (n == 300) {
        e.noteOff(1, NoteRelease{});
        e.noteOff(2, NoteRelease{});
      }
      std::vector<std::vector<float>> planes(8, std::vector<float>(kFrames, 0.0f));
      std::vector<std::array<float*, 2>> outs;
      for (int k = 0; k < 4; ++k) outs.push_back({planes[static_cast<size_t>(2 * k)].data(), planes[static_cast<size_t>(2 * k + 1)].data()});
      std::vector<float* const*> each;
      for (auto& o : outs) each.push_back(o.data());
      if (together) {
        e.beginBlock(kFrames);
        e.renderBuses(each.data(), 4, 2, kFrames, -1, 2);
        for (int k = 0; k < 4; ++k)
          if (n > 400 && e.voicesListed(k) > 0) ++rings[k];
      } else {
        e.beginBlock(kFrames);
        for (int k = 0; k < 4; ++k) e.render(each[static_cast<size_t>(k)], 2, kFrames, k % 2, k / 2);
      }
      for (size_t k = 0; k < 4; ++k) bus[k].insert(bus[k].end(), planes[2 * k].begin(), planes[2 * k].end());
    }
    if (together) MP_CHECK(only != -1 || (rings[0] > 20 && rings[3] > 20 && rings[1] == 0 && rings[2] == 0), "a bus counts as sounding while its room rings");
    return bus;
  };
  const auto all = take(true, -1), one = take(false, -1), first = take(true, 0), second = take(true, 1);
  const auto power = [](const std::vector<float>& x) { return powerOf(x, 0, x.size()); };
  MP_CHECK(power(all[1]) == 0.0 && power(all[2]) == 0.0, "nothing on the buses with no pipe");
  MP_CHECK(all[0] == first[0] && all[3] == second[3], "each pipe's room is on its own bus, and holds that pipe alone");
  MP_CHECK(apart(all[0], one[0]) < 1e-6 && apart(all[3], one[3]) < 1e-6, "rendered one after the other they are the same");
  // 100 blocks after the keys the pipes are gone and the rooms are not.
  MP_CHECK(powerOf(all[0], 400 * kFrames, 420 * kFrames) > 0.0 && powerOf(all[3], 400 * kFrames, 420 * kFrames) > 0.0, "both ring on");

  // More buses than there are rooms: each pipe is still heard in one.
  Pipes organ(0.5f, 1.0);
  VoiceEngine e;
  e.setPipeSource(&organ.source);
  e.prepare(48000.0, 64, 2, kFrames);
  e.setBusCount(12);
  for (int k = 0; k < 12; ++k) {
    VoiceStart s = organ.start(60 + k);
    s.busIndex = k;
    e.startVoice(s, static_cast<uint64_t>(k + 1));
  }
  std::vector<float> l(kFrames), r(kFrames);
  int rooms = 0;
  for (int n = 0; n < 50; ++n) {
    float* out[2] = {l.data(), r.data()};
    e.render(out, 2, kFrames);
  }
  for (int k = 0; k < organ.source.rooms(); ++k) rooms += organ.source.roomBus(k) >= 0 ? 1 : 0;
  MP_CHECK(rooms == SynthSource::kRooms, "every room is taken, and no more: " + std::to_string(rooms));
  std::vector<std::vector<float>> planes(24, std::vector<float>(kFrames, 0.0f));
  std::vector<std::array<float*, 2>> outs;
  for (size_t k = 0; k < 12; ++k) outs.push_back({planes[2 * k].data(), planes[2 * k + 1].data()});
  std::vector<float* const*> each;
  for (auto& o : outs) each.push_back(o.data());
  e.beginBlock(kFrames);
  e.renderBuses(each.data(), 12, 2, kFrames);
  int wide = 0, middle = 0;
  for (size_t k = 0; k < 12; ++k) {
    MP_CHECK(powerOf(planes[2 * k], 0, kFrames) > 0.0, "each pipe is on its own bus");
    (planes[2 * k] == planes[2 * k + 1] ? middle : wide) += 1;
  }
  MP_CHECK(wide >= SynthSource::kRooms && middle > 0, "one with no room of its own is in the middle: " + std::to_string(wide) + " wide, " + std::to_string(middle) + " not");
}};

const Case changes{"functional.synth.room-changes", Category::Functional, [] {
  // The church is changed under a held chord: no click, and the new one rings.
  Pipes organ(0.5f, 1.0);
  VoiceEngine e;
  e.setPipeSource(&organ.source);
  e.prepare(48000.0, 256, 2, 512);
  Take t;
  e.startVoice(organ.start(60), 1);
  play(e, t, 96000, 512);
  organ.source.setReverbSeconds(3.0);
  play(e, t, 144000, 512);
  double step = 0.0, usual = 0.0;
  for (size_t i = 60001; i < 95000; ++i) usual = std::max(usual, static_cast<double>(std::fabs(t.l[i] - t.l[i - 1])));
  for (size_t i = 95500; i < 102000; ++i) step = std::max(step, static_cast<double>(std::fabs(t.l[i] - t.l[i - 1])));
  MP_CHECK(step < 2.0 * usual, "no click: " + std::to_string(step) + " against " + std::to_string(usual));
  e.noteOff(1, NoteRelease{});
  const size_t off = t.l.size();
  play(e, t, 48000 * 3, 512);
  const std::vector<float> tail(t.l.begin() + static_cast<std::ptrdiff_t>(off), t.l.end());
  const double time = fallTime(tail, 48000.0, 0.4, 2.0);
  MP_CHECK(time > 2.2 && time < 3.8, "the new church rings: " + std::to_string(time) + " s");
  // Everything stopped at once is silence, and a pipe starts from silence.
  e.startVoice(organ.start(60), 2);
  play(e, t, 48000, 512);
  e.reset();
  const size_t cut = t.l.size();
  play(e, t, 24000, 512);
  MP_CHECK(powerOf(t.l, cut, t.l.size()) == 0.0, "a reset stops the church");
  // Changed many times over, with and without anything sounding.
  for (int i = 0; i < 12; ++i) {
    organ.source.setReverbSeconds(0.5 + 0.25 * i);
    if (i % 3 == 0) e.startVoice(organ.start(60 + i), static_cast<uint64_t>(10 + i));
    play(e, t, 4096, 512);
  }
  MP_CHECK(powerOf(t.l, t.l.size() - 4096, t.l.size()) > 0.0, "it still plays");
  // More or less of the church under a held chord comes in without a step.
  usual = step = 0.0;
  play(e, t, 48000, 512);
  for (size_t i = t.l.size() - 24000; i < t.l.size(); ++i) usual = std::max(usual, static_cast<double>(std::fabs(t.l[i] - t.l[i - 1])));
  const size_t from = t.l.size();
  organ.setShare(0.05f);
  play(e, t, 4096, 512);
  for (size_t i = from; i < t.l.size(); ++i) step = std::max(step, static_cast<double>(std::fabs(t.l[i] - t.l[i - 1])));
  MP_CHECK(step < 2.0 * usual, "a share changed while it sounds is heard with no click: " + std::to_string(step) + " against " + std::to_string(usual));
}};

const Case falls{"functional.synth.room-heard", Category::Functional, [] {
  // Levels every 20 ms: a pipe that stops, and a church behind it.
  const auto levels = [](double share, double seconds, int count, double noise) {
    std::vector<float> out;
    for (int i = 0; i < count; ++i) {
      const double t = (i + 0.5) * 0.02;
      const double p = share * std::pow(10.0, -6.0 * t / seconds) + (1.0 - share) * std::exp(-t / 0.01) + noise;
      out.push_back(static_cast<float>(-20.0 + db(p)));
    }
    return out;
  };
  for (const double share : {0.1, 0.35, 0.7})
    for (const double seconds : {1.2, 2.5, 6.0}) {
      double s = 0.0, t = 0.0;
      MP_CHECK(roomOf(levels(share, seconds, 200, 1e-7), 0.02, -20.0, s, t), "a church is heard");
      MP_CHECK(std::fabs(t / seconds - 1.0) < 0.1 && std::fabs(db(s) - db(share)) < 1.0,
               std::to_string(share) + " of " + std::to_string(seconds) + " s heard as " + std::to_string(s) + " of " + std::to_string(t) + " s");
    }
  double s = 0.0, t = 0.0;
  MP_CHECK(!roomOf(levels(0.3, 2.0, 8, 0.0), 0.02, -20.0, s, t), "a release of a sixth of a second tells nothing");
}};

struct Heard {
  float peak = 0.0f;
  double power = 0.0;
};
Heard run(MasterpieceProcessor& p, int blocks) {
  juce::MidiBuffer midi;
  Heard h;
  juce::AudioBuffer<float> b(2, 128);
  for (int i = 0; i < blocks; ++i) {
    b.clear();
    p.processBlock(b, midi);
    midi.clear();
    h.peak = std::max(h.peak, b.getMagnitude(0, b.getNumSamples()));
    for (int c = 0; c < 2; ++c) h.power += std::pow(static_cast<double>(b.getRMSLevel(c, 0, b.getNumSamples())), 2) / (2.0 * blocks);
  }
  return h;
}

// The kind of pipe an organ's stop is, by its name.
const Case named{"functional.synth.names", Category::Functional, [] {
  const std::pair<const char*, const char*> stops[] = {
      {"Principal 8'", "Principal"}, {"Prinzipal 8'", "Principal"}, {"Oktave 4'", "Principal"}, {"Pryncypa\xC5\x82 8'", "Principal"},
      {"Montre 8", "Montre"}, {"Open Diapason I 8", "Open Diapason"}, {"2221_StopDiapason", "Stopped Diapason"}, {"Fifteenth 2", "Doublette"}, {"HW  Quint 2 2/3'", "Quinte"},
      {"Gedackt 8'", "Bourdon"}, {"Holpijp 8", "Bourdon"}, {"Bourdon 16", "Bourdon"}, {"Subba\xC3\x9F 16'", "Subbass"},
      {"R\xC3\xB6rfl\xC3\xB6jt 8'", "Rohrfl\xC3\xB6te"}, {"Waldfl\xC3\xB6te 2'", "Fl\xC3\xBBte"}, {"Fl\xC3\xBBte harmonique 8", "Fl\xC3\xBBte harmonique"},
      {"Quintadena 8'", "Quintaton"}, {"Nasat 1 1/3'", "Nasard"}, {"Terz 1 3/5'", "Tierce"}, {"Viola da Gamba 8", "Gambe"},
      {"Violoncello 8'", "Violoncelle"}, {"Voix c\xC3\xA9leste 8", "Voix c\xC3\xA9leste"}, {"Krumhorn 8'", "Cromorne"}, {"Trumpet 8", "Trompette"},
      {"Bazuin 16", "Posaune"}, {"Fagott 16'", "Basson"}, {"Vox humana 8", "Voix humaine"}, {"Hobo 8'", "Oboe"},
      {"Tremulant", ""}, {"Zimbelstern", ""}, {"Blower", ""}};
  for (const auto& [name, type] : stops)
    MP_CHECK(typeNamed(name) == type, std::string(name) + " is a " + type + ", not a " + typeNamed(name));
}};

const Case matched{"functional.synth.matches-the-organ", Category::Functional, [] {
  mp::synth::test::Folder folder("mp-synth-match");
  const juce::File odf = mp::synth::test::writeOrgan(folder.dir, 0.4, 2.0, 0.3);
  MasterpieceProcessor p;
  auto* own = dynamic_cast<SynthExtension*>(p.extension());
  MP_CHECK(own != nullptr, "the program has them");
  if (own == nullptr) return;
  p.setPlayConfigDetails(0, 2, 48000.0, 128);
  p.prepareToPlay(48000.0, 128);
  const auto opened = p.loadOrgan(odf, 0, false);
  MP_CHECK(opened.error.empty(), "the organ opens: " + opened.error);
  p.finishLoadingSamples();

  const OrganSound heard = listenTo(p.organModel(), p.sampleLibrary(), 801);
  // A Principal of its kind plays middle C at kPipeDb - 1; the organ's plays it
  // at 0.3 of full scale.
  MP_CHECK(std::fabs(heard.organDb - (db(0.3 * 0.3 / 2.0) - kPipeDb + 1.0)) < 1.0,
           "its stops are heard " + std::to_string(heard.organDb) + " dB over synthetic ones");
  MP_CHECK(std::fabs(heard.reverb - 0.4f) < 0.08f && std::fabs(heard.reverbSeconds - 2.0f) < 0.25f,
           "in a church that is " + std::to_string(heard.reverb) + " of them for " + std::to_string(heard.reverbSeconds) + " s");
  // Its two sides have 0.3 in common.
  MP_CHECK(heard.stereo > 0 && std::fabs(heard.width - 0.7f / SynthSource::kWidest) < 0.05f, "as wide as " + std::to_string(heard.width));
  const auto low = hearPipes(p.organModel(), p.sampleLibrary(), p.organModel().stops.at(903), {48});
  MP_CHECK(low.size() == 1 && low.front().feet == 16.0, "a 16' stop is one by its name");
  // A division with no stops of its own to go by is heard as the organ is.
  MP_CHECK(listenTo(p.organModel(), p.sampleLibrary(), 9999).pipes > 0, "or in the rest of the organ");

  // What the editor gives a new stop.
  const auto ground = own->groundIn(p, 801);
  const auto& small = presets().front();
  const PresetPanel* manual = nullptr;
  for (const auto& panel : small.panels)
    if (panel.name == "Principal chorus") manual = &panel;
  MP_CHECK(manual != nullptr && manual->stops.front().ranks.front().type == "Montre", "there is a panel with a Principal 8 first");
  if (manual == nullptr) return;
  MP_CHECK(std::fabs(ground.gainDb - heard.organDb) <= 0.25 && ground.keys.at("Reverb") == std::to_string(juce::roundToInt(100.0f * heard.reverb)) &&
               std::fabs(ground.reverbSeconds.value_or(0.0) - heard.reverbSeconds) <= 0.051 && std::fabs(ground.width.value_or(0.0) - heard.width) <= 0.0051,
           "a new stop starts at " + std::to_string(ground.gainDb) + " dB, reverb " + ground.keys.at("Reverb") + ", " +
               std::to_string(ground.reverbSeconds.value_or(0.0)) + " s");

  // And its Principal stands beside the organ's own.
  mp::synth::test::AddedStops added(odf);
  const int montre = added.add(801, manual->stops.front().name, {{manual->stops.front().ranks.front(), small.style, heard.reverb}}, ground.gainDb);
  added.edits.reverbSeconds = ground.reverbSeconds;
  added.edits.reverbWidth = ground.width;
  MP_CHECK(p.loadOrgan(added.write(), 0, false).error.empty(), "the organ opens with it");
  p.finishLoadingSamples();
  // Key by key over three octaves: low pipes are the louder ones, and the church
  // answers each note in its own way.
  const std::vector<int> keys = {48, 51, 54, 57, 60, 63, 66, 69, 72, 75, 78, 81, 84};
  const auto chord = [&p](bool on) {
    for (const int key : {48, 53, 57, 60, 64, 69}) p.pressKeyDirect(701, key, on);
  };
  const auto levels = [&](Id stop) {
    std::vector<double> out;
    p.setStopEngaged(stop, true);
    run(p, 100);
    for (const int key : keys) {
      p.pressKeyDirect(701, key, true);
      run(p, 600);
      out.push_back(db(run(p, 400).power));
      p.pressKeyDirect(701, key, false);
      // The lowest key plays the recording at half its speed, and so its
      // release.
      run(p, 2200);
    }
    return out;
  };
  const auto organ = levels(901);
  p.setStopEngaged(901, false);
  const float after = run(p, 4).peak;
  MP_CHECK(organ.front() > -60.0 && after < 1e-5f, "the organ's own stop plays at " + std::to_string(organ.front()) + " dB and ends: " + std::to_string(after));
  const auto synthetic = levels(added.stopId(montre));
  double apart = 0.0;
  for (size_t i = 0; i < keys.size(); ++i) {
    std::printf("    key %d: recorded %.1f dB, synthetic %.1f dB\n", keys[i], organ[i], synthetic[i]);
    apart += (synthetic[i] - organ[i]) / static_cast<double>(keys.size());
  }
  MP_CHECK(std::fabs(apart) < 2.0, "the synthetic Principal is " + std::to_string(apart) + " dB from the organ's");
  chord(true);
  run(p, 1000);
  chord(false);
  run(p, 150);
  const Heard early = run(p, 60);
  run(p, 128);
  const Heard late = run(p, 60);
  // 188 blocks of 128 frames are half a second.
  const double time = -60.0 * 188.0 * 128.0 / 48000.0 / (db(late.power) - db(early.power));
  MP_CHECK(time > 1.2 && time < 3.2, "and rings on as long: " + std::to_string(time) + " s");
  run(p, 2200);
  MP_CHECK(own->source().sounding() == 0 && run(p, 4).peak < 1e-5f, "until it is silent");
}};

// MP_SYNTH_ODFS=<definitions, separated by ;>: a Principal 8 for every keyboard
// of real organs, set as the editor sets a new stop, beside the organ's own:
// how loud, how bright, and how long the church rings after the keys.
struct Sound {
  double level = -140.0, brightHz = 0.0, share = 0.0, seconds = 0.0;
  bool room = false;
  std::string fall;   // after the keys, below the held level
  std::string bands;  // held: an octave each from 63 Hz, below the whole
};
Sound soundOf(MasterpieceProcessor& p, Id keyboard, const std::vector<int>& keys) {
  const auto take = [&p](double seconds) {
    std::vector<float> out;
    juce::MidiBuffer midi;
    juce::AudioBuffer<float> b(2, 128);
    for (int i = 0; i < static_cast<int>(seconds * 48000.0 / 128.0); ++i) {
      b.clear();
      p.processBlock(b, midi);
      for (int f = 0; f < 128; ++f)
        for (int c = 0; c < 2; ++c) out.push_back(b.getSample(c, f));
    }
    return out;
  };
  const auto powerIn = [](const std::vector<float>& x, size_t from, size_t to) {
    double sum = 0.0;
    for (size_t i = from; i < to; ++i) sum += static_cast<double>(x[i]) * x[i];
    return sum / static_cast<double>(std::max<size_t>(1, to - from));
  };
  for (const int k : keys) p.pressKeyDirect(keyboard, k, true);
  take(1.5);
  const auto held = take(1.0);
  for (const int k : keys) p.pressKeyDirect(keyboard, k, false);
  const auto fall = take(4.0);
  take(6.0);
  Sound s;
  s.level = db(powerIn(held, 0, held.size()));
  double steps = 0.0;
  for (size_t i = 2; i < held.size(); ++i) steps += std::pow(static_cast<double>(held[i]) - held[i - 2], 2);
  s.brightHz = 48000.0 / 6.283185307179586 * std::sqrt(steps / static_cast<double>(held.size()) / std::max(1e-14, powerIn(held, 0, held.size())));
  std::vector<float> levels;
  for (size_t i = 0; i + 1920 <= fall.size(); i += 1920) levels.push_back(static_cast<float>(db(powerIn(fall, i, i + 1920))));
  s.room = roomOf(levels, 0.02, s.level, s.share, s.seconds);
  char text[32];
  for (const size_t at : {1, 3, 5, 7, 10, 15, 20, 30, 40, 60, 80}) {
    std::snprintf(text, sizeof text, "%.0f ", levels[at] - s.level);
    s.fall += text;
  }
  // Octave bands by two one-pole pairs: enough to compare two sounds.
  for (double hz = 63.0; hz < 12000.0; hz *= 2.0) {
    double sum = 0.0;
    for (int c = 0; c < 2; ++c) {
      const double w = std::tan(3.141592653589793 * hz / 48000.0), q = 1.4142, n = 1.0 / (1.0 + w / q + w * w);
      double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
      for (size_t i = static_cast<size_t>(c); i < held.size(); i += 2) {
        const double x = held[i], y = w / q * n * (x - x2) - 2.0 * (w * w - 1.0) * n * y1 - (1.0 - w / q + w * w) * n * y2;
        x2 = x1;
        x1 = x;
        y2 = y1;
        y1 = y;
        sum += y * y;
      }
    }
    std::snprintf(text, sizeof text, "%.0f ", db(sum / static_cast<double>(held.size())) - s.level);
    s.bands += text;
  }
  return s;
}

// MP_SYNTH_ODFS: every stop of real organs, and what the synthetic stop of its
// kind has: a line a pipe, for a table.
const Case census{"probe.synth.census", Category::Functional, [] {
  const char* list = std::getenv("MP_SYNTH_ODFS");
  if (list == nullptr) return;
  mp::synth::test::Folder folder("mp-synth-census");
  MasterpieceProcessor p;
  p.setCacheMode(SampleLibrary::CacheMode::Off);
  p.setPlayConfigDetails(0, 2, 48000.0, 128);
  p.prepareToPlay(48000.0, 128);
  for (const auto& path : juce::StringArray::fromTokens(juce::String::fromUTF8(list), ";", "")) {
    const juce::File odf(path);
    const char* frames = std::getenv("MP_SYNTH_FRAMES");
    const auto opened = p.loadOrgan(odf, frames != nullptr ? std::atoi(frames) : 96000, false);
    MP_CHECK(opened.ok, "the organ opens: " + opened.error);
    // Short of memory it opens with some of its stops only.
    if (opened.incomplete) std::printf("INCOMPLETE;%d;%d\n", static_cast<int>(opened.samples.loaded), static_cast<int>(opened.samples.wanted));
    p.finishLoadingSamples();
    const auto& m = p.organModel();
    const auto keyboards = mp::synth::test::keyedDivisions(m);
    for (const auto& [id, stop] : m.stops) {
      const auto at = std::find_if(keyboards.begin(), keyboards.end(), [&stop](const auto& k) { return k.id == stop.divisionId; });
      if (at == keyboards.end()) continue;
      const std::string type = typeNamed(stop.name);
      for (const HeardPipe& h : hearPipes(m, p.sampleLibrary(), stop, {36, 43, 48, 55, 60, 67, 72, 79, 84}, true)) {
        double share = 0.0, seconds = 0.0;
        if (h.tells && !roomOf(h.fallDb, 0.02, 0.0, share, seconds)) share = seconds = 0.0;
        std::printf("CENSUS;%s;%d;%s;%s;%s;%.3f;%d;%.1f;%.2f;%.2f", odf.getFileNameWithoutExtension().toRawUTF8(), pedal_coupling::namedPedal(at->name) ? 1 : 0,
                    at->name.c_str(), stop.name.c_str(), type.c_str(), h.feet, h.key, h.levelDb, share, seconds);
        for (const double b : h.bandsDb) std::printf(";%.1f", b - h.levelDb);
        PipeParams made;
        float level = 0.0f;
        if (!type.empty() && StopTypes::get().pipe(type, h.feet, h.key, "", {}, made, level)) {
          std::printf(";%.1f", level);
          for (const double b : octavesOf(made)) std::printf(";%.1f", b);
          std::printf(";%.0f;fall", 1000.0 * made.releaseSeconds);
          for (size_t i = 0; i < std::min<size_t>(25, h.fallDb.size()); ++i) std::printf(";%.1f", h.fallDb[i]);
        }
        std::printf("\n");
      }
    }
  }
}};

// One of the organ's own 8' stops of each kind, on every keyboard, and the
// synthetic stop of its name beside it.
const Case beside{"probe.synth.beside", Category::Functional, [] {
  const char* list = std::getenv("MP_SYNTH_ODFS");
  if (list == nullptr) return;
  mp::synth::test::Folder folder("mp-synth-beside");
  MasterpieceProcessor p;
  auto* own = dynamic_cast<SynthExtension*>(p.extension());
  p.setCacheMode(SampleLibrary::CacheMode::Off);
  p.setPlayConfigDetails(0, 2, 48000.0, 128);
  p.prepareToPlay(48000.0, 128);
  const char* most = std::getenv("MP_SYNTH_FRAMES");
  const int frames = most != nullptr ? std::atoi(most) : 96000;
  for (const auto& path : juce::StringArray::fromTokens(juce::String::fromUTF8(list), ";", "")) {
    const juce::File odf(path);
    const auto opened = p.loadOrgan(odf, frames, false);
    MP_CHECK(opened.ok, "the organ opens: " + opened.error);
    // Short of memory it opens with some of its stops only.
    if (opened.incomplete) std::printf("INCOMPLETE;%d;%d\n", static_cast<int>(opened.samples.loaded), static_cast<int>(opened.samples.wanted));
    p.finishLoadingSamples();
    std::printf("%s\n", odf.getFileName().toRawUTF8());
    mp::synth::test::AddedStops added(odf);
    struct Pair {
      Id theirs;
      int ours;
      std::string type;
    };
    struct Side {
      mp::synth::test::KeyedDivision division;
      std::vector<Pair> stops;
    };
    std::vector<Side> sides;
    for (const auto& k : mp::synth::test::keyedDivisions(p.organModel())) {
      const auto started = std::chrono::steady_clock::now();
      const OrganSound heard = listenTo(p.organModel(), p.sampleLibrary(), k.id);
      const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
      std::printf("  heard %-26s %3d pipes, %+5.1f dB, church %4.0f %% for %.1f s (%d tell), width %3.0f %% (%d in stereo), in %.0f ms\n", k.name.c_str(),
                  heard.pipes, heard.organDb, 100.0 * heard.reverb, heard.reverbSeconds, heard.rooms, 100.0 * heard.width, heard.stereo, ms);
      const double gainDb = heard.pipes < 3 ? 0.0 : std::clamp(static_cast<double>(heard.organDb), -40.0, 40.0);
      if (sides.empty() && heard.reverb > 0.0f) added.edits.reverbSeconds = std::clamp(static_cast<double>(heard.reverbSeconds), 0.5, 12.0);
      if (sides.empty() && heard.stereo > 0) added.edits.reverbWidth = heard.width;
      sides.push_back({k, {}});
      std::set<std::string> done;
      for (const auto& [id, stop] : p.organModel().stops) {
        const std::string type = typeNamed(stop.name), cls = StopTypes::get().classOf(type);
        if (stop.divisionId != k.id || stop.controllingSwitchId == 0 || type.empty() || classifyStop(stop.name) == StopFamily::Mixture ||
            done.count(cls) != 0)
          continue;
        const auto pipes = hearPipes(p.organModel(), p.sampleLibrary(), stop, {60});
        if (pipes.empty() || pipes.front().feet != 8.0) continue;
        done.insert(cls);
        sides.back().stops.push_back({id, added.add(k.id, type + " 8", {{{type, "8", "", {}}, "", heard.reverb}}, gainDb), type + " 8"});
      }
    }
    MP_CHECK(p.loadOrgan(added.writeIn(folder.dir), frames, false).ok, "and opens with the stops");
    p.finishLoadingSamples();
    const auto& m = p.organModel();
    for (const auto& side : sides) {
      if (side.stops.empty()) continue;
      const std::vector<int> keys = side.division.highest < 72 ? std::vector<int>{36, 43, 48, 52} : std::vector<int>{48, 55, 60, 64, 67, 72};
      Id keyboard = 0;
      p.setStopEngaged(added.stopId(side.stops.front().ours), true);
      for (const auto& [id, kb] : m.keyboards) {
        if (keyboard != 0) break;
        p.pressKeyDirect(id, keys[1], true);
        run(p, 8);
        if (own->source().sounding() > 0) keyboard = id;
        p.pressKeyDirect(id, keys[1], false);
        run(p, 1200);
      }
      p.setStopEngaged(added.stopId(side.stops.front().ours), false);
      run(p, 100);
      if (keyboard == 0) {
        std::printf("  %s: no keyboard plays it\n", side.division.name.c_str());
        continue;
      }
      const auto play = [&](Id stop) {
        p.setStopEngaged(stop, true);
        run(p, 100);
        const Sound s = soundOf(p, keyboard, keys);
        p.setStopEngaged(stop, false);
        run(p, 100);
        return s;
      };
      const auto say = [](const char* who, const Sound& x) {
        std::printf("    %-9s %6.1f dB %5.0f Hz church %3.0f %% %4.1f s | octaves %s| falls %s\n", who, x.level, x.brightHz, 100.0 * x.share, x.seconds,
                    x.bands.c_str(), x.fall.c_str());
      };
      for (const auto& pair : side.stops) {
        const auto stop = m.stops.find(pair.theirs);
        if (stop == m.stops.end()) continue;
        const Sound theirs = play(pair.theirs), ours = play(added.stopId(pair.ours));
        std::printf("  BESIDE %s / %s as %s: %+.1f dB, %.2f times as bright\n", side.division.name.c_str(), stop->second.name.c_str(),
                    pair.type.c_str(), ours.level - theirs.level, ours.brightHz / std::max(1.0, theirs.brightHz));
        say("recorded", theirs);
        say("synthetic", ours);
      }
    }
  }
}};

}  // namespace

#endif  // MP_SYNTH
