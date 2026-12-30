#include "Compiler.h"

#include "../blend/Tuning.h"
#include "Shelf.h"

#include "OdfLoader.h"
#include "OrganArchive.h"
#include "OrganModel.h"
#include "PathCase.h"
#include "Recorded.h"
#include "Rows.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string_view>
#include <tuple>

namespace composite {

namespace fs = std::filesystem;
using namespace rows;

namespace {

struct OutputRank {
  int id = 0;
  int source = 0;
  long long rank = 0;
  double levelDb = 0.0, cents = 0.0;
  int enclosure = 0;    // the division whose box it stands in; 0 for none
  bool boxed = false;   // with the standard filter when its source has none
  int tremulant = 0;    // the division whose tremulant moves it
  std::set<int> notes;  // of its pipes that some key reaches
  std::map<int, PipeTrim> pipes;
  Sound sound;          // of all its pipes
  int group = 0;        // the perspective it was sent to by itself; 0 for its position's
};

bool writeText(const fs::path& to, const std::string& text);

bool isYes(const std::string& s) { return !s.empty() && (s.front() == 'Y' || s.front() == 'y'); }

class Job {
 public:
  Job(Composite& composite, const SourceShelf& s, ConsoleArt& a, const CompileOptions& o, HwDocument& d, CompileReport& r)
      : c(composite), shelf(s), art(a), options(o), w(d), report(r) {}

  bool run() {
    if (!check()) return false;
    tune();
    general();
    findPerspectives();
    structure();
    stops();
    sound();
    controls();
    combinations();
    page();
    undrawn();
    packages();
    return report.errors.empty();
  }

 private:
  Composite& c;
  const SourceShelf& shelf;
  ConsoleArt& art;
  const CompileOptions& options;
  Writer w;
  CompileReport& report;

  std::map<int, SourceIndex> sources;
  std::unique_ptr<Tuner> tuner;
  bool pitchInFile = false;  // of the rank being written: its samples' own
  std::map<std::string, OutputRank> ranks;
  std::map<int, OutputRank*> rankById;
  std::vector<Perspective> perspectives;
  std::map<std::pair<int, std::string>, int> perspectiveControl;
  std::map<int, int> groupControl;  // of ranks sent to a perspective by themselves
  std::map<int, Positions> positions;
  std::map<std::tuple<int, long long, bool>, int> sampleIds;
  std::map<std::pair<int, long long>, int> copiedControls, compartments;
  std::map<std::tuple<int, int, bool>, int> gates;  // slider above, division, open with its tremulant
  std::map<int, int> steady;                        // controls that never move, by value
  std::map<std::tuple<int, long long, int>, int> waveformIds;  // source, waveform (0 a sine), division
  std::map<long long, CompileReport::Package> used;
  std::vector<int> couplerIds, tremulantDivisions;
  std::map<int, size_t> switchRows;
  std::map<std::string, int> imageSets;
  std::set<int> stagesWritten, inArchive;
  std::map<int, int> wanted, missing;  // sample files by source, and those not on the disk
  bool silentLoop = false;
  std::vector<std::string> shelves_;
  int nextSample = 1, nextLayer = 1, nextAttack = 1, nextRelease = 1, nextWaveform = 1, nextControl = kCopiedControl;
  int nextCompartment = 1, nextCombination = 1, nextImageSet = 1, nextInstance = 1, nextText = 1;

  void error(std::string s) { report.errors.push_back(std::move(s)); }
  void warn(std::string s) { report.warnings.push_back(std::move(s)); }

  // --- 1. what cannot be compiled
  bool check() {
    std::set<int> closed;
    for (const Stop& s : c.stops) {
      if (s.ranks.empty()) error("\"" + s.name + "\" has no rank");
      for (const RankUse& u : s.ranks) {
        const auto it = shelf.find(u.source);
        if (it == shelf.end() || it->second == nullptr) {
          if (closed.insert(u.source).second) {
            const SourceRef* ref = c.source(u.source);
            error("the source organ \"" + (ref != nullptr ? ref->name : std::to_string(u.source)) + "\" is not open");
          }
          continue;
        }
        if (it->second->rank(u.rank) == nullptr)
          error("\"" + s.name + "\": rank " + std::to_string(u.rank) + " is not in " + it->second->name);
      }
    }
    if (c.stops.empty()) error("the composite has no stop");
    if (!report.errors.empty()) return false;
    for (const Stop& s : c.stops)
      for (const RankUse& u : s.ranks)
        if (sources.count(u.source) == 0) sources.emplace(u.source, SourceIndex(*shelf.at(u.source)));
    return true;
  }

  void general() {
    w.add("_General")("Identification_UniqueOrganID", c.packageId)("Identification_Name", c.name)(
        "OrganInfo_Builder", "Composite")("Control_OrganVersion", "1.00")("AudioEngine_BasePitchHz", tuner->pitchHz())(
        "Display_ConsoleScreenWidthPixels", c.console.width)("Display_ConsoleScreenHeightPixels", c.console.height);
    if (!tuner->common()) return;
    auto t = w.add("Temperament");
    t("TemperamentID", 1)("Name", tuner->name());
    static const char* const kNotes[] = {"C", "Csharp", "D", "Dsharp", "E", "F", "Fsharp", "G", "Gsharp", "A", "Asharp", "B"};
    for (size_t i = 0; i < 12; ++i) t((std::string("CentsOffset") + kNotes[i]).c_str(), tuner->offsets()[i]);
  }

  // One pitch and one temperament over all the sources.
  void tune() {
    std::map<int, const SourceOrgan*> organs;
    for (const auto& [id, s] : sources) organs[id] = s.organ;
    tuner = std::make_unique<Tuner>(c, organs);
    if (!c.tuning.temperament.empty() && c.tuning.temperament != Tuning::kRecorded && !tuner->common())
      warn("the temperament \"" + c.tuning.temperament + "\" is not known: each organ keeps its own");
    // Where the source's own pitch counts and nothing says it.
    for (const auto& [id, s] : sources)
      if (!tuner->pitchKnown(id) && sources.size() > 1 && !tuner->fromSamples(id) &&
          (c.tuning.eachPitch || s.organ->format == "GrandOrgue"))
        warn(s.organ->name + ": its definition states no pitch, so it is taken as recorded at A = 440");
  }

  // A level slider per microphone position, for the sources with several.
  void findPerspectives() {
    std::map<int, std::set<long long>> usedRanks;
    for (const auto& [source, index] : sources) positions.emplace(source, *index.organ);
    std::map<int, std::vector<std::pair<int, std::string>>> grouped;
    for (const Stop& s : c.stops)
      for (const RankUse& u : s.ranks) {
        if (!c.sounds(shelf, u)) continue;
        if (c.group(u.group) != nullptr) {
          grouped.try_emplace(u.group);
          continue;
        }
        usedRanks[u.source].insert(u.rank);
        const std::string p = positions.at(u.source).of(*sources.at(u.source).organ->rank(u.rank));
        if (const int g = c.source(u.source)->position(p).group; c.group(g) != nullptr) grouped[g].push_back({u.source, p});
      }
    for (const SoundGroup& g : c.groups) {
      const auto its = grouped.find(g.id);
      if (its == grouped.end()) continue;
      groupControl[g.id] = kShoeControl + kPerspectiveShoe + static_cast<int>(perspectives.size());
      for (const auto& at : its->second) perspectiveControl[at] = kShoeControl + kPerspectiveShoe + static_cast<int>(perspectives.size());
      perspectives.push_back({0, g.name});
    }
    for (const auto& [source, index] : sources) {
      const auto known = index.organ->perspectives();
      std::set<std::string> here;
      for (const long long id : usedRanks[source]) {
        const SourceRank* k = index.organ->rank(id);
        if (known.count(k->perspective) != 0) here.insert(k->perspective);
      }
      if (here.size() < 2) continue;
      for (const std::string& p : here) {
        if (perspectiveControl.count({source, p}) != 0) continue;
        perspectiveControl[{source, p}] = kShoeControl + kPerspectiveShoe + static_cast<int>(perspectives.size());
        std::string name = p;
        name.front() = static_cast<char>(std::toupper(static_cast<unsigned char>(name.front())));
        // Several sources: the organ is named too.
        if (sources.size() > 1) name = c.source(source)->name.substr(0, 10) + " " + name;
        perspectives.push_back({source, name});
      }
    }
  }

  // --- 2. divisions, keyboards, couplers, tremulants
  Writer::Made addSwitch(int id, const std::string& name, bool latching = true) {
    switchRows[id] = w.rows("Switch").size();
    auto s = w.add("Switch");
    s("SwitchID", id)("Name", name);
    if (!latching) s("Latching", false);
    return s;
  }

