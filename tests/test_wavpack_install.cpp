// Samples stored with WavPack at install (#1470): each sample encoded,
// decoded back and checked before it replaces the original.
//
//   lossless   bit-exact, 16 and 24 bit, mono and stereo, every chunk of the
//              WAV kept in the wrapper (loops, cue, a chunk after the audio)
//   hybrid     the signal-to-noise ratio above the floor, the loops kept
//   load       the converted set loads as the same samples, bit for bit
//   cancel     every sample either as shipped or fully converted
//   skip       a sample already in WavPack left alone
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO
#if __has_include(<wavpack.h>)

#include "../src/mp_audio/SampleLibrary.h"
#include "../src/mp_audio/InstallStorage.h"
#include "../src/mp_audio/WavPackFormat.h"
#include "../src/mp_core/OrganModel.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>
#include <wavpack.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <random>
#include <string>
#include <vector>

namespace {

using mp::test::Category;

constexpr int kRate = 48000;
constexpr uint32_t kLoopStart = 24000;
constexpr uint32_t kLoopEnd = 71999;
constexpr uint32_t kCue = 80001;

void put16(std::vector<uint8_t>& b, uint32_t v) {
  b.push_back(static_cast<uint8_t>(v));
  b.push_back(static_cast<uint8_t>(v >> 8));
}
void put32(std::vector<uint8_t>& b, uint32_t v) {
  for (int i = 0; i < 4; ++i) b.push_back(static_cast<uint8_t>(v >> (8 * i)));
}
void tag(std::vector<uint8_t>& b, const char* t) { b.insert(b.end(), t, t + 4); }

struct Made {
  std::vector<uint8_t> bytes;
  size_t dataOffset = 0;
  size_t dataEnd = 0;
};

// A pipe-like tone with a little noise: fmt, smpl with one loop, cue with
// one point, the audio, then a LIST chunk after it, as many sets have.
Made makeWav(int bits, int channels, int frames, uint32_t seed, double noise = 0.002) {
  Made m;
  auto& h = m.bytes;
  const int bps = bits / 8;
  const uint32_t dataBytes = static_cast<uint32_t>(frames * channels * bps);
  tag(h, "RIFF");
  put32(h, 0);
  tag(h, "WAVE");
  tag(h, "fmt ");
  put32(h, 16);
  put16(h, 1);
  put16(h, static_cast<uint32_t>(channels));
  put32(h, kRate);
  put32(h, static_cast<uint32_t>(kRate * channels * bps));
  put16(h, static_cast<uint32_t>(channels * bps));
  put16(h, static_cast<uint32_t>(bits));
  tag(h, "smpl");
  put32(h, 36 + 24);
  for (int i = 0; i < 3; ++i) put32(h, 0);
  put32(h, 57);
  put32(h, 0x40000000u);
  put32(h, 0);
  put32(h, 0);
  put32(h, 1);
  put32(h, 0);
  put32(h, 0);
  put32(h, 0);
  put32(h, kLoopStart);
  put32(h, kLoopEnd);
  put32(h, 0);
  put32(h, 0);
  tag(h, "cue ");
  put32(h, 4 + 24);
  put32(h, 1);
  put32(h, 1);
  put32(h, kCue);
  tag(h, "data");
  put32(h, 0);
  put32(h, 0);
  put32(h, kCue);
  tag(h, "data");
  put32(h, dataBytes);
  m.dataOffset = h.size();
  std::mt19937 rng(seed);
  std::normal_distribution<double> n(0.0, noise);
  const double full = bits == 16 ? 32767.0 : 8388607.0;
  for (int i = 0; i < frames; ++i)
    for (int c = 0; c < channels; ++c) {
      const double t = static_cast<double>(i) / kRate;
      const double v = 0.3 * std::sin(2.0 * 3.141592653589793 * (220.0 + 3.0 * c) * t) +
                       0.1 * std::sin(2.0 * 3.141592653589793 * 660.0 * t) + n(rng);
      const auto s = static_cast<int32_t>(std::lround(std::clamp(v, -1.0, 1.0) * full));
      for (int b = 0; b < bps; ++b) h.push_back(static_cast<uint8_t>(static_cast<uint32_t>(s) >> (8 * b)));
    }
  if (dataBytes & 1) h.push_back(0);
  m.dataEnd = m.dataOffset + dataBytes;
  tag(h, "LIST");
  put32(h, 4 + 8 + 6);
  tag(h, "INFO");
  tag(h, "INAM");
  put32(h, 6);
  for (char c : std::string("Pipe1\0", 6)) h.push_back(static_cast<uint8_t>(c));
  const uint32_t riff = static_cast<uint32_t>(h.size() - 8);
  for (int i = 0; i < 4; ++i) h[4 + i] = static_cast<uint8_t>(riff >> (8 * i));
  return m;
}

juce::File freshDir(const char* name) {
  auto d = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name);
  d.deleteRecursively();
  d.createDirectory();
  return d;
}

