// Single ranks held in mono (#1807): half the memory, the average of the two
// channels, a cache of its own, and stereo kept wherever a stereo rank plays
// the same file. The Mono ticks and the two buttons in Organ settings.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_audio/SampleLibrary.h"
#include "../src/mp_ui/OrganSettings.h"

#include <cmath>

using mp::test::Category;

namespace {

void writeStereo(const juce::File& f, float left, float right) {
  juce::WavAudioFormat wav;
  std::unique_ptr<juce::FileOutputStream> os(f.createOutputStream());
  std::unique_ptr<juce::AudioFormatWriter> w(
      wav.createWriterFor(os.release(), 48000.0, 2, 24, juce::StringPairArray(), 0));
  juce::AudioBuffer<float> tone(2, 48000);
  for (int i = 0; i < 48000; ++i) {
    const float s = static_cast<float>(std::sin(2.0 * 3.141592653589793 * 440.0 * i / 48000.0));
    tone.setSample(0, i, left * s);
    tone.setSample(1, i, right * s);
  }
  w->writeFromAudioSampleBuffer(tone, 0, 48000);
}

juce::TextButton* button(juce::Component& root, const juce::String& text) {
  for (auto* c : root.getChildren()) {
    if (auto* b = dynamic_cast<juce::TextButton*>(c); b != nullptr && b->getButtonText() == text) return b;
    if (auto* deeper = button(*c, text)) return deeper;
  }
  return nullptr;
}

void monoTicks(juce::Component& root, std::vector<juce::ToggleButton*>& out) {
  for (auto* c : root.getChildren()) {
    if (auto* b = dynamic_cast<juce::ToggleButton*>(c); b != nullptr && b->getButtonText() == "Mono") out.push_back(b);
    monoTicks(*c, out);
  }
}

}  // namespace

class MonoRanksLoadTest final : public mp::test::Test {
public:
  MonoRanksLoadTest() : Test("functional.samples.mono-ranks", Category::Functional) {}

  void run() override {
    using L = mp::SampleLibrary;
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_mono_ranks");
    root.deleteRecursively();
    const auto cacheDir = root.getChildFile("cache");
    cacheDir.createDirectory();
    writeStereo(root.getChildFile("a.wav"), 0.5f, 0.1f);
    writeStereo(root.getChildFile("ar.wav"), 0.4f, 0.2f);
    writeStereo(root.getChildFile("b.wav"), 0.5f, 0.1f);
    writeStereo(root.getChildFile("shared.wav"), 0.5f, 0.1f);

    // Rank 1: an attack and a release of its own, and a file rank 2 plays too,
    // under another sample. Rank 2: a file of its own.
    mp::OrganModel model;
    const auto sample = [&](mp::Id id, const char* file) {
      mp::SampleRef ref;
      ref.sampleId = id;
      ref.fileName = file;
      model.samples[id] = ref;
    };
    sample(1, "a.wav");
    sample(2, "ar.wav");
    sample(3, "shared.wav");
    sample(4, "b.wav");
    sample(5, "shared.wav");
    const auto pipe = [&](mp::Id rankId, mp::Id attack, mp::Id release) {
      auto& rank = model.ranks[rankId];
      rank.rankId = rankId;
      rank.pipes.emplace_back();
      rank.pipes.back().layers.emplace_back();
      auto& layer = rank.pipes.back().layers.back();
      layer.attacks.emplace_back();
      layer.attacks.back().sample.sampleId = attack;
      if (release != 0) {
        layer.releases.emplace_back();
        layer.releases.back().sample.sampleId = release;
      }
    };
    pipe(1, 1, 2);
    pipe(1, 3, 0);
    pipe(2, 4, 0);
    pipe(2, 5, 0);

    MP_CHECK(L::monoSamplesOf(model, {}).empty(), "no mono rank, no mono sample");
    MP_CHECK((L::monoSamplesOf(model, {1}) == std::unordered_set<mp::Id>{1, 2}),
             "a mono rank's own samples, without the file a stereo rank plays");
    MP_CHECK((L::monoSamplesOf(model, {1, 2}) == std::unordered_set<mp::Id>{1, 2, 3, 4, 5}),
             "with both ranks mono, the shared file too");

    const auto load = [&](L& lib, std::set<mp::Id> mono, bool stream) {
      lib.setLoadThreads(1);
      lib.setStorage(mp::SampleStorage::Int24);
      lib.setCacheDir(cacheDir.getFullPathName().toStdString());
      lib.setCacheMode(L::CacheMode::PerOrgan);
      lib.setCacheIdentity("Organ-1", "definition 00aa|100");
      lib.setStreamReleases(stream);
      lib.setStreamHeadFrames(4096);
      lib.setMonoRanks(std::move(mono));
      const auto report = lib.loadAll(model, root.getFullPathName().toStdString(), 0, mp::LoopSelection::Longest);
      lib.finishCacheWrite(false);
      MP_CHECK(report.loaded == 5, "every sample loads, got " + std::to_string(report.loaded));
    };
    const auto channels = [](const L& lib, mp::Id id) {
      const auto* b = lib.provider()(id);
      return b != nullptr ? b->numChannels : 0;
    };
    int64_t whole = 0;
    {
      L lib;
      load(lib, {}, false);
      whole = lib.residentBytes();
      for (mp::Id id = 1; id <= 5; ++id) MP_CHECK(channels(lib, id) == 2, "stereo as recorded");
    }
    // Twice: read from the files, though a stereo cache is there, then from
    // the cache that load wrote.
    for (int pass = 0; pass < 2; ++pass) {
      const std::string from = pass == 0 ? " (files)" : " (cache)";
      L lib;
      load(lib, {1}, false);
      MP_CHECK(channels(lib, 1) == 1 && channels(lib, 2) == 1, "the mono rank's attack and release in mono" + from);
      MP_CHECK(channels(lib, 3) == 2 && channels(lib, 4) == 2 && channels(lib, 5) == 2, "the others in stereo" + from);
      // Four files of the same length: two of them at half their size.
      MP_CHECK(std::abs(static_cast<double>(lib.residentBytes()) / static_cast<double>(whole) - 0.75) < 0.01,
               "a quarter less memory" + from);
    }
    {
      // Back in stereo: the mono cache is not taken for it.
      L lib;
      load(lib, {}, false);
      MP_CHECK(channels(lib, 1) == 2 && lib.residentBytes() == whole, "back to stereo at the next load");
    }
    // A streamed release: its tail is mixed down as its head is, from the
    // files and from the cache.
    for (int pass = 0; pass < 2; ++pass) {
      L lib;
      load(lib, {1}, true);
      const auto* b = lib.provider()(2);
      MP_CHECK(b != nullptr && b->tail != nullptr && b->numChannels == 1, "a streamed mono release keeps its tail");
    }
    {
      // The estimate halves with it.
      L lib;
      L::ShapeJob job;
      job.path = root.getChildFile("a.wav").getFullPathName().toStdString();
      const auto shape = L::readShape(job);
      MP_CHECK(lib.residentBytes(shape, true) * 2 == lib.residentBytes(shape), "the estimate of a mono rank is half");
    }
    root.deleteRecursively();
  }
};
static MonoRanksLoadTest g_monoRanksLoad;

