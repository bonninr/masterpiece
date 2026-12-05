// mp_codecbench: the lossy-codec benchmark for Masterpiece (#1469).
//
//   mp_codecbench --organ SET --midi FILE --from S --to S --out X.wav
//                 [--codec NAME --quality Q] [--tail S] [--definition N]
//   mp_codecbench --organ SET --speed [--codecs a,b] [--speed-out F.tsv]
//   mp_codecbench --compare REF.wav TEST.wav
//   mp_codecbench --list
//
// Render: loads the organ with the real engine, draws every stop, plays the
// MIDI file between --from and --to faster than real time, lets the notes
// release for --tail seconds, and writes a 24-bit 48 kHz stereo WAV. With
// --codec, every sample goes through encode and decode after it is read, so
// the engine plays the degraded audio. Next to the WAV: X.wav.meta (where the
// last note-off and the last chord fall) and X.wav.stats (sizes).
#include "Analysis.h"
#include "Codec.h"
#include "RateStage.h"

#include "mp_audio/MasterpieceProcessor.h"
#include "mp_audio/SampleLibrary.h"
#include "mp_sampler/SplitRice.h"

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <thread>
#include <string>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;
double secondsSince(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }

// ---- the hook ------------------------------------------------------------

struct Kept {
  std::vector<int32_t> pcm;
  int channels = 1;
  int rate = 48000;
  int64_t frames = 0;
};

struct HookState {
  const cb::Codec* codec = nullptr;
  double quality = 0;
  bool collect = false;
  int64_t collectCapValues = 60'000'000;
  int collectEvery = 4;
  std::atomic<int64_t> samples{0}, skipped{0}, frames{0}, pcm24Bytes{0}, losslessBytes{0}, codecBytes{0};
  std::atomic<int64_t> counter{0}, keptValues{0}, mismatched{0};
  double rateDb = 0;  // the rate stage: 0 off, else the dB under the peak
  const cb::Codec* source = nullptr;  // the install format: a lossy round trip before everything else
  double sourceQ = 0;
  std::atomic<int64_t> sourceBytes{0};
  std::atomic<int64_t> rateSamples[5], rateFrames[5];
  double bitsSum = 0, bitsValues = 0, loopStartErrMax = 0, loopLenErrMax = 0, loopLenErrSum = 0, loopStartErrSum = 0;
  int64_t loops = 0;
  HookState() {
    for (int i = 0; i < 5; ++i) rateSamples[i] = rateFrames[i] = 0;
  }
  std::mutex mutex;
  std::vector<Kept> kept;
};

bool toCounts(const mp::SampleBuffer& b, std::vector<int32_t>& out, int& depth) {
  const size_t n = static_cast<size_t>(b.numFrames) * static_cast<size_t>(b.numChannels);
  out.resize(n);
  if (!b.pcm16.empty() && b.pcm16.size() >= n) {
    depth = 16;
    for (size_t i = 0; i < n; ++i) out[i] = static_cast<int32_t>(b.pcm16[i]) * 256;
  } else if (!b.pcm24.empty() && b.pcm24.size() >= n) {
    depth = 24;
    for (size_t i = 0; i < n; ++i) {
      const auto& p = b.pcm24[i];
      out[i] = p.b[0] | (p.b[1] << 8) | (static_cast<int8_t>(p.b[2]) << 16);
    }
  } else if (!b.frames.empty() && b.frames.size() >= n) {
    depth = 24;
    for (size_t i = 0; i < n; ++i)
      out[i] = cb::clamp24(std::lrint(static_cast<double>(b.frames[i]) * 8388608.0));
  } else {
    return false;
  }
  return true;
}