juce::File writeFile(const juce::File& dir, const juce::String& name, const std::vector<uint8_t>& bytes) {
  const auto f = dir.getChildFile(name);
  f.replaceWithData(bytes.data(), bytes.size());
  return f;
}

bool startsWithWvpk(const juce::File& f) {
  juce::MemoryBlock b;
  f.loadFileAsData(b);
  return b.getSize() >= 4 && std::memcmp(b.getData(), "wvpk", 4) == 0;
}

// The WAV header and trailer the WavPack file carries, byte for byte.
void checkWrapper(const juce::File& wv, const Made& m, const std::string& what) {
  char error[128] = {};
  WavpackContext* ctx = WavpackOpenFileInput(wv.getFullPathName().toRawUTF8(), error, OPEN_WRAPPER, 0);
  MP_CHECK(ctx != nullptr, what + ": opens: " + error);
  if (ctx == nullptr) return;
  const uint32_t headBytes = WavpackGetWrapperBytes(ctx);
  MP_CHECK(headBytes == m.dataOffset && std::memcmp(WavpackGetWrapperData(ctx), m.bytes.data(), headBytes) == 0,
           what + ": the header up to the audio is kept whole");
  WavpackFreeWrapper(ctx);
  WavpackSeekTrailingWrapper(ctx);
  const uint32_t tailBytes = WavpackGetWrapperBytes(ctx);
  const size_t expected = m.bytes.size() - m.dataEnd;
  MP_CHECK(tailBytes == expected &&
               std::memcmp(WavpackGetWrapperData(ctx), m.bytes.data() + m.dataEnd, tailBytes) == 0,
           what + ": the chunks after the audio are kept whole (" + std::to_string(tailBytes) + " of " +
               std::to_string(expected) + ")");
  WavpackCloseFile(ctx);
}

void checkMarkers(const juce::File& wv, const std::string& what) {
  mp::WavPackAudioFormat fmt;
  std::unique_ptr<juce::AudioFormatReader> r(fmt.createReaderFor(new juce::FileInputStream(wv), true));
  MP_CHECK(r != nullptr, what + ": the sample reader opens it");
  if (r == nullptr) return;
  const auto& md = r->metadataValues;
  MP_CHECK(md.getValue("NumSampleLoops", "") == "1" && md.getValue("Loop0Start", "") == juce::String(kLoopStart) &&
               md.getValue("Loop0End", "") == juce::String(kLoopEnd),
           what + ": the loop is kept");
  MP_CHECK(md.getValue("NumCuePoints", "") == "1" && md.getValue("Cue0Offset", "") == juce::String(kCue),
           what + ": the release marker is kept");
  MP_CHECK(md.getValue("MidiUnityNote", "") == "57", what + ": the recorded pitch is kept");
}

