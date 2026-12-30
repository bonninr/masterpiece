// The composite: names, operations, its file, the console's layout; and the
// definition compiled from real organs, read back with Masterpiece's loader
// and compared pipe by pipe with the sources.
#include "../../src/mp_composite/compile/Recorded.h"
#include "../../src/mp_control/EventNetwork.h"
#include "CompositeChecks.h"

#include "../../src/mp_composite/blend/Choose.h"
#include "../../src/mp_composite/blend/Measure.h"
#include "../../src/mp_composite/blend/Tuning.h"
#include "../../src/mp_composite/compile/Bench.h"

#include "../../src/mp_composite/compile/Compiler.h"
#include "../../src/mp_composite/compile/Shelf.h"

#include "../../src/mp_core/OdfLoader.h"
#include "../../src/mp_core/Temperament.h"
#include "../../src/mp_sampler/VoiceEngine.h"
#include "../../src/mp_core/Utf8Path.h"

#include <juce_core/juce_core.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;
using compositechecks::check;
using namespace composite;

namespace {

// Two manuals and a pedal: `stops` stops of 61 pipes, one rank each, on
// package 1704, every third of them enclosed.
SourceOrgan madeOrgan(int stops, const std::string& name, double pitch = 0.0, double recordedAt = 0.0, const mp::Temperament* in = nullptr) {
  SourceOrgan o;
  o.path = "made/" + name + "/OrganDefinitions/" + name + ".Organ_Hauptwerk_xml";
  o.format = "Hauptwerk";
  std::string x = "<Hauptwerk FileFormat=\"Organ\" FileFormatVersion=\"4.00\">";
  const auto table = [&x](const std::string& type, const std::string& rows) {
    x += "<ObjectList ObjectType=\"" + type + "\">" + rows + "</ObjectList>";
  };
  const auto row = [](const std::string& type, const std::vector<std::pair<std::string, std::string>>& fields) {
    std::string r = "<" + type + ">";
    for (const auto& [k, v] : fields) r += "<" + k + ">" + v + "</" + k + ">";
    return r + "</" + type + ">";
  };
  const auto n = [](int v) { return std::to_string(v); };
  table("_General", row("_General", {{"Identification_UniqueOrganID", "800200"}, {"Identification_Name", name},
                                 {"AudioEngine_BasePitchHz", pitch > 0 ? std::to_string(pitch) : std::string()}}));
  std::string div, key, stop, stopRank, rank, pipe, layer, attack, release, sample, boxPipe;
  for (int d = 1; d <= 3; ++d) {
    div += row("Division", {{"DivisionID", n(d)}, {"Name", d == 1 ? "Pedal" : d == 2 ? "Great" : "Swell"}});
    key += row("Keyboard", {{"KeyboardID", n(d)}, {"Name", d == 1 ? "Pedal" : d == 2 ? "Great" : "Swell"},
                            {"Hint_PrimaryAssociatedDivisionID", n(d)}, {"DefaultInputOutputKeyboardAsgnCode", n(d)},
                            {"KeyGen_NumberOfKeys", d == 1 ? "32" : "61"}, {"KeyGen_MIDINoteNumberOfFirstKey", "36"}});
  }
  const char* names[] = {"Principal 8", "Flute 4", "Trompete 8", "Mixtur IV", "Gamba 8", "Subbass 16", "Octave 2", "Nasard 2 2/3"};
  const int harmonics[] = {8, 16, 8, 8, 8, 4, 32, 24};
  int id = 0;
  for (int s = 1; s <= stops; ++s) {
    stop += row("Stop", {{"StopID", n(s)}, {"Name", names[s % 8]}, {"DivisionID", n(1 + s % 3)}});
    stopRank += row("StopRank", {{"StopID", n(s)}, {"RankID", n(s)}, {"MIDINoteNumOfFirstMappedDivisionInputNode", "36"},
                                 {"NumberOfMappedDivisionInputNodes", s % 3 == 0 ? "32" : "61"}});
    rank += row("Rank", {{"RankID", n(s)}, {"Name", names[s % 8]}});
    for (int k = 0; k < 61; ++k) {
      ++id;
      pipe += row("Pipe_SoundEngine01", {{"PipeID", n(id)}, {"RankID", n(s)}, {"NormalMIDINoteNumber", n(36 + k)},
                                         {"Pitch_Tempered_RankBasePitch64ftHarmonicNum", n(harmonics[s % 8])},
                                         {"Pitch_OriginalOrgan_PitchHz", recordedAt > 0 ? std::to_string(mp::pipeTargetHz(36 + k, harmonics[s % 8], recordedAt, in != nullptr ? -in->centsOffset12[9] : 0.0, in != nullptr ? *in : mp::Temperament{})) : std::string()}});
      layer += row("Pipe_SoundEngine01_Layer", {{"LayerID", n(id)}, {"PipeID", n(id)}, {"AmpLvl_LevelAdjustDecibels", "-2"}});
      attack += row("Pipe_SoundEngine01_AttackSample", {{"UniqueID", n(id)}, {"LayerID", n(id)}, {"SampleID", n(id)}});
      release += row("Pipe_SoundEngine01_ReleaseSample", {{"UniqueID", n(id)}, {"LayerID", n(id)}, {"SampleID", n(id)},
                                                          {"ReleaseSelCriteria_PreferThisRelForAttackID", n(id)}});
      sample += row("Sample", {{"SampleID", n(id)}, {"InstallationPackageID", "1704"},
                               {"SampleFilename", "r" + n(s) + "/" + n(36 + k) + ".wav"}});
      if (s % 3 == 2) boxPipe += row("EnclosurePipe", {{"EnclosureID", "1"}, {"PipeID", n(id)}, {"FiltParamWhenClsd_OverallAttnDb", "9"}});
    }
  }
  table("Division", div);
  table("Keyboard", key);
  table("Stop", stop);
  table("StopRank", stopRank);
  table("Rank", rank);
  table("Pipe_SoundEngine01", pipe);
  table("Pipe_SoundEngine01_Layer", layer);
  table("Pipe_SoundEngine01_AttackSample", attack);
  table("Pipe_SoundEngine01_ReleaseSample", release);
  table("Sample", sample);
  table("EnclosurePipe", boxPipe);
  x += "</Hauptwerk>";
  std::string error;
  check(HwDocument::readText(x, o.doc, error), "the made organ reads: " + error);
  o.catalogue();
  return o;
}

void naming() {
  const std::pair<const char*, const char*> families[] = {
      {"Principal 8", "principal"}, {"Montre 8'", "principal"}, {"Prestant 4", "principal"}, {"Gedackt 8", "flute"},
      {"Flûte harmonique 8", "flute"}, {"Bourdon 16", "flute"}, {"Viola da Gamba 8", "string"}, {"Voix céleste 8", "string"},
      {"Trompette 8", "reed"}, {"Voce umana 8", "principal"}, {"Vox humana 8", "reed"}, {"Posaune 16", "reed"}, {"Mixtur 4 fach", "mixture"}, {"Fourniture V", "mixture"}};
  for (const auto& [name, family] : families)
    check(familyOf(name) == family, std::string(name) + " is a " + family + ": " + familyOf(name));
  const std::pair<const char*, const char*> feetOf[] = {
      {"Principal 8'", "8"}, {"Nasard 2 2/3", "2 2/3"}, {"Subbass 16 ft", "16"}, {"Tierce 1 3/5'", "1 3/5"}};
  for (const auto& [name, f] : feetOf) check(footageIn(name) == f, std::string(name) + " says " + f + ": " + footageIn(name));
  check(nameWithoutFootage("Principal 8'") == "Principal", "a name without its footage: " + nameWithoutFootage("Principal 8'"));
  check(std::abs(feet("2 2/3") - 2.6667) < 0.001, "2 2/3 in feet");
  const std::pair<const char*, const char*> spoken[] = {
      {"01. P  Soubasse 16 (front)", "Soubasse 16"},      {"Rear: GO: Bombarde 16", "Bombarde 16"},
      {"Front B (diffuse): 1 octave 4", "Octave 4"},      {"051. HO GO  Montre 16' (front)", "Montre 16'"},
      {"Rear: Rec: Trompette 8 (R component)", "Trompette 8"}, {"P Subbass 16'", "Subbass 16'"},
      {"137. I  Oktave 4 (front) UNUSED", "Oktave 4"},    {"Montre 8", "Montre 8"}};
  for (const auto& [name, says] : spoken) check(speakingRankName(name) == says, std::string(name) + " is " + says + ": " + speakingRankName(name));
  const std::pair<const char*, const char*> lettered[] = {
      {"2107_Fagot 32'", "Fagot 32'"},   {"GO  Principale 8'", "Principale 8'"}, {"PED  Posaun 16'", "Posaun 16'"},
      {"P  Subbas 16'", "Subbas 16'"},   {"Rec. Flute harmon.", "Flute harmon."}, {"GO. Bourdon de 8", "Bourdon de 8"},
      {"R  Viole de gambe 8", "Viole de gambe 8"}, {"Sw. Cornopean 8", "Cornopean 8"}, {"G. Octave 4", "Octave 4"},
      {"2230_Echo Trompete 8'", "Echo Trompete 8'"}, {"Principal 8'", "Principal 8'"}, {"8' Flute", "8' Flute"}};
  for (const auto& [name, says] : lettered) check(stopLabel(name) == says, std::string(name) + " is lettered " + says + ": " + stopLabel(name));
  std::string rest;
  check(isPlaceName("II-7") && isPlaceName("P-1") && isPlaceName("402") && isPlaceName("IV-14 (Plein Jeu)", &rest) && rest == "Plein Jeu",
        "names that say only a place");
  check(!isPlaceName("Principal 8") && !isPlaceName("Mixtur IV") && !isPlaceName("P. Octave 4") && !isPlaceName("Vox"), "names that say a stop");
  const int id = privatePackageId("My composite");
  check(id >= 800000 && id <= 899999 && id == privatePackageId("My composite"), "a private package from the name");
  check(safeFileName("A/B: C?. ") == "A_B_ C_", "a file name every system takes: " + safeFileName("A/B: C?. "));
}

void operations(const SourceShelf& shelf) {
  Composite c = Composite::make("Ünited & two", 1);
  const int a = c.addSource(*shelf.at(1)), b = c.addSource(*shelf.at(2));
  check(a == 1 && b == 2 && c.addSource(*shelf.at(1)) == 1, "a source joins once");
  const auto made = c.addOrgan(shelf, a);
  check(made.size() == 24 && c.manuals() == 2, "an organ joins with its 24 stops and brings a second manual: " +
                                                   std::to_string(made.size()) + ", " + std::to_string(c.manuals()));
  History history;
  history.remember(c);
  std::string error;
  const int one = c.addStop(shelf, b, 2, 3, error);
  check(one != 0 && c.stop(one)->division == 3 && c.stop(one)->ranks.front().source == 2, "a stop of another organ: " + error);
  const int octave = c.deriveStop(shelf, one, 12, "Super", error);
  check(octave != 0 && c.stop(octave)->ranks.front().ranges.front().shift == 12, "the same stop an octave up: " + error);
  const int mixture = c.addMixture(shelf, b, 1, 2, "Mixtur II", {{36, {12, 19}}, {60, {7, 12}}}, error);
  check(mixture != 0 && !c.stop(mixture)->ranks.empty(), "a mixture from one rank: " + error);
  if (mixture != 0) {
    // One rank sounding two pitches at once is two uses of it.
    int low = 0, high = 0;
    for (const RankUse& u : c.stop(mixture)->ranks)
      for (const NoteRange& r : u.ranges)
        for (int n = 0; n < r.notes; ++n) {
          if (r.first + n == 40) ++low;
          if (r.first + n == 90) ++high;
          check(r.first + n + r.shift <= 96, "a pitch past the last pipe falls back");
        }
    check(low == 2 && high == 2, "each key sounds two pipes: " + std::to_string(low) + " and " + std::to_string(high));
  }
  Composite back;
  const std::string text = c.toText();
  check(Composite::fromText(text, back, error) && back.toText() == text, "the composite's file reads back the same: " + error);
  check(back.name == "Ünited & two" && back.stops.size() == c.stops.size(), "its name and stops");
  check(history.undo(c) && c.stops.size() == 24 && history.redo(c) && c.stops.size() == 27, "a step back and forward");
  check(c.removeSource(b) && c.stops.size() == 24, "a source leaves with its stops");

  Composite six = Composite::make("Six", 6);
  check(six.manuals() == 6 && six.addManual() == 0, "six manuals and no seventh");
  const auto all = six.couplers();
  std::set<int> ids;
  for (const Coupler& k : all) ids.insert(k.id());
  check(ids.size() == all.size(), "every coupler has its own number");
  six.tick(CouplerGroup::All4, false);
  six.tick(CouplerGroup::All16, true);
  int fours = 0, sixteens = 0;
  for (const Coupler& k : six.couplers()) {
    if (k.kind == Coupler::Kind::Plain && k.shift == 12 && k.on) ++fours;
    if (k.kind == Coupler::Kind::Plain && k.shift == -12 && k.on) ++sixteens;
  }
  check(fours == 0 && sixteens > 0, "a group of couplers ticked at once");
  check(six.removeManual(7) && six.manuals() == 5 && !six.removeManual(3), "the last manual can go, another cannot");
}

void layoutChecks(const ConsoleLayout& l, const std::string& label) {
  const Box pageBox{0, 0, l.width, l.height};
  int outside = 0, over = 0, keysOutside = 0;
  for (size_t i = 0; i < l.controls.size(); ++i) {
    if (!l.controls[i].box.inside(pageBox)) ++outside;
    for (size_t j = i + 1; j < l.controls.size(); ++j)
      if (l.controls[i].box.overlaps(l.controls[j].box)) ++over;
    for (const ConsoleKey& k : l.keys)
      if (l.controls[i].box.overlaps(k.box)) {
        ++over;
        break;
      }
  }
  for (const ConsoleKey& k : l.keys)
    if (!k.box.inside(pageBox)) ++keysOutside;
  check(outside == 0 && keysOutside == 0, label + ": everything on the page (" + std::to_string(outside) + " controls, " +
                                              std::to_string(keysOutside) + " keys out)");
  check(over == 0, label + ": nothing over anything else (" + std::to_string(over) + ")");
}

void layouts() {
  const std::pair<int, int> pages[] = {{1280, 720}, {1366, 768}, {1920, 1080}, {3840, 2160}};
  for (const int stops : {20, 60, 120, 250}) {
    SourceShelf shelf{{1, std::make_shared<SourceOrgan>(madeOrgan(stops, "Of " + std::to_string(stops)))}};
    for (const int manuals : {2, 5}) {
      Composite c = Composite::make("Page", manuals);
      c.addSource(*shelf.at(1));
      c.addOrgan(shelf, 1);
      if (manuals == 5)
        for (Stop& s : c.stops) s.division = 1 + s.id % 6;
      for (const auto& [w, h] : pages)
        for (const char* style : {"tab", "ivory", "ringed", "round", "stock"}) {
          c.console.width = w;
          c.console.height = h;
          c.console.style = style;
          c.console.couplers = std::string(style) == "tab" ? "tablet" : style;
          const ConsoleLayout l = layOut(c);
          const std::string label = std::to_string(stops) + " stops, " + std::to_string(manuals) + " manuals, " +
                                    std::to_string(w) + "x" + std::to_string(h) + ", " + style;
          layoutChecks(l, label);
          // The middle has the keyboards; the pedal and the main manual are at
          // the left of it, the others at the right, couplers with their own.
          int first = l.width, last = 0, wrong = 0, matrix = 0;
          for (const ConsoleKey& k : l.keys) first = std::min(first, k.box.x), last = std::max(last, k.box.right());
          for (const Control& k : l.controls) {
            if (k.what == Control::What::General || k.what == Control::What::Set) ++matrix;
            if (k.what != Control::What::Stop && k.what != Control::What::Coupler) continue;
            const bool left = k.division <= 2 && (manuals == 5 || k.division == 1 || c.stopsOf(3).size() > 0 || c.stopsOf(1).empty());
            if (left ? k.box.right() > first : k.box.x < last) ++wrong;
          }
          check(first < last && std::abs(first + last - l.width) <= 40, label + ": the keyboards in the middle");
          check(wrong == 0, label + ": each division in its jamb (" + std::to_string(wrong) + " not)");
          check(matrix == 0, label + ": the generals are left to the player's own window");
          std::cout << "  " << label << ": stops " << l.stopWidth << "x" << l.stopHeight << ", couplers " << l.couplerWidth << "x"
                    << l.couplerHeight << ", pistons " << l.pistonSize << ", keys " << l.naturalWidth << "x" << l.naturalHeight
                    << ", left out " << l.leftOut << "\n";
          // Tabs shrink to fit a large composite on an ordinary screen.
          if (std::string(style) == "tab" && w >= 1920) check(l.leftOut == 0, label + ": all of it fits");
          // Round knobs shrink further: 250 stops on the smallest page.
          if (std::string(style) == "round") check(l.leftOut == 0 && (w < 1920 || l.stopWidth >= 36), label + ": all of it fits");
          if (std::string(style) == "round") {
            Composite with = c;
            with.pistons.drawn = true;
            const ConsoleLayout m = layOut(with);
            layoutChecks(m, label + ", generals drawn");
            check(std::count_if(m.controls.begin(), m.controls.end(), [](const Control& k) { return k.what == Control::What::General; }) == 40,
                  label + ": 40 generals when ticked");
          }
          if (std::string(style) == "round" && w == 1920) {
            const std::string best = fittingStyle(c);
            check(stops == 250 ? best == "round" : stops > 20 || best != "round", label + ": the style for so many stops (" + best + ")");
          }
        }
    }
  }
}

mp::OrganModel loaded(const std::string& xml, const std::string& label) {
  mp::OdfLoader loader;
  mp::OdfLoader::Options o;
  mp::OrganModel m;
  mp::OdfDiagnostics d;
  check(loader.loadFromXmlString(xml, label, o, m, d), label + ": Masterpiece reads it");
  return m;
}

// Every pipe of the composite against the pipe it came from.
void compare(const Composite& c, const SourceShelf& shelf, const HwDocument& out, const std::string& label) {
  const mp::OrganModel m = loaded(out.toText(), label);
  std::map<int, mp::OrganModel> models;
  std::map<int, std::map<long long, std::vector<long long>>> rowsOf;  // source, rank: pipes in order
  std::map<int, std::unordered_map<long long, const mp::Pipe*>> pipesOf;
  std::map<int, const SourceOrgan*> used;
  for (const Stop& s : c.stops)
    for (const RankUse& u : s.ranks) used[u.source] = shelf.at(u.source).get();
  const Tuner tuner(c, used);
  check(std::abs(m.basePitchHz - tuner.pitchHz()) < 0.001, label + ": its own A");
  std::map<int, std::set<long long>> untuned;
  for (const auto& [id, organ] : used)
    for (const Row& r : organ->doc.table("Pipe_SoundEngine01")->rows)
      if (column("Pipe_SoundEngine01", "Pitch_Tempered_BaseTuningSchemeCode").integer(r, 1) == 4)
        untuned[id].insert(column("Pipe_SoundEngine01", "PipeID").integer(r));
  for (const auto& [id, organ] : shelf) {
    models[id] = loaded(organ->doc.toText(), organ->name);
    for (const auto& [rankId, rank] : models[id].ranks)
      for (const mp::Pipe& p : rank.pipes) pipesOf[id][p.pipeId] = &p;
    const Column pipe = column("Pipe_SoundEngine01", "PipeID"), of = column("Pipe_SoundEngine01", "RankID");
    for (const Row& r : organ->doc.table("Pipe_SoundEngine01")->rows) rowsOf[id][of.integer(r)].push_back(pipe.integer(r));
  }
  std::map<int, std::pair<int, long long>> rankSource;
  std::map<int, std::pair<double, double>> trims;
  for (const auto& [key, id] : c.rankIds) {
    int source = 0;
    long long rank = 0;
    double db = 0, cents = 0;
    std::sscanf(key.c_str(), "%d/%lld/%lf/%lf", &source, &rank, &db, &cents);
    rankSource[id] = {source, rank};
    trims[id] = {db, cents};
  }
  int pipes = 0, wrongFiles = 0, wrongLevel = 0, wrongTuning = 0, wrongReleases = 0, lost = 0;
  const auto file = [](const mp::SampleRef& s) {
    std::string rest = s.fileName;
    long long pack = static_cast<long long>(s.installationPackageId);
    if (pack == 0)
      if (const long long named = packageInPath(rest, &rest); named != 0) pack = named;
    std::replace(rest.begin(), rest.end(), '\\', '/');
    // The silent loop, which a composite brings itself.
    if (rest.size() >= 13 && rest.substr(rest.size() - 13) == "BlankLoop.wav") return std::string("silence");
    // A set without a package: its path is as seen from elsewhere.
    if (pack == 0) rest = rest.substr(rest.find_last_of('/') + 1);
    return std::to_string(pack) + "|" + rest;
  };
  for (const auto& [rankId, rank] : m.ranks) {
    const auto [source, sourceRank] = rankSource[static_cast<int>(rankId)];
    const auto [db, cents] = trims[static_cast<int>(rankId)];
    for (const mp::Pipe& p : rank.pipes) {
      ++pipes;
      const long long ordinal = static_cast<long long>(p.pipeId) % 10000;
      const auto& order = rowsOf[source][sourceRank];
      const mp::Pipe* from = ordinal >= 1 && ordinal <= static_cast<long long>(order.size())
                                 ? pipesOf[source][order[static_cast<size_t>(ordinal - 1)]]
                                 : nullptr;
      if (from == nullptr || p.layers.empty() || from->layers.size() < p.layers.size() || from->midiNote != p.midiNote) {
        ++lost;
        continue;
      }
      const SourceRank& k = *shelf.at(source)->rank(sourceRank);
      const double own = k.noise || untuned[source].count(from->pipeId) != 0
                             ? from->baseTuningDeviationCents
                             : tuner.cents(source, {from->midiNote, static_cast<double>(from->basePitch64ftHarmonicNum),
                                                    from->baseTuningDeviationCents, from->originalOrganPitchHz, isCeleste(k.name)});
      if (std::abs(p.baseTuningDeviationCents - own - cents) > 0.01 ||
          p.basePitch64ftHarmonicNum != from->basePitch64ftHarmonicNum)
        ++wrongTuning;
      for (size_t l = 0; l < p.layers.size(); ++l) {
        const mp::PipeLayer& x = p.layers[l];
        // A tremulant's layer may be left out, and stands after the still one.
        size_t match = l;
        if (from->layers.size() > 1 && !x.attacks.empty())
          for (size_t i = 0; i < from->layers.size(); ++i)
            if (!from->layers[i].attacks.empty() && file(from->layers[i].attacks.front().sample) == file(x.attacks.front().sample)) {
              match = i;
              break;
            }
        const mp::PipeLayer& y = from->layers[match];
        if (std::abs(x.gainDb - y.gainDb - db - layerSliders(*shelf.at(source))->startDb(static_cast<long long>(y.ampScalingControlId))) > 0.01 || x.tremAmpDepthAdjustDb != y.tremAmpDepthAdjustDb ||
            x.tremAmpDepthAdjustPct != y.tremAmpDepthAdjustPct || x.windAmpDepthAdjustPct != y.windAmpDepthAdjustPct)
          ++wrongLevel;
        if (x.attacks.size() != y.attacks.size() || x.releases.size() != y.releases.size()) {
          ++wrongReleases;
          continue;
        }
        for (size_t i = 0; i < x.attacks.size(); ++i)
          if (file(x.attacks[i].sample) != file(y.attacks[i].sample) || x.attacks[i].velHigh != y.attacks[i].velHigh ||
              x.attacks[i].sample.pitchMethodCode != y.attacks[i].sample.pitchMethodCode)
            ++wrongFiles;
        for (size_t i = 0; i < x.releases.size(); ++i) {
          if (file(x.releases[i].sample) != file(y.releases[i].sample)) ++wrongFiles;
          if (x.releases[i].holdTimeMsHigh != y.releases[i].holdTimeMsHigh ||
              (x.releases[i].preferLinkedAttackId != 0) != (y.releases[i].preferLinkedAttackId != 0))
            ++wrongReleases;
        }
      }
    }
  }
  check(pipes > 0 && lost == 0, label + ": every pipe has its source (" + std::to_string(lost) + " of " + std::to_string(pipes) + " not)");
  check(wrongFiles == 0, label + ": the same sample files (" + std::to_string(wrongFiles) + " not)");
  check(wrongLevel == 0, label + ": the same levels (" + std::to_string(wrongLevel) + " not)");
  check(wrongTuning == 0, label + ": the same tuning (" + std::to_string(wrongTuning) + " not)");
  check(wrongReleases == 0, label + ": the same releases (" + std::to_string(wrongReleases) + " not)");
  int empty = 0;
  for (const auto& [id, s] : m.stops)
    if (static_cast<int>(id) < 100000 && s.ranks.empty()) ++empty;
  check(empty == 0, label + ": every stop sounds (" + std::to_string(empty) + " not)");
}

// Pipes recorded twice, still and with the tremulant running: one of the two
// sounds, whichever the division's tremulant says.
void crossing(const Composite& c, const SourceShelf& shelf, const HwDocument& out, const std::string& label) {
  size_t sliders = 0;
  for (const auto& [id, organ] : shelf)
    for (const auto& [slider, at] : layerSliders(*organ)->of) sliders += at.recorded() ? 1 : 0;
  if (sliders == 0) return;
  const mp::OrganModel m = loaded(out.toText(), label);
  mp::EventNetwork net;
  net.setTimed(true);
  net.setDrivesStages(true);
  net.resetSwitches(m);
  net.resetControls(m, nullptr);
  net.startUp();
  net.advance(5.0);
  int pairs = 0;
  const auto wrong = [&](bool moving) {
    int bad = 0;
    pairs = 0;
    for (const auto& [id, rank] : m.ranks)
      for (const mp::Pipe& p : rank.pipes) {
        if (p.layers.size() < 2 || p.layers.front().ampScalingControlId == p.layers.back().ampScalingControlId) continue;
        ++pairs;
        const bool first = net.value(p.layers.front().ampScalingControlId) > 0, last = net.value(p.layers.back().ampScalingControlId) > 0;
        if (first == moving || last != moving) ++bad;
      }
    return bad;
  };
  const int still = wrong(false);
  for (const Division& d : c.divisions) net.set(5000 + d.id, true);
  net.advance(5.0);
  const int moved = wrong(true);
  std::cout << "      " << pairs << " pipes cross to their recorded tremulant\n";
  check(still == 0, label + ": the still recordings sound alone (" + std::to_string(still) + " of " + std::to_string(pairs) + " not)");
  check(moved == 0, label + ": with the tremulant the moving ones do (" + std::to_string(moved) + " of " + std::to_string(pairs) + " not)");
}

void compileOne(Composite& c, const SourceShelf& shelf, const std::string& label, bool quiet = false) {
  StockArt art;
  HwDocument out;
  CompileReport report;
  const auto began = std::chrono::steady_clock::now();
  const bool ok = compile(c, shelf, art, {}, out, report);
  const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
  check(ok, label + " compiles: " + (report.errors.empty() ? std::string() : report.errors.front()));
  if (!quiet)
    std::cout << "  " << label << ": " << report.stops << " stops, " << report.ranks << " ranks, " << report.pipes << " pipes, "
              << report.samples << " samples, " << report.couplers << " couplers, " << report.combinations << " combinations, "
              << report.packages.size() << " packages, " << report.warnings.size() << " warnings, " << seconds << " s\n";
  for (size_t i = 0; !quiet && i < std::min<size_t>(3, report.warnings.size()); ++i)
    std::cout << "      " << report.warnings[i].substr(0, 200) << "\n";
  if (!ok) return;
  compare(c, shelf, out, label);
  crossing(c, shelf, out, label);
  // The numbers given to its ranks hold through a second compile.
  HwDocument again;
  CompileReport second;
  check(compile(c, shelf, art, {}, again, second) && again.toText() == out.toText(), label + ": compiled again it is the same");
}

std::string definitionIn(const fs::path& organ) {
  std::error_code ec;
  std::string found;
  uintmax_t size = 0;
  for (const auto& f : fs::directory_iterator(organ / "OrganDefinitions", ec))
    if (f.path().extension() == ".Organ_Hauptwerk_xml" && f.file_size() > size) {
      size = f.file_size();
      found = mp::utf8Of(f.path());
    }
  return found;
}

// Two organs a semitone apart, one in Werckmeister, brought together.
void tuning() {
  std::cout << "tuning\n";
  const mp::Temperament& werck = *mp::findTemperament("Werckmeister III");
  const mp::Temperament& vallotti = *mp::findTemperament("Vallotti");
  SourceShelf shelf{{1, std::make_shared<SourceOrgan>(madeOrgan(9, "High", 440.0))},
                    {2, std::make_shared<SourceOrgan>(madeOrgan(9, "Low", 0.0, 415.3, &werck))},
                    {3, std::make_shared<SourceOrgan>(madeOrgan(9, "Loose", 440.0))}};
  auto loose = std::make_shared<SourceOrgan>(*shelf.at(3));
  loose->format = "GrandOrgue";
  shelf[3] = loose;
  const OwnTuning low = ownTuning(*shelf.at(2));
  check(low.measured && !low.stated && std::abs(low.pitchHz - 415.3) < 0.05, "the A of its pipes: " + std::to_string(low.pitchHz));
  double worst = 0;
  for (size_t i = 0; i < 12; ++i) worst = std::max(worst, std::abs(low.recorded[i] - (werck.centsOffset12[i] - werck.centsOffset12[9])));
  check(worst < 0.01, "the temperament of its pipes");

  Composite c = Composite::make("Together", 3);
  for (int i = 1; i <= 3; ++i) c.addSource(*shelf.at(i));
  c.source(3)->pitchHz = 430.0;
  for (int i = 1; i <= 3; ++i) c.addOrgan(shelf, i);
  // What each source's note 60 at 8 ft sounds at, against equal temperament from A = 440.
  const auto sounds = [&](const std::string& label) {
    StockArt art;
    HwDocument out;
    CompileReport report;
    check(compile(c, shelf, art, {}, out, report), label + ": compiles");
    const mp::OrganModel m = loaded(out.toText(), label);
    mp::Temperament t;
    if (const auto it = m.temperaments.find(m.defaultTemperamentId); it != m.temperaments.end()) t.centsOffset12 = it->second.centsOffset12;
    std::map<int, double> cents;
    for (const auto& [key, id] : c.rankIds) {
      const auto rank = m.ranks.find(id);
      if (rank == m.ranks.end()) continue;
      for (const mp::Pipe& p : rank->second.pipes)
        if (p.midiNote == 60 && p.basePitch64ftHarmonicNum == 8)
          cents[std::atoi(key.c_str())] = 1200.0 * std::log2(mp::pipeTargetHz(60, 8, m.basePitchHz, p.baseTuningDeviationCents, t) / 261.6255653);
    }
    return cents;
  };
  const auto near = [](double a, double b) { return std::abs(a - b) < 0.05; };
  const double down = 1200.0 * std::log2(415.3 / 440.0), loosely = 1200.0 * std::log2(440.0 / 430.0);
  auto x = sounds("as they are");
  check(near(x[1], 0) && near(x[2], 0), "the first organ's pitch for all");
  // Its samples count as 440 and are 430: they are raised by as much.
  check(near(x[3], loosely), "a GrandOrgue organ raised to it: " + std::to_string(x[3]));
  c.tuning.temperament = "Vallotti";
  c.tuning.pitchHz = 415.3;
  x = sounds("one temperament");
  const double c4 = down + vallotti.centsOffset12[0] - vallotti.centsOffset12[9];
  check(near(x[1], c4) && near(x[2], c4), "one temperament and pitch: " + std::to_string(x[1]) + ", " + std::to_string(x[2]));
  check(near(x[3], c4 + loosely), "and the GrandOrgue organ with it: " + std::to_string(x[3]));
  c.source(3)->samplePitch = true;
  x = sounds("the pitch in the files");
  check(near(x[3], c4), "tuned by its files, exactly: " + std::to_string(x[3]));
  c.source(3)->samplePitch = false;
  c.tuning = {};
  c.tuning.temperament = Tuning::kRecorded;
  c.tuning.eachPitch = true;
  x = sounds("as recorded");
  check(near(x[1], 0) && near(x[2], down + werck.centsOffset12[0] - werck.centsOffset12[9]), "as each was recorded: " + std::to_string(x[2]));
  check(near(x[3], 0), "a GrandOrgue organ as its samples are: " + std::to_string(x[3]));
  c.tuning.offsets.assign(12, 1.25);
  c.tuning.temperament = "From a file";
  std::string error;
  Composite back;
  check(Composite::fromText(c.toText(), back, error) && back.tuning == c.tuning && back.source(3)->pitchHz == 430.0, "kept in the file");
  check(isCeleste("Voix c\xc3\xa9leste 8") && isCeleste("UNDA MARIS") && !isCeleste("Principal 8"), "a celeste by its name");
  check(evenName("VOIX HUMAINE 8'") == "Voix humaine 8'" && evenName("MIXTUR IV") == "Mixtur IV" && evenName("Fl\xc3\xbbte") == "Fl\xc3\xbbte" &&
            evenName("FL\xc3\x9bTE") == "Fl\xc3\xbbte" && evenName("GC") == "GC", "names in capitals: " + evenName("FL\xc3\x9bTE"));
}

// An organ recorded from two places: what enters, where it goes, and what is
// found by asking for it; then one pipe beside its rank.
void positions() {
  std::cout << "positions and choice\n";
  const auto twoPlaces = [](const std::string& name) {
    auto o = std::make_shared<SourceOrgan>(madeOrgan(12, name));
    const Column called = column("Rank", "Name"), id = column("Rank", "RankID");
    for (Row& r : o->doc.table("Rank")->rows) called.set(r, called.text(r) + (id.integer(r) % 2 == 1 ? " (front)" : " (rear)"));
    o->catalogue();
    return o;
  };
  SourceShelf shelf{{1, twoPlaces("Near")}, {2, twoPlaces("Far")}, {3, std::make_shared<SourceOrgan>(madeOrgan(6, "Plain"))}};
  Composite c = Composite::make("Places", 2);
  for (int i = 1; i <= 3; ++i) c.addSource(*shelf.at(i));
  std::string error;
  std::vector<int> both;
  for (const int source : {1, 2}) {
    const int id = c.addStop(shelf, source, 1, 2, error);
    check(id != 0 && c.addRankTo(shelf, id, source, 4, error), "a stop of two places: " + error);
    both.push_back(id);
  }
  const int plain = c.addStop(shelf, 3, 1, 3, error);
  struct Out {
    CompileReport report;
    mp::OrganModel model;
    int ranksOf(int stop) const {
      return static_cast<int>(std::count_if(report.parts.begin(), report.parts.end(), [&](const auto& p) { return p.stop == stop; }));
    }
  };
  const auto made = [&](const std::string& label) {
    StockArt art;
    HwDocument out;
    Out o;
    check(compile(c, shelf, art, {}, out, o.report), label + ": compiles: " + (o.report.errors.empty() ? std::string() : o.report.errors.front()));
    o.model = loaded(out.toText(), label);
    return o;
  };
  const auto levelOf = [](const Out& o, int stop, int part, int note) {
    for (const auto& p : o.report.parts)
      if (p.stop == stop && p.part == part)
        for (const mp::Pipe& pipe : o.model.ranks.at(p.rank).pipes)
          if (pipe.midiNote == note && !pipe.layers.empty()) return std::pair<double, double>{pipe.layers.front().gainDb, pipe.baseTuningDeviationCents};
    return std::pair<double, double>{999, 999};
  };
  const auto near = [](double a, double b) { return std::abs(a - b) < 0.01; };
  Out o = made("two places");
  check(o.report.layout.perspectives.size() == 4 && o.report.ranks == 5, "a slider for each place of each organ");

  check(c.groupByPosition(shelf) && c.groups.size() == 2 && !c.groupByPosition(shelf), "a group for each place");
  c.groups[0].levelDb = -3;
  c.groups[1].output = 2;
  c.source(2)->setPosition("front").levelDb = -1.5;
  o = made("grouped");
  check(o.report.layout.perspectives.size() == 2, "a slider for each group");
  check(near(levelOf(o, both[0], 0, 60).first, -5) && near(levelOf(o, both[1], 0, 60).first, -6.5) && near(levelOf(o, both[1], 1, 60).first, -2),
        "the levels of group and place");
  check(o.report.outputs.size() == 2, "the rear on an output of its own");

  c.source(1)->setPosition("rear").on = false;
  o = made("one place off");
  check(o.ranksOf(both[0]) == 1 && o.ranksOf(both[1]) == 2 && o.report.ranks == 4, "a place switched off is not in the organ");
  c.source(1)->setPosition("front").on = false;
  o = made("both off");
  check(o.ranksOf(both[0]) == 0 && std::any_of(o.report.warnings.begin(), o.report.warnings.end(), [](const std::string& w) { return w.find("is silent") != std::string::npos; }),
        "a stop without a place is silent, and said to be");
  c.source(1)->setPosition("front").on = c.source(1)->setPosition("rear").on = true;
  check(c.usePosition(shelf, both, "rear", false) && c.stop(both[0])->ranks[1].off && !c.stop(both[0])->ranks[0].off, "off for these stops alone");
  check(!c.usePosition(shelf, both, "front", false), "a stop keeps one place");
  o = made("off for two stops");
  check(o.report.ranks == 3 && o.ranksOf(plain) == 1, "and only for them");
  check(c.usePosition(shelf, both, "rear", true) && !c.stop(both[1])->ranks[1].off, "and on again");

  c.stop(plain)->ranks[0].pipes[60] = {2.5, -7};
  c.stop(plain)->ranks[0].levelDb = 1;
  o = made("one pipe");
  check(near(levelOf(o, plain, 0, 60).first, 1.5) && near(levelOf(o, plain, 0, 60).second, -7) && near(levelOf(o, plain, 0, 61).first, -1) &&
            near(levelOf(o, plain, 0, 61).second, 0),
        "one pipe beside its rank");
  Composite back;
  check(Composite::fromText(c.toText(), back, error) && back.toText() == c.toText() && back.groups.size() == 2 && back.source(2)->position("front").levelDb == -1.5 &&
            back.stop(plain)->ranks[0].pipes == c.stop(plain)->ranks[0].pipes,
        "all of it kept in the file");
  check(c.removeGroup(c.groups[0].id) && c.source(1)->position("front").group == 0, "a group removed lets its places go");

  const auto count = [&](const Filter& f) { return matching(c, shelf, f).size(); };
  Filter f;
  check(count(f) == 30, "every stop: " + std::to_string(count(f)));
  f.sources = {1};
  check(count(f) == 12, "of one organ");
  f.keys = Filter::Keys::Pedal;
  check(count(f) == 4, "of its pedal");
  f = {};
  f.words = "NEAR flûte";
  check(count(f) == 2, "by words of organ and stop, without case and accents: " + std::to_string(count(f)));
  f = {};
  f.family = "reed";
  check(count(f) == 5, "by family: " + std::to_string(count(f)));
  f = {};
  f.footage = "2 2/3";
  check(count(f) == 2, "by footage: " + std::to_string(count(f)));
  f.footage = "mixture";
  check(count(f) == 5, "mixtures: " + std::to_string(count(f)));
  f = {};
  f.position = "rear";
  check(count(f) == 12, "by place: " + std::to_string(count(f)));
  f.unused = true;
  check(count(f) == 10, "not played yet: " + std::to_string(count(f)));
  f = {};
  f.enclosed = true;
  check(count(f) == 10, "enclosed: " + std::to_string(count(f)));
  check(positionsIn(shelf) == std::vector<std::string>{"front", "rear"} && footagesIn(shelf).front() == "16", "what there is to choose from");
}

// A set in an archive, its samples kept at hand.
void bench() {
  std::cout << "samples at hand\n";
  std::error_code ec;
  const fs::path at = fs::temp_directory_path(ec) / "composite-bench-test";
  fs::remove_all(at, ec);
  fs::create_directories(at, ec);
  const auto text = [](size_t n) { return juce::MemoryBlock(juce::String::repeatedString("sample ", static_cast<int>(n)).toRawUTF8(), n * 7); };
  const auto zip = [&](const char* name, int package) {
    juce::ZipFile::Builder b;
    const juce::String root = "OrganInstallationPackages/" + juce::String(package).paddedLeft('0', 6) + "/";
    for (int i = 0; i < 6; ++i) b.addEntry(new juce::MemoryInputStream(text(200 + static_cast<size_t>(i)), true), 0, root + "Rank 1/" + juce::String(36 + i) + ".wav", juce::Time());
    b.addEntry(new juce::MemoryInputStream(text(3), true), 0, "OrganDefinitions/Made.Organ_Hauptwerk_xml", juce::Time());
    const juce::File file(juce::String((at / name).string()));
    juce::FileOutputStream out(file);
    check(b.writeToStream(out, nullptr), "an archive is made");
    return file.getFullPathName().toStdString();
  };
  const std::string first = zip("first.orgue", 1704), second = zip("second.orgue", 1705);
  const std::string folder = (at / "bench").string(), cache = (at / "cache").string();
  SampleBench b(folder, cache, 1 << 20);
  std::string root, error;
  int ready = 0;
  const std::vector<SampleBench::File> two{{1704, "Rank 1\\36.wav"}, {1704, "rank 1/38.WAV"}};
  bool ok = b.fetch(first, two, root, error, {}, [&] { ++ready; });
  check(ok && ready == 1, "two samples come out: " + error);
  const fs::path out = fs::path(root) / "OrganInstallationPackages" / "001704" / "Rank 1";
  check(fs::file_size(out / "36.wav", ec) == 1400 && fs::file_size(out / "38.wav", ec) == 1414 && !fs::exists(out / "37.wav", ec), "whole, and only they");
  const auto before = fs::last_write_time(out / "36.wav", ec);
  check(b.fetch(first, two, root, error, {}, [&] { ++ready; }) && ready == 2 && fs::last_write_time(out / "36.wav", ec) == before, "the second time they are there");
  check(!b.fetch(first, {{1704, "Rank 1/99.wav"}}, root, error) && error.find("99.wav") != std::string::npos, "one that is missing is named");
  SampleBench small(folder, cache, 3000);
  fs::create_directories(fs::path(folder) / "not ours", ec);
  error.clear();
  ok = small.fetch(second, {{1705, "Rank 1/36.wav"}}, root, error);
  check(ok && !fs::exists(out, ec), "a set longest unused makes room: " + error);
  check(fs::exists(fs::path(folder) / "not ours", ec), "a folder of somebody else stays");
  small.clear();
  check(small.held() == 0 && fs::exists(fs::path(folder) / "not ours", ec), "cleared");
  fs::remove_all(at, ec);
}

// What the engine makes of a release's level and decay: a room of `seconds`
// played with `more` dB/s on top, measured from what comes out.
double playedRoom(double seconds, double more, double levelDb, double& peak) {
  const double rate = 48000.0, hz = 200.0;
  const auto tone = [&](int frames, bool loops) {
    mp::SampleBuffer b;
    b.numChannels = 1;
    b.sampleRate = rate;
    b.numFrames = frames;
    b.frames.resize(static_cast<size_t>(frames));
    for (int i = 0; i < frames; ++i)
      b.frames[static_cast<size_t>(i)] = static_cast<float>(0.3 * (loops ? 1.0 : std::pow(10.0, -3.0 * i / rate / seconds)) * std::sin(2.0 * 3.14159265358979 * hz * i / rate));
    if (loops) b.loopStart = frames / 2, b.loopEnd = frames;
    return b;
  };
  const mp::SampleBuffer attack = tone(48000, true), tail = tone(static_cast<int>(rate * seconds), false);
  mp::Pipe pipe;
  pipe.pipeId = 100;
  pipe.midiNote = 55;
  mp::PipeLayer layer;
  layer.layerId = 1;
  layer.releaseDecayDbPerSec = more;
  layer.releaseLevelDb = levelDb;
  mp::AttackSample a;
  a.id = 11;
  a.sample.sampleId = 1;
  a.sample.resolvedPitchHz = hz;
  layer.attacks.push_back(a);
  mp::ReleaseSample r;
  r.id = 21;
  r.sample.sampleId = 2;
  r.sample.resolvedPitchHz = hz;
  layer.releases.push_back(r);
  pipe.layers.push_back(std::move(layer));
  mp::VoiceEngine engine;
  engine.prepare(rate, 4, 1);
  engine.setSampleProvider([&](mp::Id id) -> const mp::SampleBuffer* { return id == 1 ? &attack : id == 2 ? &tail : nullptr; });
  mp::VoiceStart start;
  start.pipe = &pipe;
  start.layer = &pipe.layers[0];
  start.velocity = 90;
  start.ratio = 1.0;
  start.gain = 1.0f;
  if (engine.startVoice(start, 7) < 0) return 0.0;
  std::vector<float> y(static_cast<size_t>(rate * (0.5 + seconds)));
  const size_t off = 24000;
  for (size_t at = 0; at + 256 <= y.size(); at += 256) {
    if (at <= off && at + 256 > off) {
      mp::NoteRelease rel;
      rel.velocity = 64;
      engine.noteOff(7, rel);
    }
    float* out[1] = {y.data() + at};
    engine.render(out, 1, 256);
  }
  peak = 0.0;
  for (size_t i = off + 9600; i < off + 12000; ++i) peak = std::max(peak, static_cast<double>(std::abs(y[i])));
  return decaySeconds(y.data() + off + 4800, y.size() - off - 4800, rate);
}

// The elements of sound at every level, perspectives, and the matching.
void blending() {
  std::cout << "blending\n";
  SourceShelf shelf{{1, std::make_shared<SourceOrgan>(madeOrgan(6, "First"))}, {2, std::make_shared<SourceOrgan>(madeOrgan(6, "Second"))}};
  Composite c = Composite::make("Blend", 2);
  c.addSource(*shelf.at(1));
  c.addSource(*shelf.at(2));
  c.addOrgan(shelf, 1);
  c.addOrgan(shelf, 2);
  StockArt art;
  const auto model = [&](const Composite& of, CompileReport& report) {
    Composite x = of;
    HwDocument out;
    report = {};
    check(compile(x, shelf, art, {}, out, report), "the blend compiles");
    return loaded(out.toText(), "Blend");
  };
  // The layer a stop's first rank plays on one of its notes.
  const auto layerOf = [&](const mp::OrganModel& m, const CompileReport& r, int stop, int part, int note) -> const mp::PipeLayer* {
    for (const auto& p : r.parts)
      if (p.stop == stop && p.part == part)
        if (const auto rank = m.ranks.find(p.rank); rank != m.ranks.end())
          for (const mp::Pipe& pipe : rank->second.pipes)
            if (pipe.midiNote == note && !pipe.layers.empty()) return &pipe.layers.front();
    return nullptr;
  };
  CompileReport before, after;
  const mp::OrganModel plain = model(c, before);
  const Stop& chosen = c.stops.front();
  const int stop = chosen.id, note = chosen.ranks.front().ranges.front().first + chosen.ranks.front().ranges.front().shift + 12;
  c.sound.set(Element::Harmonics, 1.0);
  c.source(chosen.ranks.front().source)->sound.set(Element::Harmonics, 0.5);
  c.division(chosen.division)->sound.set(Element::Treble, -2.0);
  c.stop(stop)->sound.set(Element::Touch, 6.0);
  c.stop(stop)->ranks[0].sound.set(Element::ReleaseDecay, 20.0);
  c.stop(stop)->ranks[0].sound.set(Element::TremulantPitch, -50.0);
  c.stop(stop)->ranks[0].pipes[note].sound.set(Element::Harmonics, 2.0);
  c.stop(stop)->ranks[0].pipes[note].sound.set(Element::ReleaseLevel, -3.0);
  std::string error;
  const mp::OrganModel m = model(c, after);
  const mp::PipeLayer *was = layerOf(plain, before, stop, 0, note), *is = layerOf(m, after, stop, 0, note), *next = layerOf(m, after, stop, 0, note + 1);
  check(was != nullptr && is != nullptr && next != nullptr, "its pipes are found");
  if (was != nullptr && is != nullptr && next != nullptr) {
    const auto near = [](double a, double b) { return std::abs(a - b) < 0.01; };
    check(near(is->harmonicLevelDb - was->harmonicLevelDb, 3.5), "the levels of an element add up");
    check(near(next->harmonicLevelDb - was->harmonicLevelDb, 1.5), "a pipe's own stays with it");
    check(near(is->voicingShelfDb - was->voicingShelfDb, -2.0), "the treble of a division");
    check(near(std::abs(is->velSensMaxAttenDb) - std::abs(was->velSensMaxAttenDb), 6.0), "the touch of a stop");
    check(near(is->releaseDecayDbPerSec, 20.0) && near(is->releaseLevelDb, -3.0) && near(next->releaseLevelDb, 0.0), "the release of a rank and of a pipe");
    check(near(is->tremPitchDepthAdjustPct, was->tremPitchDepthAdjustPct * 0.5), "the tremulant of a rank");
    check(near(is->gainDb, was->gainDb), "the level is left alone");
  }

  // Elements carried from one thing to another, and a rank from stop to stop.
  {
    Composite d = c;
    Sound to;
    to.set(Element::Harmonics, -2.0);
    to.set(Element::ReleaseLevel, 1.0);
    to.take(d.stop(stop)->ranks[0].sound, "Release");
    check(to.get(Element::ReleaseDecay) == 20.0 && to.get(Element::ReleaseLevel) == 0.0 && to.get(Element::Harmonics) == -2.0, "one group of elements is copied, the others stay");
    to.take(d.stop(stop)->ranks[0].sound);
    check(to == d.stop(stop)->ranks[0].sound, "everything is copied");
    const int other = d.stops[1].id;
    const size_t had = d.stop(other)->ranks.size();
    check(!d.rankTo(stop, 0, other, false) && d.rankTo(stop, 0, other, true) && d.stop(other)->ranks.size() == had + 1 && d.stop(stop)->ranks.size() == 1, "a stop's only rank is copied, never taken");
    check(d.stop(other)->ranks.back().sound == to && d.rankTo(other, static_cast<int>(had), stop, false) && d.stop(other)->ranks.size() == had && d.stop(stop)->ranks.size() == 2, "a rank moves with its sound");
  }

  // A perspective made of what plays, and its way through the file.
  const size_t stops = c.stops.size();
  Sound dark;
  dark.set(Element::Treble, -4.0);
  const int room = c.makePerspective(shelf, "Room", 0, -6.0, dark);
  check(room != 0 && c.stops.size() == stops && c.stop(stop)->ranks.size() == 2 && c.groupOf(shelf, c.stop(stop)->ranks[1]) == room, "a perspective is made");
  const std::string text = c.toText();
  Composite again;
  check(Composite::fromText(text, again, error) && again.toText() == text, "every element is kept in the file: " + error);
  check(again.stop(stop) != nullptr && again.stop(stop)->ranks[0].pipes[note].sound == c.stop(stop)->ranks[0].pipes[note].sound, "those of a pipe too");
  const mp::OrganModel both = model(again, after);
  const mp::PipeLayer *close = layerOf(both, after, stop, 0, note), *far = layerOf(both, after, stop, 1, note);
  check(close != nullptr && far != nullptr && std::abs(far->gainDb - close->gainDb + 6.0) < 0.01 && std::abs(far->voicingShelfDb - close->voicingShelfDb + 4.0) < 0.01,
        "it plays beside the first, softer and darker");
  check(c.removeGroup(room) && c.stop(stop)->ranks.size() == 1, "removed, its copies go");

  // One position of an organ, whole.
  {
    auto two = std::make_shared<SourceOrgan>(madeOrgan(6, "Third"));
    int n = 0;
    for (SourceRank& k : two->ranks) k.perspective = n++ % 2 == 0 ? "front" : "rear";
    const SourceShelf one{{1, two}};
    const size_t rear = static_cast<size_t>(std::count_if(two->ranks.begin(), two->ranks.end(), [](const SourceRank& k) { return k.perspective == "rear"; }));
    Composite x = Composite::make("Import", 1);
    x.addSource(*two);
    int added = 0;
    const int g = x.importPosition(one, 1, "rear", added);
    bool all = g != 0 && added == static_cast<int>(rear) && x.stops.size() == rear;
    for (const Stop& s : x.stops)
      for (const RankUse& u : s.ranks) all = all && two->rank(u.rank)->perspective == "rear" && u.group == g;
    check(all, "a perspective comes in whole, and nothing else with it");
    check(x.importPosition(one, 1, "rear", added) != 0 && added == 0 && x.stops.size() == rear && x.groups.size() == 1, "a second time it adds nothing");
    // A stop with a rank from each position: the second one joins the first.
    auto pair = std::make_shared<SourceOrgan>(*two);
    for (SourceStop& s : pair->stops) {
      const long long rank = s.ranks.front().rankId, other = rank % 2 != 0 ? rank + 1 : rank - 1;
      s.ranks.push_back(s.ranks.front());
      s.ranks.back().rankId = other;
    }
    const SourceShelf shelfOfPair{{1, pair}};
    Composite y = Composite::make("Both", 2);
    y.addSource(*pair);
    y.importPosition(shelfOfPair, 1, "front", added);
    const size_t held = y.stops.size();
    y.importPosition(shelfOfPair, 1, "rear", added);
    bool joined = held > 0 && added == 0 && y.stops.size() == held && y.groups.size() == 2;
    for (const Stop& s : y.stops) joined = joined && s.ranks.size() == 2 && s.ranks[0].group != s.ranks[1].group;
    check(joined, "another position joins the same stops");
    check(x.importPosition(one, 1, "ceiling", added) == 0, "one the organ does not have is refused");
    CompileReport r;
    HwDocument out;
    check(compile(x, one, art, {}, out, r) && r.stops == static_cast<int>(rear), "it compiles");
  }

  // Rooms of a known length, with some noise under them.
  const double rate = 48000.0;
  const auto tail = [&](double seconds, double noise) {
    std::vector<float> x(static_cast<size_t>(rate * seconds * 1.2));
    unsigned r = 1;
    for (size_t i = 0; i < x.size(); ++i) {
      r = r * 1664525u + 1013904223u;
      const double t = static_cast<double>(i) / rate;
      x[i] = static_cast<float>(0.5 * std::pow(10.0, -3.0 * t / seconds) * std::sin(2.0 * 3.14159265358979 * 440.0 * t) + noise * (r / 4294967296.0 - 0.5));
    }
    return x;
  };
  for (const double seconds : {0.8, 2.5, 6.0}) {
    const auto x = tail(seconds, 0.0005);
    const double told = decaySeconds(x.data(), x.size(), rate);
    check(std::abs(told - seconds) < 0.1 * seconds, "a room of " + std::to_string(seconds) + " s is measured as " + std::to_string(told));
  }
  std::vector<float> tone(48000);
  for (size_t i = 0; i < tone.size(); ++i) {
    const double t = 2.0 * 3.14159265358979 * 440.0 * static_cast<double>(i) / rate;
    tone[i] = static_cast<float>(0.2 * std::sin(t) + 0.02 * std::sin(3.0 * t));
  }
  double level = 0, bright = 0;
  check(measureTone(tone.data(), tone.size(), rate, 440.0, level, bright) && std::abs(bright + 20.0) < 0.5 && std::abs(level + 16.95) < 0.2, "a tone's level and harmonics");

  double loud = 0, soft = 0, short1 = 0;
  const double asIs = playedRoom(5.0, 0.0, 0.0, loud), shortened = playedRoom(5.0, 60.0 / 2.0 - 60.0 / 5.0, 0.0, short1);
  playedRoom(5.0, 0.0, -6.0, soft);
  check(std::abs(asIs - 5.0) < 0.5, "a release plays as recorded: " + std::to_string(asIs) + " s");
  check(std::abs(shortened - 2.0) < 0.2, "a 5 s room set to 2 s plays as " + std::to_string(shortened) + " s");
  check(loud > 0.0 && std::abs(20.0 * std::log10(soft / loud) + 6.0) < 0.3, "a release 6 dB softer");

  Composite e = Composite::make("Even", 2);
  e.addSource(*shelf.at(1));
  e.addSource(*shelf.at(2));
  e.addOrgan(shelf, 1);
  e.addOrgan(shelf, 2);
  Figures f;
  for (const Stop& s : e.stops)
    for (const RankUse& u : s.ranks) f[{u.source, u.rank}] = {u.source == 1 ? -20.0 : -26.0, u.source == 1 ? -10.0 : -13.0, u.source == 1 ? 2.0 : 5.0, true};
  check(std::abs(shortestRelease(e, f) - 2.0) < 0.01, "the shortest organ is found");
  const Composite untouched = e;
  const Evened done = evenReleases(e, f, 2.0);
  bool together = done.changed > 0 && done.unknown == 0;
  for (const Stop& s : e.stops)
    for (const RankUse& u : s.ranks) together = together && std::abs(u.sound.get(Element::ReleaseDecay) - (u.source == 1 ? 0.0 : 18.0)) < 0.01;
  check(together, "the longer releases end with the shorter ones, which stay");
  check(e.sources[0].levelDb == 0.0 && e.sources[1].levelDb == 0.0 && e.sources[1].sound.plain(), "nothing else moves with them");
  evenLevels(e, f, 1);
  evenBrightness(e, f, 1);
  check(std::abs(e.sources[1].levelDb - 6.0) < 0.01 && std::abs(e.sources[1].sound.get(Element::Harmonics) - 3.0) < 0.01 && e.sources[0].levelDb == 0.0, "level and brightness follow the first organ");
  check(plainBrightness(e) && std::abs(e.sources[1].levelDb - 6.0) < 0.01, "brightness goes back alone");
  check(plainLevels(e) && plainReleases(e) && e.toText() == untouched.toText(), "all as recorded again");
}

// Packages in the organ folders, the second one of an archive included.
void packages() {
  std::cout << "packages\n";
  std::error_code ec;
  const fs::path at = fs::temp_directory_path(ec) / "composite-package-test";
  fs::remove_all(at, ec);
  fs::create_directories(at / "library" / "Omer" / "Volume 1", ec);
  SourceShelf shelf{{1, std::make_shared<SourceOrgan>(madeOrgan(1, "One"))}};
  Composite c = Composite::make("Packages", 2);
  c.addSource(*shelf.at(1));
  c.addOrgan(shelf, 1);
  CompileOptions o;
  o.selfTest = false;
  o.packagePlaces = {(at / "library").string()};
  o.cache = (at / "cache").string();
  o.known = std::make_shared<KnownPackages>();
  const auto archive = [&]() -> std::string {
    StockArt art;
    HwDocument out;
    CompileReport report;
    check(compile(c, shelf, art, o, out, report) && report.packages.size() == 1, "one package is used");
    return report.packages.empty() ? std::string() : report.packages.front().archive;
  };
  check(archive().empty() && o.known->absent.count(1704) == 1, "absent before it is there");
  juce::ZipFile::Builder b;
  const auto add = [&b](const juce::String& path) { b.addEntry(new juce::MemoryInputStream(juce::MemoryBlock("sample", 6), true), 0, path, juce::Time()); };
  add("OrganInstallationPackages/001703/r1/36.wav");
  for (int k = 0; k < 61; ++k) add("OrganInstallationPackages/001704/r1/" + juce::String(36 + k) + ".wav");
  const fs::path file = at / "library" / "Omer" / "Volume 1" / "Set1703_1704.orgue";
  {
    juce::FileOutputStream out(juce::File(juce::String(file.string())));
    check(b.writeToStream(out, nullptr), "an archive of two packages is made");
  }
  o.lookAgain = false;
  check(archive().empty(), "an absent one is not looked for at each edit");
  o.lookAgain = true;
  check(fs::path(archive()).filename() == "Set1703_1704.orgue", "the second package of an archive is found");
  o.packagePlaces.clear();
  check(!archive().empty() && o.known->absent.empty(), "where it was found is kept");

  // Two editions of a set under one number: the one with the samples.
  fs::remove_all(at / "library", ec);
  fs::create_directories(at / "library" / "Caen", ec);
  const auto edition = [&](const char* name, const juce::String& rank, int from) {
    juce::ZipFile::Builder z;
    for (int k = from; k < 61; ++k)
      z.addEntry(new juce::MemoryInputStream(juce::MemoryBlock("sample", 6), true), 0, "OrganInstallationPackages/001704/" + rank + "/" + juce::String(36 + k) + ".wav", juce::Time());
    juce::FileOutputStream to(juce::File(juce::String((at / "library" / "Caen" / name).string())));
    check(z.writeToStream(to, nullptr), juce::String(name).toStdString() + " is made");
  };
  edition("A first.orgue", "other", 0);
  edition("B second.orgue", "r1", 1);
  o.packagePlaces = {(at / "library").string()};
  o.known = std::make_shared<KnownPackages>();
  o.folder = (at / "made").string();
  for (int time = 0; time < 2; ++time) check(fs::path(archive()).filename() == "B second.orgue", "the edition that holds its samples is taken");
  fs::remove_all(at, ec);
}

}  // namespace