// Puts `v` (24-bit counts, `frames` frames) into the buffer's own storage,
// resized to fit.
void fromCounts(mp::SampleBuffer& b, const std::vector<int32_t>& v, int64_t frames) {
  const size_t n = static_cast<size_t>(frames) * static_cast<size_t>(b.numChannels);
  b.numFrames = frames;
  if (!b.pcm16.empty()) {
    b.pcm16.resize(n);
    for (size_t i = 0; i < n; ++i) b.pcm16[i] = static_cast<int16_t>(std::clamp((v[i] + 128) >> 8, -32768, 32767));
  } else if (!b.pcm24.empty()) {
    b.pcm24.resize(n);
    for (size_t i = 0; i < n; ++i) {
      b.pcm24[i].b[0] = static_cast<unsigned char>(v[i]);
      b.pcm24[i].b[1] = static_cast<unsigned char>(v[i] >> 8);
      b.pcm24[i].b[2] = static_cast<unsigned char>(v[i] >> 16);
    }
  } else {
    b.frames.resize(n);
    for (size_t i = 0; i < n; ++i) b.frames[i] = static_cast<float>(v[i]) / 8388608.0f;
  }
}

constexpr int kRates[5] = {48000, 32000, 24000, 16000, 12000};
int rateIndex(int rate) {
  for (int i = 0; i < 5; ++i)
    if (kRates[i] == rate) return i;
  return 0;
}

void sampleHook(mp::SampleBuffer& b, void* user) {
  auto& st = *static_cast<HookState*>(user);
  if (b.numChannels < 1 || b.numChannels > 2 || b.numFrames <= 0 || !b.pcm20.empty() || b.coded) {
    st.skipped.fetch_add(1);
    return;
  }
  std::vector<int32_t> pcm;
  int depth = 24;
  if (!toCounts(b, pcm, depth)) {
    st.skipped.fetch_add(1);
    return;
  }
  const int64_t frames = b.numFrames;
  const int channels = b.numChannels;
  st.samples.fetch_add(1);
  st.frames.fetch_add(frames);
  st.pcm24Bytes.fetch_add(frames * channels * 3);
  {
    // What the engine holds today: split rice at the file's own depth.
    std::vector<int32_t> native = pcm;
    if (depth == 16)
      for (auto& v : native) v >>= 8;
    mp::SplitRiceStream s;
    mp::CodecError err;
    if (mp::encodeSplitRice(native.data(), static_cast<uint64_t>(frames), channels, depth, s, &err,
                            mp::SplitRiceLevel::Medium))
      st.losslessBytes.fetch_add(static_cast<int64_t>(s.bytes()));
    else
      st.losslessBytes.fetch_add(frames * channels * (depth == 16 ? 2 : 3));
  }
  if (st.collect) {
    const int64_t c = st.counter.fetch_add(1);
    if (c % st.collectEvery == 0 && st.keptValues.load() < st.collectCapValues) {
      st.keptValues.fetch_add(frames * channels);
      std::lock_guard<std::mutex> lock(st.mutex);
      Kept k;
      k.pcm = pcm;
      k.channels = channels;
      k.rate = static_cast<int>(std::lround(b.sampleRate));
      k.frames = frames;
      st.kept.push_back(std::move(k));
    }
  }

  // The install format: a lossy source the cache is made from.
  if (st.source != nullptr) {
    const cb::Bytes inst = st.source->encode(pcm.data(), frames, channels, static_cast<int>(std::lround(b.sampleRate)), st.sourceQ);
    if (!inst.empty()) {
      auto back = st.source->decodeAll(inst);
      if (back.size() == pcm.size()) {
        pcm = std::move(back);
        if (depth == 16)
          for (auto& v : pcm) v = cb::clamp24(static_cast<int64_t>((v + 128) >> 8) * 256);
      }
      st.sourceBytes.fetch_add(static_cast<int64_t>(inst.size()));
    } else {
      st.sourceBytes.fetch_add(frames * channels * 3);
    }
  }

  // The rate stage: the lowest rate that keeps what the sample has.
  int outRate = 48000;
  int64_t outFrames = frames;
  std::vector<int32_t> work;
  const int32_t* in = pcm.data();
  if (st.rateDb > 0 && std::fabs(b.sampleRate - 48000.0) < 1.0) {
    outRate = cb::chooseRate(pcm.data(), frames, channels, st.rateDb);
    if (outRate != 48000) {
      work = cb::resample(pcm.data(), frames, channels, outRate, outFrames);
      if (depth == 16)  // held at the file's own 16 bits
        for (auto& v : work) v = cb::clamp24(static_cast<int64_t>((v + 128) >> 8) * 256);
      in = work.data();
    }
  }
  const int ri = rateIndex(outRate);
  st.rateSamples[ri].fetch_add(1);
  st.rateFrames[ri].fetch_add(frames);

  if (st.codec == nullptr && outRate == 48000) return;
  std::vector<int32_t> dec;
  if (st.codec != nullptr) {
    const cb::Bytes enc = st.codec->encode(in, outFrames, channels, outRate, st.quality);
    if (enc.empty()) {
      st.skipped.fetch_add(1);
      st.codecBytes.fetch_add(frames * channels * 3);  // kept as it was
      if (outRate == 48000) return;
      dec.assign(in, in + static_cast<size_t>(outFrames) * static_cast<size_t>(channels));
    } else {
      st.codecBytes.fetch_add(static_cast<int64_t>(enc.size()));
      const double ms = st.codec->meanShift(enc.data(), enc.size());
      if (ms >= 0) {
        const double values = static_cast<double>(outFrames) * channels;
        std::lock_guard<std::mutex> lock(st.mutex);
        st.bitsSum += std::max(0.0, ms - (24 - depth)) * values;
        st.bitsValues += values;
      }
      dec = st.codec->decodeAll(enc);
      if (dec.size() != static_cast<size_t>(outFrames) * static_cast<size_t>(channels)) {
        st.mismatched.fetch_add(1);
        return;
      }
    }
  } else {
    dec.assign(in, in + static_cast<size_t>(outFrames) * static_cast<size_t>(channels));
  }

  if (outRate != 48000) {
    // The buffer now runs at its own rate: the engine's interpolation plays
    // it at pitch, and the loop points move with the frames.
    const double ratio = static_cast<double>(outRate) / 48000.0;
    auto scale = [&](int64_t x) { return x < 0 ? x : static_cast<int64_t>(std::llround(static_cast<double>(x) * ratio)); };
    if (b.loopStart >= 0 && b.loopEnd > b.loopStart) {
      const int64_t s = scale(b.loopStart), e = std::min(scale(b.loopEnd), outFrames);
      const double es = std::fabs(static_cast<double>(s) - static_cast<double>(b.loopStart) * ratio);
      const double el = std::fabs(static_cast<double>(e - s) - static_cast<double>(b.loopEnd - b.loopStart) * ratio);
      {
        std::lock_guard<std::mutex> lock(st.mutex);
        st.loops++;
        st.loopStartErrMax = std::max(st.loopStartErrMax, es);
        st.loopLenErrMax = std::max(st.loopLenErrMax, el);
        st.loopLenErrSum += el;
        st.loopStartErrSum += es;
      }
      b.loopStart = s;
      b.loopEnd = e;
    }
    for (auto& span : b.allLoops) {
      span.start = scale(span.start);
      span.end = std::min(scale(span.end), outFrames);
    }
    if (b.releaseCue >= 0) b.releaseCue = scale(b.releaseCue);
    b.sampleRate = outRate;
  }
  fromCounts(b, dec, outFrames);
}

