// The synthetic panels: the ones the program comes with, their file, and an
// organ opened with some.
#include "MpTest.h"

#if defined(MP_SYNTH) && defined(MP_TEST_HAS_AUDIO)

#include "../SynthExtension.h"
#include "SynthTestOrgan.h"

#include "../../mp_audio/MasterpieceProcessor.h"
#include "../../mp_core/LoadPlan.h"
#include "../../mp_core/Perspectives.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <set>
#include <string>
#include <utility>
#include <vector>

using mp::test::Category;

namespace {

namespace sy = mp::synth;
using mp::synth::test::Folder;
using mp::synth::test::writeOrgan;
using mp::synth::test::writeWiredOrgan;

class SynthPresetsTest final : public mp::test::Test {
public:
  SynthPresetsTest() : Test("functional.synth.presets", Category::Functional) {}

  void run() override {
    const auto& organs = sy::presets();
    MP_CHECK(organs.size() == 14, "the panels the program comes with: " + std::to_string(organs.size()) + " organs");
    size_t pipes = 0;
    for (const auto& organ : organs)
      for (const auto& panel : organ.panels) {
        const std::string where = organ.name + ", " + panel.name;
        MP_CHECK(!panel.name.empty() && !panel.stops.empty(), where + " has a name and stops");
        sy::PanelSpec p;
        p.style = organ.style;
        const sy::Placed at{1, 36, panel.pedal ? 67 : 96};
        for (const auto& stop : panel.stops) {
          MP_CHECK(!stop.name.empty() && !stop.ranks.empty(), where + ": a stop has a name and ranks");
          for (const auto& rank : stop.ranks)
            for (int key = std::max(at.lowest, stop.from); key <= at.highest; key += 6) {
              const auto v = sy::voicedPipe(p, rank, key);
              MP_CHECK(v.gain > 0.0f && std::isfinite(v.gain),
                       where + ", " + stop.name + ": " + rank.type + " " + rank.feet + " sounds at key " + std::to_string(key));
              ++pipes;
            }
        }
      }
    MP_CHECK(pipes > 5000, "every one voiced");
  }
};
static SynthPresetsTest g_presets;

class SynthPanelFileTest final : public mp::test::Test {
public:
  SynthPanelFileTest() : Test("functional.synth.panel-file", Category::Functional) {}

  void run() override {
    Folder folder("mp-synth-file");
    const auto file = folder.dir.getChildFile("synth").getChildFile("organ-1.mpsynth");
    sy::PanelSet set;
    MP_CHECK(set.read(file) && set.panels.empty(), "an organ with no file has no panels");
    MP_CHECK(set.write(file) && !file.existsAsFile(), "and none is written for it");

    const auto& organ = sy::presets()[1];
    set.add(&organ.panels[0], organ.style, 1, "Pedaal");
    set.add(&organ.panels[1], organ.style, 2, "Hoofdwerk");
    set.panels[1].levelDb = -3.5f;
    set.width = 0.25f;
    auto& rank = set.panels[1].stops[0].ranks[0];
    rank.voicing.tiltDb = 1.25f;
    rank.voicing.attack = 0.5f;
    rank.voicing.harmonics = 12;
    MP_CHECK(set.write(file) && file.existsAsFile(), "written");
    MP_CHECK(!file.loadFileAsString().containsChar('\r'), "with plain line ends");
    sy::PanelSet back;
    MP_CHECK(back.read(file) && juce::JSON::toString(back.toVar()) == juce::JSON::toString(set.toVar()), "and read back the same");
    const auto& r = back.panels[1].stops[0].ranks[0];
    MP_CHECK(r == rank && back.panels[1].levelDb == -3.5f && back.width == 0.25f, "with its voicing");

    // Every id its own; a number that was used does not come back.
    std::set<int> ids;
    for (const auto& p : back.panels)
      for (const auto& s : p.stops) MP_CHECK(ids.insert(s.id).second, "a stop's number is its own");
    const int last = *ids.rbegin();
    back.panels.pop_back();
    back.add(&organ.panels[1], organ.style, 2, "Hoofdwerk");
    MP_CHECK(back.panels.back().stops.front().id == last + 1, "a new panel's stops take new numbers");

    // Damaged or made by hand: nothing it should not have.
    MP_CHECK(file.replaceWithText("{ not a panel file"), "a damaged file");
    MP_CHECK(!back.read(file) && back.panels.empty(), "gives no panels");
    MP_CHECK(back.fromVar(juce::JSON::parse(
                 R"({"panels":[{"id":3,"division":1,"stops":[{"id":7,"name":"A","ranks":[{"type":"No such pipe","feet":"x","attack":-4}]},
                     {"id":7,"name":"B"},{"id":99999,"name":"C"}]},{"id":3},{"id":0}]})")),
             "one with numbers given twice");
    MP_CHECK(back.panels.size() == 1 && back.panels[0].stops.size() == 1 && back.nextStop == 8 && back.nextPanel == 4,
             "keeps the first of each");
    MP_CHECK(sy::voicedPipe(back.panels[0], back.panels[0].stops[0].ranks[0], 60).gain == 0.0f,
             "a pipe of no known kind stays silent");
  }
};
static SynthPanelFileTest g_file;

struct Heard {
  float peak = 0.0f, rms = 0.0f;
  std::vector<float> left;
  // How much of it is at this frequency.
  double at(double hz) const {
    double re = 0.0, im = 0.0, w = 0.0;
    const size_t n = left.size();
    for (size_t i = 0; i < n; ++i) {
      const double window = 0.5 - 0.5 * std::cos(2.0 * 3.141592653589793 * static_cast<double>(i) / static_cast<double>(n));
      const double a = 2.0 * 3.141592653589793 * hz * static_cast<double>(i) / 48000.0;
      re += left[i] * window * std::cos(a);
      im += left[i] * window * std::sin(a);
      w += window;
    }
    return 2.0 * std::sqrt(re * re + im * im) / w;
  }
};

Heard play(mp::MasterpieceProcessor& p, int blocks, std::initializer_list<juce::MidiMessage> messages = {}) {
  Heard h;
  double sum = 0.0;
  for (int b = 0; b < blocks; ++b) {
    juce::AudioBuffer<float> buf(2, 256);
    buf.clear();
    juce::MidiBuffer m;
    if (b == 0)
      for (const auto& one : messages) m.addEvent(one, 0);
    p.processBlock(buf, m);
    h.peak = std::max(h.peak, buf.getMagnitude(0, 256));
    for (int i = 0; i < 256; ++i) {
      h.left.push_back(buf.getSample(0, i));
      sum += static_cast<double>(buf.getSample(0, i)) * buf.getSample(0, i);
    }
  }
  h.rms = static_cast<float>(std::sqrt(sum / static_cast<double>(std::max<size_t>(1, h.left.size()))));
  return h;
}

