// The memory list, the sound list and the short releases of Sample loading:
// what each sets, what is loaded for it, and that all of it is saved.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_audio/SampleLibrary.h"
#include "../src/mp_ui/Settings.h"

#include <cmath>

using mp::test::Category;

namespace {

// A tone that falls by `dbPerSecond` over `seconds`.
void writeDecay(const juce::File& f, double seconds, double dbPerSecond) {
  juce::WavAudioFormat wav;
  std::unique_ptr<juce::FileOutputStream> os(f.createOutputStream());
  std::unique_ptr<juce::AudioFormatWriter> w(
      wav.createWriterFor(os.release(), 48000.0, 2, 24, juce::StringPairArray(), 0));
  const int n = static_cast<int>(seconds * 48000.0);
  juce::AudioBuffer<float> tone(2, n);
  for (int i = 0; i < n; ++i) {
    const double t = i / 48000.0;
    const auto s = static_cast<float>(0.5 * std::pow(10.0, -dbPerSecond * t / 20.0) *
                                      std::sin(2.0 * 3.141592653589793 * 440.0 * t));
    tone.setSample(0, i, s);
    tone.setSample(1, i, s);
  }
  w->writeFromAudioSampleBuffer(tone, 0, n);
}

juce::ComboBox* listWith(juce::Component& panel, const juce::String& item) {
  for (auto* c : panel.getChildren())
    if (auto* box = dynamic_cast<juce::ComboBox*>(c))
      if (box->getNumItems() > 0 && box->getItemText(0) == item) return box;
  return nullptr;
}

}  // namespace

class ShortReleasesTest final : public mp::test::Test {
public:
  ShortReleasesTest() : Test("functional.samples.short-releases", Category::Functional) {}