  void keyAction(const Division& from, const Division& to, int shift, int type, int conditionSwitch, bool ifEngaged) {
    auto k = w.add("KeyAction");
    k("SourceKeyboardID", from.id)("DestIsKeyboardNotDivision", false)("DestDivisionID", to.id)("ActionTypeCode", type)(
        "ActionEffectCode", 1)("MIDINoteNumOfFirstSourceKey", from.firstNote)("NumberOfKeys", from.keys)(
        "MIDINoteNumberIncrement", shift);
    if (conditionSwitch != 0) k("ConditionSwitchID", conditionSwitch)("ConditionSwitchLinkIfEngaged", ifEngaged);
  }

  void link(int from, int to, int engage, int disengage) {
    w.add("SwitchLinkage")("SourceSwitchID", from)("DestSwitchID", to)("SourceSwitchLinkIfEngaged", true)(
        "EngageLinkActionCode", engage)("DisengageLinkActionCode", disengage);
  }

  // A stop row without ranks makes a coupler or a tremulant one of the
  // organ's listed controls.
  void listControl(int stopId, const std::string& name, int division, int sw) {
    w.add("Stop")("StopID", stopId)("Name", name)("DivisionID", division)("ControllingSwitchID", sw);
  }

  void structure() {
    const std::vector<Coupler> couplers = c.couplers();
    for (const Division& d : c.divisions) {
      w.add("Division")("DivisionID", d.id)("Name", d.name);
      w.add("Keyboard")("KeyboardID", d.id)("Name", d.name)("DefaultInputOutputKeyboardAsgnCode", d.id)(
          "Hint_PrimaryAssociatedDivisionID", d.id)("KeyGen_NumberOfKeys", d.keys)("KeyGen_MIDINoteNumberOfFirstKey", d.firstNote);
      ++report.divisions;
      int unisonOff = 0;
      for (const Coupler& k : couplers)
        if (k.on && k.kind == Coupler::Kind::UnisonOff && k.from == d.id) unisonOff = kCouplerSwitch + k.id();
      keyAction(d, d, 0, 1, unisonOff, false);
      if (d.tremulant && !c.stopsOf(d.id).empty()) tremulantDivisions.push_back(d.id);
    }
    for (const Coupler& k : couplers) {
      if (!k.on) continue;
      const int sw = kCouplerSwitch + k.id();
      couplerIds.push_back(k.id());
      addSwitch(sw, k.name);
      listControl(kCouplerStop + k.id(), k.name, k.from, sw);
      ++report.couplers;
      if (k.kind == Coupler::Kind::UnisonOff) continue;
      // 2 follows the lowest key held, 3 the highest.
      const int type = k.kind == Coupler::Kind::Bass ? 2 : k.kind == Coupler::Kind::Melody ? 3 : 1;
      keyAction(*c.division(k.from), *c.division(k.to), k.shift, type, sw, true);
    }
    for (const int id : tremulantDivisions) {
      const std::string name = "Tremulant " + c.division(id)->name;
      addSwitch(kTremulantSwitch + id, name)("DefaultInputOutputSwitchAsgnCode", 1700 + id);
      listControl(kTremulantStop + id, name, id, kTremulantSwitch + id);
    }
    if (c.generalTremulant && !tremulantDivisions.empty()) {
      addSwitch(kTremulantSwitch, "Tremulant")("DefaultInputOutputSwitchAsgnCode", 1700);
      listControl(kTremulantStop, "Tremulant", tremulantDivisions.back(), kTremulantSwitch);
      for (const int id : tremulantDivisions) link(kTremulantSwitch, kTremulantSwitch + id, 1, 2);
    }
  }

  // --- 3. stops, and the output ranks they need
  OutputRank& rankFor(const RankUse& u, long long rank, double levelDb, double cents, const Sound& sound, int group, const Division& d, bool swung) {
    const SourceRank& k = *sources.at(u.source).organ->rank(rank);
    const bool boxed = d.encloseAll || (d.enclosed && k.enclosureId != 0);
    const int tremulant = swung && d.tremulant ? d.id : 0;
    char key[200];
    std::snprintf(key, sizeof key, "%d/%lld/%.2f/%.2f/%d/%d", u.source, rank, levelDb, cents, boxed ? d.id : 0, tremulant);
    if (!u.pipes.empty() || !sound.plain() || group != 0) {
      // The same trims on the same rank are one rank.
      uint64_t sum = 1469598103934665603ull;
      const auto mix = [&](long long v) { sum = (sum ^ static_cast<uint64_t>(v)) * 1099511628211ull; };
      const auto mixText = [&](const std::string& s) {
        for (const char ch : s) mix(static_cast<unsigned char>(ch));
      };
      for (const auto& [note, t] : u.pipes) {
        mix(note), mix(std::llround(t.levelDb * 100)), mix(std::llround(t.cents * 100));
        mixText(t.sound.text());
      }
      mixText(sound.text());
      if (group != 0) mix(-group);
      const size_t at = std::string_view(key).size();
      std::snprintf(key + at, sizeof key - at, "/%016llx", static_cast<unsigned long long>(sum));
    }
    int& id = c.rankIds[key];
    if (id == 0) {
      int highest = 0;
      for (const auto& [other, n] : c.rankIds) highest = std::max(highest, n);
      id = highest + 1;
    }
    OutputRank& r = ranks[key];
    if (r.id == 0) {
      r = {id, u.source, rank, levelDb, cents, boxed ? d.id : 0, d.encloseAll, tremulant, {}, u.pipes, sound, group};
      rankById[id] = &r;
    }
    return r;
  }

  void stops() {
    for (const Stop& s : c.stops) {
      const Division& d = *c.division(s.division);
      addSwitch(kStopSwitch + s.id, s.name);
      listControl(s.id, s.name, s.division, kStopSwitch + s.id);
      ++report.stops;
      int part = -1, playing = 0;
      for (const RankUse& u : s.ranks) {
        ++part;
        if (!c.sounds(shelf, u)) continue;
        ++playing;
        const SourceRef* ref = c.source(u.source);
        const SourceIndex& index = sources.at(u.source);
        const Position at = ref != nullptr ? ref->position(positions.at(u.source).of(*index.organ->rank(u.rank))) : Position{};
        const int own = c.group(u.group) != nullptr ? u.group : 0;
        const SoundGroup* group = c.group(own != 0 ? own : at.group);
        Sound sound = c.sound;
        if (ref != nullptr) sound.add(ref->sound);
        if (group != nullptr) sound.add(group->sound);
        for (const Sound* part : {&d.sound, &s.sound, &u.sound}) sound.add(*part);
        const double level = s.levelDb + u.levelDb + d.levelDb + (ref != nullptr ? ref->levelDb : 0.0) + index.generalDb +
                             at.levelDb + (group != nullptr ? group->levelDb : 0.0);
        const double cents = s.cents + u.cents + d.cents + (ref != nullptr ? ref->cents : 0.0);
        // A rank recorded with the tremulant running as well is swapped for
        // that recording; neither is swung on top of it.
        const bool swaps = u.tremulantRank != 0 && d.tremulant && index.organ->rank(u.tremulantRank) != nullptr;
        OutputRank& rank = rankFor(u, u.rank, level, cents, sound, own, d, !swaps);
        OutputRank* other = swaps ? &rankFor(u, u.tremulantRank, level, cents, sound, own, d, false) : nullptr;
        report.parts.push_back({s.id, part, rank.id, false});
        if (other != nullptr) report.parts.push_back({s.id, part, other->id, true});
        if (group != nullptr && group->output > 0)
          for (const OutputRank* o : {&rank, other})
            if (o != nullptr) report.outputs[o->id] = group->output;
        for (const NoteRange& r : u.ranges) {
          auto row = w.add("StopRank");
          row("StopID", s.id)("RankID", rank.id)("ActionTypeCode", 1)("ActionEffectCode", 1)(
              "MIDINoteNumOfFirstMappedDivisionInputNode", r.first)("NumberOfMappedDivisionInputNodes", r.notes)(
              "MIDINoteNumIncrementFromDivisionToRank", r.shift);
          if (other != nullptr)
            row("AlternateRankID", other->id)("SwitchIDToSwitchToAlternateRank", kTremulantSwitch + d.id)(
                "RetriggerNotesWhenSwitchingBetweenNormalAndAlternateRanks", false);
          for (int n = 0; n < r.notes; ++n) {
            rank.notes.insert(r.first + n + r.shift);
            if (other != nullptr) other->notes.insert(r.first + n + r.shift);
          }
        }
      }
      if (playing == 0) warn("\"" + s.name + "\" is silent: every microphone position it was recorded from is off");
    }
  }