class LosslessTest final : public mp::test::Test {
public:
  LosslessTest() : Test("functional.files.wavpack-install-lossless", Category::Functional) {}
  void run() override {
    const auto dir = freshDir("mp-wavpack-install-lossless");
    for (int bits : {16, 24})
      for (int channels : {1, 2}) {
        const std::string what = std::to_string(bits) + " bit, " + std::to_string(channels) + " channel(s)";
        const Made m = makeWav(bits, channels, 96001, static_cast<uint32_t>(bits * 10 + channels));
        const auto name = juce::String(bits) + "-" + juce::String(channels) + ".wav";
        const auto original = writeFile(dir, "orig-" + name, m.bytes);
        const auto file = writeFile(dir, name, m.bytes);
        const auto o = mp::storeSample(file, mp::InstallStorage::WavPackLossless);
        MP_CHECK(o.result == mp::StoreResult::Converted, what + ": converted, got " + std::to_string(int(o.result)));
        MP_CHECK(startsWithWvpk(file), what + ": the file is WavPack now, under its own name");
        MP_CHECK(o.bytesAfter < o.bytesBefore, what + ": and smaller");
        MP_CHECK(!juce::File(file.getFullPathName() + ".mp-wavpack").exists(), what + ": no file left beside it");
        double snr = 0.0;
        MP_CHECK(mp::verifyWavPack(original, file, mp::InstallStorage::WavPackLossless, snr) ==
                     mp::StoreResult::Converted,
                 what + ": decodes bit for bit to the original");
        checkWrapper(file, m, what);
        checkMarkers(file, what);
      }
    dir.deleteRecursively();
  }
};

class HybridTest final : public mp::test::Test {
public:
  HybridTest() : Test("functional.files.wavpack-install-hybrid", Category::Functional) {}
  void run() override {
    const auto dir = freshDir("mp-wavpack-install-hybrid");
    for (auto storage : {mp::InstallStorage::WavPackLight, mp::InstallStorage::WavPackMax})
      for (int bits : {16, 24}) {
        const std::string what = std::string(storage == mp::InstallStorage::WavPackLight ? "light" : "max") + ", " +
                                 std::to_string(bits) + " bit";
        const Made m = makeWav(bits, 2, 96000, 7);
        const auto original = writeFile(dir, "orig.wav", m.bytes);
        const auto file = writeFile(dir, "pipe.wav", m.bytes);
        const auto o = mp::storeSample(file, storage);
        MP_CHECK(o.result == mp::StoreResult::Converted, what + ": converted, got " + std::to_string(int(o.result)));
        MP_CHECK(o.snrDb >= mp::kWavPackHybridSnrFloorDb,
                 what + ": the signal-to-noise ratio is above the floor: " + std::to_string(o.snrDb));
        // About bits-per-sample over the source's bits, plus headers.
        const double ratio = static_cast<double>(o.bytesAfter) / static_cast<double>(o.bytesBefore);
        MP_CHECK(ratio < (mp::bitsPerSampleOf(storage) + 1.0) / bits,
                 what + ": the file is about its bit rate's size: " + std::to_string(ratio));
        double snr = 0.0;
        MP_CHECK(mp::verifyWavPack(original, file, storage, snr) == mp::StoreResult::Converted &&
                     std::abs(snr - o.snrDb) < 1e-9,
                 what + ": the same ratio measured again");
        checkMarkers(file, what);
        checkWrapper(file, m, what);
      }
    // A floor that cannot be met keeps the sample as shipped: white noise has
    // nothing to predict, and 3 bits a sample leave far less than 40 dB.
    const Made noise = makeWav(24, 1, 48000, 3, 0.3);
    const auto file = writeFile(dir, "noise.wav", noise.bytes);
    const auto o = mp::storeSample(file, mp::InstallStorage::WavPackMax);
    MP_CHECK(o.result == mp::StoreResult::BelowFloor, "noise: below the floor, got " + std::to_string(int(o.result)) +
                                                          " at " + std::to_string(o.snrDb) + " dB");
    juce::MemoryBlock after;
    file.loadFileAsData(after);
    MP_CHECK(after.getSize() == noise.bytes.size() && std::memcmp(after.getData(), noise.bytes.data(), after.getSize()) == 0,
             "noise: kept as shipped, byte for byte");
    dir.deleteRecursively();
  }
};