class SynthInAnOrganTest final : public mp::test::Test {
public:
  SynthInAnOrganTest() : Test("functional.synth.in-an-organ", Category::Functional) {}

  static double db(double a, double b) { return 20.0 * std::log10(std::max(1e-9, a) / std::max(1e-9, b)); }

  void run() override {
    Folder folder("mp-synth-organ");
    const auto odf = writeOrgan(folder.dir);
    using Msg = juce::MidiMessage;
    // What the organ is without a panel, and its key.
    std::string key;
    size_t stopsBefore = 0, pagesBefore = 0;
    Heard plain;
    {
      mp::MasterpieceProcessor p;
      p.prepareToPlay(48000.0, 256);
      MP_CHECK(p.extension() != nullptr, "the program has synthetic stops");
      MP_CHECK(p.loadOrgan(odf, 0, false).ok, "the organ opens");
      key = p.organKey();
      stopsBefore = p.stopList().size();
      pagesBefore = p.organModel().displayPages.size();
      auto* own = dynamic_cast<sy::SynthExtension*>(p.extension());
      MP_CHECK(own != nullptr && own->panels().panels.empty() && own->source().empty(), "with none of them");
      const auto boards = sy::panelKeyboards(p.organModel());
      MP_CHECK(boards.size() == 3 && boards[0].name == "Pedal" && boards[0].pedal && boards[0].highest == 67 &&
                   boards[1].name == "Hauptwerk" && !boards[1].pedal && boards[1].lowest == 36 && boards[1].highest == 96,
               "its three keyboards can have a panel");
      p.setStopEngaged(901, true);
      play(p, 40, {Msg::noteOn(1, 60, 0.8f), Msg::noteOn(2, 60, 0.8f), Msg::noteOn(3, 60, 0.8f)});
      plain = play(p, 40);
      MP_CHECK(plain.peak > 0.01f, "and it plays");

      // Two panels for it: a pedal and a Swell one.
      auto set = own->panels();
      const auto& small = sy::presets().front();
      set.add(&small.panels[0], "", 803, "Pedal");
      auto& sw = set.add(nullptr, "german-romantic", 802, "Swell");
      sw.name = "Strings";
      sy::StopSpec s;
      s.name = "Salicional 8";
      s.ranks.push_back({"Salicional", "8", "", {}});
      set.addStop(sw, s);
      auto& lost = set.add(nullptr, "", 850, "Echo");
      lost.name = "Echo";
      set.addStop(lost, s);
      MP_CHECK(own->needsOpening(set), "the organ has to open again for them");
      MP_CHECK(own->save(own->opening(), set) && own->file().getFileName() == juce::String(key) + ".mpsynth", "its file is written under the organ's name");
    }

    mp::MasterpieceProcessor p;
    p.prepareToPlay(48000.0, 256);
    MP_CHECK(p.loadOrgan(odf, 0, false).ok, "the organ opens with its panels");
    auto* own = dynamic_cast<sy::SynthExtension*>(p.extension());
    MP_CHECK(own->panels().panels.size() == 3 && own->placed().size() == 2, "two have a keyboard, the third is kept for one");
    MP_CHECK(p.stopList().size() == stopsBefore + 11, "eleven stops more: " + std::to_string(p.stopList().size()));
    MP_CHECK(p.organModel().displayPages.size() == pagesBefore + 2, "and a page a panel");
    for (const auto& st : p.stopList()) MP_CHECK(st.playable, st.name + " can be played");

    // Closed knobs change nothing: the organ sounds as before, to the bit.
    p.setStopEngaged(901, true);
    play(p, 40, {Msg::noteOn(1, 60, 0.8f), Msg::noteOn(2, 60, 0.8f), Msg::noteOn(3, 60, 0.8f)});
    MP_CHECK(play(p, 40).left == plain.left, "the organ's own stops sound as they did");
    play(p, 400, {Msg::noteOff(1, 60), Msg::noteOff(2, 60), Msg::noteOff(3, 60)});
    p.setStopEngaged(901, false);
    MP_CHECK(play(p, 4).peak < 1e-5f, "and stop");

    const sy::PanelSet panels = own->panels();
    const auto stopNamed = [&](const std::string& name) -> const sy::StopSpec& {
      for (const auto& panel : panels.panels)
        for (const auto& s : panel.stops)
          if (s.name == name) return s;
      throw mp::test::Failure("no stop " + name);
    };

    // A Principal 16 on the pedal, key 48 (c): an octave under the key.
    const auto& sixteen = stopNamed("Principal 16");
    p.setStopEngaged(sy::stopIdOf(sixteen), true);
    MP_CHECK(p.switchEngaged(sy::switchIdOf(sixteen)), "its knob is out");
    const auto press = [&](mp::Id keyboard, int note, bool on) { p.pressKeyDirect(keyboard, note, on); };
    press(703, 48, true);
    play(p, 100);
    Heard h = play(p, 200);
    const double c = 440.0 * std::exp2((48 - 69) / 12.0);
    MP_CHECK(own->source().sounding() == 1 && p.voiceEngine().activeVoiceCount() == 1, "one pipe sounds");
    MP_CHECK(h.at(c / 2.0) > 0.003 && h.at(c / 2.0) > 20.0 * h.at(c / 2.0 * 1.19),
             "a pedal key plays it an octave down: " + std::to_string(h.at(c / 2.0)));
    press(703, 48, false);
    play(p, 600);
    MP_CHECK(own->source().sounding() == 0 && play(p, 4).peak < 1e-5f, "and lets it go");
    press(701, 48, true);
    play(p, 60);
    MP_CHECK(own->source().sounding() == 0, "the Hauptwerk's keys do not play a pedal stop");
    press(701, 48, false);

    // The Swell's Salicional, from its own keys and through the couplers.
    const auto& string = stopNamed("Salicional 8");
    p.setStopEngaged(sy::stopIdOf(sixteen), false);
    p.setSwitchEngaged(sy::switchIdOf(string), true);
    press(702, 60, true);
    play(p, 100);
    const Heard open = play(p, 200);
    MP_CHECK(own->source().sounding() == 1 && open.at(261.6256) > 0.002, "the Swell plays its new stop");
    p.setControlValue(5, 0);
    play(p, 200);
    const Heard closed = play(p, 200);
    MP_CHECK(db(open.rms, closed.rms) > 12.0, "its box closes on it: " + std::to_string(db(open.rms, closed.rms)) + " dB");
    p.setControlValue(5, 127);
    press(702, 60, false);
    play(p, 600);
    p.setSwitchEngaged(1201, true);
    p.setSwitchEngaged(1202, true);
    press(701, 60, true);
    play(p, 60);
    MP_CHECK(own->source().sounding() == 1, "the organ's own coupler brings it to the Hauptwerk");
    press(701, 60, false);
    play(p, 600);
    press(703, 60, true);
    play(p, 60);
    MP_CHECK(own->source().sounding() == 1, "and on to the pedal");

    // Voicing, heard while the key is down.
    const Heard before = play(p, 200);
    auto edited = panels;
    for (auto& panel : edited.panels)
      if (panel.name == "Strings") panel.stops[0].ranks[0].voicing.levelDb = -12.0f;
    MP_CHECK(!own->hear(own->opening() - 1, edited), "an edit for the organ before this one does nothing");
    MP_CHECK(own->hear(own->opening(), edited) && !own->needsOpening(edited), "a voicing is heard at once");
    play(p, 40);
    const double change = db(before.rms, play(p, 200).rms);
    MP_CHECK(std::abs(change - 12.0) < 1.0, "12 dB less sounds 12 dB softer: " + std::to_string(change));
    // A panel taken away sounds on until the organ opens again.
    auto fewer = edited;
    fewer.panels.pop_back();
    fewer.panels.pop_back();
    MP_CHECK(own->hear(own->opening(), fewer) && own->needsOpening(fewer), "a panel can be taken away");
    MP_CHECK(play(p, 40).peak > 1e-4f, "a panel taken away sounds until the organ opens again");
    own->hear(own->opening(), edited);
    press(703, 60, false);
    play(p, 600);

    // Tuned with the organ.
    p.setSwitchEngaged(1201, false);
    p.setSwitchEngaged(1202, false);
    p.setMasterPitchHz(440.0 * std::exp2(-1.0 / 12.0));
    press(702, 69, true);
    play(p, 100);
    const Heard low = play(p, 300);
    MP_CHECK(low.at(415.3047) > 10.0 * low.at(440.0), "the organ's tuning reaches it");
    press(702, 69, false);
    play(p, 600);

    // The settings' archive carries the panels, and an organ without the file
    // is as it was.
    MP_CHECK(own->file().deleteFile() && p.loadOrgan(odf, 0, false).ok, "the organ opens without the file");
    MP_CHECK(p.stopList().size() == stopsBefore && p.organModel().displayPages.size() == pagesBefore && own->source().empty(),
             "with its own stops only");
  }
};
static SynthInAnOrganTest g_inAnOrgan;