// ---- options ---------------------------------------------------------------

struct Options {
  std::string organ, midi, out, codec = "none";
  double quality = 0, from = 0, to = 30, tail = 4, gainDb = 0, rateDb = 0;
  int definition = 0;
  bool speed = false, list = false, noSoundCheck = false;
  std::string speedOut, codecs, cmpRef, cmpTest, source;
  int speedEvery = 4;
  long long speedCap = 60'000'000;
};

bool parse(int argc, char** argv, Options& o) {
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
    if (a == "--organ") o.organ = next();
    else if (a == "--midi") o.midi = next();
    else if (a == "--from") o.from = std::atof(next().c_str());
    else if (a == "--to") o.to = std::atof(next().c_str());
    else if (a == "--tail") o.tail = std::atof(next().c_str());
    else if (a == "--out") o.out = next();
    else if (a == "--codec") o.codec = next();
    else if (a == "--gain") o.gainDb = std::atof(next().c_str());
    else if (a == "--rate") o.rateDb = std::atof(next().c_str());
    else if (a == "--source") o.source = next();
    else if (a == "--quality") o.quality = std::atof(next().c_str());
    else if (a == "--definition") o.definition = std::atoi(next().c_str());
    else if (a == "--speed") o.speed = true;
    else if (a == "--speed-out") o.speedOut = next();
    else if (a == "--speed-every") o.speedEvery = std::max(1, std::atoi(next().c_str()));
    else if (a == "--speed-cap") o.speedCap = std::atoll(next().c_str());
    else if (a == "--codecs") o.codecs = next();
    else if (a == "--list") o.list = true;
    else if (a == "--compare") {
      o.cmpRef = next();
      o.cmpTest = next();
    } else {
      std::fprintf(stderr, "unknown option %s\n", a.c_str());
      return false;
    }
  }
  return true;
}