  void run() override {
    using L = mp::SampleLibrary;
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_short_releases");
    root.deleteRecursively();
    const auto cacheDir = root.getChildFile("cache");
    cacheDir.createDirectory();
    writeDecay(root.getChildFile("attack.wav"), 1.0, 0.0);
    writeDecay(root.getChildFile("dry.wav"), 4.0, 80.0);    // 40 dB down at half a second
    writeDecay(root.getChildFile("church.wav"), 4.0, 10.0);  // 20 dB down at two seconds
    writeDecay(root.getChildFile("noise.wav"), 4.0, 80.0);

    mp::OrganModel model;
    const char* files[] = {"attack.wav", "dry.wav", "church.wav", "noise.wav", "attack.wav"};
    for (int i = 0; i < 5; ++i) {
      mp::SampleRef ref;
      ref.sampleId = i + 1;
      ref.fileName = files[i];
      model.samples[i + 1] = ref;
    }
    const auto pipe = [&](mp::Id rankId, mp::Id attack, std::vector<std::pair<mp::Id, int>> releases, bool noise) {
      auto& rank = model.ranks[rankId];
      rank.rankId = rankId;
      rank.noiseEffect = noise;
      rank.pipes.emplace_back();
      rank.pipes.back().layers.emplace_back();
      auto& layer = rank.pipes.back().layers.back();
      layer.attacks.emplace_back();
      layer.attacks.back().sample.sampleId = attack;
      for (const auto& [id, hold] : releases) {
        layer.releases.emplace_back();
        layer.releases.back().sample.sampleId = id;
        layer.releases.back().holdTimeMsHigh = hold;
      }
    };
    pipe(1, 1, {{2, 200}, {3, INT32_MAX}}, false);
    pipe(2, 1, {{3, INT32_MAX}}, false);
    pipe(3, 5, {{4, INT32_MAX}}, true);
    MP_CHECK((L::shortReleaseSamplesOf(model) == std::unordered_set<mp::Id>{1, 2, 3}), "a noise's samples stay whole");

    L first;
    first.setShortReleases(true);
    MP_CHECK(first.releasesLoaded() == L::ReleaseChoice::Shortest, "short releases load the shortest one");
    mp::OrganModel kept = model;
    L::pruneReleases(kept, first.releasesLoaded());
    MP_CHECK(kept.ranks[1].pipes[0].layers[0].releases.size() == 1 &&
                 kept.ranks[1].pipes[0].layers[0].releases[0].sample.sampleId == 2,
             "of two releases, the short key press's");
    MP_CHECK(kept.ranks[2].pipes[0].layers[0].releases.size() == 1, "an only release stays");

    const auto load = [&](L& lib, bool shortOnes, bool stream) {
      lib.setLoadThreads(1);
      lib.setStorage(mp::SampleStorage::Int24);
      lib.setCacheDir(cacheDir.getFullPathName().toStdString());
      lib.setCacheMode(L::CacheMode::PerOrgan);
      lib.setCacheIdentity("Organ-1", "definition 00aa|100");
      lib.setStreamReleases(stream);
      lib.setShortReleases(shortOnes);
      const auto report = lib.loadAll(model, root.getFullPathName().toStdString(), 0, mp::LoopSelection::Longest);
      lib.finishCacheWrite(false);
      MP_CHECK(report.loaded == 5, "every sample loads, got " + std::to_string(report.loaded));
    };
    const auto seconds = [](const L& lib, mp::Id id) {
      const auto* b = lib.provider()(id);
      return b != nullptr ? static_cast<double>(b->numFrames) / 48000.0 : 0.0;
    };
    {
      L lib;
      load(lib, false, false);
      MP_CHECK(std::abs(seconds(lib, 2) - 4.0) < 0.001, "whole at first");
    }
    for (int pass = 0; pass < 2; ++pass) {
      const std::string from = pass == 0 ? " (files)" : " (cache)";
      L lib;
      load(lib, true, false);
      MP_CHECK(seconds(lib, 2) > 0.5 && seconds(lib, 2) < 0.75,
               "a dry release ends where it has died away, " + std::to_string(seconds(lib, 2)) + " s" + from);
      MP_CHECK(std::abs(seconds(lib, 3) - 2.0) < 0.001, "a church's stops at 2 s" + from);
      MP_CHECK(std::abs(seconds(lib, 4) - 4.0) < 0.001, "a noise's stays whole" + from);
      MP_CHECK(std::abs(seconds(lib, 1) - 1.0) < 0.001, "an attack stays whole" + from);
      const auto* b = lib.provider()(3);
      MP_CHECK(b != nullptr && std::abs(b->sample(b->numFrames - 1, 0)) < 1.0e-4f, "and ends in silence" + from);
    }
    {
      L lib;
      load(lib, true, true);
      const auto* b = lib.provider()(3);
      MP_CHECK(b != nullptr && b->tail == nullptr, "a short release is held, not read from disk");
    }
    {
      L lib;
      lib.setShortReleases(true);
      L::ShapeJob job;
      job.path = root.getChildFile("church.wav").getFullPathName().toStdString();
      job.releaseOnly = true;
      job.keptBy = L::kKeptByShortest;
      const auto shape = L::readShape(job);
      MP_CHECK(lib.residentBytes(shape) == 2 * 48000 * 2 * 3, "the estimate counts 2 s, got " +
                                                                   std::to_string(lib.residentBytes(shape)));
    }
    root.deleteRecursively();
  }
};
static ShortReleasesTest g_shortReleases;

class PedalRanksTest final : public mp::test::Test {
public:
  PedalRanksTest() : Test("functional.samples.mono-pedal", Category::Functional) {}

  void run() override {
    mp::OrganModel model;
    model.divisions[1] = {1, "Pedal", 0, {}, {}};
    model.divisions[2] = {2, "Great", 1, {}, {}};
    model.divisions[3] = {3, "Noises", 0, {}, {}};
    for (mp::Id id = 1; id <= 5; ++id) model.ranks[id].rankId = id;
    model.ranks[4].noiseEffect = true;
    const auto stop = [&](mp::Id id, mp::Id division, std::vector<mp::Id> ranks) {
      auto& s = model.stops[id];
      s.stopId = id;
      s.divisionId = division;
      for (const mp::Id r : ranks) {
        s.ranks.emplace_back();
        s.ranks.back().rankId = r;
      }
    };
    stop(1, 1, {1, 3});
    stop(2, 2, {2, 3});
    stop(3, 3, {5});
    MP_CHECK((mp::MasterpieceProcessor::pedalAndNoiseRanks(model) == std::set<mp::Id>{1, 4}),
             "the pedal's own rank and the noise; a rank a manual shares stays stereo");
    // A pedal stop's recordings with the tremulant, and the ranks behind its pallets.
    for (mp::Id id = 6; id <= 8; ++id) model.ranks[id].rankId = id;
    model.stops[1].ranks.front().alternateRankId = 6;
    model.stops[1].palletRanks = {7, 8};
    model.stops[2].palletRanks = {8};
    MP_CHECK((mp::MasterpieceProcessor::pedalAndNoiseRanks(model) == std::set<mp::Id>{1, 4, 6, 7}),
             "every rank the pedal alone sounds");
  }
};
static PedalRanksTest g_pedalRanks;