// What an organ reads, and how its ranks are grouped by microphone position,
// is the same with a panel and without.
class SynthLoadPlanTest final : public mp::test::Test {
public:
  SynthLoadPlanTest() : Test("functional.synth.load-plan", Category::Functional) {}
  void run() override {
    for (const bool pallets : {false, true}) {
      // Forty stops of a front and a rear rank each, on one keyed division.
      mp::OrganModel m;
      m.divisions[1].divisionId = 1;
      m.divisions[1].name = "Great";
      auto& kb = m.keyboards[1];
      kb.keyboardId = 1;
      kb.primaryDivisionHint = 1;
      kb.numKeys = 61;
      kb.firstMidiNote = 36;
      for (int i = 0; i < 40; ++i) {
        mp::Stop stop;
        stop.stopId = 100 + i;
        stop.divisionId = 1;
        for (const bool rear : {false, true}) {
          mp::Rank rank;
          rank.rankId = 1000 + 2 * i + (rear ? 1 : 0);
          rank.name = "Stop " + std::to_string(i) + (rear ? " (rear)" : " (front)");
          mp::Pipe pipe;
          pipe.pipeId = 5000 + rank.rankId;
          pipe.midiNote = 60;
          if (pallets) pipe.palletSwitchId = 9000 + i;
          rank.pipes.push_back(pipe);
          m.ranks[rank.rankId] = rank;
          mp::StopRankEntry e;
          e.rankId = rank.rankId;
          e.numMappedNotes = 61;
          e.firstMappedDivisionNote = 36;
          if (!pallets) stop.ranks.push_back(e);
        }
        m.stops[stop.stopId] = stop;
      }
      mp::OrganModel with = m;
      sy::PanelSet set;
      for (const auto& organ : sy::presets())
        for (const auto& p : organ.panels) set.add(&p, organ.style, 1, "Great");
      MP_CHECK(sy::addPanels(set, with).size() == set.panels.size() && with.ranks.size() > 500, "every panel is in");
      const mp::Id synthetic = sy::stopIdOf(set.panels.front().stops.front());

      MP_CHECK(mp::perspectivesOf(m).size() == 2 && mp::perspectivesOf(with) == mp::perspectivesOf(m), "the positions stay as they are");
      for (const std::set<std::string>& positions : {std::set<std::string>{}, std::set<std::string>{"rear"}, std::set<std::string>{"rear", "front"}})
        for (const std::set<mp::Id>& stops : {std::set<mp::Id>{}, std::set<mp::Id>{100, 101}})
          for (const std::set<mp::Id>& ranks : {std::set<mp::Id>{}, std::set<mp::Id>{1004}}) {
            const auto a = mp::planLoad(m, positions, stops, ranks), b = mp::planLoad(with, positions, stops, ranks);
            MP_CHECK(a.onlyRanks == b.onlyRanks && a.unloadedStops == b.unloadedStops && a.readsNothing == b.readsNothing &&
                         a.perspectivesLeftOut == b.perspectivesLeftOut && a.ranksLeftOut == b.ranksLeftOut,
                     "the same samples are read");
            // A synthetic stop left out is dimmed, and nothing else changes.
            auto more = stops;
            more.insert(synthetic);
            auto c = mp::planLoad(with, positions, more, ranks);
            MP_CHECK(c.unloadedStops.erase(synthetic) == 1 && c.onlyRanks == a.onlyRanks && c.unloadedStops == a.unloadedStops,
                     "one of them left out changes no more than itself");
          }
    }
  }
};
static SynthLoadPlanTest g_loadPlan;

class SynthKeyboardsTest final : public mp::test::Test {
public:
  SynthKeyboardsTest() : Test("functional.synth.keyboards", Category::Functional) {}
  void run() override {
    // A Great, a manual with no stops of its own, and the keys of the noises.
    mp::OrganModel m;
    const char* names[] = {"Great", "Coupler manual", "Noises"};
    for (int i = 1; i <= 3; ++i) {
      m.divisions[i].divisionId = i;
      m.divisions[i].name = names[i - 1];
      auto& kb = m.keyboards[i];
      kb.keyboardId = i;
      kb.primaryDivisionHint = i;
      kb.numKeys = 61;
      kb.firstMidiNote = 36;
      if (i == 2) continue;
      mp::Rank rank;
      rank.rankId = 10 + i;
      rank.isNoise = i == 3;
      mp::Pipe pipe;
      pipe.pipeId = 100 + i;
      pipe.midiNote = 60;
      rank.pipes.push_back(pipe);
      m.ranks[rank.rankId] = rank;
      mp::Stop stop;
      stop.stopId = 20 + i;
      stop.divisionId = i;
      mp::StopRankEntry e;
      e.rankId = rank.rankId;
      e.firstMappedDivisionNote = 36;
      e.numMappedNotes = 61;
      stop.ranks.push_back(e);
      m.stops[stop.stopId] = stop;
    }
    const auto all = sy::panelKeyboards(m);
    MP_CHECK(all.size() == 2 && all[0].name == "Great" && all[1].name == "Coupler manual", "no panels on the keys of the noises");
    m.divisions.erase(1);
    m.divisions.erase(2);
    MP_CHECK(sy::panelKeyboards(m).size() == 1, "unless there are no others");
  }
};
static SynthKeyboardsTest g_keyboards;

