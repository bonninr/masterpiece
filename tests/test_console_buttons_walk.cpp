// Every console button the player has learned goes on working (D#1214): long
// runs of learning, saving, changing organ, starting again and plugging the
// consoles in, and after each step every button still works what it was
// learned for, on whichever organ is loaded.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_audio/DataFolder.h"

#include <cmath>
#include <cstdlib>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace {

using mp::test::Category;
using Kind = mp::MidiTargetKind;

// One manual (keyboard 2, the first manual by Hauptwerk's assignment code)
// playing division `division`.
juce::File writeOrgan(const juce::File& root, int division, int organId, int code = 2) {
  root.deleteRecursively();
  const auto defs = root.getChildFile("OrganDefinitions");
  const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
  defs.createDirectory();
  pkg.createDirectory();
  {
    juce::WavAudioFormat fmt;
    std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile("tone.wav").createOutputStream());
    std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 16, {}, 0));
    juce::AudioBuffer<float> tone(1, 4800);
    for (int i = 0; i < 4800; ++i)
      tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 261.63 * i / 48000.0)));
    w->writeFromAudioSampleBuffer(tone, 0, 4800);
  }
  const auto d = std::to_string(division);
  const auto odf = defs.getChildFile("organ" + juce::String(organId) + ".Organ_Hauptwerk_xml");
  odf.replaceWithText(juce::String(
      "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
      "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Organ " + std::to_string(organId) +
      "</Identification_Name><Identification_UniqueOrganID>" + std::to_string(organId) +
      "</Identification_UniqueOrganID></_General></ObjectList>"
      "<ObjectList ObjectType=\"RequiredInstallationPackage\"><RequiredInstallationPackage>"
      "<InstallationPackageID>1</InstallationPackageID><Name>P</Name></RequiredInstallationPackage></ObjectList>"
      "<ObjectList ObjectType=\"Sample\"><Sample><SampleID>101</SampleID><InstallationPackageID>1</InstallationPackageID>"
      "<SampleFilename>tone.wav</SampleFilename><Pitch_SpecificationMethodCode>1</Pitch_SpecificationMethodCode>"
      "<Pitch_ExactSamplePitch>261.63</Pitch_ExactSamplePitch></Sample></ObjectList>"
      "<ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>Principal</Name></Rank></ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01\"><Pipe_SoundEngine01><PipeID>301</PipeID><RankID>201</RankID>"
      "<NormalMIDINoteNumber>60</NormalMIDINoteNumber></Pipe_SoundEngine01></ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\"><Pipe_SoundEngine01_Layer><LayerID>401</LayerID>"
      "<PipeID>301</PipeID></Pipe_SoundEngine01_Layer></ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\"><Pipe_SoundEngine01_AttackSample><UniqueID>501</UniqueID>"
      "<LayerID>401</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample></ObjectList>"
      "<ObjectList ObjectType=\"Keyboard\"><Keyboard><KeyboardID>2</KeyboardID><Name>Manual I</Name>"
      "<DefaultInputOutputKeyboardAsgnCode>" + std::to_string(code) + "</DefaultInputOutputKeyboardAsgnCode>"
      "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey>"
      "<Hint_PrimaryAssociatedDivisionID>" + d + "</Hint_PrimaryAssociatedDivisionID></Keyboard></ObjectList>"
      "<ObjectList ObjectType=\"Division\"><Division><DivisionID>" + d + "</DivisionID><Name>Great</Name></Division></ObjectList>"
      "<ObjectList ObjectType=\"KeyAction\"><KeyAction><SourceKeyboardID>2</SourceKeyboardID>"
      "<DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>" + d + "</DestDivisionID>"
      "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode>"
      "<MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction></ObjectList>"
      "<ObjectList ObjectType=\"Stop\"><Stop><StopID>901</StopID><Name>Principal 8</Name><DivisionID>" + d +
      "</DivisionID><ControllingSwitchID>1302</ControllingSwitchID></Stop></ObjectList>"
      "<ObjectList ObjectType=\"StopRank\"><StopRank><StopID>901</StopID><RankID>201</RankID>"
      "<MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
      "<NumberOfMappedDivisionInputNodes>61</NumberOfMappedDivisionInputNodes></StopRank></ObjectList>"
      "<ObjectList ObjectType=\"Switch\"><Switch><SwitchID>1302</SwitchID><Name>Principal 8</Name>"
      "<Latching>Y</Latching><DefaultToEngaged>N</DefaultToEngaged></Switch></ObjectList></Hauptwerk>"));
  return odf;
}

