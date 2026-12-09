// The voicing shelf at load (#1585): a sample asked for its layer's shelf
// holds the frames the voice's filter gives, and a layer marked as baked
// starts its voices with no filter.
#include "MpTest.h"

#include "../src/mp_core/VoicingShelf.h"
#include "../src/mp_sampler/VoiceEngine.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#ifdef MP_TEST_HAS_AUDIO
#include "../src/mp_audio/SampleLibrary.h"
#include "../src/mp_core/LoadProgress.h"

#include <memory>
#endif

using mp::test::Category;

class BakedShelfVoiceTest final : public mp::test::Test {
public:
  BakedShelfVoiceTest() : Test("functional.voice.baked-shelf", Category::Functional) {}

  static bool startsWithShelf(bool baked) {
    mp::SampleBuffer tone;
    tone.numChannels = 1;
    tone.numFrames = 4800;
    tone.sampleRate = 48000.0;
    tone.frames.assign(4800, 0.1f);
    mp::Pipe pipe;
    mp::PipeLayer layer;
    layer.layerId = 1;
    layer.voicingShelfDb = 4.0;
    layer.voicingShelfKHz = 2.0;
    layer.voicingShelfWidthPct = 100.0;
    layer.voicingShelfBaked = baked;
    mp::AttackSample a;
    a.id = 11;
    a.sample.sampleId = 1;
    layer.attacks.push_back(a);
    pipe.pipeId = 100;
    pipe.midiNote = 69;
    pipe.layers.push_back(std::move(layer));
    mp::VoiceEngine eng;
    eng.prepare(48000.0, 8, 2, 256);
    eng.setSampleProvider([&tone](mp::Id id) -> const mp::SampleBuffer* { return id == 1 ? &tone : nullptr; });
    mp::VoiceStart st;
    st.pipe = &pipe;
    st.layer = &pipe.layers[0];
    st.velocity = 64;
    st.ratio = 1.0;
    st.gain = 1.0f;
    const int slot = eng.startVoice(st, 1);
    return slot >= 0 && eng.voice(slot).shelf;
  }

  void run() override {
    MP_CHECK(startsWithShelf(false), "a layer with a shelf starts its voice with the filter");
    MP_CHECK(!startsWithShelf(true), "a layer whose shelf is in its samples starts its voice with no filter");
  }
};
static BakedShelfVoiceTest g_bakedShelfVoice;

#ifdef MP_TEST_HAS_AUDIO

class BakedShelfLoadTest final : public mp::test::Test {
public:
  BakedShelfLoadTest() : Test("functional.samples.baked-shelf", Category::Functional) {}

  static constexpr int kFrames = 24000;

  static std::vector<float> noise(float level) {
    std::vector<float> v(static_cast<size_t>(kFrames));
    uint32_t s = 2463534242u;
    for (float& x : v) {
      s = s * 1664525u + 1013904223u;
      x = level * static_cast<float>(static_cast<int32_t>(s)) / 2147483648.0f;
    }
    return v;
  }

  static bool writeWav(const juce::File& f, const std::vector<float>& mono) {
    f.getParentDirectory().createDirectory();
    f.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::FileOutputStream> os(f.createOutputStream());
    if (os == nullptr) return false;
    std::unique_ptr<juce::AudioFormatWriter> w(
        wav.createWriterFor(os.get(), 48000.0, 1, 24, juce::StringPairArray(), 0));
    if (w == nullptr) return false;
    os.release();
    const float* ch[1] = {mono.data()};
    return w->writeFromFloatArrays(ch, 1, kFrames);
  }

  static double stored(const mp::SampleBuffer& b, size_t i) {
    if (!b.pcm24.empty()) return static_cast<double>(static_cast<float>(b.pcm24[i])) * static_cast<double>(b.pcmScale);
    if (!b.pcm16.empty()) return static_cast<double>(b.pcm16[i]) * static_cast<double>(b.pcmScale);
    if (!b.pcm20.empty()) return static_cast<double>(mp::pcm20At(b.pcm20.data(), i)) * static_cast<double>(b.pcmScale);
    return static_cast<double>(b.frames[i]);
  }