// Which engine carries the keys, for a processor made meanwhile.
struct Engine {
  explicit Engine(bool events) { set(events ? "1" : "0"); }
  ~Engine() { set(""); }
  static void set(const char* to) {
#ifdef _WIN32
    _putenv_s("MP_EVENT_NETWORK", to);
#else
    if (*to == 0) unsetenv("MP_EVENT_NETWORK");
    else setenv("MP_EVENT_NETWORK", to, 1);
#endif
  }
};

class SynthWiredOrganTest final : public mp::test::Test {
public:
  SynthWiredOrganTest() : Test("functional.synth.wired-organ", Category::Functional) {}
  void run() override {
    for (const bool events : {true, false}) {
      const std::string mode = events ? " (event network)" : " (classic)";
      const Engine engine(events);
      Folder folder("mp-synth-wired");
      const juce::File odf = writeWiredOrgan(folder.dir);
      mp::MasterpieceProcessor p;
      p.prepareToPlay(48000.0, 256);
      MP_CHECK(p.loadOrgan(odf, 0, true).ok, "the organ opens");
      auto* own = dynamic_cast<sy::SynthExtension*>(p.extension());
      const auto boards = sy::panelKeyboards(p.organModel());
      MP_CHECK(boards.size() == 2 && boards[0].lowest == 60 && boards[0].highest == 71 && boards[1].lowest == 60 && boards[1].highest == 71,
               "both manuals can have a panel, of an octave" + mode);
      if (boards.size() != 2) return;
      // What the organ's own pallets do, before and after.
      const auto pallets = [&p] {
        std::string s;
        for (const bool coupled : {false, true}) {
          for (const mp::Id sw : {21, 22}) p.setSwitchEngaged(sw, true);
          p.setSwitchEngaged(30, coupled);
          for (const mp::Id k : {1, 2}) {
            p.pressKeyDirect(k, 64, true);
            play(p, 3);
            s += std::string(p.switchEngaged(3004) ? "G" : "-") + (p.switchEngaged(4004) ? "S" : "-");
            p.pressKeyDirect(k, 64, false);
            play(p, 3);
            s += p.switchEngaged(3004) || p.switchEngaged(4004) ? " open " : " ";
          }
        }
        for (const mp::Id sw : {21, 22, 30}) p.setSwitchEngaged(sw, false);
        play(p, 2);
        return s;
      };
      const std::string before = pallets();
      MP_CHECK(before == "G- -S GS -S ", "the organ's keys open its pallets: " + before + mode);

      sy::PanelSet set;
      for (const auto& b : boards) {
        sy::StopSpec s;
        s.name = "Flute";
        s.ranks.push_back({});
        set.addStop(set.add(nullptr, "", b.division, b.name), s);
      }
      MP_CHECK(own->save(own->opening(), set) && p.loadOrgan(odf, 0, true).ok, "it opens with two panels");
      MP_CHECK(pallets() == before, "the organ's pallets do as they did: " + pallets() + mode);
      const auto& m = p.organModel();
      const auto now = own->panels();
      const auto boxOf = [&](const sy::PanelSpec& panel) {
        const auto& rank = m.ranks.at(m.stops.at(sy::stopIdOf(panel.stops.front())).ranks.front().rankId);
        const auto box = m.pipeEnclosure.find(rank.pipes.front().pipeId);
        return rank.pipes.size() == 12 ? (box == m.pipeEnclosure.end() ? mp::Id(0) : box->second) : mp::Id(-1);
      };
      MP_CHECK(boxOf(now.panels[0]) == 0 && boxOf(now.panels[1]) == 7, "the Swell's pipes stand in its box" + mode);

      const auto sounding = [&](mp::Id keyboard) {
        play(p, 1);
        p.pressKeyDirect(keyboard, 64, true);
        play(p, 3);
        const int n = own->source().sounding();
        p.pressKeyDirect(keyboard, 64, false);
        play(p, 1);
        for (int i = 0; i < 400 && own->source().sounding() > 0; ++i) play(p, 1);
        return n;
      };
      const mp::Id great = sy::switchIdOf(now.panels[0].stops.front()), swell = sy::switchIdOf(now.panels[1].stops.front());
      const auto both = [&sounding] {
        const int one = sounding(1);
        return std::to_string(one) + " and " + std::to_string(sounding(2));
      };
      std::string heard = both();
      MP_CHECK(heard == "0 and 0", "with no stop drawn nothing plays: " + heard + mode);
      p.setSwitchEngaged(great, true);
      heard = both();
      MP_CHECK(heard == "1 and 0", "the Great's stop plays from its keys: " + heard + mode);
      p.setSwitchEngaged(swell, true);
      heard = both();
      MP_CHECK(heard == "1 and 1", "the Swell's from its own: " + heard + mode);
      p.setSwitchEngaged(30, true);
      heard = both();
      MP_CHECK(heard == "2 and 1", "and through the organ's coupler: " + heard + mode);
    }
  }
};
static SynthWiredOrganTest g_wired;

// What the player does with a sampled stop, done with a synthetic one:
// pistons, the sequencer, the crescendo, the tremulant, the voicing window's
// figures, the faders, the outputs and the choice of what is loaded.
class SynthEverydayTest final : public mp::test::Test {
public:
  SynthEverydayTest() : Test("functional.synth.everyday", Category::Functional) {}

  static double levelDb(const Heard& h) { return 20.0 * std::log10(std::max(1e-9f, h.rms)); }
  // The loudest and the softest twentieth of a second, in dB.
  static double sway(const Heard& h) {
    double lo = 1e9, hi = 0.0;
    for (size_t at = 0; at + 2400 <= h.left.size(); at += 600) {
      double sum = 0.0;
      for (size_t i = at; i < at + 2400; ++i) sum += static_cast<double>(h.left[i]) * h.left[i];
      lo = std::min(lo, sum);
      hi = std::max(hi, sum);
    }
    return 10.0 * std::log10(hi / std::max(lo, 1e-12));
  }