struct Console {
  std::string name, socket;
  bool plugged = true;
  int id = 0;
};
struct Setup {
  const char* name;
  std::vector<Console> consoles;
  bool keepBoth = false;    // Keep both is chosen now and then
  bool late = false;        // a console is switched on after the organ loads
  bool moves = false;       // a console is plugged into another socket between runs
  bool movesLive = false;   // and while the program runs
};

// The player, the consoles and what each button was last learned for.
class Walk {
public:
  using Target = std::pair<Kind, mp::Id>;
  using Button = std::pair<int, int>;  // console, controller

  Walk(const Setup& s, const std::vector<juce::File>& organs, unsigned seed)
      : setup_(s), consoles_(s.consoles), organs_(organs), rng_(seed) {
    start(false);
  }
  // The first thing that went wrong, or nothing.
  std::string run(int steps) {
    for (int i = 0; i < steps; ++i) {
      step();
      if (const auto wrong = check(); !wrong.empty()) return wrong + "\n      after: " + trail();
    }
    return {};
  }

private:
  int pick(int n) { return static_cast<int>(rng_() % static_cast<unsigned>(n)); }
  std::string trail() const {
    std::string out;
    for (const auto& s : steps_) out += (out.empty() ? "" : " | ") + s;
    return out;
  }
  static std::string text(const Target& t) {
    const char* n = t.first == Kind::PlayerScoped       ? "scoped "
                    : t.first == Kind::PlayerReversible ? "reversible "
                    : t.first == Kind::PlayerGeneral    ? "general "
                    : t.first == Kind::PlayerDivisional ? "divisional "
                                                        : "stop ";
    return n + std::to_string(t.second);
  }
  std::string text(const Button& b) const {
    return "button " + std::to_string(b.second) + " of console " + std::to_string(b.first);
  }
  void plug(int c) {
    auto& k = consoles_[static_cast<size_t>(c)];
    k.plugged = true;
    // As the program does every few seconds: what the system lists now.
    juce::StringArray connected;
    for (const auto& other : consoles_)
      if (other.plugged) connected.add(other.socket);
    proc_->setConnectedMidiInputs(connected);
    k.id = proc_->registerMidiDevice(k.name, k.socket);
  }
  void load() {
    MP_CHECK(proc_->loadOrgan(organs_[static_cast<size_t>(organ_)], 0, false).ok, "the organ loads");
    proc_->prepareToPlay(48000.0, 64);
  }
  void start(bool late) {
    if (proc_ != nullptr) proc_->saveMidiMapIfDirty();
    proc_.reset();
    proc_ = std::make_unique<mp::MasterpieceProcessor>();
    proc_->setAskOnLearnConflict(true);
    const int away = late ? pick(static_cast<int>(consoles_.size())) : -1;
    // The system lists its inputs in no fixed order.
    const int first = pick(static_cast<int>(consoles_.size()));
    for (size_t i = 0; i < consoles_.size(); ++i) {
      const int c = (first + static_cast<int>(i)) % static_cast<int>(consoles_.size());
      if (c == away) consoles_[static_cast<size_t>(c)].plugged = false;
      else plug(c);
    }
    load();
  }
  void press(const Button& b, int value) {
    proc_->pushMidi(consoles_[static_cast<size_t>(b.first)].id, juce::MidiMessage::controllerEvent(1, b.second, value));
    juce::AudioBuffer<float> buf(2, 64);
    juce::MidiBuffer none;
    buf.clear();
    proc_->processBlock(buf, none);
  }
  void learn() {
    Target t;
    switch (pick(8)) {
      case 0: t = {Kind::PlayerGeneral, 1 + pick(4)}; break;
      case 1: t = {Kind::PlayerReversible, 1 + pick(4)}; break;
      case 2: t = {Kind::PlayerDivisional, mp::playerDivisionalTarget(organ_ == 0 ? 3 : organ_ == 1 ? 7 : 9, 1 + pick(4))}; break;
      case 3: t = {Kind::Switch, 1302}; break;
      default: t = {Kind::PlayerScoped, 1 + pick(8)}; break;
    }
    const Button b{pick(static_cast<int>(consoles_.size())), 20 + pick(10)};
    if (!consoles_[static_cast<size_t>(b.first)].plugged) return;
    std::string how = "learn " + text(b) + " for " + text(t);
    proc_->beginLearnAs(t.first, t.second, t.first == Kind::Switch ? mp::MidiTrigger::Toggle : mp::MidiTrigger::Momentary);
    press(b, 127);
    proc_->serviceMidiRequests();
    press(b, 0);
    bool taken = true, moved = false;
    if (proc_->learnConflict() != nullptr) {
      const int c = pick(setup_.keepBoth ? 5 : 4);
      taken = c != 3;
      moved = c < 3;
      how += c == 3 ? ", cancelled" : c == 4 ? ", both kept" : ", moved";
      proc_->resolveLearnConflict(c == 3   ? mp::MasterpieceProcessor::LearnChoice::Cancel
                                  : c == 4 ? mp::MasterpieceProcessor::LearnChoice::KeepBoth
                                           : mp::MasterpieceProcessor::LearnChoice::MoveHere);
    }
    steps_.push_back(how);
    if (!taken) return;
    if (moved)
      for (auto& [target, buttons] : want_) buttons.erase(b);
    if (mp::MidiMap::isConsoleTarget(t.first)) want_[t].insert(b);
    if (pick(3) != 0) proc_->saveMidiMapIfDirty();
  }
  void step() {
    const int what = pick(12);
    if (what < 6) return learn();
    if (what < 9) {
      proc_->saveMidiMapIfDirty();
      organ_ = pick(static_cast<int>(organs_.size()));
      steps_.push_back("load organ " + std::to_string(organ_));
      return load();
    }
    if (what == 9) {
      steps_.push_back("save");
      proc_->saveMidiMap();
      return;
    }
    if (what == 10) {
      for (size_t c = 0; c < consoles_.size(); ++c)
        if (!consoles_[c].plugged) {
          steps_.push_back("switch console " + std::to_string(c) + " on");
          return plug(static_cast<int>(c));
        }
      if (!setup_.movesLive) return;
      const int c = pick(static_cast<int>(consoles_.size()));
      consoles_[static_cast<size_t>(c)].socket = "socket-" + std::to_string(++sockets_);
      steps_.push_back("move console " + std::to_string(c) + " to another socket");
      return plug(c);
    }
    std::string how = "start again";
    if (setup_.moves && pick(2) == 0) {
      const int c = pick(static_cast<int>(consoles_.size()));
      consoles_[static_cast<size_t>(c)].socket = "socket-" + std::to_string(++sockets_);
      how += ", console " + std::to_string(c) + " in another socket";
    }
    const bool late = setup_.late && pick(2) == 0;
    start(late);
    for (size_t c = 0; c < consoles_.size(); ++c)
      if (!consoles_[c].plugged) how += ", console " + std::to_string(c) + " off";
    steps_.push_back(how);
  }
  bool answers(const Target& t, const mp::MidiSource& source) const {
    const auto is = [&](const mp::MidiAction& a) { return a.kind == t.first && a.targetId == t.second; };
    if (is(proc_->midiMap().actionFor(source, 127))) return true;
    mp::MidiAction more[mp::MidiMap::kMaxCross];
    const int n = proc_->midiMap().crossActions(source, 127, more, mp::MidiMap::kMaxCross);
    for (int i = 0; i < n; ++i)
      if (is(more[i])) return true;
    return false;
  }
  std::string check() const {
    for (const auto& [target, buttons] : want_)
      for (const auto& b : buttons) {
        const auto& k = consoles_[static_cast<size_t>(b.first)];
        if (!k.plugged) continue;
        mp::MidiSource s;
        s.kind = mp::MidiSourceKind::ControlChange;
        s.channel = 1;
        s.number = b.second;
        s.deviceId = k.id;
        if (answers(target, s)) continue;
        bool shown = false;
        for (const auto* row : proc_->midiMap().bindingsFor(target.first, target.second))
          shown = shown || row->source.number == b.second;
        return text(b) + " does not work " + text(target) + (shown ? ", which SHOWS it" : ", which has LOST it");
      }
    return {};
  }