class MonoRanksPanelTest final : public mp::test::Test {
public:
  MonoRanksPanelTest() : Test("functional.ui.mono-ranks", Category::Functional) {}

  void run() override {
    juce::MessageManager::getInstance();
    const auto data = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-mono-ranks-ui");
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
      mp::ui::StopsLoadPanel panel(proc, {});
      panel.setSize(900, 600);
      std::vector<juce::ToggleButton*> ticks;
      monoTicks(panel, ticks);
      auto* mono = button(panel, "Shown ranks mono");
      auto* stereo = button(panel, "Shown ranks stereo");
      MP_CHECK(ticks.size() == proc.organModel().ranks.size() && mono != nullptr && stereo != nullptr,
               "a Mono tick on every rank, and the two buttons");
      if (ticks.empty() || mono == nullptr || stereo == nullptr) return;
      MP_CHECK(proc.monoRanks().empty() && !ticks[0]->getToggleState(), "stereo at first");

      juce::TextEditor* filter = nullptr;
      for (auto* c : panel.getChildren())
        if (auto* t = dynamic_cast<juce::TextEditor*>(c)) filter = t;
      MP_CHECK(filter != nullptr, "the filter is there");
      if (filter == nullptr) return;
      filter->setText("clunk", juce::dontSendNotification);
      filter->onTextChange();
      mono->onClick();
      MP_CHECK(proc.monoRanks() == std::set<mp::Id>{92}, "only the rank the filter shows");
      filter->setText({}, juce::dontSendNotification);
      filter->onTextChange();
      mono->onClick();
      MP_CHECK(proc.monoRanks() == (std::set<mp::Id>{91, 92}), "every rank with no filter");
      filter->setText("blower", juce::dontSendNotification);
      filter->onTextChange();
      stereo->onClick();
      MP_CHECK(proc.monoRanks() == std::set<mp::Id>{92}, "and back to stereo for the one shown");
      MP_CHECK(proc.saveSettings(), "saved with the organ");
    }
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(odf, 0, true).ok && proc.monoRanks() == std::set<mp::Id>{92},
               "the choice comes back with the organ");
    }
  }
};
static MonoRanksPanelTest g_monoRanksPanel;

#endif  // MP_TEST_HAS_AUDIO