  struct Loaded {
    std::unique_ptr<mp::SampleLibrary> lib;
    const mp::SampleBuffer* buf = nullptr;
  };

  static Loaded load(const juce::File& root, mp::SampleStorage storage, double db) {
    mp::OrganModel model;
    mp::SampleRef ref;
    ref.sampleId = 1;
    ref.fileName = "shelf.wav";
    model.samples[1] = ref;
    Loaded l;
    l.lib = std::make_unique<mp::SampleLibrary>();
    l.lib->setLoadThreads(1);
    l.lib->setStorage(storage);
    if (db != 0.0)
      l.lib->setEqBake(
          [db](mp::Id, mp::SampleLibrary::ShelfAsk& ask) {
            ask.db = db;
            ask.kHz = 2.0;
            ask.widthPct = 100.0;
            return true;
          },
          "test");
    mp::LoadProgress progress;
    progress.resetBudget(0);
    l.lib->loadAll(model, root.getFullPathName().toStdString(), 0, mp::LoopSelection::Longest, &progress);
    l.buf = l.lib->provider()(1);
    return l;
  }

  // The gap between the frames a load baked and the voice's filter over the
  // plain frames, in dB below the filtered sound.
  void compare(const juce::File& root, mp::SampleStorage storage, double db, const char* name) {
    const Loaded plain = load(root, storage, 0.0);
    const Loaded baked = load(root, storage, db);
    MP_CHECK(plain.buf != nullptr && baked.buf != nullptr, std::string(name) + ": both loads hold the sample");
    if (plain.buf == nullptr || baked.buf == nullptr) return;
    MP_CHECK(!plain.buf->shelvesBaked, std::string(name) + ": a load with no ask leaves the sample as recorded");
    MP_CHECK(baked.buf->shelvesBaked && baked.buf->bakedShelfDb == db,
             std::string(name) + ": the sample says which shelf it holds");
    MP_CHECK(plain.buf->numFrames == kFrames && baked.buf->numFrames == kFrames, std::string(name) + ": every frame is held");
    float q[5];
    mp::voicingShelfFigures(48000.0, 2.0, 100.0, db, q);
    double z1 = 0.0, z2 = 0.0, diff = 0.0, sig = 0.0;
    for (int i = 0; i < kFrames; ++i) {
      const double in = stored(*plain.buf, static_cast<size_t>(i));
      const double o = q[0] * in + z1;
      z1 = q[1] * in - q[3] * o + z2;
      z2 = q[2] * in - q[4] * o;
      const double d = stored(*baked.buf, static_cast<size_t>(i)) - o;
      diff += d * d;
      sig += o * o;
    }
    const double gap = 10.0 * std::log10(std::max(diff, 1.0e-30) / std::max(sig, 1.0e-30));
    std::printf("        %s, %+.0f dB: the baked frames differ %.1f dB below the filtered sound\n", name, db, gap);
    MP_CHECK(gap < -80.0, std::string(name) + ": the baked frames are the filtered ones: " + std::to_string(gap) + " dB");
  }

  void run() override {
    const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_baked_shelf_test");
    root.deleteRecursively();
    // Quiet enough for a boost to stay inside full scale, then loud enough
    // for one to pass it: the storage holds those frames against their peak.
    MP_CHECK(writeWav(root.getChildFile("shelf.wav"), noise(0.2f)), "the quiet file is written");
    compare(root, mp::SampleStorage::Float32, 6.0, "float");
    compare(root, mp::SampleStorage::Int24, 6.0, "24-bit");
    compare(root, mp::SampleStorage::Int24, -6.0, "24-bit");
    compare(root, mp::SampleStorage::Int20, 6.0, "20-bit");
    compare(root, mp::SampleStorage::Int16, 6.0, "16-bit");
    MP_CHECK(writeWav(root.getChildFile("shelf.wav"), noise(0.95f)), "the loud file is written");
    compare(root, mp::SampleStorage::Int24, 9.0, "24-bit past full scale");
    root.deleteRecursively();
  }
};
static BakedShelfLoadTest g_bakedShelfLoad;

#endif