  void run() override {
    for (const bool events : {true, false}) {
      const std::string mode = events ? " (event network)" : " (classic)";
      const Engine engine(events);
      Folder folder("mp-synth-everyday");
      const auto odf = writeOrgan(folder.dir);
      mp::MasterpieceProcessor p;
      p.prepareToPlay(48000.0, 256);
      MP_CHECK(p.loadOrgan(odf, 0, false).ok, "the organ opens");
      auto* own = dynamic_cast<sy::SynthExtension*>(p.extension());
      sy::PanelSet set;
      const auto add = [&](mp::Id division, const char* name, const char* type) {
        sy::StopSpec s;
        s.name = name;
        s.ranks.push_back({});
        s.ranks[0].type = type;
        set.addStop(set.add(nullptr, "", division, division == 802 ? "Swell" : "Hauptwerk"), s);
      };
      add(802, "Salicional", "Salicional");
      MP_CHECK(own->save(own->opening(), set) && p.loadOrgan(odf, 0, false).ok, "it opens with a stop more");
      const auto stop = own->panels().panels.front().stops.front();
      const mp::Id knob = sy::switchIdOf(stop), rank = sy::rankIdOf(stop, 0);
      const auto key = [&](bool on) {
        p.pressKeyDirect(702, 69, on);
        play(p, on ? 100 : 200);
      };

      // Pistons, the sequencer and the crescendo.
      p.setSwitchEngaged(knob, true);
      play(p, 2);
      p.setCaptureMode(true);
      p.pressGeneral(3);
      p.stepperGoto(2);
      p.setCaptureMode(false);
      MP_CHECK(p.storeCrescendoStep(9), "a step of the crescendo is stored" + mode);
      p.pressGeneralCancel();
      play(p, 2);
      MP_CHECK(!p.switchEngaged(knob), "General Cancel puts it in" + mode);
      p.pressGeneral(3);
      play(p, 2);
      MP_CHECK(p.switchEngaged(knob), "a general draws it" + mode);
      p.pressGeneralCancel();
      play(p, 2);
      p.stepperGoto(2);
      play(p, 2);
      MP_CHECK(p.switchEngaged(knob), "a frame of the sequencer draws it" + mode);
      p.pressGeneralCancel();
      p.gotoCrescendoStep(0);
      play(p, 2);
      p.gotoCrescendoStep(9);
      play(p, 2);
      MP_CHECK(p.switchEngaged(knob), "the crescendo draws it" + mode);
      p.gotoCrescendoStep(0);
      play(p, 2);
      MP_CHECK(!p.switchEngaged(knob), "and puts it in again" + mode);

      // The tremulant of the pipes it stands with.
      p.setSwitchEngaged(knob, true);
      key(true);
      const double still = sway(play(p, 200));
      p.setSwitchEngaged(1301, true);
      play(p, 200);
      const double shaken = sway(play(p, 200));
      p.setSwitchEngaged(1301, false);
      play(p, 200);
      std::printf("  %s: tremulant off %.2f dB, on %.2f dB\n", mode.c_str(), still, shaken);
      MP_CHECK(shaken > still + 1.0, "the Swell's tremulant shakes it" + mode);

      // The voicing window's level, tuning and EQ, and the rank's fader.
      const Heard plain = play(p, 200);
      auto& voicing = p.voicing().live();
      mp::PipeVoicing v;
      v.gainDb = -6.0f;
      voicing.setRank(rank, v);
      p.voicingChanged();
      play(p, 40);
      const double softer = levelDb(plain) - levelDb(play(p, 200));
      v.gainDb = 0.0f;
      v.tuningCents = 100.0f;
      voicing.setRank(rank, v);
      p.voicingChanged();
      play(p, 40);
      key(false);
      key(true);
      const Heard sharp = play(p, 200);
      v.tuningCents = 0.0f;
      voicing.setRank(rank, v);
      p.voicingChanged();
      key(false);
      key(true);
      mp::VoicingEqSettings eq;
      eq.on = true;
      eq.gainDb = -9.0;
      voicing.setRankEq(rank, eq);
      p.applyVoicingEq();
      // A rank's first EQ is heard from its next note.
      key(false);
      key(true);
      const double cut = levelDb(plain) - levelDb(play(p, 200));
      voicing.setRankEq(rank, mp::VoicingEqSettings{});
      p.applyVoicingEq();
      key(false);
      key(true);
      std::printf("  %s: gain -6 -> %.2f dB, EQ -9 -> %.2f dB, tuned a semitone: %.4f at A flat's 466 Hz, %.4f at 440\n", mode.c_str(),
                  softer, cut, sharp.at(466.1638), sharp.at(440.0));
      MP_CHECK(std::abs(softer - 6.0) < 0.7, "its level in the voicing window: " + std::to_string(softer) + mode);
      MP_CHECK(sharp.at(466.1638) > 10.0 * sharp.at(440.0), "its tuning" + mode);
      MP_CHECK(std::abs(cut - 9.0) < 0.7, "its EQ: " + std::to_string(cut) + mode);
      const int fader = p.liveRankIndexOf(rank);
      MP_CHECK(fader >= 0, "it has a fader" + mode);
      p.setLiveRankLevel(fader, 0);
      play(p, 100);
      const double down = levelDb(plain) - levelDb(play(p, 100));
      p.setLiveRankLevel(fader, 127);
      play(p, 100);
      MP_CHECK(down > 30.0, "the fader takes it away: " + std::to_string(down) + mode);
      MP_CHECK(std::abs(levelDb(plain) - levelDb(play(p, 200))) < 0.7, "and brings it back" + mode);
      key(false);

      // The combinations know it when the organ opens again, another panel
      // before it or not.
      p.pressGeneralCancel();
      play(p, 2);
      MP_CHECK(p.saveCombinations(), "the combinations are saved" + mode);
      auto two = own->panels();
      sy::StopSpec flute;
      flute.name = "Flute";
      flute.ranks.push_back({});
      two.addStop(two.add(nullptr, "", 801, "Hauptwerk"), flute);
      std::swap(two.panels[0], two.panels[1]);
      p.setExcludedStops({901, 902});
      MP_CHECK(own->save(own->opening(), two) && p.loadOrgan(odf, 0, false).ok, "it opens with two of its own stops left out");
      const mp::Id other = sy::switchIdOf(own->panels().panels.front().stops.front());
      MP_CHECK(other != knob, "the new stop has a number of its own");
      p.pressGeneral(3);
      play(p, 2);
      MP_CHECK(p.switchEngaged(knob) && !p.switchEngaged(other), "the general draws the stop it was made with" + mode);
      key(true);
      MP_CHECK(own->source().sounding() == 1, "which sounds with those left out" + mode);
      key(false);
    }
  }
};
static SynthEverydayTest g_everyday;