  // --- 4. sound rows
  const Column pipeId = column("Pipe_SoundEngine01", "PipeID");
  const Column pipeRank = column("Pipe_SoundEngine01", "RankID");
  const Column pipeNote = column("Pipe_SoundEngine01", "NormalMIDINoteNumber");
  const Column pallet = column("Pipe_SoundEngine01", "ControllingPalletSwitchID");
  const Column deviation = column("Pipe_SoundEngine01", "Pitch_Tempered_BaseTuningDeviation");
  const Column originalHz = column("Pipe_SoundEngine01", "Pitch_OriginalOrgan_PitchHz");
  const Column scheme = column("Pipe_SoundEngine01", "Pitch_Tempered_BaseTuningSchemeCode");
  const Column harmonic = column("Pipe_SoundEngine01", "Pitch_Tempered_RankBasePitch64ftHarmonicNum");
  const Column windIn = column("Pipe_SoundEngine01", "WindSupply_SourceWindCompartmentID");
  const Column windOut = column("Pipe_SoundEngine01", "WindSupply_OutputWindCompartmentID");
  const Column layerId = column("Pipe_SoundEngine01_Layer", "LayerID");
  const Column layerPipe = column("Pipe_SoundEngine01_Layer", "PipeID");
  const Column layerDb = column("Pipe_SoundEngine01_Layer", "AmpLvl_LevelAdjustDecibels");
  const Column scaling = column("Pipe_SoundEngine01_Layer", "AmpLvl_ScalingContinuousControlID");
  const Column layerControls[4] = {column("Pipe_SoundEngine01_Layer", "Main_AttackSelCriteria_ContinuousControlID"),
                                   column("Pipe_SoundEngine01_Layer", "Main_ReleaseSelCriteria_ContinuousControlID"),
                                   column("Pipe_SoundEngine01_Layer", "PitchLvl_IncrementingContinuousControlID"),
                                   column("Pipe_SoundEngine01_Layer", "HarmonicShaping_IncrementingContinuousControlID")};
  const Column attackId = column("Pipe_SoundEngine01_AttackSample", "UniqueID");
  const Column attackLayer = column("Pipe_SoundEngine01_AttackSample", "LayerID");
  const Column attackSample = column("Pipe_SoundEngine01_AttackSample", "SampleID");
  const Column releaseId = column("Pipe_SoundEngine01_ReleaseSample", "UniqueID");
  const Column releaseLayer = column("Pipe_SoundEngine01_ReleaseSample", "LayerID");
  const Column releaseSample = column("Pipe_SoundEngine01_ReleaseSample", "SampleID");
  const Column releaseFor = column("Pipe_SoundEngine01_ReleaseSample", "ReleaseSelCriteria_PreferThisRelForAttackID");

  void sound() {
    for (const auto& [id, r] : rankById) rank(*r);
  }

  void rank(const OutputRank& r) {
    SourceIndex& s = sources.at(r.source);
    const SourceRank& k = *s.organ->rank(r.rank);
    // With the organ's name: two Principals 8 are told apart.
    std::string name = k.name.empty() ? "Rank " + std::to_string(k.id) : k.name;
    if (sources.size() > 1) name = c.source(r.source)->name + ": " + name;
    w.add("Rank")("RankID", r.id)("Name", name);
    ++report.ranks;
    const auto at = s.pipes.find(r.rank);
    if (at == s.pipes.end()) return;
    int ordinal = 0;
    const bool celeste = isCeleste(k.name);
    pitchInFile = tuner->fromSamples(r.source) && !k.noise && !celeste;
    for (const Row* source : at->second) {
      // Numbered over the whole rank, so a pipe keeps its number when the
      // stops using the rank change.
      const int id = r.id * kPipesPerRank + ++ordinal;
      if (r.notes.count(static_cast<int>(pipeNote.integer(*source, 60))) == 0) continue;
      const long long old = pipeId.integer(*source);
      Row p = *source;
      put(pipeId, p, id);
      put(pipeRank, p, r.id);
      drop(pallet, p);
      const double was = deviation.number(p, 0.0);
      double cents = was;
      const bool noise = k.noise || scheme.integer(p, 1) == 4;
      if (!noise)
        cents = tuner->cents(r.source, {static_cast<int>(pipeNote.integer(p, 60)), harmonic.number(p, 8.0), was,
                                        originalHz.number(p, 0.0), celeste});
      PipeTrim trim;
      if (const auto t = r.pipes.find(static_cast<int>(pipeNote.integer(p, 60))); t != r.pipes.end()) trim = t->second;
      trim.cents += r.cents;
      cents += trim.cents;
      if (std::abs(cents - was) > 0.0005) deviation.set(p, num(cents));
      if (trim.cents != 0.0) {
        if (const double hz = originalHz.number(p, 0.0); hz > 0.0) originalHz.set(p, num(hz * std::pow(2.0, trim.cents / 1200.0)));
      }
      for (const Column* chestField : {&windIn, &windOut}) {
        const long long chest = chestField->integer(p);
        if (c.windAsRecorded && chest != 0) put(*chestField, p, compartment(r.source, chest));
        else drop(*chestField, p);
      }
      Sound sound = r.sound;
      sound.add(trim.sound);
      if (!noise) shape(sound, p);
      else sound.clear();
      const int note = static_cast<int>(pipeNote.integer(p, 60));
      w.rows("Pipe_SoundEngine01").push_back(std::move(p));
      ++report.pipes;
      bool recorded = false;
      if (const auto l = s.layers.find(old); l != s.layers.end()) {
        const std::vector<std::pair<const Row*, Plays>> plays = playing(r, s, l->second);
        for (const auto& [row, how] : plays) {
          layer(r, s, k, *row, id, r.levelDb + trim.levelDb, sound, note, how);
          recorded = recorded || how != Plays::Always;
        }
      }
      if (r.enclosure != 0) enclose(r, s, old, id);
      // Recorded with the tremulant running: only what the source swings on
      // top of that.
      if (r.tremulant != 0 && (!recorded || s.waveformPipes.count(old) != 0)) tremble(r, s, old, id);
    }
  }

  enum class Plays { Always, Still, Moving };

  // Which of a pipe's layers sound, the still ones first. A layer recorded
  // with the tremulant running waits for the division's; one the source never
  // opens beside another stays out.
  std::vector<std::pair<const Row*, Plays>> playing(const OutputRank& r, const SourceIndex& s, const std::vector<const Row*>& layers) {
    std::vector<std::pair<const Row*, Plays>> out;
    if (layers.size() > 1) {
      const auto sliders = layerSliders(*s.organ);
      std::vector<std::pair<const Row*, Plays>> moving;
      for (const Row* row : layers) {
        const auto at = sliders->of.find(scaling.integer(*row));
        if (at == sliders->of.end()) out.emplace_back(row, Plays::Always);
        else if (at->second.still()) out.emplace_back(row, r.tremulant != 0 ? Plays::Still : Plays::Always);
        else if (at->second.recorded() && r.tremulant != 0) moving.emplace_back(row, Plays::Moving);
        else if (!at->second.recorded() && at->second.rest > 0) out.emplace_back(row, Plays::Always);
      }
      // Nothing to cross to or from: as if the source said nothing.
      if (out.empty()) moving.clear();
      if (moving.empty())
        for (auto& [row, how] : out) how = Plays::Always;
      out.insert(out.end(), moving.begin(), moving.end());
    }
    if (out.empty())
      for (const Row* row : layers) out.emplace_back(row, Plays::Always);
    return out;
  }

  // A slider that follows the one above it, or stands open, while the
  // division's tremulant is on (or off), and is shut otherwise.
  int gate(int above, int division, bool withTremulant) {
    int& id = gates[{above, division, withTremulant}];
    if (id != 0) return id;
    const auto fixed = [&](int value) {
      int& made = steady[value];
      if (made == 0) {
        made = nextControl++;
        w.add("ContinuousControl")("ControlID", made)("Name", value == 0 ? "Shut" : "Open")("AccessibleForInput", false)("DefaultValue", value)(
            "Clickable", false);
      }
      return made;
    };
    const int open = above != 0 ? above : fixed(127), shut = fixed(0), made = nextControl++;
    id = made;
    w.add("ContinuousControl")("ControlID", made)("Name", (withTremulant ? "Tremulant on, " : "Tremulant off, ") + c.division(division)->name)(
        "AccessibleForInput", false)("DefaultValue", withTremulant ? 0 : 127)("Clickable", false);
    for (const bool on : {true, false})
      w.add("ContinuousControlLinkage")("SourceControlID", on == withTremulant ? open : shut)("DestControlID", made)("LinkTypeCode", 1)(
          "ConditionSwitchID", kTremulantSwitch + division)("ConditionSwitchLinkIfEngaged", on)("ReevaluateIfCondSwitchChangesState", true)(
          "InvertSourceControlValue", false);
    return made;
  }