// ---- loading ---------------------------------------------------------------

bool loadOrgan(mp::MasterpieceProcessor& proc, const Options& o, double& seconds) {
  juce::File odf{juce::String::fromUTF8(o.organ.c_str())};
  if (!odf.exists()) {
    std::fprintf(stderr, "no such organ: %s\n", o.organ.c_str());
    return false;
  }
  const auto ext = odf.getFileExtension().toLowerCase();
  if (ext == ".rar" || ext == ".orgue" || ext == ".zip") {
    juce::String error;
    const auto defs = proc.openPackagedOrgan(odf, error);
    if (defs.isEmpty()) {
      std::fprintf(stderr, "the package did not open: %s\n", error.toRawUTF8());
      return false;
    }
    for (int i = 0; i < defs.size(); ++i)
      std::fprintf(stderr, "definition %d: %s\n", i, defs[i].getFileName().toRawUTF8());
    odf = defs[std::min(o.definition, defs.size() - 1)];
  }
  const auto t0 = Clock::now();
  const auto r = proc.loadOrgan(odf, 0, false);
  seconds = secondsSince(t0);
  if (!r.ok) {
    std::fprintf(stderr, "the organ did not load\n");
    return false;
  }
  return true;
}

void prepare(mp::MasterpieceProcessor& proc) {
  proc.prepareToPlay(48000.0, 256);
  proc.setLoadSampleRate(48000.0);
  proc.setSampleStorage(mp::SampleStorage::Int24);
  proc.setCodeSamples(false);
  proc.overrideCacheMode(mp::SampleLibrary::CacheMode::Off);
}

// ---- render ----------------------------------------------------------------