// A stop of the organ that has no knob drawn is moved by the knob of its name.
// A synthetic stop of that name on the same keys is another stop.
class SynthSameNameTest final : public mp::test::Test {
public:
  SynthSameNameTest() : Test("functional.synth.same-name", Category::Functional) {}
  void run() override {
    for (const bool events : {true, false}) {
      const Engine engine(events);
      Folder folder("mp-synth-same-name");
      const auto odf = writeOrgan(folder.dir);
      mp::MasterpieceProcessor p;
      p.setPlayConfigDetails(0, 2, 48000.0, 256);
      p.prepareToPlay(48000.0, 256);
      MP_CHECK(p.loadOrgan(odf, 0, false).ok, "the organ opens");
      auto* own = dynamic_cast<sy::SynthExtension*>(p.extension());
      sy::PanelSet set;
      sy::StopSpec s;
      s.name = "Principal 8";
      s.ranks.push_back({});
      set.addStop(set.add(nullptr, "", 801, "Hauptwerk"), s);
      MP_CHECK(own->save(own->opening(), set) && p.loadOrgan(odf, 0, false).ok, "it opens with a second Principal 8");
      const sy::PanelSet now = own->panels();
      const mp::Id theirs = 901, ours = sy::stopIdOf(now.panels.front().stops.front());
      const auto play = [&] {
        juce::AudioBuffer<float> b(2, 256);
        juce::MidiBuffer m;
        p.pressKeyDirect(701, 60, true);
        for (int i = 0; i < 20; ++i) p.processBlock(b, m);
        const int sounding = own->source().sounding();
        p.pressKeyDirect(701, 60, false);
        for (int i = 0; i < 200; ++i) p.processBlock(b, m);
        return sounding;
      };
      p.setStopEngaged(theirs, true);
      MP_CHECK(p.stopEngaged(theirs) && !p.stopEngaged(ours) && play() == 0, "the organ's own plays alone");
      p.setStopEngaged(theirs, false);
      p.setSwitchEngaged(sy::switchIdOf(now.panels.front().stops.front()), true);
      MP_CHECK(p.stopEngaged(ours) && !p.stopEngaged(theirs) && play() == 1, "and so does the synthetic one");
    }
  }
};
static SynthSameNameTest g_sameName;

// A synthetic stop on outputs of its own: heard there and nowhere else, its
// room with it, to the end.
class SynthOutputsTest final : public mp::test::Test {
public:
  SynthOutputsTest() : Test("functional.synth.outputs", Category::Functional) {}
  void run() override {
    Folder folder("mp-synth-outputs");
    const auto odf = writeOrgan(folder.dir);
    mp::MasterpieceProcessor p;
    juce::AudioProcessor::BusesLayout layout;
    layout.outputBuses.add(juce::AudioChannelSet::discreteChannels(4));
    MP_CHECK(p.setBusesLayout(layout), "four outputs");
    p.prepareToPlay(48000.0, 256);
    MP_CHECK(p.loadOrgan(odf, 0, false).ok, "the organ opens");
    auto* own = dynamic_cast<sy::SynthExtension*>(p.extension());
    sy::PanelSet set;
    sy::StopSpec s;
    s.name = "Flute";
    s.ranks.push_back({});
    auto& panel = set.add(nullptr, "", 801, "Hauptwerk");
    panel.reverb = 0.3f;
    set.reverbSeconds = 6.0f;
    set.addStop(panel, s);
    MP_CHECK(own->save(own->opening(), set) && p.loadOrgan(odf, 0, false).ok, "it opens with a stop more");
    const sy::StopSpec stop = own->panels().panels.front().stops.front();
    auto& mixer = p.mixer();
    mixer.buses.clear();
    for (int i = 0; i < 2; ++i) {
      mp::MixerBus b;
      b.id = mp::BusId{i + 1};
      b.deviceChannels = {2 * i, 2 * i + 1};
      mixer.buses.push_back(b);
    }
    for (const mp::Id rank : {mp::Id(201), mp::Id(202), mp::Id(203), sy::rankIdOf(stop, 0)}) {
      mp::RankRouting r;
      r.rankId = rank;
      r.perspectives[0].dest = mp::BusId{rank == sy::rankIdOf(stop, 0) ? 2 : 1};
      mixer.rankRoutings[rank] = r;
    }
    p.refreshMixerBuses();
    // Each output's peak, a quarter of a second at a time.
    const auto listen = [&](double seconds) {
      std::vector<std::array<float, 4>> out;
      for (double t = 0.0; t < seconds; t += 0.25) {
        std::array<float, 4> peak{};
        for (int b = 0; b < 47; ++b) {
          juce::AudioBuffer<float> buf(4, 256);
          buf.clear();
          juce::MidiBuffer m;
          p.processBlock(buf, m);
          for (int c = 0; c < 4; ++c) peak[static_cast<size_t>(c)] = std::max(peak[static_cast<size_t>(c)], buf.getMagnitude(c, 0, 256));
        }
        out.push_back(peak);
      }
      return out;
    };
    p.setSwitchEngaged(sy::switchIdOf(stop), true);
    // A chord: one tone alone comes and goes as a room dies away.
    for (const int key : {48, 55, 60, 64, 67, 72}) p.pressKeyDirect(701, key, true);
    const auto held = listen(3.0).back();
    MP_CHECK(held[0] == 0.0f && held[1] == 0.0f && held[2] > 0.001f && held[3] > 0.001f, "its outputs, and no others");
    for (const int key : {48, 55, 60, 64, 67, 72}) p.pressKeyDirect(701, key, false);
    const auto after = listen(9.0);
    std::string line;
    bool elsewhere = false;
    for (const auto& a : after) {
      line += juce::String(juce::Decibels::gainToDecibels(a[2] / held[2], -120.0f), 0).toStdString() + " ";
      elsewhere = elsewhere || a[0] != 0.0f || a[1] != 0.0f;
    }
    std::printf("  after the key, a quarter of a second at a time, in dB: %s\n", line.c_str());
    MP_CHECK(!elsewhere, "the room sounds from them alone");
    // 60 dB in six seconds, and no cut on the way where a quiet output would
    // have been set aside.
    const auto level = [&](size_t quarter) {
      return static_cast<double>(juce::Decibels::gainToDecibels(after[quarter][2] / held[2], -200.0f));
    };
    for (size_t q = 2; q < 24; ++q) {
      const double off = level(q) - level(1) + 10.0 * 0.25 * static_cast<double>(q - 1);
      MP_CHECK(std::abs(off) < 9.0, "it falls 10 dB a second: " + std::to_string(off) + " dB off after " + std::to_string(q / 4) + " s");
    }
    MP_CHECK(after.back()[2] < 1e-6f, "and it ends");
  }
};
static SynthOutputsTest g_outputs;