  void layer(const OutputRank& r, SourceIndex& s, const SourceRank& k, const Row& source, int pipe, double levelDb, const Sound& sound, int note, Plays how) {
    const long long old = layerId.integer(source);
    Row l = source;
    const int id = nextLayer++;
    put(layerId, l, id);
    put(layerPipe, l, pipe);
    // As loud as the source opens with.
    if (const long long slider = scaling.integer(source); slider != 0) levelDb += layerSliders(*s.organ)->startDb(slider);
    if (levelDb != 0.0) layerDb.set(l, num(layerDb.number(l, 0.0) + levelDb));
    // The source's own sliders are not on this console.
    drop(scaling, l);
    int above = 0;
    if (const auto own = groupControl.find(r.group); r.group != 0 && own != groupControl.end())
      above = own->second;
    else if (const auto it = perspectiveControl.find({r.source, positions.at(r.source).of(k)}); it != perspectiveControl.end())
      above = it->second;
    if (how != Plays::Always) above = gate(above, r.tremulant, how == Plays::Moving);
    if (above != 0) l.set(scaling.full, std::to_string(above));
    for (const Column& what : layerControls)
      if (const long long control = what.integer(l); control != 0) put(what, l, copiedControl(r.source, s, control));
    // Below version 5 these two letters are decibels; the composite is
    // written at version 7, where they are percentages.
    if (l.compact && s.formatVersion < 5.0) {
      const std::pair<NameId, NameId> letters[] = {{nameId("p"), nameId("AmpLvl_TremulantModDepthAdjustDecibels")},
                                                   {nameId("n"), nameId("AmpLvl_WindModelModDepthAdjustDecibels")}};
      for (const auto& [letter, full] : letters)
        if (const std::string* v = l.find(letter)) {
          const std::string value = *v;
          l.remove(letter);
          l.set(full, value);
        }
    }
    shapeLayer(sound, l);
    w.rows("Pipe_SoundEngine01_Layer").push_back(std::move(l));

    std::map<long long, int> attackIds;
    if (const auto a = s.attacks.find(old); a != s.attacks.end())
      for (const Row* row : a->second) {
        Row x = *row;
        const int unique = nextAttack++;
        attackIds[attackId.integer(x)] = unique;
        put(attackId, x, unique);
        put(attackLayer, x, id);
        put(attackSample, x, sample(r.source, s, attackSample.integer(x)));
        w.rows("Pipe_SoundEngine01_AttackSample").push_back(std::move(x));
      }
    if (const auto a = s.releases.find(old); a != s.releases.end())
      for (const Row* row : a->second) {
        Row x = *row;
        put(releaseId, x, nextRelease++);
        put(releaseLayer, x, id);
        put(releaseSample, x, sample(r.source, s, releaseSample.integer(x)));
        shapeRelease(sound, x, note);
        if (const long long wants = releaseFor.integer(x); wants != 0) {
          const auto it = attackIds.find(wants);
          if (it != attackIds.end()) put(releaseFor, x, it->second);
          else drop(releaseFor, x);
        }
        w.rows("Pipe_SoundEngine01_ReleaseSample").push_back(std::move(x));
      }
  }

  int sample(int source, SourceIndex& s, long long old) {
    if (old == 0) return 0;
    const std::tuple<int, long long, bool> key{source, old, pitchInFile};
    const auto known = sampleIds.find(key);
    if (known != sampleIds.end()) return known->second;
    const auto it = s.samples.find(old);
    if (it == s.samples.end()) return sampleIds[key] = 0;
    static const Column id = column("Sample", "SampleID"), package = column("Sample", "InstallationPackageID"),
                        file = column("Sample", "SampleFilename");
    Row x = *it->second;
    const int made = nextSample++;
    put(id, x, made);
    // Its frequency stays as well, for a file that says nothing.
    static const Column method = column("Sample", "Pitch_SpecificationMethodCode");
    if (pitchInFile && method.integer(x) == 4) method.set(x, "1");
    std::string path = file.text(x);
    long long pack = package.integer(x);
    if (pack == 0) {
      std::string rest;
      if (const long long named = packageInPath(path, &rest); named != 0) {
        pack = named;
        path = rest;
      } else {
        if (!s.organ->archive.empty() && inArchive.insert(source).second)
          warn(s.organ->name + ": its samples have no package number, so the archive has to be unpacked");
        const std::string whole = fromHere(*s.organ, path);
        if (isSilentLoop(path) && !onDisk(whole)) {
          pack = c.packageId;
          path = "BlankLoop.wav";
          silentLoop = true;
        } else {
          path = whole;
        }
      }
      put(package, x, pack);
      file.set(x, path);
    }
    if (pack > 1 && pack != c.packageId) {
      auto& p = used[pack];
      if (p.id == 0) {
        p.id = pack;
        for (const SourcePackage& named : s.organ->packages)
          if (named.id == pack) p.name = named.name;
        findPackage(p, *s.organ, path);
      }
      ++p.samples;
      if (!p.folder.empty()) count(source, p.folder + "/OrganInstallationPackages/" + six(pack) + "/" + path);
    } else if (pack == 0) {
      count(source, s.organ->root() + "/" + file.text(*it->second));
    }
    w.rows("Sample").push_back(std::move(x));
    ++report.samples;
    return sampleIds[key] = made;
  }

  void count(int source, std::string path) {
    std::replace(path.begin(), path.end(), '\\', '/');
    std::error_code ec;
    const auto size = fs::file_size(mp::pathOf(path), ec);
    if (!ec) report.sampleBytes += static_cast<long long>(size);
    ++wanted[source];
    if (ec) ++missing[source];
  }

  // A sample of a set with no package number, as seen from the composite's
  // folder: relative on the same drive, whole on another.
  std::string fromHere(const SourceOrgan& organ, std::string path) const {
    std::replace(path.begin(), path.end(), '\\', '/');
    std::error_code ec;
    const fs::path whole = fs::absolute(mp::pathOf(organ.root()) / mp::pathOf(path), ec).lexically_normal();
    fs::path seen = whole;
    if (!options.folder.empty()) {
      const fs::path from = whole.lexically_relative(fs::absolute(mp::pathOf(options.folder), ec).lexically_normal());
      if (!from.empty()) seen = from;
    }
    std::string out = mp::utf8Of(seen);
    std::replace(out.begin(), out.end(), '\\', '/');
    return out;
  }

  // The file GrandOrgue composites play where only a release sounds; it is not
  // part of any set, so the composite brings its own.
  static bool isSilentLoop(const std::string& path) {
    std::string end = path.size() > 13 ? path.substr(path.size() - 13) : path;
    for (char& ch : end) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return end == "blankloop.wav";
  }

  bool onDisk(const std::string& path) const {
    std::error_code ec;
    const fs::path p = mp::pathOf(path);
    return fs::exists(p.is_absolute() ? p : mp::pathOf(options.folder) / p, ec);
  }

  // A quarter of a second of silence, looped whole.
  bool writeSilentLoop(const fs::path& file) const {
    constexpr uint32_t kRate = 48000, kFrames = 12000;
    std::string b;
    const auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) b += static_cast<char>(v >> (8 * i)); };
    const auto u16 = [&](uint32_t v) { for (int i = 0; i < 2; ++i) b += static_cast<char>(v >> (8 * i)); };
    b += "RIFF"; u32(4 + 24 + 68 + 8 + kFrames * 4); b += "WAVE";
    b += "fmt "; u32(16); u16(1); u16(2); u32(kRate); u32(kRate * 4); u16(4); u16(16);
    b += "smpl"; u32(60); u32(0); u32(0); u32(1000000000u / kRate); u32(60); u32(0); u32(0); u32(0); u32(1); u32(0);
    u32(0); u32(0); u32(0); u32(kFrames - 1); u32(0); u32(0);
    b += "data"; u32(kFrames * 4); b.append(kFrames * 4, '\0');
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    return writeText(file, b);
  }