int doRender(const Options& o) {
  if (o.organ.empty() || o.midi.empty() || o.out.empty()) {
    std::fprintf(stderr, "render needs --organ, --midi and --out\n");
    return 2;
  }
  std::unique_ptr<cb::Codec> codec = cb::makeCodec(o.codec);
  if (!codec) {
    std::fprintf(stderr, "unknown codec %s\n", o.codec.c_str());
    return 2;
  }
  HookState st;
  st.codec = codec.get();
  st.quality = o.quality;
  st.rateDb = o.rateDb;
  std::unique_ptr<cb::Codec> source;
  if (!o.source.empty()) {
    const size_t colon = o.source.find(':');
    source = cb::makeCodec(o.source.substr(0, colon));
    if (!source) {
      std::fprintf(stderr, "unknown source codec %s\n", o.source.c_str());
      return 2;
    }
    st.source = source.get();
    st.sourceQ = colon == std::string::npos ? 0.0 : std::atof(o.source.c_str() + colon + 1);
  }
  mp::SampleLibrary::setSampleHook(sampleHook, &st);

  auto proc = std::make_unique<mp::MasterpieceProcessor>();
  prepare(*proc);
  double loadSeconds = 0;
  if (!loadOrgan(*proc, o, loadSeconds)) return 1;
  mp::SampleLibrary::setSampleHook(nullptr, nullptr);
  const int drawn = proc->engageAllStops();
  std::fprintf(stderr, "loaded in %.1f s; %lld samples (%lld skipped), %d stops drawn\n", loadSeconds,
               static_cast<long long>(st.samples.load()), static_cast<long long>(st.skipped.load()), drawn);

  // The MIDI file, in seconds, all tracks together.
  juce::MidiFile mf;
  {
    juce::FileInputStream in{juce::File(juce::String::fromUTF8(o.midi.c_str()))};
    if (!in.openedOk() || !mf.readFrom(in)) {
      std::fprintf(stderr, "cannot read %s\n", o.midi.c_str());
      return 1;
    }
  }
  mf.convertTimestampTicksToSeconds();
  juce::MidiMessageSequence all;
  for (int t = 0; t < mf.getNumTracks(); ++t) all.addSequence(*mf.getTrack(t), 0.0);
  all.sort();

  const double rate = 48000.0;
  const long long frames = static_cast<long long>(std::ceil((o.to - o.from + o.tail) * rate));
  struct Ev {
    long long at;
    juce::MidiMessage m;
  };
  std::vector<Ev> evs;
  std::set<std::pair<int, int>> sounding;
  long long lastOff = 0;
  std::vector<double> onTimes;
  for (int i = 0; i < all.getNumEvents(); ++i) {
    const auto& m = all.getEventPointer(i)->message;
    const double t = m.getTimeStamp();
    if (t < o.from || t >= o.to) continue;
    const long long at = static_cast<long long>((t - o.from) * rate);
    if (m.isNoteOn()) {
      sounding.insert({m.getChannel(), m.getNoteNumber()});
      onTimes.push_back(t - o.from);
    } else if (m.isNoteOff()) {
      if (sounding.erase({m.getChannel(), m.getNoteNumber()}) == 0) continue;
      lastOff = std::max(lastOff, at);
    } else if (!m.isController() && !m.isPitchWheel()) {
      continue;
    }
    evs.push_back({at, m});
  }
  const long long endAt = static_cast<long long>((o.to - o.from) * rate);
  for (const auto& [ch, note] : sounding) {
    evs.push_back({endAt, juce::MidiMessage::noteOff(ch, note)});
    lastOff = std::max(lastOff, endAt);
  }
  std::stable_sort(evs.begin(), evs.end(), [](const Ev& a, const Ev& b) { return a.at < b.at; });
  double finalOn = 0;
  if (!onTimes.empty()) {
    std::sort(onTimes.begin(), onTimes.end());
    size_t k = onTimes.size() - 1;
    while (k > 0 && onTimes[k] - onTimes[k - 1] < 1.5) --k;
    finalOn = onTimes[k];
  }

  // Start-up: the blower and the chains settle before the music.
  const int block = 256;
  juce::AudioBuffer<float> buf(2, block);
  for (int i = 0; i < 1200; ++i) {
    buf.clear();
    juce::MidiBuffer none;
    proc->processBlock(buf, none);
  }
  std::vector<float> out(static_cast<size_t>(frames) * 2, 0.0f);
  size_t ev = 0;
  const auto t0 = Clock::now();
  float peak = 0;
  const float gain = static_cast<float>(std::pow(10.0, o.gainDb / 20.0));
  for (long long pos = 0; pos < frames; pos += block) {
    const int n = static_cast<int>(std::min<long long>(block, frames - pos));
    buf.setSize(2, block, false, false, true);
    buf.clear();
    juce::MidiBuffer midi;
    while (ev < evs.size() && evs[ev].at < pos + n) {
      midi.addEvent(evs[ev].m, static_cast<int>(std::max<long long>(0, evs[ev].at - pos)));
      ++ev;
    }
    proc->processBlock(buf, midi);
    for (int c = 0; c < 2; ++c) {
      const float* s = buf.getReadPointer(std::min(c, buf.getNumChannels() - 1));
      for (int i = 0; i < n; ++i) {
        const float v = s[i] * gain;
        out[static_cast<size_t>((pos + i) * 2 + c)] = v;
        peak = std::max(peak, std::fabs(v));
      }
    }
  }
  const double renderSeconds = secondsSince(t0);
  std::fprintf(stderr, "rendered %.1f s of audio in %.1f s, peak %.3f\n", static_cast<double>(frames) / rate,
               renderSeconds, static_cast<double>(peak));
  if (peak < 1e-4f) std::fprintf(stderr, "WARNING: the render is silent\n");
  if (peak > 1.0f) std::fprintf(stderr, "WARNING: the render clips (peak %.3f)\n", static_cast<double>(peak));
  if (!cb::writeWav24(o.out, out, 2, 48000)) {
    std::fprintf(stderr, "cannot write %s\n", o.out.c_str());
    return 1;
  }
  if (FILE* f = std::fopen((o.out + ".meta").c_str(), "w")) {
    std::fprintf(f, "rate 48000\nframes %lld\nlast_off %lld\nfinal_on %lld\npeak %.6f\n", frames, lastOff,
                 static_cast<long long>(finalOn * rate), static_cast<double>(peak));
    std::fclose(f);
  }
  if (FILE* f = std::fopen((o.out + ".stats").c_str(), "w")) {
    std::fprintf(f,
                 "samples %lld\nskipped %lld\nmismatched %lld\nframes %lld\npcm24_bytes %lld\nlossless_bytes %lld\n"
                 "codec_bytes %lld\nload_seconds %.2f\nrender_seconds %.2f\n",
                 static_cast<long long>(st.samples.load()), static_cast<long long>(st.skipped.load()),
                 static_cast<long long>(st.mismatched.load()), static_cast<long long>(st.frames.load()),
                 static_cast<long long>(st.pcm24Bytes.load()), static_cast<long long>(st.losslessBytes.load()),
                 static_cast<long long>(st.codecBytes.load()), loadSeconds, renderSeconds);
    for (int i = 0; i < 5; ++i)
      std::fprintf(f, "rate_%d_samples %lld\nrate_%d_frames %lld\n", kRates[i] / 1000,
                   static_cast<long long>(st.rateSamples[i].load()), kRates[i] / 1000,
                   static_cast<long long>(st.rateFrames[i].load()));
    std::fprintf(f, "install_bytes %lld\n", static_cast<long long>(st.sourceBytes.load()));
    std::fprintf(f, "bits_removed_mean %.4f\n", st.bitsValues > 0 ? st.bitsSum / st.bitsValues : -1.0);
    std::fprintf(f, "loops_moved %lld\nloop_start_err_max_frames %.3f\nloop_start_err_mean_frames %.3f\n"
                    "loop_len_err_max_frames %.3f\nloop_len_err_mean_frames %.3f\n",
                 static_cast<long long>(st.loops), st.loopStartErrMax,
                 st.loops ? st.loopStartErrSum / static_cast<double>(st.loops) : 0.0, st.loopLenErrMax,
                 st.loops ? st.loopLenErrSum / static_cast<double>(st.loops) : 0.0);
    std::fclose(f);
  }
  const double pcm24 = static_cast<double>(st.pcm24Bytes.load());
  const double lossless = static_cast<double>(st.losslessBytes.load());
  const double enc = static_cast<double>(st.codecBytes.load());
  std::printf("SIZE codec=%s quality=%g samples=%lld pcm24=%.1f MB lossless=%.1f MB (%.2fx) encoded=%.1f MB "
              "(%.2fx vs 24-bit, %.2fx vs lossless)\n",
              o.codec.c_str(), o.quality, static_cast<long long>(st.samples.load()), pcm24 / 1e6, lossless / 1e6,
              pcm24 / std::max(1.0, lossless), enc / 1e6, pcm24 / std::max(1.0, enc), lossless / std::max(1.0, enc));
  return 0;
}