// Another sound device under an open organ: its rate and its buffer change, the
// pipes do not.
class SynthDevicesTest final : public mp::test::Test {
public:
  SynthDevicesTest() : Test("functional.synth.devices", Category::Functional) {}
  void run() override {
    Folder folder("mp-synth-devices");
    const auto odf = writeOrgan(folder.dir);
    mp::MasterpieceProcessor p;
    p.prepareToPlay(48000.0, 256);
    MP_CHECK(p.loadOrgan(odf, 0, false).ok, "the organ opens");
    auto* own = dynamic_cast<sy::SynthExtension*>(p.extension());
    sy::PanelSet set;
    sy::StopSpec s;
    s.name = "Principal";
    s.ranks.push_back({"Principal", "8", "", {}});
    set.reverbSeconds = 0.6f;
    set.addStop(set.add(nullptr, "", 801, "Hauptwerk"), s);
    MP_CHECK(own->save(own->opening(), set) && p.loadOrgan(odf, 0, false).ok, "it opens with a stop more");
    set = own->panels();
    p.setSwitchEngaged(sy::switchIdOf(set.panels.front().stops.front()), true);

    double rate = 0.0;
    int block = 0;
    const auto listen = [&](double seconds) {
      std::vector<float> left;
      while (static_cast<double>(left.size()) < seconds * rate) {
        juce::AudioBuffer<float> buf(2, block);
        buf.clear();
        juce::MidiBuffer m;
        p.processBlock(buf, m);
        left.insert(left.end(), buf.getReadPointer(0), buf.getReadPointer(0) + block);
      }
      return left;
    };
    const auto tone = [&](const std::vector<float>& x, double hz) {
      double re = 0.0, im = 0.0, w = 0.0;
      for (size_t i = 0; i < x.size(); ++i) {
        const double window = 0.5 - 0.5 * std::cos(6.283185307179586 * static_cast<double>(i) / static_cast<double>(x.size()));
        const double a = 6.283185307179586 * hz * static_cast<double>(i) / rate;
        re += x[i] * window * std::cos(a);
        im += x[i] * window * std::sin(a);
        w += window;
      }
      return 20.0 * std::log10(2.0 * std::sqrt(re * re + im * im) / w + 1e-12);
    };
    double first[2] = {0.0, 0.0};
    for (const bool half : {true, false})
      for (const auto& [hz, frames] : {std::pair{48000.0, 256}, std::pair{96000.0, 1024}, std::pair{44100.0, 64}, std::pair{192000.0, 512},
                                       std::pair{88200.0, 2048}, std::pair{32000.0, 128}}) {
        rate = hz;
        block = frames;
        p.setNativeRate(half);
        p.prepareToPlay(rate, block);
        const std::string where = std::to_string(static_cast<int>(rate)) + " Hz, " + std::to_string(block) + " frames" + (half ? "" : ", no half rate") + ": ";
        set.panels.front().reverb = 0.0f;
        MP_CHECK(own->hear(own->opening(), set), where + "the panel is there");
        p.pressKeyDirect(701, 69, true);
        listen(0.5);
        MP_CHECK(own->source().sounding() == 1, where + "one pipe sounds");
        const auto held = listen(1.0);
        const double level[2] = {tone(held, 440.0), tone(held, 880.0)};
        if (first[0] == 0.0) std::copy(std::begin(level), std::end(level), std::begin(first));
        MP_CHECK(level[0] > -50.0 && std::fabs(level[0] - first[0]) < 0.6 && std::fabs(level[1] - first[1]) < 1.0,
                 where + "the same pitch and level: " + std::to_string(level[0]) + " and " + std::to_string(level[1]) + " dB, " + std::to_string(first[0]) +
                     " and " + std::to_string(first[1]));
        p.pressKeyDirect(701, 69, false);
        listen(0.5);
        MP_CHECK(own->source().sounding() == 0 && p.voiceEngine().activeVoiceCount() == 0, where + "and stops");
        // In the church, and on after the key.
        set.panels.front().reverb = 0.5f;
        own->hear(own->opening(), set);
        for (const int key : {48, 55, 60, 64, 67, 72}) p.pressKeyDirect(701, key, true);
        const auto chord = listen(1.0);
        for (const int key : {48, 55, 60, 64, 67, 72}) p.pressKeyDirect(701, key, false);
        listen(0.2);
        const auto church = listen(0.1);
        const auto loudest = [](const std::vector<float>& x) {
          float most = 0.0f;
          for (const float v : x) most = std::max(most, std::fabs(v));
          return 20.0 * std::log10(static_cast<double>(most) + 1e-12);
        };
        // 60 dB in 0.6 s: some 25 dB under the chord after 0.25 s.
        const double fall = loudest(church) - loudest(chord);
        MP_CHECK(fall < -12.0 && fall > -45.0, where + "the church rings on: " + std::to_string(fall) + " dB after a quarter of a second");
        listen(2.0);
        MP_CHECK(loudest(listen(0.1)) < -120.0, where + "and ends");
      }
  }
};
static SynthDevicesTest g_devices;

