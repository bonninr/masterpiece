// A real organ's full registration in a long chord and in short ones, written
// to a file and measured: how far over full scale it goes, and what is in it.
// Run by hand, on an organ of this machine:
//   MP_PROBE_ODF=<definition> [MP_FULL_OUT=<wav>] [MP_FULL_RATE=96000]
//   [MP_FULL_ONLY=<parts of stop names, with a | between>] [MP_FULL_REALISM=1..3]
//   [MP_FULL_KEYS=8] mp_tests --only probe.real-set.full-organ
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

namespace {

using mp::test::Category;

int envInt(const char* n, int d) {
  const char* v = std::getenv(n);
  return v != nullptr && *v != 0 ? std::atoi(v) : d;
}

class RealSetFullOrganProbe final : public mp::test::Test {
public:
  RealSetFullOrganProbe() : Test("probe.real-set.full-organ", Category::Functional) {}

  void run() override {
    const char* path = std::getenv("MP_PROBE_ODF");
    if (path == nullptr || *path == 0) return;
    juce::MessageManager::getInstance();
    const auto data = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-full-data");
    data.deleteRecursively();
    data.createDirectory();
    mp::setDataFolder(data);
    const double rate = envInt("MP_FULL_RATE", 96000);
    constexpr int kBlock = 256;
    mp::MasterpieceProcessor proc;
    proc.setRateAndBufferSizeDetails(rate, kBlock);
    proc.prepareToPlay(rate, kBlock);
    proc.licenceAsker = [](const std::string&, const std::string&) { return true; };
    // As every organ's default: a load puts back the default, not the value in force.
    if (const char* tier = std::getenv("MP_FULL_REALISM")) {
      data.getChildFile("settings.mpglobal").replaceWithText(juce::String("windrealism ") + tier + "\n");
      proc.loadGlobalDefaults();
    }
    // Packed without loss, so the whole organ fits in this machine's memory.
    proc.setCodeSamples(true);
    proc.setCodeLevel(mp::SplitRiceLevel::Adaptive);
    const auto loaded = proc.loadOrgan(juce::File(juce::String::fromUTF8(path)), 0, false);
    proc.finishLoadingSamples();  // the probe plays faster than the clock
    MP_CHECK(loaded.ok && !loaded.incomplete, "the whole organ loads: " + std::to_string(loaded.samples.loaded) + " of " +
                                                  std::to_string(loaded.samples.wanted) + " samples");
    if (!loaded.ok || loaded.incomplete) return;
    proc.setPolyphonyLimit(16384);

    std::vector<std::vector<float>> heard(2);
    bool keep = false;
    juce::AudioBuffer<float> buf(2, kBlock);
    const auto block = [&](juce::MidiBuffer m = {}) {
      buf.clear();
      proc.processBlock(buf, m);
      if (keep)
        for (int c = 0; c < 2; ++c)
          heard[static_cast<size_t>(c)].insert(heard[static_cast<size_t>(c)].end(), buf.getReadPointer(c), buf.getReadPointer(c) + kBlock);
    };
    const auto seconds = [&](double s) {
      for (int i = 0; i < static_cast<int>(s * rate / kBlock); ++i) block();
    };
    seconds(6.0);  // the blower and what starts with it

    juce::StringArray only;
    if (const char* names = std::getenv("MP_FULL_ONLY")) only.addTokens(juce::String::fromUTF8(names), "|", "");
    const auto& model = proc.organModel();
    std::vector<mp::Id> drawn;
    for (const bool speaking : {false, true}) {  // what makes the organ work, then its stops
      for (const auto& e : proc.stopList()) {
        const auto st = model.stops.find(e.stopId);
        if (!e.playable || e.control || st == model.stops.end()) continue;
        bool tonal = false;
        for (const auto& rr : st->second.ranks) {
          const auto rk = model.ranks.find(rr.rankId);
          tonal = tonal || (rk != model.ranks.end() && !rk->second.isNoise && !rk->second.noiseEffect);
        }
        if (tonal != speaking) continue;
        const auto sw = model.switches.find(st->second.controllingSwitchId);
        if (sw != model.switches.end() && (sw->second.isTremulant || sw->second.isCoupler)) continue;
        const auto name = juce::String::fromUTF8(e.name.c_str());
        if (speaking && !only.isEmpty() &&
            std::none_of(only.begin(), only.end(), [&](const juce::String& part) { return name.containsIgnoreCase(part); }))
          continue;
        proc.setStopEngaged(e.stopId, true);
        if (speaking) drawn.push_back(e.stopId);
      }
      seconds(2.0);
    }
    int on = 0;
    for (const mp::Id id : drawn) on += proc.stopEngaged(id) ? 1 : 0;

    proc.clearChannelAssignments();
    int channels = 0;
    for (const auto& [id, kb] : model.keyboards)
      if (kb.accessibleForInput && channels < 16) proc.setKeyboardForChannel(++channels, id);
    const int notes[] = {48, 52, 55, 60, 64, 67, 72, 76, 79, 84};
    const int keys = std::clamp(envInt("MP_FULL_KEYS", 8), 1, static_cast<int>(std::size(notes)));
    const auto strike = [&](bool down) {
      juce::MidiBuffer m;
      for (int ch = 1; ch <= channels; ++ch)
        for (int k = 0; k < keys; ++k)
          m.addEvent(down ? juce::MidiMessage::noteOn(ch, notes[k], static_cast<juce::uint8>(100))
                          : juce::MidiMessage::noteOff(ch, notes[k]),
                     0);
      block(m);
    };
    keep = true;
    strike(true);
    seconds(6.0);
    const int voices = proc.soundingVoices();
    if (std::getenv("MP_FULL_LIST") != nullptr) {
      std::printf("    list: %d of %d samples loaded%s\n", static_cast<int>(loaded.samples.loaded), static_cast<int>(loaded.samples.wanted),
                  loaded.incomplete ? ", incomplete" : "");
      std::map<mp::Id, std::vector<mp::Id>> byRank;
      std::map<mp::Id, mp::Id> rankOf;
      for (const auto& [id, rank] : model.ranks)
        for (const auto& pipe : rank.pipes) rankOf[pipe.pipeId] = id;
      for (int i = 0; i < proc.voiceEngine().poolSize(); ++i)
        if (const auto& v = proc.voiceEngine().voice(i); v.phase != mp::VoicePhase::Idle) byRank[rankOf[v.pipeId]].push_back(v.pipeId);
      for (const auto& [rank, pipes] : byRank) {
        const auto rk = model.ranks.find(rank);
        std::printf("    list: rank %d %s: %d voices\n", static_cast<int>(rank), rk == model.ranks.end() ? "" : rk->second.name.c_str(),
                    static_cast<int>(pipes.size()));
      }
      for (const mp::Id id : drawn)
        std::printf("    list: stop %s %s\n", model.stops.at(id).name.c_str(), proc.stopEngaged(id) ? "drawn" : "not drawn");
    }
    strike(false);
    seconds(3.0);
    for (int i = 0; i < 8; ++i) {
      strike(true);
      seconds(0.25);
      strike(false);
      seconds(0.25);
    }
    seconds(3.0);

    for (int c = 0; c < 2; ++c) {
      const auto& x = heard[static_cast<size_t>(c)];
      double top = 0.0, sum = 0.0;
      size_t over = 0;
      for (const float v : x) {
        top = std::max(top, std::abs(static_cast<double>(v)));
        sum += static_cast<double>(v) * v;
        over += std::abs(v) > 1.0f ? 1 : 0;
      }
      std::printf("    full: %s peak %+.1f dBFS, mean %+.1f dBFS, %d samples over full scale (%.2f%%)\n", c == 0 ? "left " : "right",
                  20.0 * std::log10(top + 1e-12), 10.0 * std::log10(sum / static_cast<double>(std::max<size_t>(1, x.size())) + 1e-12),
                  static_cast<int>(over), 100.0 * static_cast<double>(over) / static_cast<double>(std::max<size_t>(1, x.size())));
    }
    std::printf("    full: %d of %d stops drawn, %d manuals of %d keys, %d voices, realism %d, limiter %s\n", on,
                static_cast<int>(drawn.size()), channels, keys, voices, proc.windRealism(), proc.limiterEnabled() ? "on" : "off");
    if (const char* out = std::getenv("MP_FULL_OUT")) {
      const juce::File f(juce::String::fromUTF8(out));
      f.deleteFile();
      juce::AudioBuffer<float> all(2, static_cast<int>(heard[0].size()));
      for (int c = 0; c < 2; ++c) all.copyFrom(c, 0, heard[static_cast<size_t>(c)].data(), all.getNumSamples());
      juce::WavAudioFormat format;
      std::unique_ptr<juce::AudioFormatWriter> writer(
          format.createWriterFor(new juce::FileOutputStream(f), rate, 2, 32, {}, 0));
      MP_CHECK(writer != nullptr && writer->writeFromAudioSampleBuffer(all, 0, all.getNumSamples()), "the sound is written");
    }
  }
};
static RealSetFullOrganProbe g_realSetFullOrgan;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
