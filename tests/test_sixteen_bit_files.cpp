// A 16-bit file takes two bytes a sample in memory, whatever the load does to
// it: mono, a shorter release, another rate, its pipe's pitch. So its mono
// takes half the memory of its stereo, compressed too.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/SampleLibrary.h"
#include "../src/mp_audio/SampleRound.h"

#include <cmath>
#include <functional>
#include <string>
#include <vector>

using mp::test::Category;

namespace {

constexpr int kFrames = 96000;

// The counts of a stereo file: a tone in each channel and a few counts of
// noise under it, as a recording has.
int countAt(int channel, int i) {
  const uint32_t r = (static_cast<uint32_t>(i) * 2654435761u + static_cast<uint32_t>(channel) * 40503u) >> 13;
  const double fall = i < 60000 ? 1.0 : std::exp(-(i - 60000) / 12000.0);
  const double tone = (channel == 0 ? 5200.0 : 3900.0) *
                      std::sin(2.0 * 3.14159265358979323846 * 220.0 * i / 48000.0 + 0.7 * channel);
  return static_cast<int>(std::lround(tone * fall)) + static_cast<int>(r % 7u) - 3;
}

void writeFile(const juce::File& f, int bits) {
  juce::StringPairArray meta;
  meta.set("NumSampleLoops", "1");
  meta.set("Loop0Start", "20000");
  meta.set("Loop0End", "50000");
  juce::WavAudioFormat wav;
  std::unique_ptr<juce::FileOutputStream> os(f.createOutputStream());
  std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(os.release(), 48000.0, 2, bits, meta, 0));
  juce::AudioBuffer<float> audio(2, kFrames);
  for (int c = 0; c < 2; ++c)
    for (int i = 0; i < kFrames; ++i)
      audio.setSample(c, i, static_cast<float>(countAt(c, i)) / 32768.0f + (bits > 16 ? 0.3f / 32768.0f : 0.0f));
  w->writeFromAudioSampleBuffer(audio, 0, kFrames);
}

class SixteenBitFilesTest final : public mp::test::Test {
public:
  SixteenBitFilesTest() : Test("functional.samples.sixteen-bit-files", Category::Functional) {}

