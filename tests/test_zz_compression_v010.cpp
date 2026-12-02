// The real-set compression probe of #1343, on 0.10.0 as it shipped: the same
// passage, figures and bit-for-bit check as on the compression branch, for a
// comparison of the two. Runs only when MP_PROBE_ODF names a definition.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_set>
#include <vector>

namespace {

using mp::test::Category;

const char* probeDefinition() {
  const char* p = std::getenv("MP_PROBE_ODF");
  return p != nullptr && *p != 0 ? p : nullptr;
}

struct Rig {
  mp::MasterpieceProcessor proc;
  juce::AudioBuffer<float> buf{2, 256};
  mp::MasterpieceProcessor::LoadResult last;
  void block(const juce::MidiBuffer& m = {}) {
    buf.clear();
    juce::MidiBuffer copy(m);
    proc.processBlock(buf, copy);
  }
  void blocks(int n) {
    for (int i = 0; i < n; ++i) block();
  }
  bool load(const char* path) {
    proc.prepareToPlay(48000.0, 256);
    juce::File odf(juce::String::fromUTF8(path));
    // A package as it ships: opened, and its first definition played from
    // the archive.
    if (odf.hasFileExtension(".rar")) {
      juce::String error;
      const auto definitions = proc.openPackagedOrgan(odf, error);
      if (definitions.isEmpty()) {
        std::printf("    package did not open: %s\n", error.toRawUTF8());
        return false;
      }
      odf = definitions[0];
      std::printf("    package definition: %s\n", odf.getFileName().toRawUTF8());
    }
    last = proc.loadOrgan(odf, 0, false);
    if (!last.ok) return false;
    blocks(1200);  // the blower and the start-up chains, 6 s
    return true;
  }
  // Tone pipes heard: their voices. A set whose samples are not on this
  // machine sounds nothing, and there the pallets of tone pipes open stand in
  // (on a set whose pallets open with the key whatever is drawn, as
  // Friesach's do, they say nothing).
  struct Heard {
    int voices = 0;
    int pallets = 0;
  };
  Heard tonePipes() const {
    Heard h;
    h.voices = proc.soundingTonePipes();
    for (const auto& [rankId, rank] : proc.organModel().ranks) {
      (void)rankId;
      if (rank.isNoise || rank.noiseEffect) continue;
      for (const auto& pipe : rank.pipes)
        if (pipe.palletSwitchId != 0 && proc.switchEngaged(pipe.palletSwitchId)) ++h.pallets;
    }
    return h;
  }
};

// Lossless compression on a real set (#1343): each level's memory, load
// time and render time against plain, and the render the same to the bit.
// Every playable stop drawn, a passage on the first manual: eight chords of
// eight keys, each held 250 blocks of 256 frames (1.3 s at 48 kHz), then the
// releases, 2,400 blocks in all. Played three times: the first pass decodes
// every attack, the next two read loops already decoded; the time is the
// first pass and the fastest. Every sample of the first pass is compared.
class RealSetCompressionProbe final : public mp::test::Test {
public:
  RealSetCompressionProbe() : Test("probe.real-set.compression", Category::Functional) {}
  void run() override {
    const char* path = probeDefinition();
    if (path == nullptr) return;
    struct Result {
      double loadSeconds = 0, renderSeconds = 0, firstSeconds = 0;
      int64_t bytes = 0;
      std::vector<float> out;
    };
    // The width plain samples are held at: 24 bits unless a run asks for
    // another, to see how much of plain's cost is reading memory.
    mp::SampleStorage plainStorage = mp::SampleStorage::Int24;
    const auto measure = [&](bool coded, mp::SplitRiceLevel level, Result& res) {
      Rig r;
      // A run on packages keeps each setting's samples in a cache, so only
      // the first load reads the archive.
      if (const char* dir = std::getenv("MP_PROBE_CACHE_DIR"); dir != nullptr && *dir != 0) {
        mp::MasterpieceProcessor::setCacheDirectoryForTests(juce::File(juce::String::fromUTF8(dir)));
        r.proc.overrideCacheMode(mp::SampleLibrary::CacheMode::PerOrgan);
      } else {
        r.proc.overrideCacheMode(mp::SampleLibrary::CacheMode::Off);
      }
      if (!coded) r.proc.setSampleStorage(plainStorage);
      r.proc.setCodeSamples(coded);
      r.proc.setCodeLevel(level);
      const auto t0 = std::chrono::steady_clock::now();
      if (!r.load(path)) return false;
      res.loadSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
      res.bytes = r.proc.sampleLibrary().residentBytes();
      std::printf("    load: %d of %d samples, %d missing, %d failed, %zu resident, stopped at the memory limit %d\n",
                  r.last.samples.loaded, r.last.samples.wanted, r.last.samples.missing, r.last.samples.failed,
                  r.proc.sampleLibrary().residentCount(), r.last.outOfMemory ? 1 : 0);
      for (const auto& s : r.proc.stopList()) r.proc.setStopEngaged(s.stopId, s.playable && !s.control);
      mp::Id first = 0;
      for (const auto& [id, kb] : r.proc.organModel().keyboards) {
        (void)kb;
        if (first == 0 || id < first) first = id;
      }
      r.proc.clearChannelAssignments();
      r.proc.setKeyboardForChannel(1, first);
      r.blocks(40);
      static constexpr int kChord[8] = {36, 43, 48, 55, 60, 64, 67, 72};
      static constexpr int kShift[8] = {0, 5, 7, 2, 9, 4, 11, 3};
      res.out.clear();
      res.renderSeconds = 1e9;
      for (int pass = 0; pass < 3; ++pass) {
        double seconds = 0;
        for (int b = 0; b < 2400; ++b) {
          juce::MidiBuffer events;
          if (b % 250 == 0 && b <= 2000) {
            const int k = b / 250;
            if (k > 0)
              for (const int n : kChord) events.addEvent(juce::MidiMessage::noteOff(1, n + kShift[k - 1]), 0);
            if (k < 8)
              for (const int n : kChord) events.addEvent(juce::MidiMessage::noteOn(1, n + kShift[k], 0.8f), 0);
          }
          const auto s0 = std::chrono::steady_clock::now();
          r.block(events);
          seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - s0).count();
          if (pass == 0)
            for (int c = 0; c < 2; ++c) {
              const float* d = r.buf.getReadPointer(c);
              res.out.insert(res.out.end(), d, d + r.buf.getNumSamples());
            }
        }
        if (pass == 0) res.firstSeconds = seconds;
        res.renderSeconds = std::min(res.renderSeconds, seconds);
        if (coded) std::printf("    pass %d: %.3f s\n", pass + 1, seconds);
      }
      return true;
    };
    Result plain;
    MP_CHECK(measure(false, mp::SplitRiceLevel::Medium, plain), std::string("the set loads: ") + path);
    std::printf("  plain: %.0f MB, load %.1f s, render %.3f s first, %.3f s fastest, %zu samples\n",
                static_cast<double>(plain.bytes) / 1e6, plain.loadSeconds, plain.firstSeconds, plain.renderSeconds,
                plain.out.size());
    // Plain at other widths: 16 bits reads two bytes a sample, floats four.
    // How the cost follows the width says how much of it is memory.
    if (std::getenv("MP_PROBE_STORAGES") != nullptr) {
      for (const auto storage : {mp::SampleStorage::Int16, mp::SampleStorage::Float32}) {
        plainStorage = storage;
        Result w;
        MP_CHECK(measure(false, mp::SplitRiceLevel::Medium, w), "the set loads at another width");
        std::printf("  plain at %s: %.0f MB, render %.3f s first (%.2fx 24-bit), %.3f s fastest (%.2fx 24-bit)\n",
                    storage == mp::SampleStorage::Int16 ? "16 bits" : "float", static_cast<double>(w.bytes) / 1e6,
                    w.firstSeconds, w.firstSeconds / plain.firstSeconds, w.renderSeconds,
                    w.renderSeconds / plain.renderSeconds);
      }
      plainStorage = mp::SampleStorage::Int24;
      return;
    }
    // Plain again: a set that renders differently each time it loads
    // differs from itself, and no level can match it.
    if (std::getenv("MP_PROBE_PLAIN_TWICE") != nullptr) {
      Result again;
      MP_CHECK(measure(false, mp::SplitRiceLevel::Medium, again), "the set loads again");
      size_t differ = 0;
      for (size_t i = 0; i < std::min(again.out.size(), plain.out.size()); ++i)
        if (std::memcmp(&again.out[i], &plain.out[i], sizeof(float)) != 0) ++differ;
      std::printf("  plain again: %.0f MB, %zu of %zu samples differ\n", static_cast<double>(again.bytes) / 1e6,
                  differ, again.out.size());
    }
    // Every level is measured before any is judged: one that differs from
    // plain still leaves the others' figures.
    std::string differs;
    for (const auto level : {mp::SplitRiceLevel::Light, mp::SplitRiceLevel::Medium}) {
      Result res;
      MP_CHECK(measure(true, level, res), "the set loads coded");
      size_t differ = 0;
      float worst = 0;
      for (size_t i = 0; i < std::min(res.out.size(), plain.out.size()); ++i)
        if (std::memcmp(&res.out[i], &plain.out[i], sizeof(float)) != 0) {
          ++differ;
          worst = std::max(worst, std::abs(res.out[i] - plain.out[i]));
        }
      std::printf("  %s: %.0f MB (%.2fx smaller), load %.1f s, render %.3f s first (%.2fx plain), %.3f s fastest"
                  " (%.2fx plain); %zu of %zu samples differ, at most %g\n",
                  mp::splitRiceLevelName(level), static_cast<double>(res.bytes) / 1e6,
                  static_cast<double>(plain.bytes) / static_cast<double>(std::max<int64_t>(res.bytes, 1)),
                  res.loadSeconds, res.firstSeconds, res.firstSeconds / plain.firstSeconds, res.renderSeconds,
                  res.renderSeconds / plain.renderSeconds, differ, res.out.size(), static_cast<double>(worst));
      if (res.out.size() != plain.out.size() || differ != 0)
        differs += std::string(differs.empty() ? "" : ", ") + mp::splitRiceLevelName(level);
    }
    MP_CHECK(differs.empty(), "every level renders what plain renders, to the bit; differ: " + differs);
  }
};
static RealSetCompressionProbe g_realSetCompression;

} // namespace

#endif