  // The places named and two levels of folders in them: a library keeps an
  // organ's archives in "Washington_Hebrew/Volume 1 (Demo)". What an update
  // replaced, "_replaced", is left aside.
  const std::vector<std::string>& shelves() {
    if (!shelves_.empty()) return shelves_;
    std::error_code ec;
    for (const std::string& place : options.packagePlaces) {
      shelves_.push_back(place);
      auto it = fs::recursive_directory_iterator(mp::pathOf(place), fs::directory_options::skip_permission_denied, ec);
      for (; !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_directory(ec)) continue;
        const std::string name = mp::utf8Of(it->path().filename());
        if (name.empty() || name[0] == '_' || name == "OrganInstallationPackages") {
          it.disable_recursion_pending();
          continue;
        }
        shelves_.push_back(mp::utf8Of(it->path()));
        if (it.depth() >= 1) it.disable_recursion_pending();
      }
      ec.clear();
    }
    return shelves_;
  }

  void findPackage(CompileReport::Package& p, const SourceOrgan& organ, std::string file) {
    std::replace(file.begin(), file.end(), '\\', '/');
    std::vector<std::string> places{organ.root()};
    // A GrandOrgue composite stands in or beside the folder of packages.
    if (const fs::path above = mp::pathOf(organ.root()).parent_path(); !above.empty()) places.push_back(mp::utf8Of(above));
    std::error_code ec;
    if (options.known != nullptr) {
      const std::lock_guard<std::mutex> hold(options.known->lock);
      if (const auto at = options.known->found.find(p.id); at != options.known->found.end()) {
        const auto& [folder, archive, editions] = at->second;
        const fs::path was = archive.empty() ? mp::pathOf(folder) / "OrganInstallationPackages" / six(p.id) : mp::pathOf(archive);
        if (fs::exists(was, ec)) {
          p.folder = folder;
          p.archive = archive;
          p.editions = editions;
          return;
        }
      }
      if (!options.lookAgain && options.known->absent.count(p.id) != 0) {
        absent(p, organ);
        return;
      }
    }
    lookFor(p, file, std::move(places));
    if (options.known != nullptr) {
      const std::lock_guard<std::mutex> hold(options.known->lock);
      if (p.folder.empty() && p.archive.empty()) {
        options.known->absent.insert(p.id);
      } else {
        options.known->absent.erase(p.id);
        options.known->found[p.id] = {p.folder, p.archive, p.editions};
      }
    }
    if (p.folder.empty() && p.archive.empty()) absent(p, organ);
  }

  void absent(CompileReport::Package& p, const SourceOrgan& organ) {
    p.archive = organ.archive;
    if (p.archive.empty()) warn("package " + six(p.id) + (p.name.empty() ? "" : ", " + p.name) + ", is not here");
  }

  void lookFor(CompileReport::Package& p, const std::string& file, std::vector<std::string> places) {
    places.insert(places.end(), shelves().begin(), shelves().end());
    std::error_code ec;
    for (const std::string& place : places) {
      const fs::path dir = mp::pathOf(place) / "OrganInstallationPackages" / six(p.id);
      if (!fs::is_directory(dir, ec)) continue;
      const bool whole = fs::exists(mp::resolvePathIgnoringCase(dir / mp::pathOf(file)), ec);
      if (p.folder.empty() || whole) p.folder = place;
      if (whole) return;
    }
    if (!p.folder.empty()) return;
    const std::vector<std::string> archives = mp::OrganArchive::carryingIn(shelves(), {six(p.id)});
    p.archive = archives.empty() ? sharedArchive(p.id, file) : archives.front();
    if (archives.size() > 1) p.editions = archives;
  }

  // An archive is known by its first package. One that holds several,
  // "Omer1710_1713_1715", is listed when another of them was found in it, or
  // when its name has the number.
  std::string sharedArchive(long long id, const std::string& file) {
    std::vector<std::string> likely;
    for (const auto& [other, p] : used)
      if (!p.archive.empty()) likely.push_back(p.archive);
    const std::string number = std::to_string(id);
    std::error_code ec;
    for (const std::string& shelf : shelves()) {
      for (auto it = fs::directory_iterator(mp::pathOf(shelf), ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        const std::string name = mp::utf8Of(it->path().filename());
        if (isArchive(name) && it->is_regular_file(ec) && namesNumber(name, number)) likely.push_back(mp::utf8Of(it->path()));
      }
      ec.clear();
    }
    std::set<std::string> listed;
    for (const std::string& path : likely) {
      if (!listed.insert(path).second) continue;
      mp::OrganArchive archive;
      std::string error;
      if (!listArchive(path, options.cache.empty() ? defaultCache() : options.cache, archive, error)) continue;
      if (archive.find("OrganInstallationPackages/" + six(id) + "/" + file) != nullptr) return path;
    }
    return {};
  }

  // "1713" in "Omer1710_1713_1715", and not in "Set17130".
  static bool namesNumber(const std::string& name, const std::string& number) {
    if (number.size() < 3) return false;  // "vol 12" is no package
    const auto digit = [&](size_t at) { return at < name.size() && std::isdigit(static_cast<unsigned char>(name[at])) != 0; };
    for (size_t at = name.find(number); at != std::string::npos; at = name.find(number, at + 1)) {
      size_t from = at;
      while (from > 0 && name[from - 1] == '0') --from;
      if ((from == 0 || !digit(from - 1)) && !digit(at + number.size())) return true;
    }
    return false;
  }

  // A control some layer is chosen or tuned by: undrawn, at the value the
  // source starts with.
  int copiedControl(int source, SourceIndex& s, long long old) {
    const auto known = copiedControls.find({source, old});
    if (known != copiedControls.end()) return known->second;
    const auto it = s.controls.find(old);
    if (it == s.controls.end()) return copiedControls[{source, old}] = 0;
    const int id = nextControl++;
    const Row& r = *it->second;
    w.add("ContinuousControl")("ControlID", id)("Name", column("ContinuousControl", "Name").text(r))("AccessibleForInput", false)(
        "DefaultValue", column("ContinuousControl", "DefaultValue").integer(r, 0))("Clickable", false);
    return copiedControls[{source, old}] = id;
  }

  int compartment(int source, long long old) {
    int& id = compartments[{source, old}];
    if (id == 0) id = nextCompartment++;
    return id;
  }

  void standardFilter(int box, int pipe) {
    w.add("EnclosurePipe")("EnclosureID", box)("PipeID", pipe)("FiltParamWhenClsd_OverallAttnDb", 6)(
        "FiltParamWhenClsd_MaxFreqHz", 1000)("FiltParamWhenClsd_MinFreqHz", 5500)("FiltParamWhenClsd_ExtraAttnAtMinDb", 12)(
        "FiltParamWhenOpen_MaxFreqHz", 200)("FiltParamWhenOpen_MinFreqHz", 15000);
  }

  void enclose(const OutputRank& r, SourceIndex& s, long long old, int pipe) {
    static const Column box = column("EnclosurePipe", "EnclosureID"), of = column("EnclosurePipe", "PipeID");
    const auto it = s.enclosurePipes.find(old);
    if (it != s.enclosurePipes.end()) {
      Row e = *it->second;
      put(box, e, r.enclosure);
      put(of, e, pipe);
      w.rows("EnclosurePipe").push_back(std::move(e));
    } else if (r.boxed) {
      standardFilter(r.enclosure, pipe);
    } else {
      return;
    }
    if (c.generalSwell) standardFilter(kGeneralSwellShoe, pipe);
  }

  void tremble(const OutputRank& r, SourceIndex& s, long long old, int pipe) {
    static const Column of = column("TremulantWaveformPipe", "PipeID"), wave = column("TremulantWaveformPipe", "TremulantWaveformID");
    const auto it = s.waveformPipes.find(old);
    const Row* waveform = nullptr;
    long long waveformOld = 0;
    if (it != s.waveformPipes.end()) {
      waveformOld = wave.integer(*it->second);
      if (const auto f = s.waveforms.find(waveformOld); f != s.waveforms.end()) waveform = f->second;
    }
    int& id = waveformIds[{waveform != nullptr ? r.source : 0, waveform != nullptr ? waveformOld : 0, r.tremulant}];
    if (id == 0) {
      id = nextWaveform++;
      if (waveform != nullptr) {
        static const Column wid = column("TremulantWaveform", "TremulantWaveformID"), trem = column("TremulantWaveform", "TremulantID"),
                            one = column("TremulantWaveform", "PitchAndFundamentalWaveformSampleID"),
                            three = column("TremulantWaveform", "ThirdHarmonicWaveformSampleID");
        Row x = *waveform;
        put(wid, x, id);
        put(trem, x, r.tremulant);
        for (const Column* f : {&one, &three})
          if (const long long recorded = f->integer(x); recorded != 0) put(*f, x, sample(r.source, s, recorded));
        w.rows("TremulantWaveform").push_back(std::move(x));
      } else {
        w.add("TremulantWaveform")("TremulantWaveformID", id)("Name", "Sine")("TremulantID", r.tremulant);
      }
    }
    if (waveform != nullptr) {
      Row x = *it->second;
      put(of, x, pipe);
      put(wave, x, id);
      w.rows("TremulantWaveformPipe").push_back(std::move(x));
    } else {
      w.add("TremulantWaveformPipe")("PipeID", pipe)("TremulantWaveformID", id)("AmplitudeModDepthAdjustDecibels", 0)(
          "PitchModDepthAdjustPercent", 100);
    }
  }

  // --- tremulants and wind: what the sound rows point to
  void controls() {
    static const Column tid = column("Tremulant", "TremulantID"), name = column("Tremulant", "Name"),
                        sw = column("Tremulant", "ControllingSwitchID");
    for (const int id : tremulantDivisions) {
      // The rate of the first source tremulant that moves one of its ranks.
      const Row* like = nullptr;
      for (const auto& [number, r] : rankById) {
        if (r->tremulant != id || like != nullptr) continue;
        const SourceIndex& s = sources.at(r->source);
        if (const auto t = s.tremulants.find(s.organ->rank(r->rank)->tremulantId); t != s.tremulants.end()) like = t->second;
      }
      const std::string title = "Tremulant " + c.division(id)->name;
      if (like != nullptr) {
        Row t = *like;
        put(tid, t, id);
        name.set(t, title);
        put(sw, t, kTremulantSwitch + id);
        w.rows("Tremulant").push_back(std::move(t));
      } else {
        w.add("Tremulant")("TremulantID", id)("Name", title)("ControllingSwitchID", kTremulantSwitch + id)(
            "FrequencyWhenEngagedHz", 6)("FrequencyWhenDisengagedHz", 6);
      }
    }
    if (c.windAsRecorded) wind();
  }

  void wind() {
    static const Column id = column("WindCompartment", "WindCompartmentID"),
                        pressure = column("WindCompartment", "PressureOutputContinuousControlID"),
                        extension = column("WindCompartment", "Bellows_ExtensionOutputContinuousControlID");
    static const Column a = column("WindCompartmentLinkage", "FirstWindCompartmentID"),
                        b = column("WindCompartmentLinkage", "SecondWindCompartmentID"),
                        valve = column("WindCompartmentLinkage", "ValveControllingSwitchID"),
                        open = column("WindCompartmentLinkage", "ValveOpenIfControllingSwitchEngaged"),
                        slider = column("WindCompartmentLinkage", "ValveControllingContinuousControlID"),
                        type = column("WindCompartmentLinkage", "ValveControlTypeCode");
    for (auto& [source, s] : sources) {
      if (const Table* t = s.organ->doc.table("WindCompartment"))
        for (const Row& row : t->rows) {
          Row x = row;
          put(id, x, compartment(source, id.integer(row)));
          drop(pressure, x);
          drop(extension, x);
          w.rows("WindCompartment").push_back(std::move(x));
        }
      if (const Table* t = s.organ->doc.table("WindCompartmentLinkage"))
        for (const Row& row : t->rows) {
          // A valve stays as the source starts with it: the blower's open, a
          // tremulant's shut.
          if (const long long by = valve.integer(row); by != 0) {
            const auto of = s.switches.find(by);
            const bool on = of != s.switches.end() && isYes(column("Switch", "DefaultToEngaged").text(*of->second));
            const std::string when = open.text(row);
            if (on != (when.empty() ? !row.compact : isYes(when))) continue;
          }
          if (const long long by = slider.integer(row); by != 0) {
            const auto v = s.controls.find(by);
            if (v == s.controls.end() || column("ContinuousControl", "DefaultValue").integer(*v->second) == 0) continue;
          }
          Row x = row;
          put(a, x, compartment(source, a.integer(row)));
          put(b, x, compartment(source, b.integer(row)));
          for (const Column* f : {&valve, &open, &slider}) drop(*f, x);
          put(type, x, 1);
          w.rows("WindCompartmentLinkage").push_back(std::move(x));
        }
    }
  }

  // --- 5. combinations
  using Elements = std::vector<std::pair<int, bool>>;

  void combination(int sw, const std::string& name, int type, bool capture, int division, const Elements& elements) {
    const int id = nextCombination++;
    auto row = w.add("Combination");
    row("CombinationID", id)("Name", name)("CombinationTypeCode", type)("ActivatingSwitchID", sw)(
        "CanEngageControlledSwitches", true)("CanDisengageControlledSwitches", true)("AllowsCapture", capture);
    if (division != 0) row("DivisionID", division);
    static const NameId combo = nameId("CombinationID"), controlled = nameId("ControlledSwitchID"),
                        state = nameId("InitialStoredStateIsEngaged");
    const std::string number = std::to_string(id);
    for (const auto& [element, on] : elements)
      w.add("CombinationElement")(combo, number)(controlled, std::to_string(element))(state, on ? "Y" : "N");
    ++report.combinations;
  }

  void combinations() {
    Elements all;
    for (const Stop& s : c.stops) all.emplace_back(kStopSwitch + s.id, false);
    for (const int id : couplerIds) all.emplace_back(kCouplerSwitch + id, false);
    for (const int id : tremulantDivisions) all.emplace_back(kTremulantSwitch + id, false);
    const Pistons& p = c.pistons;
    for (int g = 1; g <= p.generals; ++g) {
      const std::string name = "General " + std::to_string(g);
      addSwitch(kGeneralSwitch + g, name, false);
      combination(kGeneralSwitch + g, name, 1, true, 0, all);
    }
    for (const Division& d : c.divisions) {
      Elements mine;
      for (const Stop* s : c.stopsOf(d.id)) mine.emplace_back(kStopSwitch + s->id, false);
      for (const int id : couplerIds)
        if (id / 1000 == d.id) mine.emplace_back(kCouplerSwitch + id, false);
      for (const int id : tremulantDivisions)
        if (id == d.id) mine.emplace_back(kTremulantSwitch + id, false);
      for (int n = 1; n <= p.divisionals; ++n) {
        const int sw = kDivisionalSwitch + d.id * 100 + n;
        const std::string name = d.name + " " + std::to_string(n);
        addSwitch(sw, name, false);
        combination(sw, name, 1, true, d.id, mine);
      }
    }
    if (p.cancel) {
      addSwitch(kCancelSwitch, "General cancel", false)("DefaultInputOutputSwitchAsgnCode", 900581);
      combination(kCancelSwitch, "General cancel", 6, false, 0, all);
    }
    if (p.set) addSwitch(kSetSwitch, "Set", false)("DefaultInputOutputSwitchAsgnCode", 12);
    if (p.sequencer) {
      addSwitch(kNextSwitch, "Next", false)("DefaultInputOutputSwitchAsgnCode", 900366);
      addSwitch(kPreviousSwitch, "Previous", false)("DefaultInputOutputSwitchAsgnCode", 900369);
    }
    if (p.tutti) {
      addSwitch(kTuttiSwitch, "Tutti", false);
      Elements tutti;
      for (const Stop& s : c.stops)
        tutti.emplace_back(kStopSwitch + s.id, s.family == "principal" || s.family == "mixture" || s.family == "reed");
      for (const Coupler& k : c.couplers())
        if (k.on) tutti.emplace_back(kCouplerSwitch + k.id(), k.kind == Coupler::Kind::Plain && k.shift == 0);
      combination(kTuttiSwitch, "Tutti", 1, true, 0, tutti);
    }
  }

  // --- 6. the page
  int imageSet(const ArtImage& a) {
    std::string key = std::to_string(a.package) + "|" + std::to_string(a.width) + "x" + std::to_string(a.height) + "+" + std::to_string(a.beyondX) + "+" +
                      std::to_string(a.beyondY);
    for (const std::string& f : a.files) key += "|" + f;
    int& id = imageSets[key];
    if (id != 0) return id;
    id = nextImageSet++;
    auto set = w.add("ImageSet");
    set("ImageSetID", id)("Name", "Set " + std::to_string(id))("InstallationPackageID", a.package);
    if (a.width > 0)
      set("ImageWidthPixels", a.width)("ImageHeightPixels", a.height)(
          "ClickableAreaLeftRelativeXPosPixels", a.beyondX)("ClickableAreaRightRelativeXPosPixels", a.width - a.beyondX)(
          "ClickableAreaTopRelativeYPosPixels", a.beyondY)("ClickableAreaBottomRelativeYPosPixels", a.height - a.beyondY);
    int index = 1;
    for (const std::string& f : a.files)
      w.add("ImageSetElement")("ImageSetID", id)("ImageIndexWithinSet", index++)("Name", f)("BitmapFilename", f);
    if (a.package == c.packageId) report.images += static_cast<int>(a.files.size());
    return id;
  }

  int instance(int set, int x, int y, int layerNumber, int tileRight = 0, int tileBottom = 0) {
    const int id = nextInstance++;
    auto i = w.add("ImageSetInstance");
    i("ImageSetInstanceID", id)("Name", "Instance " + std::to_string(id))("ImageSetID", set)("DefaultImageIndexWithinSet", 1)(
        "DisplayPageID", 1)("ScreenLayerNumber", layerNumber)("LeftXPosPixels", x)("TopYPosPixels", y);
    if (tileRight > 0) i("RightXPosPixelsIfTiling", tileRight)("BottomYPosPixelsIfTiling", tileBottom);
    return id;
  }

  void text(const std::string& s, int style, const Box& box, int attached) {
    if (s.empty()) return;
    auto t = w.add("TextInstance");
    t("TextInstanceID", nextText++)("Name", s)("TextStyleID", style)("Text", s)("DisplayPageID", 1)("XPosPixels", box.x)(
        "YPosPixels", box.y)("BoundingBoxWidthPixelsIfWordWrap", box.w)("BoundingBoxHeightPixelsIfWordWrap", box.h)(
        "AttachedToAnImageSetInstance", attached != 0);
    if (attached != 0) t("AttachedToImageSetInstanceID", attached)("PosRelativeToTopLeftOfImageSetInstance", true);
  }

  void style(int id, const char* name, int px, int weight, int red, int green, int blue) {
    w.add("TextStyle")("StyleID", id)("Name", name)("Face_WindowsName", "Times New Roman")("Font_SizePixels", px)(
        "Font_WeightCode", weight)("Colour_Red", red)("Colour_Green", green)("Colour_Blue", blue)("HorizontalAlignmentCode", 0)(
        "VerticalAlignmentCode", 0);
  }

  void show(int sw, int inst) {
    const auto it = switchRows.find(sw);
    if (it == switchRows.end()) return;
    Row& row = w.rows("Switch")[it->second];
    row.set(nameId("Clickable"), "Y");
    row.set(nameId("Disp_ImageSetInstanceID"), std::to_string(inst));
    row.set(nameId("Disp_ImageSetIndexEngaged"), "2");
    row.set(nameId("Disp_ImageSetIndexDisengaged"), "1");
  }

  void page() {
    using What = Control::What;
    report.layout = layOut(c, perspectives);
    const ConsoleLayout& l = report.layout;
    report.leftOut = l.leftOut;
    if (l.leftOut > 0)
      warn(std::to_string(l.leftOut) + " controls have no room on the page: a larger page or smaller controls take them");

    for (const Control& k : l.controls)
      if (k.what == What::Reversible) {
        const int coupler = kCouplerSwitch + Coupler{Coupler::Kind::Plain, 1, k.ref, 0, false, {}}.id();
        addSwitch(kReversibleSwitch + k.ref, c.division(k.ref)->name + " to pedal, reversible", false);
        link(kReversibleSwitch + k.ref, coupler, 3, 7);
        w.add("MasterpieceSwitchDisplay")("SwitchID", kReversibleSwitch + k.ref)("ShownSwitchID", coupler);
      }

    w.add("DisplayPage")("PageID", 1)("Name", c.name)("MasterpieceScreenWidth", l.width)("MasterpieceScreenHeight", l.height);
    art.begin(options.folder.empty() ? std::string() : options.folder + "/OrganInstallationPackages/" + six(c.packageId),
              c.packageId);
    const ArtImage behind = art.background(l);
    if (!behind.files.empty()) {
      instance(imageSet(behind), 0, 0, 1);
    } else {
      instance(imageSet({1, 0, 0, {"SeamlessWoodBkgnds - VGrain004.bmp"}}), 0, 0, 1, l.width, l.height);
      for (const Block& b : l.blocks)
        instance(imageSet({1, 0, 0, {"SeamlessWoodBkgnds - HGrain010.bmp"}}), b.box.x, b.box.y, 2, b.box.right(), b.box.bottom());
    }
    if (!art.lettered()) {
      style(1, "Division", 15, 3, 240, 230, 205);
      style(2, "Stop", 11, 2, 40, 20, 10);
      style(3, "Piston", 12, 2, 20, 20, 20);
      style(4, "Shoe", 11, 2, 240, 230, 205);
      for (const Block& b : l.blocks) text(b.title, 1, {b.box.x, b.box.y + 2, b.box.w, b.titleHeight}, 0);
    }

    for (const Control& k : l.controls) {
      const ArtImage a = art.control(k);
      if (a.files.empty()) continue;
      const int set = imageSet(a);
      const int inst = instance(set, k.box.x - a.beyondX, k.box.y - a.beyondY, 5);
      if (k.what == What::Shoe) {
        shoe(k, set, inst, static_cast<int>(a.files.size()));
        if (!art.lettered()) text(k.label, 4, {4 - 4, 20, k.box.w, 24}, inst);
        continue;
      }
      show(switchOf(k), inst);
      if (!art.lettered())
        text(k.footage.empty() ? k.label : k.label + " " + k.footage, k.style == "stock-piston" ? 3 : 2,
             {4, 4, k.box.w - 8, k.box.h - 8}, inst);
    }
    for (const ConsoleKey& k : l.keys) {
      const int sw = kKeySwitch + k.division * 200 + k.note;
      addSwitch(sw, c.division(k.division)->name + " key " + std::to_string(k.note), false);
      w.add("KeyboardKey")("KeyboardID", k.division)("SwitchID", sw)("NormalMIDINoteNumber", k.note);
      const ArtImage a = art.key(k);
      // Sharps over the naturals they overlap.
      if (!a.files.empty()) show(sw, instance(imageSet(a), k.box.x, k.box.y, k.shape == "Sharp" ? 4 : 3));
    }
    std::string why;
    if (!art.finish(why)) error("the console images: " + why);
  }

  static int switchOf(const Control& k) {
    using What = Control::What;
    switch (k.what) {
      case What::Stop: return kStopSwitch + k.ref;
      case What::Coupler: return kCouplerSwitch + k.ref;
      case What::Tremulant: return kTremulantSwitch + k.ref;
      case What::General: return kGeneralSwitch + k.ref;
      case What::Divisional: return kDivisionalSwitch + k.division * 100 + k.ref;
      case What::Cancel: return kCancelSwitch;
      case What::Set: return kSetSwitch;
      case What::Previous: return kPreviousSwitch;
      case What::Next: return kNextSwitch;
      case What::Reversible: return kReversibleSwitch + k.ref;
      case What::Tutti: return kTuttiSwitch;
      case What::Shoe: break;
    }
    return 0;
  }

  void shoe(const Control& k, int set, int inst, int stages) {
    const int control = kShoeControl + k.ref;
    const bool crescendo = k.ref == kCrescendoShoe;
    // A microphone's level comes back with the organ; a swell shoe is where
    // the foot is.
    w.add("ContinuousControl")("ControlID", control)("Name", k.label)("AccessibleForInput", true)(
        "DefaultValue", crescendo ? 0 : 127)("RememberStateFromLastLoad", k.ref >= kPerspectiveShoe)("Clickable", true)(
        "ClickingHigherIncreasesValue", true)("ImageSetInstanceID", inst);
    if (stagesWritten.insert(set).second)
      for (int f = 1; f <= stages; ++f)
        w.add("ContinuousControlImageSetStage")("ImageSetID", set)("HighestContinuousControlValue", f * 128 / stages - 1)(
            "ImageSetIndex", f);
    if (k.ref < kCrescendoShoe) enclosure(k.ref, k.label);
    if (crescendo) crescendoSteps(control);
  }

  void enclosure(int id, const std::string& name) {
    w.add("Enclosure")("EnclosureID", id)("Name", name)("ShutterPositionContinuousControlID", kShoeControl + id);
  }

  // Soft to loud: strings and flutes, principals, upper work, mixtures,
  // reeds. Each step draws one stop and, going back, puts it away.
  void crescendoSteps(int control) {
    std::vector<const Stop*> order;
    for (const Stop& s : c.stops) order.push_back(&s);
    const auto weight = [](const Stop* s) {
      const double f = feet(s->footage);
      const double high = f > 0 ? std::max(0.0, std::log2(8.0 / f)) : 2.0;
      const std::string& family = s->family;
      return high + (family == "string"      ? 0.0
                     : family == "flute"     ? 0.5
                     : family == "principal" ? 2.0
                     : family == "mixture"   ? 5.0
                     : family == "reed"      ? 5.5
                                             : 1.5);
    };
    std::stable_sort(order.begin(), order.end(), [&](const Stop* a, const Stop* b) { return weight(a) < weight(b); });
    for (size_t i = 0; i < order.size(); ++i)
      w.add("ContinuousControlStageSwitch")("ContinuousControlID", control)(
          "ContinuousControlValue", 4 + static_cast<int>(i * 120 / order.size()))("ControlledSwitchID", kStopSwitch + order[i]->id)(
          "EngageWhenValueIncreasing", true)("EngageWhenValueDecreasing", false)("DisengageWhenValueIncreasing", false)(
          "DisengageWhenValueDecreasing", true);
  }

  // A shoe the page had no room for still has its box: every enclosure and
  // slider the pipes name is in the definition.
  void undrawn() {
    std::set<long long> controlsMade, boxes, wanted;
    const Column controlId = column("ContinuousControl", "ControlID"), boxId = column("Enclosure", "EnclosureID"),
                 pipeBox = column("EnclosurePipe", "EnclosureID");
    for (const Row& r : w.rows("ContinuousControl")) controlsMade.insert(controlId.integer(r));
    for (const Row& r : w.rows("Enclosure")) boxes.insert(boxId.integer(r));
    for (const Row& r : w.rows("EnclosurePipe")) wanted.insert(pipeBox.integer(r));
    const auto control = [&](int id, const std::string& name) {
      if (controlsMade.insert(id).second)
        w.add("ContinuousControl")("ControlID", id)("Name", name)("AccessibleForInput", true)("DefaultValue", 127)(
            "Clickable", false);
    };
    for (const long long id : wanted) {
      if (boxes.count(id) != 0) continue;
      const Division* d = c.division(static_cast<int>(id));
      const std::string name = d != nullptr ? d->name : "General";
      control(kShoeControl + static_cast<int>(id), name);
      enclosure(static_cast<int>(id), name);
    }
    for (size_t i = 0; i < perspectives.size(); ++i)
      control(kShoeControl + kPerspectiveShoe + static_cast<int>(i), perspectives[i].name);
  }

  // --- 7. packages
  void packages() {
    for (const auto& [id, n] : missing)
      if (n > 0) warn(sources.at(id).organ->name + ": " + std::to_string(n) + " of its " + std::to_string(wanted[id]) + " sample files are not on the disk: their pipes are silent");
    for (const auto& [id, p] : used) {
      w.add("RequiredInstallationPackage")("InstallationPackageID", id)("Name", p.name.empty() ? "Package " + six(id) : p.name);
      report.packages.push_back(p);
    }
    if (silentLoop && !options.folder.empty() &&
        !writeSilentLoop(mp::pathOf(options.folder) / "OrganInstallationPackages" / six(c.packageId) / "BlankLoop.wav"))
      error("cannot write the silent loop");
    if (report.images > 0 || silentLoop)
      w.add("RequiredInstallationPackage")("InstallationPackageID", c.packageId)("Name", c.name + ": console");
  }
};