  Setup setup_;
  std::vector<Console> consoles_;
  std::vector<juce::File> organs_;
  std::mt19937 rng_;
  std::unique_ptr<mp::MasterpieceProcessor> proc_;
  std::map<Target, std::set<Button>> want_;
  std::vector<std::string> steps_;
  int organ_ = 0;
  int sockets_ = 0;
};

class ConsoleButtonsKeepWorkingTest final : public mp::test::Test {
public:
  ConsoleButtonsKeepWorkingTest() : Test("functional.midi.console-buttons-keep-working", Category::Functional) {}
  void run() override {
    const juce::File before = mp::dataFolder();
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(juce::String("mp-console-walk") + (std::getenv("MP_WALK_SETUP") != nullptr ? std::getenv("MP_WALK_SETUP") : ""));
    root.deleteRecursively();
    std::vector<juce::File> organs;
    const int divisions[] = {3, 7, 9};
    for (int i = 0; i < 3; ++i)
      organs.push_back(writeOrgan(root.getChildFile("organ" + juce::String(i)), divisions[i], 12700 + i));

    const Console piston{"Pistons", "socket-p"}, keys{"Keys", "socket-k"}, twin{"Pistons", "socket-q"};
    const std::vector<Setup> setups = {
        {"one console", {piston}},
        {"two consoles", {keys, piston}},
        {"two of one model", {piston, twin}},
        {"a console with no socket named", {{"Pistons", ""}, {"Keys", ""}}},
        {"Keep both", {keys, piston}, true},
        {"a console switched on late", {keys, piston}, false, true},
        {"another socket between runs", {keys, piston}, false, false, true},
        {"another socket between runs and switched on late", {keys, piston}, false, true, true},
        {"another socket while playing", {keys, piston}, false, false, false, true},
        {"everything", {keys, piston}, true, true, true, true},
    };
    const char* seeds = std::getenv("MP_WALK_SEEDS");
    const int runs = seeds != nullptr ? std::atoi(seeds) : 6;
    const char* only = std::getenv("MP_WALK_SETUP");
    std::string report;
    for (const auto& s : setups) {
      if (only != nullptr && std::atoi(only) != static_cast<int>(&s - setups.data())) continue;
      int bad = 0;
      std::string first;
      for (int seed = 1; seed <= runs; ++seed) {
        const auto data = root.getChildFile("data");
        data.deleteRecursively();
        mp::setDataFolder(data);
        std::string wrong;
        {
          Walk walk(s, organs, static_cast<unsigned>(seed));
          wrong = walk.run(40);
        }
        if (wrong.empty()) continue;
        // The shortest story tells the most.
        if (++bad == 1 || wrong.size() < first.size()) first = wrong;
      }
      if (bad != 0)
        report += "\n    " + std::string(s.name) + ": " + std::to_string(bad) + " of " + std::to_string(runs) +
                  " runs went wrong. " + first;
    }
    mp::setDataFolder(before);
    root.deleteRecursively();
    MP_CHECK(report.empty(), report);
  }
};
static ConsoleButtonsKeepWorkingTest g_consoleButtonsKeepWorking;

}  // namespace

#endif