// ---- speed ------------------------------------------------------------------

double median(std::vector<double> v) {
  std::sort(v.begin(), v.end());
  return v[v.size() / 2];
}

int doSpeed(const Options& o) {
  HookState st;
  st.collect = true;
  st.collectEvery = o.speedEvery;
  st.collectCapValues = o.speedCap;
  mp::SampleLibrary::setSampleHook(sampleHook, &st);
  auto proc = std::make_unique<mp::MasterpieceProcessor>();
  prepare(*proc);
  double loadSeconds = 0;
  if (!loadOrgan(*proc, o, loadSeconds)) return 1;
  mp::SampleLibrary::setSampleHook(nullptr, nullptr);
  proc.reset();
  std::fprintf(stderr, "kept %zu samples, %.1f M values\n", st.kept.size(),
               static_cast<double>(st.keptValues.load()) / 1e6);
  if (st.kept.empty()) return 1;

  std::vector<std::string> names;
  if (o.codecs.empty()) {
    for (const auto& n : cb::codecNames()) names.push_back(n);
  } else {
    size_t p = 0;
    while (p <= o.codecs.size()) {
      const size_t q = o.codecs.find(',', p);
      names.push_back(o.codecs.substr(p, q == std::string::npos ? std::string::npos : q - p));
      if (q == std::string::npos) break;
      p = q + 1;
    }
  }
  FILE* tsv = o.speedOut.empty() ? nullptr : std::fopen(o.speedOut.c_str(), "w");
  if (tsv) std::fprintf(tsv, "codec\tquality\tns_per_sample\tus_per_jump\tencode_ratio\n");
  int64_t totalValues = 0;
  for (const auto& k : st.kept) totalValues += k.frames * k.channels;

  for (const auto& name : names) {
    auto codec = cb::makeCodec(name);
    if (!codec) continue;
    for (const double q : cb::ladder(name)) {
      std::vector<cb::Bytes> enc;
      int64_t bytes = 0, rawBytes = 0;
      for (const auto& k : st.kept) {
        cb::Bytes e = codec->encode(k.pcm.data(), k.frames, k.channels, k.rate, q);
        if (e.empty()) continue;
        bytes += static_cast<int64_t>(e.size());
        rawBytes += k.frames * k.channels * 3;
        enc.push_back(std::move(e));
      }
      if (enc.empty()) continue;
      // Encode time, single thread and with every thread, on the kept samples.
      double mbps1 = 0, mbpsN = 0;
      {
        double kept24 = 0;
        for (const auto& k : st.kept) kept24 += static_cast<double>(k.frames * k.channels * 3);
        const auto t1 = Clock::now();
        for (const auto& k : st.kept) {
          const cb::Bytes e = codec->encode(k.pcm.data(), k.frames, k.channels, k.rate, q);
          (void)e;
        }
        mbps1 = kept24 / 1e6 / std::max(1e-9, secondsSince(t1));
        const unsigned nThreads = std::max(1u, std::thread::hardware_concurrency());
        std::atomic<size_t> nextSample{0};
        const auto tN = Clock::now();
        std::vector<std::thread> pool;
        for (unsigned t = 0; t < nThreads; ++t)
          pool.emplace_back([&] {
            for (size_t i; (i = nextSample.fetch_add(1)) < st.kept.size();) {
              const auto& k = st.kept[i];
              const cb::Bytes e = codec->encode(k.pcm.data(), k.frames, k.channels, k.rate, q);
              (void)e;
            }
          });
        for (auto& t : pool) t.join();
        mbpsN = kept24 / 1e6 / std::max(1e-9, secondsSince(tN));
      }
      // Straight through, in the engine's 64-frame reads.
      std::vector<double> nsRuns;
      std::vector<int32_t> buf(64 * 2);
      for (int run = 0; run < 5; ++run) {
        int64_t values = 0;
        double sink = 0;
        const auto t0 = Clock::now();
        for (const auto& e : enc) {
          auto d = codec->open(e.data(), e.size());
          if (!d) continue;
          d->seek(0);
          int64_t got;
          while ((got = d->read(64, buf.data())) > 0) {
            values += got * d->channels();
            sink += buf[0];
          }
        }
        const double s = secondsSince(t0);
        if (sink == 12345.678) std::fputs("", stdout);
        nsRuns.push_back(s * 1e9 / static_cast<double>(std::max<int64_t>(1, values)));
      }
      // Loop jumps: a random sample, a random frame, 64 frames from there.
      const size_t pool = std::min<size_t>(enc.size(), 200);
      std::vector<std::unique_ptr<cb::Decoder>> dec;
      std::vector<size_t> idx;
      for (size_t i = 0; i < pool; ++i) {
        auto d = codec->open(enc[i].data(), enc[i].size());
        if (d && d->frames() > 256) {
          dec.push_back(std::move(d));
          idx.push_back(i);
        }
      }
      std::vector<double> usRuns;
      const int jumps = 5000;
      for (int run = 0; run < 5; ++run) {
        std::mt19937 rng(1234 + static_cast<unsigned>(run));
        double sink = 0;
        const auto t0 = Clock::now();
        for (int j = 0; j < jumps; ++j) {
          auto& d = *dec[rng() % dec.size()];
          const int64_t f = static_cast<int64_t>(rng() % static_cast<uint64_t>(d.frames() - 64));
          d.seek(f);
          d.read(64, buf.data());
          sink += buf[0];
        }
        const double s = secondsSince(t0);
        if (sink == 12345.678) std::fputs("", stdout);
        usRuns.push_back(s * 1e6 / jumps);
      }
      const double ns = median(nsRuns), us = median(usRuns);
      const double ratio = static_cast<double>(rawBytes) / static_cast<double>(bytes);
      std::printf("SPEED codec=%s quality=%g ns_per_sample=%.2f us_per_jump=%.2f ratio_vs_24bit=%.2f\n",
                  name.c_str(), q, ns, us, ratio);
      std::fflush(stdout);
      if (tsv) std::fprintf(tsv, "%s\t%g\t%.2f\t%.2f\t%.3f\n", name.c_str(), q, ns, us, ratio);
    }
  }
  (void)totalValues;
  if (tsv) std::fclose(tsv);
  return 0;
}