void selfTest(const std::string& xml, const std::string& name, const CompileOptions& options, CompileReport& report) {
  mp::OdfLoader loader;
  mp::OdfLoader::Options o;
  mp::OrganModel model;
  mp::OdfDiagnostics d;
  (void)options;
  const auto back = [](const std::string& s) { return "reading it back: " + s; };
  const bool read = loader.loadFromXmlString(xml, name, o, model, d);
  for (const std::string& e : d.errors) report.errors.push_back(back(e));
  if (!read) {
    if (d.errors.empty()) report.errors.push_back(back("the loader refused it"));
    return;
  }
  for (const std::string& e : d.warnings) report.warnings.push_back(back(e));
  if (!d.danglingIds.empty())
    report.errors.push_back(back(std::to_string(d.danglingIds.size()) + " rows point at nothing, the first at " +
                                 std::to_string(d.danglingIds.front())));
  if (!d.switchLinkageDangling.empty()) report.errors.push_back(back("a switch link points at no switch"));
  int pipes = 0;
  for (const auto& [id, r] : model.ranks) pipes += static_cast<int>(r.pipes.size());
  if (static_cast<int>(model.ranks.size()) != report.ranks || pipes != report.pipes)
    report.errors.push_back(back(std::to_string(model.ranks.size()) + " ranks and " + std::to_string(pipes) + " pipes, written " +
                                 std::to_string(report.ranks) + " and " + std::to_string(report.pipes)));
}