void compositeTests() {
  packages();
  naming();
  tuning();
  positions();
  blending();
  bench();
  SourceShelf shelf{{1, std::make_shared<SourceOrgan>(madeOrgan(24, "First"))},
                    {2, std::make_shared<SourceOrgan>(madeOrgan(9, "Second"))}};
  operations(shelf);
  std::cout << "console\n";
  layouts();

  // A composite with everything on.
  Composite c = Composite::make("All of it", 3);
  c.addSource(*shelf.at(1));
  c.addSource(*shelf.at(2));
  c.addOrgan(shelf, 1);
  c.addOrgan(shelf, 2);
  c.sources[1].levelDb = -3;
  c.sources[1].cents = 12;
  c.divisions[2].enclosed = true;
  c.divisions[3].encloseAll = true;
  c.generalSwell = true;
  c.pistons.tutti = c.pistons.crescendo = true;
  for (const CouplerGroup g : {CouplerGroup::All16, CouplerGroup::All4, CouplerGroup::UnisonOff, CouplerGroup::BassMelody}) c.tick(g, true);
  std::string error;
  for (Stop& s : c.stops)
    if (s.id % 5 == 0) s.division = 4;
  compileOne(c, shelf, "All of it");
}

void compileTests(const std::string& shims, const std::string& go) {
  if (!shims.empty()) {
    std::cout << "composites of shims\n";
    const std::vector<std::vector<std::string>> sets = {{"Nancy", "Friesach"}, {"Ashton-under-Lyne", "Nowa_Ruda"},
                                                        {"Munich_St_Margaret", "Pinerolo", "Duren"},
                                                        {"Giubiasco", "Strassburg"}, {"Goch", "Ermelo"}, {"Beziers", "Azzio"}};
    for (const auto& set : sets) {
      SourceShelf shelf;
      Composite c = Composite::make(set.front(), 1);
      std::string label;
      for (const std::string& name : set) {
        auto organ = std::make_shared<SourceOrgan>();
        std::string error;
        const std::string path = definitionIn(mp::pathOf(shims) / mp::pathOf(name));
        if (path.empty() || !openSource(path, {}, defaultCache(), *organ, error)) {
          check(false, name + " opens: " + error);
          continue;
        }
        const int id = c.addSource(*organ);
        shelf[id] = organ;
        const size_t made = c.addOrgan(shelf, id).size();
        check(made > 0, name + " gives stops");
        check(name == "Azzio" || std::any_of(organ->divisions.begin(), organ->divisions.end(), [](const SourceDivision& d) { return d.pedal; }),
              name + " has a pedal");
        label += (label.empty() ? "" : " + ") + name;
      }
      if (c.stops.empty()) continue;
      for (Division& d : c.divisions) d.enclosed = true;
      compileOne(c, shelf, label);
      c.windAsRecorded = true;
      c.stops.front().levelDb = -4.5;
      c.stops.front().cents = 7;
      compileOne(c, shelf, label + ", wind as recorded", true);
    }
    for (const char* name : {"SP-Modern-composite", "Jehmlich-composite", "Late_Romantic", "Zamardi-Buda-composite",
                             "SP_Great_Romantic", "Large_Dutch", "Great_American"}) {
      SourceShelf shelf;
      auto organ = std::make_shared<SourceOrgan>();
      std::string error;
      const std::string path = definitionIn(mp::pathOf(shims) / mp::pathOf(name));
      if (path.empty() || !openSource(path, {}, defaultCache(), *organ, error)) {
        check(false, std::string(name) + " opens: " + error);
        continue;
      }
      Composite c = Composite::make(organ->name, 1);
      shelf[c.addSource(*organ)] = organ;
      check(!c.addOrgan(shelf, 1).empty(), std::string(name) + " gives stops");
      if (!c.stops.empty()) compileOne(c, shelf, name);
    }
  }
  if (go.empty()) return;
  std::cout << "GrandOrgue composites\n";
  std::error_code ec;
  for (const auto& folder : fs::directory_iterator(mp::pathOf(go), ec)) {
    if (!folder.is_directory()) continue;
    for (const auto& f : fs::directory_iterator(folder.path(), ec)) {
      if (f.path().extension() != ".organ") continue;
      SourceShelf shelf;
      auto organ = std::make_shared<SourceOrgan>();
      std::string error;
      const std::string label = mp::utf8Of(f.path().filename());
      if (!openSource(mp::utf8Of(f.path()), {}, defaultCache(), *organ, error)) {
        check(false, label + " opens: " + error);
        continue;
      }
      Composite c = Composite::make(organ->name, 1);
      shelf[c.addSource(*organ)] = organ;
      check(!c.addOrgan(shelf, 1).empty(), label + " gives stops");
      if (!c.stops.empty()) compileOne(c, shelf, label);
    }
  }
}