// ---- compare ---------------------------------------------------------------

std::string fmt(double v) {
  char b[32];
  if (std::isinf(v)) return v > 0 ? "inf" : "-inf";
  if (std::isnan(v)) return "nan";
  std::snprintf(b, sizeof b, "%.2f", v);
  return b;
}

int doCompare(const Options& o) {
  cb::Wav ref, test;
  if (!cb::readWav(o.cmpRef, ref) || !cb::readWav(o.cmpTest, test)) {
    std::fprintf(stderr, "cannot read the files\n");
    return 1;
  }
  std::vector<std::pair<std::string, double>> meta;
  cb::readMeta(o.cmpRef + ".meta", meta);
  const long long tailFrom = static_cast<long long>(cb::metaValue(meta, "last_off", -1));
  cb::Comparison c;
  if (!cb::compareWavs(ref, test, tailFrom, c)) {
    std::fprintf(stderr, "the files differ in rate or channels\n");
    return 1;
  }
  std::printf("SNR overall            %s dB\n", fmt(c.snrOverall).c_str());
  std::printf("SNR release tail       %s dB  (from %.2f s)\n", fmt(c.snrTail).c_str(),
              tailFrom >= 0 ? static_cast<double>(tailFrom) / ref.rate : -1.0);
  std::printf("SNR worst 50 ms window %s dB  (at %.2f s, %d windows above -60 dBFS)\n", fmt(c.snrWorst).c_str(),
              c.worstAtSeconds, c.windowsCounted);
  std::printf("noise below the signal, octave bands:\n");
  std::string bands;
  for (size_t i = 0; i < c.bandCentres.size(); ++i) {
    std::printf("  %6.0f Hz  %s dB\n", c.bandCentres[i], fmt(c.bandSnr[i]).c_str());
    bands += (i ? "," : "") + std::to_string(static_cast<int>(c.bandCentres[i])) + ":" + fmt(c.bandSnr[i]);
  }
  std::printf("RESULT snr=%s tail=%s worst=%s bands=%s\n", fmt(c.snrOverall).c_str(), fmt(c.snrTail).c_str(),
              fmt(c.snrWorst).c_str(), bands.c_str());
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  Options o;
  if (!parse(argc, argv, o)) return 2;
  if (o.list) {
    for (const auto& n : cb::codecNames()) {
      std::printf("%-8s", n.c_str());
      for (const double q : cb::ladder(n)) std::printf(" %g", q);
      std::printf("  %s\n", cb::qualityUnit(n));
    }
    return 0;
  }
  if (!o.cmpRef.empty()) return doCompare(o);
  juce::ScopedJuceInitialiser_GUI init;
  if (o.speed) return doSpeed(o);
  return doRender(o);
}