bool writeText(const fs::path& to, const std::string& text) {
  std::ofstream f(to, std::ios::binary | std::ios::trunc);
  f.write(text.data(), static_cast<std::streamsize>(text.size()));
  f.flush();
  return static_cast<bool>(f);
}

// The edition of a set that holds the most of the samples asked for.
void chooseEdition(CompileReport::Package& p, const std::vector<std::string>& files, const CompileOptions& options, CompileReport& report) {
  size_t most = 0;
  for (const std::string& path : p.editions) {
    mp::OrganArchive archive;
    std::string error;
    if (!listArchive(path, options.cache.empty() ? defaultCache() : options.cache, archive, error)) continue;
    const std::string folder = "OrganInstallationPackages/" + six(p.id) + "/";
    const size_t there = static_cast<size_t>(std::count_if(files.begin(), files.end(), [&](const std::string& f) { return archive.find(folder + f) != nullptr; }));
    if (there <= most) continue;
    most = there;
    p.archive = path;
    if (there == files.size()) return;
  }
  report.warnings.push_back("package " + six(p.id) + (p.name.empty() ? "" : ", " + p.name) + ": " + std::to_string(files.size() - most) + " of " +
                            std::to_string(files.size()) + " samples are in none of its archives");
}

}  // namespace

std::string safeFileName(const std::string& name) {
  std::string out;
  for (const char ch : name) {
    const auto u = static_cast<unsigned char>(ch);
    out += u < 0x20 || std::string_view("<>:\"/\\|?*").find(ch) != std::string_view::npos ? '_' : ch;
  }
  while (!out.empty() && (out.back() == '.' || out.back() == ' ')) out.pop_back();
  return out.empty() ? "Composite" : out;
}