// What the engine plays: every vector of the loaded buffer and its markers.
bool sameBuffer(const mp::SampleBuffer& a, const mp::SampleBuffer& b) {
  return a.frames == b.frames && a.pcm16 == b.pcm16 && a.pcmScale == b.pcmScale && a.numChannels == b.numChannels &&
         a.numFrames == b.numFrames && a.sampleRate == b.sampleRate && a.loopStart == b.loopStart &&
         a.loopEnd == b.loopEnd && a.releaseCue == b.releaseCue && a.fileMidiNote == b.fileMidiNote &&
         a.pcm24.size() == b.pcm24.size() &&
         (a.pcm24.empty() || std::memcmp(a.pcm24.data(), b.pcm24.data(), a.pcm24.size() * sizeof(a.pcm24[0])) == 0) &&
         a.pcm20.size() == b.pcm20.size() &&
         (a.pcm20.empty() || std::memcmp(a.pcm20.data(), b.pcm20.data(), a.pcm20.size() * sizeof(a.pcm20[0])) == 0);
}

class LoadTest final : public mp::test::Test {
public:
  LoadTest() : Test("functional.files.wavpack-install-loads", Category::Functional) {}
  void run() override {
    const auto dir = freshDir("mp-wavpack-install-loads");
    mp::OrganModel model;
    int id = 1;
    for (int bits : {16, 24})
      for (int channels : {1, 2}) {
        const auto name = "p" + std::to_string(bits) + "-" + std::to_string(channels) + ".wav";
        writeFile(dir, name, makeWav(bits, channels, 96001, static_cast<uint32_t>(id)).bytes);
        mp::SampleRef ref;
        ref.sampleId = id;
        ref.fileName = name;
        model.samples[id] = ref;
        ++id;
      }
    const std::string root = dir.getFullPathName().toStdString();
    mp::SampleLibrary before;
    MP_CHECK(before.loadAll(model, root).loaded == 4, "the set loads as shipped");
    const auto report = mp::storeSamples({dir}, mp::InstallStorage::WavPackLossless, {}, 2);
    MP_CHECK(report.converted == 4 && report.kept.empty() && !report.cancelled, "every sample converted");
    MP_CHECK(report.bytesAfter < report.bytesBefore, "the set is smaller");
    mp::SampleLibrary after;
    MP_CHECK(after.loadAll(model, root).loaded == 4, "the same definition loads the converted set");
    for (int i = 1; i < id; ++i) {
      const mp::SampleBuffer* a = before.provider()(static_cast<mp::Id>(i));
      const mp::SampleBuffer* b = after.provider()(static_cast<mp::Id>(i));
      MP_CHECK(a != nullptr && b != nullptr, "sample " + std::to_string(i) + " is resident both times");
      if (a != nullptr && b != nullptr)
        MP_CHECK(sameBuffer(*a, *b), "sample " + std::to_string(i) + " plays the same, bit for bit");
    }
    dir.deleteRecursively();
  }
};

bool sameBytes(const juce::File& a, const std::vector<uint8_t>& b) {
  juce::MemoryBlock m;
  a.loadFileAsData(m);
  return m.getSize() == b.size() && std::memcmp(m.getData(), b.data(), b.size()) == 0;
}