class MemoryPresetsTest final : public mp::test::Test {
public:
  MemoryPresetsTest() : Test("functional.ui.memory-presets", Category::Functional) {}

  void run() override {
    juce::MessageManager::getInstance();
    const auto data = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-memory-presets");
    data.deleteRecursively();
    data.createDirectory();
    struct Restore {
      juce::File previous, data;
      ~Restore() {
        mp::setDataFolder(previous);
        data.deleteRecursively();
      }
    } restore{mp::dataFolder(), data};
    mp::setDataFolder(data);
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/m24.expression.Organ_Hauptwerk_xml");
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads");
      mp::ui::EnginePanel panel(proc);
      panel.setSize(770, 1350);
      auto* memory = listWith(panel, "Uncompressed");
      auto* sound = listWith(panel, "Full stereo");
      MP_CHECK(memory != nullptr && sound != nullptr, "the Memory and Sound lists");
      if (memory == nullptr || sound == nullptr) return;
      MP_CHECK(memory->getSelectedId() == 1 && sound->getSelectedId() == 1, "uncompressed stereo at first");
      const auto choose = [](juce::ComboBox& box, int id) {
        box.setSelectedId(id, juce::dontSendNotification);
        box.onChange();
      };
      proc.setStreamReleases(true);
      choose(*memory, 2);
      MP_CHECK(proc.codeSamples() && proc.codeLevel() == mp::SplitRiceLevel::Adaptive &&
                   proc.codeLossy() == mp::LossyLevel::None,
               "Adaptive compression");
      choose(*memory, 3);
      MP_CHECK(proc.codeLevel() == mp::SplitRiceLevel::Medium && proc.codeLossy() == mp::LossyLevel::None,
               "Full compression, lossless");
      choose(*memory, 4);
      MP_CHECK(proc.codeSamples() && proc.codeLossy() == mp::LossyLevel::Light, "Lossy compression");
      MP_CHECK(proc.sampleStorage() == mp::SampleStorage::Int24, "every one as recorded");
      MP_CHECK(proc.streamReleases(), "releases from disk are a choice of their own");
      choose(*sound, 3);
      MP_CHECK(proc.loadMono() && !proc.monoPedal(), "All mono");
      choose(*sound, 2);
      MP_CHECK(!proc.loadMono() && proc.monoPedal(), "Mono pedal");
      proc.setShortReleases(true);
      MP_CHECK(proc.saveSettings(), "saved with the organ");
    }
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads again");
      MP_CHECK(proc.codeSamples() && proc.codeLossy() == mp::LossyLevel::Light, "lossy compression comes back");
      MP_CHECK(proc.monoPedal() && proc.shortReleases(), "and the mono pedal and the short releases");
      mp::ui::EnginePanel panel(proc);
      auto* memory = listWith(panel, "Uncompressed");
      MP_CHECK(memory != nullptr && memory->getSelectedId() == 4, "shown as Lossy compression");
      proc.setSampleStorage(mp::SampleStorage::Int16);
      mp::ui::EnginePanel custom(proc);
      memory = listWith(custom, "Uncompressed");
      MP_CHECK(memory != nullptr && memory->getText() == "Custom", "16-bit samples show as Custom");
    }
  }
};
static MemoryPresetsTest g_memoryPresets;

#endif  // MP_TEST_HAS_AUDIO