// What the stops cost in the whole program: full chords of a sampled organ's
// two stops, of two synthetic ones, and of every stop of large panels, with
// one render thread and with more.
class SynthOrganPerf final : public mp::test::Test {
public:
  SynthOrganPerf() : Test("perf.synth.organ", Category::Perf) {}
  void run() override {
    Folder folder("mp-synth-perf");
    const auto odf = writeOrgan(folder.dir);
    mp::MasterpieceProcessor p;
    p.prepareToPlay(48000.0, 256);
    MP_CHECK(p.loadOrgan(odf, 0, false).ok, "the organ opens");
    auto* own = dynamic_cast<sy::SynthExtension*>(p.extension());
    sy::PanelSet set;
    const auto one = [&](mp::Id division, const char* name, const char* type) {
      sy::StopSpec s;
      s.name = name;
      s.ranks.push_back({});
      s.ranks[0].type = type;
      set.addStop(set.add(nullptr, "", division, name), s);
    };
    one(801, "Principal", "Principal");
    one(802, "Flute", "Rohrflöte");
    // The largest ready-made panel there is for a manual.
    const sy::PresetPanel* most = nullptr;
    std::string style;
    for (const auto& o : sy::presets())
      for (const auto& panel : o.panels)
        if (!panel.pedal && (most == nullptr || panel.stops.size() > most->stops.size())) {
          most = &panel;
          style = o.style;
        }
    for (const mp::Id division : {801, 802}) {
      auto& panel = set.add(most, style, division, "Large");
      panel.reverb = 0.3f;
    }
    MP_CHECK(own->save(own->opening(), set) && p.loadOrgan(odf, 0, false).ok, "it opens with the panels");
    const auto panels = own->panels();
    std::vector<mp::Id> large;
    for (size_t i = 2; i < 4; ++i)
      for (const auto& s : panels.panels[i].stops) large.push_back(sy::switchIdOf(s));
    struct Case {
      const char* name;
      std::vector<mp::Id> switches;
      int step;
    };
    const Case cases[] = {
        {"two sampled stops, every key", {1101, 1102}, 1},
        {"two synthetic stops, every key", {sy::switchIdOf(panels.panels[0].stops[0]), sy::switchIdOf(panels.panels[1].stops[0])}, 1},
        {"two large panels, every third key", large, 3},
    };
    for (const auto& c : cases)
      for (const int threads : {1, 2, 4, 8}) {
        p.setRenderThreadsChosen(threads);
        for (const mp::Id sw : c.switches) p.setSwitchEngaged(sw, true);
        for (const mp::Id kb : {701, 702})
          for (int key = 36; key <= 96; key += c.step) p.pressKeyDirect(kb, key, true);
        play(p, 200);
        const int voices = p.voiceEngine().activeVoiceCount();
        juce::AudioBuffer<float> buf(2, 256);
        juce::MidiBuffer none;
        const auto t = mp::test::measure([&] {
          for (int b = 0; b < 188; ++b) p.processBlock(buf, none);  // a second
        });
        for (const mp::Id kb : {701, 702})
          for (int key = 36; key <= 96; key += c.step) p.pressKeyDirect(kb, key, false);
        for (const mp::Id sw : c.switches) p.setSwitchEngaged(sw, false);
        play(p, 800);
        std::printf("    %-34s %d thread%s: %5d voices, %6.2f %% of the time, %5.2f us a voice and second\n", c.name, p.renderThreadCount(),
                    p.renderThreadCount() == 1 ? " " : "s", voices, 100.0 * t.wallSeconds, 1e6 * t.wallSeconds / std::max(1, voices));
      }
  }
};
static SynthOrganPerf g_organPerf;

// MP_SYNTH_ODFS, definitions separated by ';': which keys play a synthetic
// stop on each keyboard of a real organ. Definitions only, no sample is read.
struct SynthKeysProbe final : mp::test::Test {
  SynthKeysProbe() : Test("probe.synth.keys", Category::Functional) {}

  void run() override {
    const char* env = std::getenv("MP_SYNTH_ODFS");
    if (env == nullptr) return;
    int silent = 0;
    for (const auto& path : juce::StringArray::fromTokens(juce::String::fromUTF8(env), ";", "")) {
      const juce::File odf(path);
      Folder folder("mp-synth-keys");
      mp::MasterpieceProcessor p;
      p.prepareToPlay(48000.0, 256);
      const auto first = p.loadOrgan(odf, 0, true);
      if (!first.ok) {
        std::printf("%s: %s\n", odf.getFileName().toRawUTF8(), first.error.c_str());
        continue;
      }
      auto* own = dynamic_cast<sy::SynthExtension*>(p.extension());
      sy::PanelSet set;
      const auto boards = sy::panelKeyboards(p.organModel());
      for (const auto& b : boards) {
        sy::StopSpec s;
        s.name = "Test " + b.name;
        s.ranks.push_back({});
        set.addStop(set.add(nullptr, "", b.division, b.name), s);
      }
      own->save(own->opening(), set);
      const auto t0 = juce::Time::getMillisecondCounterHiRes();
      MP_CHECK(p.loadOrgan(odf, 0, true).ok, "opens with the panels");
      const double took = juce::Time::getMillisecondCounterHiRes() - t0;
      play(p, 20);
      std::printf("\n%s: %d keyboards for panels, %d keyboards in all, opens in %.0f ms\n", odf.getFileName().toRawUTF8(),
                  static_cast<int>(boards.size()), static_cast<int>(p.organModel().keyboards.size()), took);
      const auto placed = own->placed();
      const sy::PanelSet now = own->panels();
      for (const auto& panel : now.panels) {
        const auto& stop = panel.stops.front();
        const auto at = placed.find(panel.id);
        if (at == placed.end()) {
          std::printf("  %-28s no keyboard\n", panel.divisionName.c_str());
          ++silent;
          continue;
        }
        p.setSwitchEngaged(sy::switchIdOf(stop), true);
        const auto tryKeys = [&](juce::String& keys) {
          int most = 0;
          for (const auto& [id, kb] : p.organModel().keyboards) {
            int n = 0;
            for (const int key : {at->second.lowest, (at->second.lowest + at->second.highest) / 2, at->second.highest}) {
              p.pressKeyDirect(id, key, true);
              play(p, 3);
              n += own->source().sounding() > 0 ? 1 : 0;
              p.pressKeyDirect(id, key, false);
              play(p, 1);
              for (int i = 0; i < 400 && own->source().sounding() > 0; ++i) play(p, 1);
            }
            if (n > 0) keys << " " << juce::String::fromUTF8(kb.name.c_str()) << " (" << n << " of 3)";
            most = std::max(most, n);
          }
          return most;
        };
        juce::String keys;
        int sounded = tryKeys(keys);
        if (sounded == 0) {
          // The organ may keep a manual shut until a control of its own opens
          // it, as Nancy's Appel G.O. does: what the wires to it wait for.
          const auto& m = p.organModel();
          std::set<mp::Id> inputs, gates;
          for (const auto& in : m.divisionInputs)
            if (in.divisionId == panel.division) inputs.insert(in.switchId);
          for (const auto& l : m.switchLinkages)
            if (inputs.count(l.destSwitchId) != 0 && l.conditionSwitchId != 0) gates.insert(l.conditionSwitchId);
          for (const auto& a : m.keyActions)
            if (a.destDivision == panel.division && a.conditionSwitchId != 0) gates.insert(a.conditionSwitchId);
          for (const mp::Id g : gates) p.setSwitchEngaged(g, true);
          sounded = tryKeys(keys);
          for (const mp::Id g : gates) p.setSwitchEngaged(g, false);
          keys << " once switch";
          for (const mp::Id g : gates) keys << " " << juce::String(static_cast<juce::int64>(g));
          keys << " is on";
        }
        p.setSwitchEngaged(sy::switchIdOf(stop), false);
        play(p, 2);
        std::printf("  %-28s keys %d-%d, played by:%s\n", panel.divisionName.c_str(), at->second.lowest, at->second.highest,
                    sounded == 0 ? " NOTHING" : keys.toRawUTF8());
        silent += sounded == 0 ? 1 : 0;
      }
      std::fflush(stdout);
    }
    std::printf("\n%d panels with no key\n", silent);
  }
};
static SynthKeysProbe g_keys;

}  // namespace

#endif