class CancelTest final : public mp::test::Test {
public:
  CancelTest() : Test("functional.files.wavpack-install-cancel", Category::Functional) {}
  void run() override {
    const auto dir = freshDir("mp-wavpack-install-cancel");
    // Within one sample: the original stays, nothing is left beside it.
    {
      const Made m = makeWav(24, 2, 400000, 1);
      const auto file = writeFile(dir, "one.wav", m.bytes);
      int calls = 0;
      const auto o = mp::storeSample(file, mp::InstallStorage::WavPackLossless, [&] { return ++calls < 3; });
      MP_CHECK(o.result == mp::StoreResult::Cancelled, "a cancel inside a sample stops it");
      MP_CHECK(sameBytes(file, m.bytes), "and leaves it as shipped");
      MP_CHECK(!juce::File(file.getFullPathName() + ".mp-wavpack").exists(), "with nothing beside it");
      file.deleteFile();
    }
    // Across a set: each sample either as shipped or converted whole.
    std::vector<Made> made;
    for (int i = 0; i < 16; ++i) {
      made.push_back(makeWav(24, 2, 200000, static_cast<uint32_t>(i)));
      writeFile(dir, "s" + juce::String(i) + ".wav", made.back().bytes);
    }
    const auto orig = dir.getChildFile("orig");
    orig.createDirectory();
    for (int i = 0; i < 16; ++i) writeFile(orig, "s" + juce::String(i) + ".wav", made[static_cast<size_t>(i)].bytes);
    int calls = 0;
    const auto report = mp::storeSamples({dir.getChildFile("s0.wav"), dir.getChildFile("s1.wav"), dir.getChildFile("s2.wav"),
                                          dir.getChildFile("s3.wav"), dir.getChildFile("s4.wav"), dir.getChildFile("s5.wav"),
                                          dir.getChildFile("s6.wav"), dir.getChildFile("s7.wav"), dir.getChildFile("s8.wav"),
                                          dir.getChildFile("s9.wav"), dir.getChildFile("s10.wav"), dir.getChildFile("s11.wav"),
                                          dir.getChildFile("s12.wav"), dir.getChildFile("s13.wav"), dir.getChildFile("s14.wav"),
                                          dir.getChildFile("s15.wav")},
                                         mp::InstallStorage::WavPackLossless,
                                         [&](double f) { return f <= 0.0 || ++calls < 2; }, 1);
    MP_CHECK(report.cancelled, "the set is cancelled");
    int converted = 0, shipped = 0;
    for (int i = 0; i < 16; ++i) {
      const auto f = dir.getChildFile("s" + juce::String(i) + ".wav");
      MP_CHECK(!juce::File(f.getFullPathName() + ".mp-wavpack").exists(), "nothing left beside a sample");
      if (startsWithWvpk(f)) {
        double snr = 0.0;
        MP_CHECK(mp::verifyWavPack(orig.getChildFile(f.getFileName()), f, mp::InstallStorage::WavPackLossless, snr) ==
                     mp::StoreResult::Converted,
                 "a converted sample is whole: " + f.getFileName().toStdString());
        ++converted;
      } else {
        MP_CHECK(sameBytes(f, made[static_cast<size_t>(i)].bytes), "any other is as shipped: " + f.getFileName().toStdString());
        ++shipped;
      }
    }
    MP_CHECK(converted == report.converted, "the report counts what was converted: " + std::to_string(converted));
    MP_CHECK(converted >= 1 && shipped >= 1,
             "the cancel lands midway: " + std::to_string(converted) + " converted, " + std::to_string(shipped) + " as shipped");
    dir.deleteRecursively();
  }
};

class SkipTest final : public mp::test::Test {
public:
  SkipTest() : Test("functional.files.wavpack-install-skip", Category::Functional) {}
  void run() override {
    const auto dir = freshDir("mp-wavpack-install-skip");
    const auto file = writeFile(dir, "pipe.wav", makeWav(16, 1, 48000, 5).bytes);
    MP_CHECK(mp::storeSample(file, mp::InstallStorage::WavPackLossless).result == mp::StoreResult::Converted,
             "converted once");
    juce::MemoryBlock once;
    file.loadFileAsData(once);
    const auto again = mp::storeSamples({dir}, mp::InstallStorage::WavPackMax);
    MP_CHECK(again.alreadyWavPack == 1 && again.converted == 0 && again.kept.empty(),
             "a sample already in WavPack is left alone");
    juce::MemoryBlock twice;
    file.loadFileAsData(twice);
    MP_CHECK(once == twice, "byte for byte");
    // Float samples are kept as shipped, with the reason.
    juce::WavAudioFormat wav;
    const auto floatFile = dir.getChildFile("float.wav");
    {
      std::unique_ptr<juce::AudioFormatWriter> w(
          wav.createWriterFor(new juce::FileOutputStream(floatFile), kRate, 1, 32, {}, 0));
      juce::AudioBuffer<float> b(1, 1000);
      b.clear();
      w->writeFromAudioSampleBuffer(b, 0, 1000);
    }
    const auto report = mp::storeSamples({dir}, mp::InstallStorage::WavPackLossless);
    MP_CHECK(report.kept.size() == 1 && report.kept[0].why == mp::StoreResult::NotPcm,
             "a 32-bit float sample is kept as shipped, as not 16- or 24-bit PCM");
    dir.deleteRecursively();
  }
};

LosslessTest g_lossless;
HybridTest g_hybrid;
LoadTest g_load;
CancelTest g_cancel;
SkipTest g_skip;

}  // namespace

#endif
#endif