bool compile(Composite& c, const SourceShelf& shelf, ConsoleArt& art, const CompileOptions& options, HwDocument& out,
             CompileReport& report) {
  report = {};
  out = HwDocument{};
  out.rootAttributes = {{"FileFormat", "Organ"}, {"FileFormatVersion", "7.00"}};
  if (c.packageId < 800000 || c.packageId > 899999) c.packageId = privatePackageId(c.name);
  std::error_code ec;
  const fs::path root = mp::pathOf(options.folder);
  if (!options.folder.empty()) {
    fs::create_directories(root / "OrganDefinitions", ec);
    if (ec) {
      report.errors.push_back("cannot make " + options.folder + ": " + ec.message());
      return false;
    }
  }
  if (!Job(c, shelf, art, options, out, report).run()) return false;

  const std::string xml = out.toText();
  if (options.selfTest) selfTest(xml, c.name, options, report);
  if (!report.errors.empty()) return false;
  if (!options.folder.empty()) {
    const fs::path file = root / "OrganDefinitions" / mp::pathOf(safeFileName(c.name) + ".Organ_Hauptwerk_xml");
    if (!writeText(file, xml)) {
      report.errors.push_back("cannot write " + mp::utf8Of(file));
      return false;
    }
    report.definition = mp::utf8Of(file);
    // Where the samples are, in the files the player keeps its own answers
    // in, so the first load asks for nothing.
    std::map<long long, std::vector<std::string>> several;
    for (const auto& p : report.packages)
      if (p.folder.empty() && p.editions.size() > 1) several[p.id];
    if (!several.empty()) {
      static const Column package = column("Sample", "InstallationPackageID"), name = column("Sample", "SampleFilename");
      if (const Table* samples = out.table("Sample"); samples != nullptr)
        for (const Row& x : samples->rows)
          if (const auto it = several.find(package.integer(x)); it != several.end()) it->second.push_back(name.text(x));
      for (auto& p : report.packages)
        if (const auto it = several.find(p.id); it != several.end()) chooseEdition(p, it->second, options, report);
    }
    if (options.atHand) {
      std::map<std::string, std::vector<std::pair<long long, std::string>>> wanted;
      std::map<long long, std::string> in;
      for (const auto& p : report.packages)
        if (p.folder.empty() && !p.archive.empty()) in[p.id] = p.archive;
      static const Column package = column("Sample", "InstallationPackageID"), name = column("Sample", "SampleFilename");
      if (const Table* samples = in.empty() ? nullptr : out.table("Sample"); samples != nullptr)
        for (const Row& x : samples->rows)
          if (const auto it = in.find(package.integer(x)); it != in.end()) wanted[it->second].push_back({it->first, name.text(x)});
      for (const auto& [archive, files] : wanted)
        if (const std::string folder = options.atHand(archive, files); !folder.empty())
          for (auto& p : report.packages)
            if (p.archive == archive && p.folder.empty()) p.folder = folder;
    }
    std::string folders, archives;
    for (const auto& p : report.packages) {
      if (!p.folder.empty())
        folders += std::to_string(p.id) + "\t" + mp::utf8Of(fs::absolute(mp::pathOf(p.folder), ec).make_preferred()) + "\n";
      else if (!p.archive.empty() && archives.find(p.archive + "\n") == std::string::npos)
        archives += p.archive + "\n";
    }
    if (!folders.empty()) writeText(root / "package-folders.txt", folders);
    if (!archives.empty()) writeText(root / "joined-packages.txt", archives);
    std::string outputs;
    for (const auto& [rank, pair] : report.outputs) outputs += std::to_string(rank) + "\t" + std::to_string(pair) + "\n";
    if (!outputs.empty()) writeText(root / kOutputsFile, outputs);
    else fs::remove(root / kOutputsFile, ec);
  }
  report.ok = true;
  return true;
}

std::string CompileReport::text() const {
  std::ostringstream o;
  o << (ok ? "compiled" : "not compiled") << "\n";
  if (!definition.empty()) o << "definition  " << definition << "\n";
  o << "divisions " << divisions << ", stops " << stops << ", couplers " << couplers << ", combinations " << combinations << "\n";
  o << "ranks " << ranks << ", pipes " << pipes << ", samples " << samples << "\n";
  if (sampleBytes > 0) {
    char b[80];
    std::snprintf(b, sizeof b, "sample files %.2f GB on disk\n", static_cast<double>(sampleBytes) / 1e9);
    o << b;
  }
  o << "console " << layout.width << " x " << layout.height << ", stops " << layout.style << " " << layout.stopWidth << " x "
    << layout.stopHeight << ", couplers " << layout.couplerWidth << " x " << layout.couplerHeight << ", pistons "
    << layout.pistonSize << ", keys " << layout.naturalWidth << " x " << layout.naturalHeight;
  if (leftOut > 0) o << ", " << leftOut << " controls left out";
  o << "\n";
  for (const Package& p : packages)
    o << "package " << six(p.id) << "  " << p.samples << " samples  "
      << (!p.folder.empty() ? p.folder : !p.archive.empty() ? p.archive : std::string("not found")) << "  " << p.name << "\n";
  for (const std::string& e : errors) o << "error: " << e << "\n";
  for (const std::string& e : warnings) o << "warning: " << e << "\n";
  return o.str();
}

}  // namespace composite