  void run() override {
    using L = mp::SampleLibrary;
    // Halves go to the even count beside them, and nothing leaves the range.
    const float c = 1.0f / 32768.0f;
    for (const auto& [in, want] : std::vector<std::pair<float, float>>{
             {0.5f, 0.0f}, {1.5f, 2.0f}, {-0.5f, 0.0f}, {-1.5f, -2.0f}, {2.4f, 2.0f}, {-2.6f, -3.0f}, {40000.0f, 32767.0f}, {-40000.0f, -32768.0f}})
      MP_CHECK(mp::wholeSixteenBits(in * c) == want * c, std::to_string(in) + " counts give " + std::to_string(want));
    MP_CHECK(mp::wholeSixteenBits(std::nanf("")) == 0.0f, "no number gives silence");

    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_sixteen_bit_files");
    root.deleteRecursively();
    root.createDirectory();
    writeFile(root.getChildFile("attack.wav"), 16);
    writeFile(root.getChildFile("release.wav"), 16);
    writeFile(root.getChildFile("deep.wav"), 24);
    mp::OrganModel model;
    int id = 0;
    for (const char* name : {"attack.wav", "release.wav", "deep.wav"}) {
      mp::SampleRef ref;
      ref.sampleId = ++id;
      ref.fileName = name;
      model.samples[ref.sampleId] = ref;
    }
    auto& rank = model.ranks[1];
    rank.rankId = 1;
    for (int p = 0; p < 2; ++p) {
      rank.pipes.emplace_back();
      rank.pipes.back().layers.emplace_back();
      auto& layer = rank.pipes.back().layers.back();
      layer.attacks.emplace_back();
      layer.attacks.back().sample.sampleId = p == 0 ? 1 : 3;
      if (p == 0) {
        layer.releases.emplace_back();
        layer.releases.back().sample.sampleId = 2;
      }
    }

    struct Case {
      const char* name;
      std::function<void(L&)> set;
      bool mono;
    };
    const auto pitch = [](double ratio) { return [ratio](mp::Id, double) { return ratio; }; };
    const Case cases[] = {
        {"as recorded", [](L&) {}, false},
        {"in mono", [](L& l) { l.setLoadMono(true); }, true},
        {"with short releases", [](L& l) { l.setReleaseMaxMs(500); }, false},
        {"at another rate", [](L& l) { l.setLoadSampleRate(44100.0); }, false},
        {"at its pipe's pitch", [&](L& l) { l.setBake(48000.0, pitch(1.01), "a"); }, false},
        {"at its pipe's pitch in mono", [&](L& l) { l.setLoadMono(true); l.setBake(48000.0, pitch(1.01), "a"); }, true},
        {"at the device's rate", [&](L& l) { l.setBake(44100.0, pitch(1.0), "a"); }, false},
    };
    int64_t coded[2][2] = {};  // retuned or not, mono or not
    for (const auto storage : {mp::SampleStorage::Int24, mp::SampleStorage::Int20})
      for (const Case& k : cases)
        for (const bool code : {false, true}) {
          if (code && storage != mp::SampleStorage::Int24) continue;
          L lib;
          lib.setLoadThreads(1);
          lib.setCacheMode(L::CacheMode::Off);
          lib.setStorage(storage);
          lib.setCodeSamples(code);
          k.set(lib);
          const auto report = lib.loadAll(model, root.getFullPathName().toStdString(), 0, mp::LoopSelection::Longest);
          MP_CHECK(report.loaded == 3, std::string("every file loads ") + k.name);
          const mp::SampleBuffer* held = lib.provider()(1);
          MP_CHECK(held != nullptr, "the attack is held");
          if (code) {
            const bool retuned = std::string(k.name).find("pitch") != std::string::npos;
            if (std::string(k.name).find("rate") == std::string::npos && std::string(k.name).find("releases") == std::string::npos)
              coded[retuned ? 1 : 0][k.mono ? 1 : 0] = held->residentBytes();
            continue;
          }
          for (mp::Id s : {1, 2}) {
            const mp::SampleBuffer* b = lib.provider()(s);
            const int64_t whole = b->numFrames * (k.mono ? 1 : 2) * 2;
            MP_CHECK(b->residentBytes() == whole, (s == 1 ? "the attack " : "the release ") + std::string(k.name) +
                                                      " takes two bytes a sample: " + std::to_string(b->residentBytes()) +
                                                      " of " + std::to_string(whole));
          }
          const mp::SampleBuffer* deep = lib.provider()(3);
          MP_CHECK(deep->residentBytes() > deep->numFrames * (k.mono ? 1 : 2) * 2, std::string("a 24-bit file keeps its width ") + k.name);
          // The estimate before the load says the same.
          L::SampleShape shape;
          shape.frames = kFrames;
          shape.channels = 2;
          shape.rate = 48000.0;
          shape.bits = 16;
          // It knows the device's rate; the pitch, one in a hundred here, it leaves out.
          const double said = static_cast<double>(lib.residentBytes(shape));
          const double loose = std::string(k.name).find("pitch") != std::string::npos ? 0.011 : 0.001;
          MP_CHECK(std::abs(said / static_cast<double>(held->residentBytes()) - 1.0) < loose,
                   std::string("the estimate agrees ") + k.name + ": " + std::to_string(said));
          if (std::string(k.name) != "in mono" || storage != mp::SampleStorage::Int24) continue;
          // The mix of the two channels, to half a count, leaning neither way.
          double worst = 0.0, lean = 0.0;
          for (int i = 0; i < kFrames; ++i) {
            const double mix = 0.5 * (countAt(0, i) + countAt(1, i));
            const double off = held->pcm16[static_cast<size_t>(i)] * static_cast<double>(held->pcmScale) * 32768.0 - mix;
            worst = std::max(worst, std::abs(off));
            lean += mix > 0.0 ? off : -off;
          }
          MP_CHECK(worst < 0.501, "the mono sample is the mix to half a count, off by " + std::to_string(worst));
          MP_CHECK(std::abs(lean / kFrames) < 0.01, "and as often under as over it: " + std::to_string(lean / kFrames));
        }
    for (int retuned = 0; retuned < 2; ++retuned) {
      const double share = static_cast<double>(coded[retuned][1]) / static_cast<double>(coded[retuned][0]);
      std::printf("        compressed, %s: mono takes %.0f %% of stereo\n", retuned ? "retuned" : "as recorded", 100.0 * share);
      MP_CHECK(share < 0.62, "compressed, mono takes about half of stereo: " + std::to_string(share));
    }
    root.deleteRecursively();
  }
};
SixteenBitFilesTest g_sixteenBitFiles;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
