// SPDX-License-Identifier: GPL-3.0-only
// ODF front-end (M1 unified ObjectList engine, ADR-014).
//
// FORMAT TRUTH (verified against real sets: Nancy demo + Lemmer, and
// OdfEdit's /Hauptwerk/ObjectList XPath): BOTH FileFormat="Organ" (full)
// and FileFormat="CustomOrgan" (CODM) use
//   <ObjectList ObjectType="T"><T><Field>value</Field>...</T></ObjectList>
// Expanded files use full field names; compacted files use the OdfEdit-dict
// single-letter codes — field() tries the full name first, then the code.
// (An earlier revision parsed a flat attribute syntax that no real file
// uses; it was replaced wholesale after the Nancy finding.)
//
// - Unknown tables -> warnings + unknownTables (ADR-002), never hard errors.
// - Dangling IDREFs -> OdfDiagnostics::danglingIds; missing _General (full
//   ODF) -> error; missing WAVs/bitmaps on disk -> missing lists (M1.1-M1.4
//   validator queries).
// - No JUCE anywhere: plain std::ifstream file I/O, so the validator,
//   tests and core-only builds never need an audio/UI stack.
#include "OdfLoader.h"
#include "Utf8Path.h"

#include "CodmCompiler.h"
#include "GrandOrgueImport.h"
#include "ReadFile.h"
#include "mp_jorgan/JOrganImport.h"
#include "Temperament.h"

#include <pugixml.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <functional>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <vector>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <map>
#include <set>
#include <unordered_set>

namespace mp {
namespace {

// Table elements recognised as ObjectList ObjectType values (full + CODM
// families, exact case as written by Hauptwerk). Everything else warns
// (forward-compat) — the validator surfaces the list against real sets.
const std::unordered_set<std::string>& knownTables() {
  static const std::unordered_set<std::string> tables = {
    // _General + packages + samples
    "_General", "RequiredInstallationPackage", "Sample",
    // pipework core
    "Rank", "Pipe_SoundEngine01", "Pipe_SoundEngine01_Layer",
    "Pipe_SoundEngine01_AttackSample", "Pipe_SoundEngine01_ReleaseSample",
    // keyboards / divisions / key actions
    "Division", "DivisionInput", "Keyboard", "KeyboardKey", "KeyImageSet",
    // stops / switches
    "Stop", "StopRank", "KeyAction", "Switch", "SwitchLinkage",
    "SwitchExclusiveSelectGroup", "SwitchExclusiveSelectGroupElement",
    // display
    "DisplayPage", "ImageSet", "ImageSetElement", "ImageSetInstance",
    "TextInstance", "TextStyle",
    // Masterpiece's own, written by the GrandOrgue import
    "MasterpieceRankWindchest", "MasterpieceSwitchDisplay", "MasterpieceGrandOrgueObject",
    "MasterpieceGrandOrgueRank", "MasterpieceGrandOrgueVoicing",
    "MasterpieceGeneralCancel", "MasterpieceNoiseEffect", "MasterpieceRankRecipe",
    // combinations
    "Combination", "CombinationElement",
    // physical modelling (parsed in M2/M3; recognised now so they don't warn)
    "Enclosure", "EnclosurePipe", "WindCompartment", "WindCompartmentLinkage",
    "ContinuousControl", "ContinuousControlDoubleLinkage",
    "ContinuousControlImageSetStage", "ContinuousControlLinkage",
    "ContinuousControlStageSwitch", "Tremulant", "TremulantWaveform",
    "TremulantWaveformPipe", "Temperament",
    // CODM family (compiled by MP-CODM-HWv9, see CodmCompiler)
    "General", "Package", "Coupler", "Noise",
  };
  return tables;
}

bool hasSuffixInsensitive(const std::string& value, const char* suffix) {
  const std::string suf(suffix);
  if (value.size() < suf.size()) return false;
  return std::equal(suf.rbegin(), suf.rend(), value.rbegin(),
                    [](char a, char b) {
                      return std::tolower(static_cast<unsigned char>(a)) ==
                             std::tolower(static_cast<unsigned char>(b));
                    });
}

bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

std::string trim(std::string s) {
  s.erase(s.begin(), std::find_if(s.begin(), s.end(),
                                  [&](char c) { return !isSpace(c); }));
  s.erase(std::find_if(s.rbegin(), s.rend(),
                       [&](char c) { return !isSpace(c); })
              .base(),
          s.end());
  return s;
}

// The fields asked for during one load, as "Table.Field", when the caller
// wants to know which fields of the definition nothing read
// (Options::reportUnreadFields). Null otherwise, which costs one test a read.
thread_local std::unordered_set<std::string>* fieldsAskedFor = nullptr;

// A compact definition (rows named <o>, fields named by letter) leaves out
// every field that holds its default, and some of those defaults are not the
// ones a long-form file would be read with when a field is missing. Each one
// below was checked against the long form the format's own program writes from
// the same compact file (Nancy, #53).
bool isCompact(const pugi::xml_node& row) { return std::strcmp(row.name(), "o") == 0; }

// A field's text as the file has it, "" when the row has no such field: by its
// full name, or by its letter in a compact definition (OdfEdit dict). A
// compact row is asked for the letter first: it has no full names, and looking
// for one goes through every field of the row.
const char* textOf(const pugi::xml_node& row, const char* full, const char* code) {
  if (fieldsAskedFor != nullptr) {
    const std::string table = row.parent().attribute("ObjectType").value();
    fieldsAskedFor->insert(table + "." + full);
    if (code != nullptr) fieldsAskedFor->insert(table + "." + code);
  }
  const bool letterFirst = code != nullptr && isCompact(row);
  pugi::xml_node e = row.child(letterFirst ? code : full);
  if (!e && code != nullptr) e = row.child(letterFirst ? full : code);
  return e.child_value();
}

// The same as a string, trimmed for pretty-printed files.
std::string field(const pugi::xml_node& row, const char* full, const char* code = nullptr) {
  const char* from = textOf(row, full, code);
  while (isSpace(*from)) ++from;
  const char* to = from + std::strlen(from);
  while (to > from && isSpace(to[-1])) --to;
  return {from, to};
}

// A compact definition writes whole numbers in scientific notation: 127 is
// "1.27e+2" and 30 is "3e+1". Read as an integer that is 1 and 3, which is
// how Nancy's controls loaded at 1% where they should start full (#53).
int fieldInt(const pugi::xml_node& row, const char* full, const char* code, int dflt) {
  const char* v = textOf(row, full, code);
  char* end = nullptr;
  const long r = std::strtol(v, &end, 10);
  if (end == v) return dflt;
  if (*end == '.' || *end == 'e' || *end == 'E') {
    const double d = std::strtod(v, nullptr);
    if (std::isfinite(d) && std::fabs(d) < 2.0e9)
      return static_cast<int>(std::lround(d));
  }
  return static_cast<int>(r);
}

// A selection ceiling -- the highest velocity, controller value or hold time
// an attack or release answers to. -1 is the format's own "no limit", written
// out by some sets where others write 99999 or leave the field out (OdfEdit
// treats -1 and 99999 alike). Read literally it is a limit nothing passes: a
// release that asked for "any hold time" matched no key release at all, and
// the note ended in a short fade instead of its recorded tail (#59).
int ceilingField(const pugi::xml_node& row, const char* full, const char* code, int dflt) {
  const int v = fieldInt(row, full, code, dflt);
  return v < 0 ? dflt : v;
}

double fieldDouble(const pugi::xml_node& row, const char* full, const char* code, double dflt) {
  const char* v = textOf(row, full, code);
  char* end = nullptr;
  const double r = std::strtod(v, &end);
  return end != v ? r : dflt;
}

bool fieldBool(const pugi::xml_node& row, const char* full, const char* code, bool dflt) {
  const char* v = textOf(row, full, code);
  while (isSpace(*v)) ++v;
  const char c = static_cast<char>(std::tolower(static_cast<unsigned char>(*v)));
  if (c == 'y' || c == '1' || c == 't') return true;
  if (c == 'n' || c == '0' || c == 'f') return false;
  return dflt;
}

std::string lower(std::string s) {
  for (auto& c : s)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// Hauptwerk installs each package under a SIX-DIGIT zero-padded directory:
// package 2514 lives in OrganInstallationPackages/002514. Getting the padding
// wrong resolves nothing and the organ loads silent.
std::string packageDirName(Id packageId) {
  std::string digits = std::to_string(packageId);
  if (digits.size() < 6) digits.insert(0, 6 - digits.size(), '0');
  return digits;
}

// Whether the files an organ names are there, asked a folder at a time.
//
// An organ names tens of thousands of samples and they sit a rank to a
// folder. Asking the disk about each one is one request per file, and on a
// network share, a USB disk or a drive that has just been plugged in that is
// most of what opening the organ takes: Nancy's definition took 74 seconds to
// read cold, nearly all of it here. A folder is listed once and every file in
// it is answered from the list.
//
// A name the list does not have is still asked of the disk itself, so the
// answer is the disk's own wherever the list cannot speak for it: a file
// system that ignores case, or spells accents its own way.
//
// A name in the list is taken as there without asking what kind of thing it
// is. Asking is the request per file this exists to avoid -- on a mount that
// does not say an entry's kind in its listing, it took back two thirds of the
// time saved. So a link that leads nowhere counts as present here, and is
// reported when its sample is read.
class DiskIndex {
public:
  explicit DiskIndex(const std::string& rootDir) : root_(pathOf(rootDir)) {}

  bool missing(std::string rel) {
    if (root_.empty() || rel.empty()) return false;
    std::replace(rel.begin(), rel.end(), '\\', '/');
    const size_t cut = rel.rfind('/') + 1;  // 0 without a folder
    const std::string name = rel.substr(cut);
    if (!name.empty() && name != "." && name != "..") {
      // Files come a folder at a time: the one just asked about is at hand.
      if (at_ == nullptr || rel.compare(0, cut, atDir_) != 0) {
        atDir_ = rel.substr(0, cut);
        const auto [known, isNew] = dirs_.try_emplace(atDir_);
        if (isNew) known->second = listed(root_ / pathOf(atDir_));
        at_ = &known->second;
      }
      if (at_->absent) return true;
#if defined(_WIN32)
      if (at_->names.count(pathOf(name).native()) != 0) return false;
#else
      if (at_->names.count(name) != 0) return false;
#endif
    }
    std::error_code ec;
    return !std::filesystem::exists(root_ / pathOf(rel), ec);
  }

private:
  struct Folder {
    std::unordered_set<std::filesystem::path::string_type> names;
    bool absent = false;
  };

  static Folder listed(const std::filesystem::path& dir) {
    Folder out;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
      out.names.insert(it->path().filename().native());
    // A folder that is not there holds none of its files. A demo names the
    // whole organ and ships a part of it: most of what Nancy's names is in
    // folders it does not have, and each of those files was asked for on its
    // own.
    std::error_code dirEc;
    out.absent = !std::filesystem::is_directory(dir, dirEc);
    return out;
  }

  std::filesystem::path root_;
  std::unordered_map<std::string, Folder> dirs_;  // by the folder's name in the definition
  std::string atDir_;
  const Folder* at_ = nullptr;
};

// Iterate rows of every <ObjectList ObjectType="table"> block (exact-case
// match; CODM matching lives in parseCodm which is case-insensitive).
template <typename Fn>
void forEachRow(const pugi::xml_node& odfRoot, const char* table, Fn&& fn) {
  for (pugi::xml_node list : odfRoot.children()) {
    if (list.type() != pugi::node_element) continue;
    if (lower(list.name()) != "objectlist") continue;
    if (std::string(list.attribute("ObjectType").value()) != table) continue;
    for (pugi::xml_node row : list.children()) {
      if (row.type() != pugi::node_element) continue;
      fn(row);
    }
  }
}

bool isEncryptedFile(const std::string& file) {
  return hasSuffixInsensitive(file, ".hbw") || hasSuffixInsensitive(file, ".hbx");
}

// A definition with nothing but its general table, which says whose organ it
// is, or "" where that takes the whole file. The programs that write the
// format put that table first or last, beside up to 80 MB of others.
std::string generalTableOnly(const std::string& path) {
  constexpr std::streamoff kPiece = 64 * 1024;
  std::ifstream f(pathOf(path), std::ios::binary | std::ios::ate);
  const std::streamoff size = f ? static_cast<std::streamoff>(f.tellg()) : 0;
  if (size < 4 * kPiece) return {};
  std::string pieces[2];
  for (int i = 0; i < 2; ++i) {
    pieces[i].resize(static_cast<size_t>(kPiece));
    f.seekg(i == 0 ? std::streamoff{0} : size - kPiece);
    if (!f.read(pieces[i].data(), kPiece)) return {};
  }
  const size_t tables = pieces[0].find("<ObjectList");
  if (tables == std::string::npos || pieces[0].rfind("<Hauptwerk FileFormat=\"Organ\"", tables) == std::string::npos) return {};
  for (const auto& piece : pieces) {
    const size_t from = piece.find("<ObjectList ObjectType=\"_General\">");
    const size_t to = from == std::string::npos ? from : piece.find("</ObjectList>", from);
    if (to == std::string::npos) continue;
    std::string alone = pieces[0].substr(0, tables) + piece.substr(from, to - from) + "</ObjectList></Hauptwerk>";
    if (pugi::xml_document doc; doc.load_string(alone.c_str())) return alone;
  }
  return {};
}

void reportEncrypted(OrganModel& model, OdfDiagnostics& diag, const std::string& file) {
  if (file.empty()) return;
  model.hasEncryptedSamples = true;
  if (std::find(diag.encryptedSamples.begin(), diag.encryptedSamples.end(), file) ==
      diag.encryptedSamples.end())
    diag.encryptedSamples.push_back(file);
}

// Every encrypted file a field below `node` names.
void findEncrypted(const pugi::xml_node& node, OrganModel& model, OdfDiagnostics& diag) {
  for (const pugi::xml_node child : node.children()) {
    if (std::strstr(child.name(), "Filename") != nullptr)
      if (const std::string file = trim(child.child_value()); isEncryptedFile(file)) reportEncrypted(model, diag, file);
    findEncrypted(child, model, diag);
  }
}

// A drawstop latches, whatever the definition says (#445).
//
// Pekela's demo definition marks sixteen of its drawstops, its couplers and
// its tremulant Latching N: each knob, and the stop switch it drives, is
// momentary, so the stop sounds while the mouse is held and goes in when it
// is let go. The other players read every drawstop as latching, and no other
// definition we hold marks one momentary, Wildervank from the same builder
// included.
//
// A drawstop here is a drawn, clickable switch upstream of a stop's
// controlling switch through plain follows (engage 1, disengage 2, no
// condition). The momentary switches on that path latch: the knob and the
// stop switches between it and the node. The node itself is left alone, as
// every set wires it as a momentary follower. A toggling link (a reversible
// piston) is no follow and stops the walk, and so does a switch that reaches
// more than one stop: a Tutti or a general is a registration aid, and a
// momentary one stays a button.
void latchDrawstops(OrganModel& model, OdfDiagnostics& diag) {
  std::unordered_map<Id, std::vector<Id>> feeders;
  for (const auto& l : model.switchLinkages)
    if (l.sourceSwitchId != l.destSwitchId && l.sourceWhenEngaged && l.conditionSwitchId == 0 &&
        l.engageAction == 1 && l.disengageAction == 2)
      feeders[l.destSwitchId].push_back(l.sourceSwitchId);
  if (feeders.empty()) return;

  auto drawn = [&model](Id id) {
    const auto it = model.switches.find(id);
    return it != model.switches.end() && it->second.clickable && it->second.dispInstanceId != 0;
  };
  // Every switch upstream of `node`, `node` left out; none past `stopAt`.
  std::vector<Id> queue;
  std::unordered_set<Id> seen;
  auto upstream = [&](Id node, const std::unordered_set<Id>* stopAt) {
    queue.assign(1, node);
    seen.clear();
    seen.insert(node);
    for (size_t head = 0; head < queue.size() && queue.size() < 4096; ++head) {
      const auto it = feeders.find(queue[head]);
      if (it == feeders.end()) continue;
      for (Id up : it->second) {
        if (!seen.insert(up).second) continue;
        if (stopAt != nullptr && stopAt->count(up) != 0) continue;
        queue.push_back(up);
      }
    }
    queue.erase(queue.begin());
  };

  std::unordered_set<Id> nodes;
  for (const auto& [stopId, stop] : model.stops)
    if (stop.controllingSwitchId != 0) nodes.insert(stop.controllingSwitchId);

  // The switches that reach more than one stop.
  std::unordered_map<Id, int> reach;
  for (Id node : nodes) {
    upstream(node, nullptr);
    for (Id id : queue) ++reach[id];
  }
  std::unordered_set<Id> aids;
  for (const auto& [id, n] : reach)
    if (n > 1) aids.insert(id);

  std::vector<Id> latched;
  for (Id node : nodes) {
    upstream(node, &aids);
    if (aids.count(node) != 0) continue;
    std::vector<Id> path(queue.begin(), queue.end());
    if (drawn(node)) path.push_back(node);
    if (std::none_of(path.begin(), path.end(), drawn)) continue;
    for (Id id : path) {
      auto it = model.switches.find(id);
      if (it == model.switches.end() || it->second.latching) continue;
      it->second.latching = true;
      latched.push_back(id);
    }
  }
  std::sort(latched.begin(), latched.end());

  // A latched knob follows the stop switch it draws (#920). Pekela's knobs, one
  // on each page, drive the stop switch with no link back: a momentary knob
  // needs none, as it goes in by itself. Latched, it would stay out when a
  // general cancel or a combination moves the stop switch, which is the one
  // the combinations hold. A latching stop's knobs are wired both ways, and a
  // link back gives a latched knob the same wiring.
  const std::unordered_set<Id> isLatched(latched.begin(), latched.end());
  std::set<std::pair<Id, Id>> linked;
  for (const auto& l : model.switchLinkages) linked.insert({l.sourceSwitchId, l.destSwitchId});
  std::vector<SwitchLinkage> back;
  for (const auto& l : model.switchLinkages) {
    const Id knob = l.sourceSwitchId, stop = l.destSwitchId;
    if (isLatched.count(knob) == 0 || isLatched.count(stop) == 0 || !drawn(knob)) continue;
    if (!l.sourceWhenEngaged || l.conditionSwitchId != 0 || l.engageAction != 1 || l.disengageAction != 2) continue;
    if (!linked.insert({stop, knob}).second) continue;
    SwitchLinkage follow;
    follow.sourceSwitchId = stop;
    follow.destSwitchId = knob;
    back.push_back(follow);
  }
  model.switchLinkages.insert(model.switchLinkages.end(), back.begin(), back.end());
  diag.latchedDrawstops = std::move(latched);
}

} // namespace

// Forward: CODM ObjectList compiler (defined at end of file).
bool parseCodm(const pugi::xml_node& odfRoot, const OdfLoader::Options& odfOpts,
               OrganModel& model, OdfDiagnostics& diag);

OdfType OdfLoader::detectType(const std::string& xmlHead, const std::string& fileName) {
  auto has = [&](const char* s) { return xmlHead.find(s) != std::string::npos; };
  if (fileName.find("CustomOrgan") != std::string::npos ||
      has("FileFormat=\"CustomOrgan\"") || has("CustomOrgan_Hauptwerk"))
    return OdfType::Codm;
  if (fileName.find("Organ_Hauptwerk") != std::string::npos ||
      has("FileFormat=\"Organ\"") || has("Organ_Hauptwerk") || has("_General"))
    return OdfType::Full;
  return OdfType::Unknown;
}

bool OdfLoader::load(const std::string& odfPath, const Options& opts,
                     OrganModel& outModel, OdfDiagnostics& outDiag, ProgressFn progress) {
  (void)progress;
  std::string organ;
  if (isGrandOrgueDefinition(odfPath)) {
    if (!readFile(pathOf(odfPath), organ)) {
      outDiag.errors.emplace_back("cannot open " + odfPath);
      return false;
    }
    // One of the program's own: GrandOrgue's text, with sections beside its.
    if (const std::string text = grandOrgueText(organ); OrganEdits::inText(text)) {
      const OrganText file(text);
      if (OrganEdits::isOne(file)) {
        std::vector<std::string> notes;
        const OrganEdits edits = opts.edits != nullptr ? *opts.edits : OrganEdits::read(file, notes);
        for (const auto& n : notes) outDiag.warnings.emplace_back("organ file: " + n);
        return loadChanged(odfPath, organ, true, edits, opts, outModel, outDiag);
      }
    }
  }
  if (opts.edits != nullptr && !opts.headerOnly) return loadChanged(odfPath, organ, false, *opts.edits, opts, outModel, outDiag);
  return loadPlain(odfPath, organ, opts, outModel, outDiag);
}

namespace {

std::string folderOf(const std::string& path) { return utf8Of(pathOf(path).parent_path()); }

// Where an organ is that a file names: there, or beside the file, or wherever
// the program finds it. Empty when it is nowhere.
std::string placeOf(const std::string& file, const std::string& name, Id id, const std::string& from,
                    const OdfLoader::Options& opts) {
  std::error_code ec;
  if (!file.empty())
    for (const auto& p : {pathOf(file), pathOf(folderOf(from)) / pathOf(file)})
      if (std::filesystem::is_regular_file(p, ec)) return utf8Of(p);
  return opts.findOrgan ? opts.findOrgan(name, id) : std::string();
}

}  // namespace

bool OdfLoader::loadChanged(const std::string& odfPath, const std::string& organ, bool ownFile,
                            const OrganEdits& edits, const Options& opts, OrganModel& outModel,
                            OdfDiagnostics& outDiag) {
  if (opts.headerOnly && edits.organId != 0) {
    outModel = OrganModel{};
    outModel.organName = edits.name;
    outModel.uniqueOrganId = edits.organId;
    return true;
  }
  auto kept = std::make_shared<EditedOrgan>();
  Options plain = opts;
  plain.edits = nullptr;
  if (ownFile && !edits.baseFile.empty()) {
    const std::string base = placeOf(edits.baseFile, edits.baseName, edits.baseId, odfPath, opts);
    if (base.empty()) {
      outDiag.errors.emplace_back("this organ is made from " + (edits.baseName.empty() ? edits.baseFile : edits.baseName) +
                                  ", which is not installed");
      return false;
    }
    plain.organRootDir = deriveOrganRoot(base);
    plain.depth = opts.depth + 1;
    if (plain.depth > 4 || !load(base, plain, outModel, outDiag)) {
      if (outDiag.errors.empty()) outDiag.errors.emplace_back("this organ is made from itself");
      return false;
    }
    if (outModel.edited != nullptr) {
      outDiag.errors.emplace_back("this organ is made from " + edits.baseName + ", which is a changed organ itself");
      return false;
    }
    kept->baseFile = base;
  } else {
    if (!loadPlain(odfPath, organ, plain, outModel, outDiag)) return false;
    if (!ownFile) kept->baseFile = odfPath;
  }
  if (ownFile) kept->file = odfPath;
  kept->edits = edits;
  kept->loadedRanks = edits.ranks;
  kept->base = outlineOf(outModel);

  const OrganOpener open = opts.openOrgan ? opts.openOrgan : [&](const OrganEdits::Source& from, std::string& whyNot) {
    OpenedOrgan out;
    const std::string file = placeOf(from.file, from.name, from.organId, odfPath, opts);
    if (file.empty()) return out;
    if (opts.depth > 3) {
      whyNot = "the two organs take stops from each other";
      return out;
    }
    Options other;
    other.organRootDir = deriveOrganRoot(file);
    other.findOrgan = opts.findOrgan;
    other.rootOf = opts.rootOf;
    other.controlsAtRest = opts.controlsAtRest;
    other.notesInFiles = opts.notesInFiles;
    other.recipes = opts.recipes;
    other.depth = opts.depth + 1;
    auto model = std::make_shared<OrganModel>();
    OdfDiagnostics diag;
    OdfLoader loader;
    if (!loader.load(file, other, *model, diag)) {
      whyNot = diag.errors.empty() ? "it cannot be read" : diag.errors.front();
      return out;
    }
    if (opts.controlsAtRest) out.atRest = opts.controlsAtRest(*model);
    out.root = model->edited != nullptr && !model->edited->baseFile.empty() ? deriveOrganRoot(model->edited->baseFile) : other.organRootDir;
    if (opts.rootOf)
      if (auto elsewhere = opts.rootOf(*model, out.root); !elsewhere.empty()) out.root = std::move(elsewhere);
    if (model->tunedAsRecorded && opts.notesInFiles) out.recorded = scaleInFiles(*model, opts.notesInFiles(*model, someOfEachNote(*model), out.root));
    out.model = std::move(model);
    return out;
  };
  // What comes to it from elsewhere is tuned to its own pipes.
  std::optional<ScaleCents> scale;
  if (outModel.tunedAsRecorded && !edits.ranks.empty() && opts.notesInFiles)
    scale = scaleInFiles(outModel, opts.notesInFiles(outModel, someOfEachNote(outModel), plain.organRootDir));
  std::vector<std::string> notes;
  kept->samples = applyEdits(edits, opts.editsFolder.empty() ? folderOf(odfPath) : opts.editsFolder, open, outModel, notes, scale);
  for (const auto& n : notes) outDiag.warnings.emplace_back("organ file: " + n);
  outModel.edited = std::move(kept);
  return true;
}

bool OdfLoader::loadPlain(const std::string& odfPath, const std::string& organ, const Options& opts,
                          OrganModel& outModel, OdfDiagnostics& outDiag) {
  // A jOrgan disposition is converted by the jOrgan module (src/mp_jorgan).
  if (isJOrganDisposition(odfPath)) {
    JOrganImportReport j = convertJOrgan(odfPath, "", opts.headerOnly);
    if (!j.ok) {
      outDiag.errors.emplace_back(j.error);
      return false;
    }
    for (const auto& n : j.notes) outDiag.warnings.emplace_back("jOrgan import: " + n);
    const bool ok = loadFromXmlString(std::move(j.xml), odfPath, opts, outModel, outDiag);
    outModel.everyKeyboardPlayable = true;
    return ok;
  }
  // A GrandOrgue definition is converted to the equivalent definition in
  // memory and loaded as that; nothing past this point knows the difference.
  if (isGrandOrgueDefinition(odfPath)) {
    const auto slash = odfPath.find_last_of("/\\");
    pugi::xml_document definition;
    const GrandOrgueImportReport go = convertGrandOrgueText(
        organ, slash == std::string::npos ? "." : odfPath.substr(0, slash), opts.headerOnly, &definition);
    if (!go.ok) {
      outDiag.errors.emplace_back(go.error);
      return false;
    }
    // It opened with a console and stayed silent (D#1757).
    if (go.noSamples && !opts.recipes && !opts.headerOnly) {
      outDiag.errors.emplace_back("this organ has no samples, only the names of synthetic stops");
      return false;
    }
    for (const auto& n : go.notes) outDiag.warnings.emplace_back("GrandOrgue import: " + n);
    const bool ok = loadFromDocument(definition, {}, odfPath, opts, outModel, outDiag);
    // Its keyboards are all manuals (#638).
    outModel.everyKeyboardPlayable = true;
    outModel.tunedAsRecorded = true;
    // Its swell boxes follow GrandOrgue's level law (#774).
    for (auto& [id, e] : outModel.enclosures) e.linearAmplitude = true;
    // The pitch swings in proportion to the level: a pipe's level swing over
    // the recorded waveform's own (tremulantAmpSwing) scales that waveform's
    // pitch swing (tremulantPitchSwingSemitones). GrandOrgue's default 15%
    // swings 8.4 cents, 6% swings 3.4.
    if (opts.grandOrgueTremulantPitch)
      for (auto& [pipeId, mod] : outModel.tremulantPipes)
        mod.pitchDepthPct = 100.0 * std::pow(10.0, mod.ampDepthDb / 20.0);
    // The shade filter a definition gets when its EnclosurePipe rows state
    // nothing (the compact defaults): closed, 12 dB down from 1 kHz to
    // 5.5 kHz; open, out of the way. The level stays GrandOrgue's.
    if (opts.grandOrgueSwellFilter)
      for (auto& [id, e] : outModel.enclosures) {
        e.closedMaxHz = 1000.0;
        e.closedMinHz = 5500.0;
        e.closedShelfDb = 12.0;
        e.openMaxHz = 200.0;
        e.openMinHz = 15000.0;
      }
    return ok;
  }
  std::string xml;
  if (opts.headerOnly) xml = generalTableOnly(odfPath);
  if (xml.empty() && !readFile(pathOf(odfPath), xml)) {
    outDiag.errors.emplace_back("cannot open ODF file: " + odfPath);
    return false;
  }
  return loadFromXmlString(std::move(xml), odfPath, opts, outModel, outDiag);
}

bool OdfLoader::loadFromXmlString(std::string xml, const std::string& fileNameHint,
                                  const Options& opts, OrganModel& outModel,
                                  OdfDiagnostics& outDiag) {
  outModel = OrganModel{};

  // A definition encrypted for another program starts with its own marker,
  // not XML. Said plainly: a parse error at offset 53 reads as a broken file.
  if (xml.rfind("\xff\xff\xff\xffHPWF", 0) == 0 || (isEncryptedFile(fileNameHint) && xml.find('<') != 0 &&
                                                      xml.rfind("<?xml", 0) != 0 && xml.rfind("\xef\xbb\xbf", 0) != 0)) {
    outDiag.errors.emplace_back(
        "This organ definition is encrypted (.hbx). Encrypted definitions can only be opened by the "
        "program they were encrypted for.");
    return false;
  }

  // Parsed where it lies, without a second copy: the document points into the
  // text, and the text is no longer itself.
  const std::string head = xml.substr(0, 4096);
  pugi::xml_document doc;
  const auto parseResult =
      doc.load_buffer_inplace(xml.data(), std::strlen(xml.c_str()), pugi::parse_default, pugi::encoding_utf8);
  if (!parseResult) {
    outDiag.errors.emplace_back(std::string("XML parse error at offset ") +
                                std::to_string(parseResult.offset) + ": " +
                                parseResult.description());
    return false;
  }
  return loadFromDocument(doc, head, fileNameHint, opts, outModel, outDiag);
}

bool OdfLoader::loadFromDocument(const pugi::xml_document& doc, const std::string& head, const std::string& fileNameHint,
                                 const Options& opts, OrganModel& outModel, OdfDiagnostics& outDiag) {
  outModel = OrganModel{};

  // Root is <Hauptwerk> in both formats (FileFormat attr selects the
  // vocabulary). A bare table-root fragment (unit tests, SQLite exports)
  // is accepted as a degenerate single-table document.
  pugi::xml_node docEl = doc.document_element();
  pugi::xml_node odfRoot = docEl;
  const bool formatFrom5 = docEl.attribute("FileFormatVersion").as_double() >= 5.0;
  const std::string docName = docEl.name();
  const std::string fileFormat = docEl.attribute("FileFormat").value();
  if (docName == "Hauptwerk" && fileFormat == "CustomOrgan")
    outModel.odfType = OdfType::Codm;
  else if (docName == "Hauptwerk")
    outModel.odfType = OdfType::Full;
  else if (docName == "Organ_Hauptwerk_xml")
    outModel.odfType = OdfType::Full;
  else if (docName == "CustomOrgan_Hauptwerk_xml")
    outModel.odfType = OdfType::Codm;
  else
    outModel.odfType = detectType(head, fileNameHint);

  if (outModel.odfType == OdfType::Unknown) {
    outDiag.errors.emplace_back("Unknown ODF type: not Full (*.Organ_Hauptwerk_xml) nor CODM (*.CustomOrgan_Hauptwerk_xml)");
    return false;
  }

  // CODM files take the ObjectList compiler, never the full-ODF tables.
  if (outModel.odfType == OdfType::Codm)
    return parseCodm(odfRoot, opts, outModel, outDiag);

  // Version 3 of the format wrote table names in lower case ("_general",
  // "keyboardkey": Cembalo Mietke). They are given the spelling the tables
  // are read by.
  {
    std::unordered_map<std::string, std::string> byLower;
    for (const auto& name : knownTables()) byLower[lower(name)] = name;
    for (pugi::xml_node list : odfRoot.children()) {
      if (list.type() != pugi::node_element || lower(list.name()) != "objectlist") continue;
      pugi::xml_attribute type = list.attribute("ObjectType");
      const std::string name = type.value();
      if (name.empty() || knownTables().count(name) != 0) continue;
      const auto it = byLower.find(lower(name));
      if (it != byLower.end()) type.set_value(it->second.c_str());
    }
  }

  std::unordered_set<std::string> asked;
  if (opts.reportUnreadFields) fieldsAskedFor = &asked;

  // Unknown tables: warn + record, never fail (ADR-002).
  {
    std::unordered_set<std::string> seen;
    for (pugi::xml_node list : odfRoot.children()) {
      if (list.type() != pugi::node_element) continue;
      if (lower(list.name()) != "objectlist") continue;
      const std::string name = list.attribute("ObjectType").value();
      if (name.empty() || knownTables().count(name) != 0 || seen.count(name) != 0) continue;
      seen.insert(name);
      outModel.unknownTables.push_back(name);
      // Warn only when the table has rows. Hauptwerk writes many object lists
      // as empty placeholders -- all 22 sets on hand carry ReversiblePiston,
      // ExternalRank, SwitchExclusiveSelectGroup and three more with nothing
      // in them -- and a warning for a list with no content reads as an
      // unsupported feature. It sent a whole implementation plan after six
      // features no set here uses. A table that DOES have rows is the case
      // worth hearing about, and it says how many, so it stands out.
      size_t rows = 0;
      for (pugi::xml_node row : list.children())
        if (row.type() == pugi::node_element) ++rows;
      if (rows > 0)
        outDiag.warnings.emplace_back("unknown table preserved (forward-compat): " +
                                      name + " -- " + std::to_string(rows) +
                                      " row(s) ignored");
    }
  }

  // ---- M1.1: _General (required for full ODF) ----
  {
    bool found = false;
    forEachRow(odfRoot, "_General", [&](pugi::xml_node row) {
      if (found) return;
      found = true;
      outModel.organName = field(row, "Identification_Name", "c");
      outModel.church = field(row, "OrganInfo_Location", "e");
      outModel.builder = field(row, "OrganInfo_Builder", "f");
      outModel.uniqueOrganId = fieldInt(row, "Identification_UniqueOrganID", "b", 0);
      outModel.organVersion = field(row, "Control_OrganVersion", "u");
      outModel.basePitchHz = fieldDouble(row, "AudioEngine_BasePitchHz", "n1", 440.0);
      outModel.basePitchDeclared =
          !trim(field(row, "AudioEngine_BasePitchHz", "n1")).empty() && outModel.basePitchHz > 0.0;
      // A zero here means "not stated", not "silence". The Barton theatre
      // consoles write 0, and taking it literally tuned every pipe to 0 Hz --
      // an organ that loads, draws and plays nothing audible.
      if (!(outModel.basePitchHz > 0.0)) outModel.basePitchHz = 440.0;
      // The producer's own output trim, so two sets recorded at different
      // levels play at a comparable loudness. Every set we have declares one
      // and they are not all zero: Azzio +2 dB, Raszczyce -4 dB. Ignoring it
      // leaves a 6 dB step between sets that the producer meant to remove.
      outModel.audioOutputTrimDb =
          fieldDouble(row, "AudioOut_AmplitudeLevelAdjustDecibels", nullptr, 0.0);
      // The console screen each layout was drawn for. Sets built from the
      // custom-organ template park unused pieces beyond it, where the host's
      // window never shows them.
      outModel.consoleWidthPx[0] = fieldInt(row, "Display_ConsoleScreenWidthPixels", "l", 0);
      outModel.consoleHeightPx[0] = fieldInt(row, "Display_ConsoleScreenHeightPixels", "m", 0);
      outModel.consoleWidthPx[1] =
          fieldInt(row, "Display_AlternateConsoleScreenLayout1_WidthPixels", "n", 0);
      outModel.consoleHeightPx[1] =
          fieldInt(row, "Display_AlternateConsoleScreenLayout1_HeightPixels", "p", 0);
      outModel.consoleWidthPx[2] =
          fieldInt(row, "Display_AlternateConsoleScreenLayout2_WidthPixels", "q", 0);
      outModel.consoleHeightPx[2] =
          fieldInt(row, "Display_AlternateConsoleScreenLayout2_HeightPixels", "r", 0);
      outModel.consoleWidthPx[3] =
          fieldInt(row, "Display_AlternateConsoleScreenLayout3_WidthPixels", "s", 0);
      outModel.consoleHeightPx[3] =
          fieldInt(row, "Display_AlternateConsoleScreenLayout3_HeightPixels", "t", 0);
    });
    if (!found)
      outDiag.errors.emplace_back("missing required table: _General");
    // Asked only who this organ is; that is now known.
    if (opts.headerOnly) return outDiag.ok();
  }

  // ---- M1.1: Sample table -> registry ----
  forEachRow(odfRoot, "Sample", [&](pugi::xml_node row) {
    SampleRef s;
    s.sampleId = fieldInt(row, "SampleID", "a", 0);
    s.packageId = field(row, "InstallationPackageID", "b");
    s.fileName = field(row, "SampleFilename", "c");
    // Encrypted is the file itself: nothing but the program it was encrypted
    // for can read it. A licence flag is the publisher asking for its licence
    // before the plain files are used -- a different thing, and a question
    // for the player (ADR-003).
    s.encrypted = isEncryptedFile(s.fileName);
    // The field holds the number of the licence a file needs, 0 for none:
    // St. Maximin writes 1 on its releases and 2440 on its attacks.
    const std::string licence = field(row, "LicenceSerialNumRequiredForSampleFile", "h");
    const char lc = licence.empty() ? 'n' : static_cast<char>(std::tolower(static_cast<unsigned char>(licence[0])));
    const bool licenceNumbered =
        lc == 'y' || lc == 't' || (lc != 'n' && lc != 'f' && std::strtod(licence.c_str(), nullptr) != 0.0);
    s.licenceRequired = !s.encrypted && licenceNumbered;
    if (s.licenceRequired) outModel.hasLicensedSamples = true;
    s.pitchHz = fieldDouble(row, "Pitch_ExactSamplePitch", "g", 0.0);
    s.installationPackageId = fieldInt(row, "InstallationPackageID", "b", 0);
    s.midiNote = fieldInt(row, "Pitch_NormalMIDINoteNumber", "f", isCompact(row) ? 0 : -1);
    // Which of those fields the set means. Friesach declares code 1 on 11400
    // of its 12146 samples and leaves every pitch field empty, so a loader
    // that reads the fields and not the code learns nothing from it at all.
    s.pitchMethodCode = fieldInt(row, "Pitch_SpecificationMethodCode", "d", isCompact(row) ? 1 : -1);
    s.rankBasePitch64ftHarmonicNum =
        fieldInt(row, "Pitch_RankBasePitch64ftHarmonicNum", "e", isCompact(row) ? 0 : 8);
    if (s.sampleId != 0) outModel.samples[s.sampleId] = s;
    if (s.encrypted) reportEncrypted(outModel, outDiag, s.fileName);
  });

  // Encrypted *Filename fields anywhere else (nested spots, ADR-003). The
  // tables left out are read above or name no files, and they are nine tenths
  // of a definition.
  {
    static const std::unordered_set<std::string> leftOut = {
        "Sample", "Pipe_SoundEngine01", "Pipe_SoundEngine01_Layer", "Pipe_SoundEngine01_AttackSample",
        "Pipe_SoundEngine01_ReleaseSample", "Switch", "SwitchLinkage", "ImageSetInstance", "CombinationElement",
        "EnclosurePipe", "TremulantWaveformPipe"};
    for (const pugi::xml_node list : odfRoot.children())
      if (leftOut.count(list.attribute("ObjectType").value()) == 0) findEncrypted(list, outModel, outDiag);
  }
  if (outModel.hasEncryptedSamples)
    // Said plainly, and without an internal issue number: a player reading
    // this needs to know the set cannot be opened by anything but the program
    // it was encrypted for, and that nothing here is broken.
    outDiag.warnings.emplace_back(
        "This set's samples are encrypted (.hbw/.hbx). Encrypted sets can only "
        "be played by the program they were encrypted for.");

  // ---- M1.2 validator: missing WAVs on disk ----
  // SampleFilename is relative to the sample's OWN installation package, not
  // to the set root (see resolvePath in SampleLibrary.cpp, which resolves the
  // same samples for real at load time) -- so a package-bearing sample has to
  // be checked under OrganInstallationPackages/<id>, the same place the
  // loader will actually look, or every packaged sample reports missing
  // regardless of whether it truly is.
  if (!opts.organRootDir.empty()) {
    // A GrandOrgue definition shipped in a Hauptwerk package at its top level,
    // beside OrganInstallationPackages, names its samples from inside that
    // folder: "./001629/Ped_04_Diapason 8/036-c.wav". Its author meant it to
    // sit in there; read from where it is, the samples are under it.
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path root = pathOf(opts.organRootDir);
    std::map<std::string, bool> movedFolder;  // first folder -> found under the packages
    for (auto& [id, s] : outModel.samples) {
      (void)id;
      if (s.installationPackageId != 0 || s.fileName.empty()) continue;
      std::string rel = s.fileName;
      std::replace(rel.begin(), rel.end(), '\\', '/');
      while (rel.rfind("./", 0) == 0) rel.erase(0, 2);
      const auto slash = rel.find('/');
      if (slash == std::string::npos) continue;
      const std::string first = rel.substr(0, slash);
      auto known = movedFolder.find(first);
      if (known == movedFolder.end())
        known = movedFolder.emplace(first, !fs::exists(root / pathOf(first), ec) &&
                                               fs::is_directory(root / "OrganInstallationPackages" / pathOf(first), ec))
                    .first;
      if (known->second) s.fileName = "OrganInstallationPackages/" + rel;
    }
    DiskIndex disk(opts.organRootDir);
    for (const auto& [id, s] : outModel.samples) {
      (void)id;
      if (s.encrypted || s.fileName.empty()) continue;
      std::string rel = s.fileName;
      if (s.installationPackageId > 0)
        rel = "OrganInstallationPackages/" + packageDirName(s.installationPackageId) +
              "/" + rel;
      if (disk.missing(rel))
        outDiag.missingSampleFiles.push_back(s.fileName);
    }
  }

  // ---- M1.2: Rank table ----
  forEachRow(odfRoot, "Rank", [&](pugi::xml_node row) {
    Rank r;
    r.rankId = fieldInt(row, "RankID", "a", 0);
    r.name = field(row, "Name", "b");
    if (r.rankId != 0) outModel.ranks[r.rankId] = std::move(r);
  });
  // A GrandOrgue set's windchest groups, carried through its conversion (#136).
  forEachRow(odfRoot, "MasterpieceRankWindchest", [&](pugi::xml_node row) {
    const Id rankId = fieldInt(row, "RankID", "a", 0);
    const std::string name = field(row, "Name", "b");
    if (rankId != 0 && !name.empty()) outModel.rankWindchests[rankId] = name;
  });
  // A GrandOrgue set's noise effects: its ranks that take no retuning (#1161).
  forEachRow(odfRoot, "MasterpieceNoiseEffect", [&](pugi::xml_node row) {
    const auto it = outModel.ranks.find(fieldInt(row, "RankID", "a", 0));
    if (it != outModel.ranks.end()) it->second.noiseEffect = true;
  });
  // What the program makes a rank from that has no recordings.
  forEachRow(odfRoot, "MasterpieceRankRecipe", [&](pugi::xml_node row) {
    const auto it = outModel.ranks.find(fieldInt(row, "RankID", "a", 0));
    const std::string key = field(row, "Key", "b");
    if (it == outModel.ranks.end() || key.empty()) return;
    it->second.generated = true;
    it->second.recipe[key] = field(row, "Value", "c");
  });

  // ---- M1.2: Pipe table (linked into ranks) ----
  // Count first: vectors must not reallocate after pipeById takes addresses.
  {
    std::unordered_map<Id, size_t> pipeCount;
    forEachRow(odfRoot, "Pipe_SoundEngine01", [&](pugi::xml_node row) {
      pipeCount[fieldInt(row, "RankID", "b", 0)]++;
    });
    for (auto& [id, rank] : outModel.ranks) {
      const auto it = pipeCount.find(id);
      if (it != pipeCount.end()) rank.pipes.reserve(it->second);
    }
  }
  std::unordered_map<Id, Pipe*> pipeById;
  // Per rank, its pipes on tuning scheme 4 and all its pipes (#1161).
  std::unordered_map<Id, std::pair<size_t, size_t>> untunedPipes;
  forEachRow(odfRoot, "Pipe_SoundEngine01", [&](pugi::xml_node row) {
    Pipe p;
    p.pipeId = fieldInt(row, "PipeID", "a", 0);
    const Id rankId = fieldInt(row, "RankID", "b", 0);
    {
      auto& [untuned, all] = untunedPipes[rankId];
      ++all;
      if (fieldInt(row, "Pitch_Tempered_BaseTuningSchemeCode", "e", 1) == 4) ++untuned;
    }
    p.midiNote = fieldInt(row, "NormalMIDINoteNumber", "d", 60);
    p.palletSwitchId = fieldInt(row, "ControllingPalletSwitchID", "c", 0);
    p.baseTuningDeviationCents =
        fieldDouble(row, "Pitch_Tempered_BaseTuningDeviation", "g", 0.0);
    // The pipe's random tuning error under a temperament (#808): the largest
    // error in percent of a semitone (cents) and in hertz, and the share of
    // pipes that err by less. Both limits bound the error: a pipe with either
    // at 0 stays in tune (#1050).
    p.tuningErrorMaxCents = std::max(
        0.0, fieldDouble(row, "Pitch_Tempered_RandomTuningError_MaxDetuningPctSemitones", "i", 0.0));
    p.tuningErrorMaxHz = std::max(
        0.0, fieldDouble(row, "Pitch_Tempered_RandomTuningError_MaxDetuningHz", "j", 0.0));
    if (p.tuningErrorMaxCents > 0.0 && p.tuningErrorMaxHz > 0.0)
      p.tuningErrorUnit = randomTuningUnit(
          static_cast<uint64_t>(fieldInt(row, "PipeID", "a", 0)),
          fieldInt(row, "Pitch_Tempered_RandomTuningError_IndexGeneratingProbabilityFn", "k", 4),
          fieldDouble(row, "Pitch_Tempered_RandomTuningError_ProbPctOfDetuningByLessThanMax", "h", 99.0));
    // What this pipe does to the wind: where it draws from, where it exhausts
    // to, and how much it draws. The flow rate is the number that makes a
    // 32-foot reed sag the organ and a 2-foot flute not: on Nancy it varies by
    // more than an order of magnitude within a single rank.
    p.windMassFlowKgPerSec = fieldDouble(
        row, "WindSupply_MassFlowRateKilogramsPerSecAtReferencePressureDiff", "t",
        0.0);
    p.windAirConsumption = p.windMassFlowKgPerSec; // the CODM path's own name
    p.windSourceCompartmentId =
        fieldInt(row, "WindSupply_SourceWindCompartmentID", "r", 0);
    p.windOutputCompartmentId =
        fieldInt(row, "WindSupply_OutputWindCompartmentID", "s", 0);
    p.windRefPressureInches =
        fieldDouble(row, "WindSupply_ReferencePressureDifferenceInches", "u", 1.0);
    if (p.windRefPressureInches <= 0.0) p.windRefPressureInches = 1.0;
    // Absent, not "equal to 8": defaulting to 8 and then treating 8 as
    // permission to look at the other field cannot tell a rank that really is
    // a unison from one that said nothing. A set declaring a tempered 8 and a
    // plain 32 would be read as 32 -- two octaves up, on a rank whose own
    // definition says otherwise. Sentinel 0 means absent, and only absent
    // falls through.
    p.basePitch64ftHarmonicNum =
        fieldInt(row, "Pitch_Tempered_RankBasePitch64ftHarmonicNum", "f", 0);
    if (p.basePitch64ftHarmonicNum <= 0)
      p.basePitch64ftHarmonicNum =
          fieldInt(row, "Pitch_RankBasePitch64ftHarmonicNum", nullptr, 0);
    if (p.basePitch64ftHarmonicNum <= 0) p.basePitch64ftHarmonicNum = 8;
    // The pitch this pipe sounded on the instrument that was sampled. Kept
    // separate from the sample's own recorded pitch: the difference between
    // the two IS the pipe's detuning, and a set that records a pipe slightly
    // out of tune means it.
    p.originalOrganPitchHz =
        fieldDouble(row, "Pitch_OriginalOrgan_PitchHz", "m", 0.0);
    // The drift of this pipe's share of its tremulant (#806).
    p.tremDepthRandom.on =
        fieldBool(row, "TremulantDepthRandomisation_RandomiseTremDepth", "f1", false);
    if (p.tremDepthRandom.on) {
      p.tremDepthRandom.accel = fieldDouble(
          row, "TremulantDepthRandomisation_PositiveAcceleratingCoeff", "g1", 0.0);
      p.tremDepthRandom.damping = fieldDouble(
          row, "TremulantDepthRandomisation_PositiveDampingCoeff", "h1", 0.0);
      p.tremDepthRandom.fn = fieldInt(
          row, "TremulantDepthRandomisation_IndexGeneratingProbabilityFn", "i1", 0);
      p.tremDepthRandom.maxPct = fieldDouble(
          row, "TremulantDepthRandomisation_MaxDepthFluctuationPct", "j1", 0.0);
    }
    // The drift of the air this pipe draws (#807): the same four figures.
    p.windFlowRandom.on = fieldBool(row, "WindSupply_FlowRandomisation_RandomiseFlow", "a1", false);
    if (p.windFlowRandom.on) {
      p.windFlowRandom.accel = fieldDouble(
          row, "WindSupply_FlowRandomisation_PositiveAcceleratingCoeff", "b1", 0.0);
      p.windFlowRandom.damping = fieldDouble(
          row, "WindSupply_FlowRandomisation_PositiveDampingCoeff", "c1", 0.0);
      p.windFlowRandom.fn = fieldInt(
          row, "WindSupply_FlowRandomisation_IndexGeneratingProbabilityFn", "d1", 0);
      p.windFlowRandom.maxPct = fieldDouble(
          row, "WindSupply_FlowRandomisation_MaxFlowFluctuationPct", "e1", 0.0);
    }
    // M2: harmonicNum (f), original-organ pitch (l/m) feed the temperament solver.
    if (p.pipeId == 0) return;
    auto rankIt = outModel.ranks.find(rankId);
    if (rankIt == outModel.ranks.end()) {
      outDiag.danglingIds.push_back(rankId);
      return;
    }
    rankIt->second.pipes.push_back(std::move(p));
    pipeById[p.pipeId] = &rankIt->second.pipes.back();
  });
  // A rank whose every pipe is on tuning scheme 4 takes no tuning at all:
  // the sets use it for their noises, the key and stop actions, the blower,
  // the shutters, and for nothing that speaks. A noise effect (#1161).
  for (const auto& [rankId, counts] : untunedPipes) {
    if (counts.first == 0 || counts.first != counts.second) continue;
    const auto it = outModel.ranks.find(rankId);
    if (it != outModel.ranks.end()) it->second.noiseEffect = true;
  }

  // ---- M1.2: Layer table (linked into pipes; reserve like pipes above) ----
  {
    std::unordered_map<Id, size_t> layerCount;
    forEachRow(odfRoot, "Pipe_SoundEngine01_Layer", [&](pugi::xml_node row) {
      layerCount[fieldInt(row, "PipeID", "b", 0)]++;
    });
    for (auto& [id, rank] : outModel.ranks) {
      (void)id;
      for (auto& pipe : rank.pipes) {
        const auto it = layerCount.find(pipe.pipeId);
        if (it != layerCount.end()) pipe.layers.reserve(it->second);
      }
    }
  }
  std::unordered_map<Id, PipeLayer*> layerById;
  forEachRow(odfRoot, "Pipe_SoundEngine01_Layer", [&](pugi::xml_node row) {
    const Id layerId = fieldInt(row, "LayerID", "a", 0);
    const Id pipeId = fieldInt(row, "PipeID", "b", 0);
    if (layerId == 0) return;
    auto pipeIt = pipeById.find(pipeId);
    if (pipeIt == pipeById.end()) {
      outDiag.danglingIds.push_back(pipeId);
      return;
    }
    PipeLayer layer;
    layer.layerId = layerId;
    layer.gainDb = fieldDouble(row, "AmpLvl_LevelAdjustDecibels", "h", 0.0);
    layer.optimalChannel = fieldInt(row, "AudioOut_OptimalChannelFormatCode", "o1", 0);
    if (layer.optimalChannel == 0)
      layer.optimalChannel = fieldInt(row, "AudioOut_OptimalMemoryChannelFormatCode", nullptr, 0);
    layer.optimalResolution = fieldInt(row, "AudioOut_OptimalSampleResolutionCode", "p1", 0);
    // How the organ's own level sliders reach this layer. Every layer of a
    // real set names one.
    layer.ampScalingControlId =
        fieldInt(row, "AmpLvl_ScalingContinuousControlID", "s", 0);
    layer.attackSelectControlId =
        fieldInt(row, "Main_AttackSelCriteria_ContinuousControlID", "e", 0);
    layer.releaseSelectControlId =
        fieldInt(row, "Main_ReleaseSelCriteria_ContinuousControlID", "f", 0);
    layer.pitchControlId =
        fieldInt(row, "PitchLvl_IncrementingContinuousControlID", "a1", 0);
    layer.pitchSensitivityHzPerUnit = fieldDouble(
        row, "PitchLvl_IncrementingCtsCtrlSensitivityHzPerCtrlUnit", "b1", 0.0);
    layer.detuneCents = fieldDouble(row, "PitchLvl_DetuningPercentSemitones", "t", 0.0);
    // How hard the key is struck reaches the pipe's level, and how far this
    // layer trims the chest's tremulant depth. All four are stated per layer
    // and two thirds of the corpus fills them; unread they made every note
    // one level and every stop on a tremmed chest wobble alike.
    layer.velSensMaxAttenDb = fieldDouble(
        row, "AmpLvl_VelocitySensitivityMaxAttenuationDecibels", "i", 0.0);
    layer.invertVelocitySens =
        fieldBool(row, "AmpLvl_InvertVelocitySensitivity", "j", false);
    // Decibels up to version 4, a percentage from version 5: a compact row
    // writes either in the same tag.
    layer.tremAmpDepthAdjustDb = fieldDouble(
        row, "AmpLvl_TremulantModDepthAdjustDecibels", formatFrom5 ? nullptr : "p", 0.0);
    layer.tremAmpDepthAdjustPct = fieldDouble(
        row, "AmpLvl_TremulantModDepthAdjustPercent", formatFrom5 ? "p" : nullptr, 100.0);
    layer.tremPitchDepthAdjustPct = fieldDouble(
        row, "PitchLvl_TremulantModDepthAdjustPercent", "y", 100.0);
    // The same trims for the wind model (#821), with the same change of unit
    // at version 5.
    layer.windAmpDepthAdjustDb = fieldDouble(
        row, "AmpLvl_WindModelModDepthAdjustDecibels", formatFrom5 ? nullptr : "n", 0.0);
    layer.windAmpDepthAdjustPct = fieldDouble(
        row, "AmpLvl_WindModelModDepthAdjustPercent", formatFrom5 ? "n" : nullptr, 100.0);
    layer.windPitchDepthAdjustPct = fieldDouble(
        row, "PitchLvl_WindModelModDepthAdjustPercent", "x", 100.0);
    // The layer's voicing EQ, a high shelf (#815).
    layer.voicingShelfKHz = fieldDouble(row, "VoicingEQ01_TransitionFrequencyKHertz", "i1", 2.0);
    layer.voicingShelfWidthPct = fieldDouble(
        row, "VoicingEQ01_TransitionWidthAsPercentOfTransitionFrequency", "j1", 100.0);
    layer.voicingShelfDb = fieldDouble(row, "VoicingEQ01_HighFrequencyBoostDecibels", "k1", 0.0);
    // The level of the third and upper harmonics (#809).
    layer.harmonicLevelDb =
        fieldDouble(row, "HarmonicShaping_ThirdAndUpperHarmonicsLevelAdjustDecibels", "c1", 0.0);
    // Its knob, its wind curve and its modulation depths (#1626).
    layer.harmonicControlId = fieldInt(row, "HarmonicShaping_IncrementingContinuousControlID", "h1", 0);
    layer.harmonicFlowPct = fieldDouble(row, "HarmonicShaping_PercentageOfPipeReferenceAirMassFlowRate", nullptr, 96.8);
    layer.harmonicFlowAttnDb =
        fieldDouble(row, "HarmonicShaping_ThirdAndUpperHarmonicsAttnAtThisFlowRateDecibls", nullptr, 2.0);
    layer.harmonicTremDepthDb =
        fieldDouble(row, "HarmonicShaping_TremulantModDepthAdjustDecibelsAtThirdHarmonic", nullptr, 0.0);
    layer.harmonicWindDepthDb =
        fieldDouble(row, "HarmonicShaping_WindModelModDepthAdjustDecibelsAtThirdHarmonic", nullptr, 0.0);
    // Masterpiece's own, written by the GrandOrgue import.
    layer.percussive = fieldBool(row, "MasterpiecePercussive", nullptr, false);
    layer.independentRelease =
        layer.percussive && fieldBool(row, "MasterpieceIndependentRelease", nullptr, false);
    pipeIt->second->layers.push_back(std::move(layer));
    layerById[layerId] = &pipeIt->second->layers.back();
  });

  // ---- M1.2: Attack samples (M1: first-match semantics; full matrix in M2.1) ----
  forEachRow(odfRoot, "Pipe_SoundEngine01_AttackSample", [&](pugi::xml_node row) {
    const Id layerId = fieldInt(row, "LayerID", "b", 0);
    const Id sampleId = fieldInt(row, "SampleID", "c", 0);
    auto layerIt = layerById.find(layerId);
    auto sampleIt = outModel.samples.find(sampleId);
    if (layerIt == layerById.end()) {
      outDiag.danglingIds.push_back(layerId);
      return;
    }
    if (sampleIt == outModel.samples.end()) {
      outDiag.danglingIds.push_back(sampleId);
      return;
    }
    AttackSample attack;
    attack.id = fieldInt(row, "UniqueID", "a", 0);
    attack.sample = sampleIt->second;
    attack.velHigh = ceilingField(row, "AttackSelCriteria_HighestVelocity", "h", 127);
    attack.minTimeSinceCloseMs =
        fieldInt(row, "AttackSelCriteria_MinTimeSincePrevPipeCloseMs", "i", 0);
    attack.ctsHigh = ceilingField(row, "AttackSelCriteria_HighestCtsCtrlValue", "j", 127);
    attack.loadStartType = fieldInt(row, "LoadSampleRange_StartPositionTypeCode", "d", 0);
    attack.loadStartValue = fieldInt(row, "LoadSampleRange_StartPositionValue", "e", 0);
    attack.loadEndType =
        fieldInt(row, "LoadSampleRange_EndPositionTypeCode", "f", isCompact(row) ? 6 : 0);
    attack.loadEndValue = fieldInt(row, "LoadSampleRange_EndPositionValue", "g", 0);
    layerIt->second->attacks.push_back(std::move(attack));
    layerIt->second->loopCrossfadeMs =
        fieldDouble(row, "LoopCrossfadeLengthInSrcSampleMs", "k",
                    isCompact(row) ? 80.0 : layerIt->second->loopCrossfadeMs);
  });

  // ---- M1.2: Release samples (coupled to the played attack per voice, M2.1) ----
  forEachRow(odfRoot, "Pipe_SoundEngine01_ReleaseSample", [&](pugi::xml_node row) {
    const Id layerId = fieldInt(row, "LayerID", "b", 0);
    const Id sampleId = fieldInt(row, "SampleID", "c", 0);
    auto layerIt = layerById.find(layerId);
    auto sampleIt = outModel.samples.find(sampleId);
    if (layerIt == layerById.end()) {
      outDiag.danglingIds.push_back(layerId);
      return;
    }
    if (sampleIt == outModel.samples.end()) {
      outDiag.danglingIds.push_back(sampleId);
      return;
    }
    ReleaseSample release;
    release.id = fieldInt(row, "UniqueID", "a", 0);
    release.sample = sampleIt->second;
    release.attackVelHigh =
        ceilingField(row, "AttackSelCriteria_HighestVelocity", "h", 127);
    release.attackCtsHigh =
        ceilingField(row, "AttackSelCriteria_HighestCtsCtrlValue", "j", 127);
    release.velHigh = ceilingField(row, "ReleaseSelCriteria_HighestVelocity", "p", 127);
    release.ctsHigh = ceilingField(row, "ReleaseSelCriteria_HighestCtsCtrlValue", "r", 127);
    release.scaleAmplitude = fieldBool(row, "ScaleAmplitudeAutomatically", "k", true);
    release.preferLinkedAttackId =
        fieldInt(row, "ReleaseSelCriteria_PreferThisRelForAttackID", "s", 0);
    release.loadStartType =
        fieldInt(row, "LoadSampleRange_StartPositionTypeCode", "d", isCompact(row) ? 1 : 0);
    release.loadStartValue = fieldInt(row, "LoadSampleRange_StartPositionValue", "e", 0);
    release.loadEndType =
        fieldInt(row, "LoadSampleRange_EndPositionTypeCode", "f", isCompact(row) ? 6 : 0);
    release.loadEndValue = fieldInt(row, "LoadSampleRange_EndPositionValue", "g", 0);
    release.holdTimeMsHigh =
        ceilingField(row, "ReleaseSelCriteria_LatestKeyReleaseTimeMs", "q", INT32_MAX);
    // A compact row leaves out the format's own default; a full row that
    // gives none is marked, and takes a length by its pipe's pitch below.
    release.releaseCrossfadeMs = fieldDouble(row, "ReleaseCrossfadeLengthMs", "n", isCompact(row) ? 45.0 : -1.0);
    release.phaseAlign = fieldBool(row, "PhaseAlignAutomatically", "m", isCompact(row));
    layerIt->second->releases.push_back(std::move(release));
  });
  for (auto& [rankId, rank] : outModel.ranks) {
    if (!rank.generated) continue;
    for (auto& pipe : rank.pipes)
      for (auto& layer : pipe.layers) {
        layer.generated = true;
        layer.attacks.resize(1);
        layer.attacks.front().id = layer.layerId;
        layer.releases.clear();
      }
    tuneGenerated(rank);
  }
  // A release whose definition gives no crossfade takes one by its pipe's
  // MIDI note, as GrandOrgue does: 184 ms up to note 42, 6 ms from note 87,
  // in a straight line between, 46 ms for a pipe of no known note. A fixed
  // 10 ms joined a bass pipe's release to its sustain in a fraction of its
  // period, and the joint was heard as a bump (#565).
  for (auto& [rankId, rank] : outModel.ranks) {
    (void)rankId;
    for (auto& pipe : rank.pipes)
      for (auto& layer : pipe.layers)
        for (auto& release : layer.releases) {
          if (release.releaseCrossfadeMs >= 0.0) continue;
          const int note = pipe.midiNote;
          int ms = 46;
          if (note > 0 && note < 133) {
            ms = 184 - static_cast<int>(((static_cast<float>(note) - 42.0f) / 44.0f) * 178.0f);
            if (note < 42) ms = 184;
            if (note > 86) ms = 6;
          }
          release.releaseCrossfadeMs = ms;
        }
  }

  // ---- M2.1 validator: velocity coverage + dead release branches ----
  // A velocity is covered when some attack's ceiling reaches it (ceilings
  // are the only velocity dimension HW stores). A prefer-linked release
  // naming a nonexistent attack id in its layer can never win pass 0 and
  // only sounds via file-order fallback — flagged, not failed.
  for (const auto& [rankId, rank] : outModel.ranks) {
    (void)rankId;
    for (const auto& pipe : rank.pipes) {
      for (const auto& layer : pipe.layers) {
        for (int v = 0; v < 128; ++v) {
          bool covered = false;
          for (const auto& a : layer.attacks)
            if (v <= a.velHigh) {
              covered = true;
              break;
            }
          if (!covered) {
            outDiag.layersUncoveredVelocity.push_back(layer.layerId);
            break;
          }
        }
        std::unordered_set<Id> attackIds;
        for (const auto& a : layer.attacks) attackIds.insert(a.id);
        for (const auto& r : layer.releases)
          if (r.preferLinkedAttackId != 0 && attackIds.count(r.preferLinkedAttackId) == 0)
            outDiag.deadReleaseBranches.push_back(r.id);
      }
    }
  }

  // ---- M1.3: Keyboard table ----
  forEachRow(odfRoot, "Keyboard", [&](pugi::xml_node row) {
    Keyboard k;
    k.keyboardId = fieldInt(row, "KeyboardID", "a", 0);
    k.name = field(row, "Name", "b");
    k.assignmentCode =
        fieldInt(row, "DefaultInputOutputKeyboardAsgnCode", "d", 0);
    k.primaryDivisionHint =
        fieldInt(row, "Hint_PrimaryAssociatedDivisionID", "x", 0);
    k.accessibleForInput = fieldBool(row, "AccessibleForInput", "e", true);
    k.numKeys = fieldInt(row, "KeyGen_NumberOfKeys", "h", 0);
    k.firstMidiNote = fieldInt(row, "KeyGen_MIDINoteNumberOfFirstKey", "i", 0);
    // A GrandOrgue manual's key map, as the import writes it: "note=key"
    // pairs for the notes that play another key. A key off the manual's
    // range plays nothing, as GrandOrgue's manual ignores it.
    if (const std::string map = field(row, "MasterpieceMidiKeyMap"); !map.empty()) {
      k.midiKeyMap.resize(128);
      for (int n = 0; n < 128; ++n) k.midiKeyMap[static_cast<size_t>(n)] = static_cast<int16_t>(n);
      std::istringstream in(map);
      std::string pair;
      while (in >> pair) {
        const auto eq = pair.find('=');
        if (eq == std::string::npos) continue;
        const int note = std::atoi(pair.substr(0, eq).c_str());
        const int key = std::atoi(pair.substr(eq + 1).c_str());
        if (note < 0 || note > 127) continue;
        const bool onManual = key >= 0 && key <= 127 &&
                              (k.numKeys <= 0 ||
                               (key >= k.firstMidiNote && key < k.firstMidiNote + k.numKeys));
        k.midiKeyMap[static_cast<size_t>(note)] = static_cast<int16_t>(onManual ? key : -1);
      }
    }
    // Where the console draws this manual, if it draws it at all.
    k.keyImageSetId = fieldInt(row, "KeyGen_KeyImageSetID", "j", 0);
    k.displayPageId = fieldInt(row, "KeyGen_DisplayPageID", "k", 0);
    k.dispLeftPx = fieldInt(row, "KeyGen_DispKeyboardLeftXPos", "l", 0);
    k.dispTopPx = fieldInt(row, "KeyGen_DispKeyboardTopYPos", "m", 0);
    // The same manual on the other console layouts, with its own key artwork.
    static constexpr const char* kAltKb[3][3] = {
        {"KeyGen_AlternateScreenLayout1_KeyImageSetID",
         "KeyGen_AlternateScreenLayout1_DispKeyboardLeftXPos",
         "KeyGen_AlternateScreenLayout1_DispKeyboardTopYPos"},
        {"KeyGen_AlternateScreenLayout2_KeyImageSetID",
         "KeyGen_AlternateScreenLayout2_DispKeyboardLeftXPos",
         "KeyGen_AlternateScreenLayout2_DispKeyboardTopYPos"},
        {"KeyGen_AlternateScreenLayout3_KeyImageSetID",
         "KeyGen_AlternateScreenLayout3_DispKeyboardLeftXPos",
         "KeyGen_AlternateScreenLayout3_DispKeyboardTopYPos"}};
    static constexpr const char* kAltKbCodes[3][3] = {
        {"n", "p", "q"}, {"r", "s", "t"}, {"u", "v", "w"}};
    for (int a = 0; a < 3; ++a) {
      k.altKeyImageSetId[a] = fieldInt(row, kAltKb[a][0], kAltKbCodes[a][0], 0);
      if (k.altKeyImageSetId[a] == 0) continue;
      k.altLeftPx[a] = fieldInt(row, kAltKb[a][1], kAltKbCodes[a][1], 0);
      k.altTopPx[a] = fieldInt(row, kAltKb[a][2], kAltKbCodes[a][2], 0);
    }
    if (k.keyboardId != 0) outModel.keyboards[k.keyboardId] = k;
  });

  // ---- KeyImageSet: the per-shape artwork a drawn manual is assembled from.
  // Compact letter codes verified against the OdfEdit attribute dictionary in
  // specs/odfedit, not guessed. ----
  forEachRow(odfRoot, "KeyImageSet", [&](pugi::xml_node row) {
    KeyImageSet k;
    k.keyImageSetId = fieldInt(row, "KeyImageSetID", "a", 0);
    if (k.keyImageSetId == 0) return;
    k.name = field(row, "Name", "b");
    k.shapeCF = fieldInt(row, "KeyShapeImageSetID_CF", "c", 0);
    k.shapeD = fieldInt(row, "KeyShapeImageSetID_D", "d", 0);
    k.shapeEB = fieldInt(row, "KeyShapeImageSetID_EB", "e", 0);
    k.shapeG = fieldInt(row, "KeyShapeImageSetID_G", "f", 0);
    k.shapeA = fieldInt(row, "KeyShapeImageSetID_A", "g", 0);
    k.shapeWholeNatural =
        fieldInt(row, "KeyShapeImageSetID_WholeNatural", "h", 0);
    k.shapeSharp = fieldInt(row, "KeyShapeImageSetID_Sharp", "i", 0);
    k.shapeFirstKeyDA = fieldInt(row, "KeyShapeImageSetID_FirstKeyDA", "j", 0);
    k.shapeFirstKeyG = fieldInt(row, "KeyShapeImageSetID_FirstKeyG", "k", 0);
    k.shapeLastKeyDG = fieldInt(row, "KeyShapeImageSetID_LastKeyDG", "l", 0);
    k.shapeLastKeyA = fieldInt(row, "KeyShapeImageSetID_LastKeyA", "m", 0);
    k.indexEngaged = fieldInt(row, "ImageIndexWithinImageSets_Engaged", "n", 2);
    k.indexDisengaged =
        fieldInt(row, "ImageIndexWithinImageSets_Disengaged", "p", 1);
    k.spacingNaturalToNatural = fieldInt(
        row, "HorizSpacingPixels_LeftOfNaturalFromLeftOfNatural", "q", 0);
    k.spacingCFToSharp =
        fieldInt(row, "HorizSpacingPixels_LeftOfCFSharpFromLeftOfCF", "r", 0);
    k.spacingDAToSharp =
        fieldInt(row, "HorizSpacingPixels_LeftOfDASharpFromLeftOfDA", "s", 0);
    k.spacingGToSharp =
        fieldInt(row, "HorizSpacingPixels_LeftOfGSharpFromLeftOfG", "t", 0);
    k.spacingSharpToDG =
        fieldInt(row, "HorizSpacingPixels_LeftOfDGFromLeftOfCFSharp", "u", 0);
    k.spacingSharpToEB =
        fieldInt(row, "HorizSpacingPixels_LeftOfEBFromLeftOfDASharp", "v", 0);
    k.spacingSharpToA =
        fieldInt(row, "HorizSpacingPixels_LeftOfAFromLeftOfGSharp", "w", 0);
    outModel.keyImageSets[k.keyImageSetId] = std::move(k);
  });

  // ---- KeyboardKey: a manual's keys, as individual switches ----
  // A set whose manuals are part of a photographed backdrop draws each key as
  // its own clickable switch rather than assembling them from a KeyImageSet.
  // Both shapes have to be playable, and this is the one Nancy uses.
  forEachRow(odfRoot, "KeyboardKey", [&](pugi::xml_node row) {
    KeyboardKeyRef k;
    k.keyboardId = fieldInt(row, "KeyboardID", "a", 0);
    const Id switchId = fieldInt(row, "SwitchID", "b", 0);
    k.midiNote = fieldInt(row, "NormalMIDINoteNumber", "c", isCompact(row) ? 60 : -1);
    if (switchId == 0 || k.keyboardId == 0 || k.midiNote < 0) return;
    outModel.keyboardKeys[switchId] = k;
  });
  forEachRow(odfRoot, "DivisionInput", [&](pugi::xml_node row) {
    DivisionInput in;
    in.divisionId = fieldInt(row, "DivisionID", "a", 0);
    in.switchId = fieldInt(row, "SwitchID", "b", 0);
    // A compact row leaves out a field at its default, and the default note
    // is 60: every division's middle C input comes without one, as its
    // KeyboardKey does (#517, #521).
    in.midiNote = fieldInt(row, "NormalMIDINoteNumber", "c", isCompact(row) ? 60 : -1);
    if (in.divisionId == 0 || in.switchId == 0 || in.midiNote < 0 || in.midiNote > 127) return;
    outModel.divisionInputs.push_back(in);
  });

  // ---- M1.3: Division table ----
  forEachRow(odfRoot, "Division", [&](pugi::xml_node row) {
    Division d;
    d.divisionId = fieldInt(row, "DivisionID", "a", 0);
    d.name = field(row, "Name", "b");
    if (d.divisionId != 0) outModel.divisions[d.divisionId] = std::move(d);
  });

  // keyboard -> division links (Hint Primary/Second/ThirdAssociatedDivisionID).
  // In a compact row y is the master couplers' assignment code, a small number
  // that also reads as a division; the second hint is z.
  forEachRow(odfRoot, "Keyboard", [&](pugi::xml_node row) {
    const Id kbId = fieldInt(row, "KeyboardID", "a", 0);
    const Id hints[3] = {
      fieldInt(row, "Hint_PrimaryAssociatedDivisionID", "x", 0),
      fieldInt(row, "Hint_SecondAssociatedDivisionID", "z", 0),
      fieldInt(row, "Hint_ThirdAssociatedDivisionID", nullptr, 0),
    };
    for (Id divId : hints) {
      if (divId == 0) continue;
      auto divIt = outModel.divisions.find(divId);
      if (divIt == outModel.divisions.end()) {
        outDiag.danglingIds.push_back(divId);
        continue;
      }
      divIt->second.keyboardIds.push_back(kbId);
    }
  });

  // ---- M1.3: KeyAction table (full matrix incl. traps/pizz in M3) ----
  forEachRow(odfRoot, "KeyAction", [&](pugi::xml_node row) {
    KeyAction ka;
    ka.sourceKeyboard = fieldInt(row, "SourceKeyboardID", "a", 0);
    // Which of the two destination fields applies. Real organs mostly leave
    // DestIsKeyboardNotDivision unstated and simply write the one that
    // matters, so presence decides and the flag only breaks a tie. Trusting
    // the flag's default instead threw away every division-terminated edge —
    // which is every edge that actually reaches pipework.
    const int destKb = fieldInt(row, "DestKeyboardID", "c", 0);
    const int destDiv = fieldInt(row, "DestDivisionID", "d", 0);
    const bool flagged = fieldBool(row, "DestIsKeyboardNotDivision", "b", true);
    ka.destIsKeyboard = (destKb != 0 && destDiv != 0) ? flagged : (destKb != 0);
    ka.destKeyboard = ka.destIsKeyboard ? destKb : 0;
    ka.destDivision = ka.destIsKeyboard ? 0 : destDiv;
    ka.conditionSwitchId = fieldInt(row, "ConditionSwitchID", "f", 0);
    ka.conditionWhenEngaged =
        fieldBool(row, "ConditionSwitchLinkIfEngaged", "g", !isCompact(row));
    ka.actionType = fieldInt(row, "ActionTypeCode", "h", 1);
    ka.effectCode = fieldInt(row, "ActionEffectCode", "i", 0);
    // The source window. NumberOfKeys is routinely written without the note
    // it starts from, in which case it is anchored on the source keyboard's
    // own first key — every Lemmer edge is written this way. Anchoring it on
    // 0 instead makes the window 0..26 and the whole compass falls outside it,
    // so the keyboard reaches nothing at all.
    ka.firstSourceNote =
        fieldInt(row, "MIDINoteNumOfFirstSourceKey", "l", isCompact(row) ? 36 : -1);
    ka.numKeys = fieldInt(row, "NumberOfKeys", "m", isCompact(row) ? 61 : 0);
    if (ka.firstSourceNote < 0) {
      const auto kbIt = outModel.keyboards.find(ka.sourceKeyboard);
      if (kbIt != outModel.keyboards.end() && kbIt->second.numKeys > 0)
        ka.firstSourceNote = kbIt->second.firstMidiNote;
      else
        ka.numKeys = 0; // nothing says where the window starts: carry everything
    }
    ka.midiIncrement = fieldInt(row, "MIDINoteNumberIncrement", "n", 0);
    if ((ka.actionType < 1 || ka.actionType > 3) &&
        std::find(outDiag.unmappedActionTypes.begin(), outDiag.unmappedActionTypes.end(),
                  ka.actionType) == outDiag.unmappedActionTypes.end())
      outDiag.unmappedActionTypes.push_back(ka.actionType);
    if (!ka.destIsKeyboard && ka.destDivision != 0 &&
        outModel.divisions.count(ka.destDivision) == 0)
      outDiag.danglingIds.push_back(ka.destDivision);
    outModel.keyActions.push_back(ka);
  });

  // ---- M1.3: Stop table ----
  forEachRow(odfRoot, "Stop", [&](pugi::xml_node row) {
    Stop s;
    s.stopId = fieldInt(row, "StopID", "a", 0);
    s.name = field(row, "Name", "b");
    s.divisionId = fieldInt(row, "DivisionID", "c", 0);
    s.controllingSwitchId = fieldInt(row, "ControllingSwitchID", "d", 0);
    s.defaultAsgnCode =
        fieldInt(row, "Hint_DefaultAssignmentCodeOfAssocInputOutputSwitch", "e", 0);
    s.hintPrimaryRankId = fieldInt(row, "Hint_PrimaryAssociatedRankID", "f", 0);
    if (s.stopId != 0) outModel.stops[s.stopId] = std::move(s);
  });

  // ---- M1.3: StopRank table (note mapping + unification window) ----
  forEachRow(odfRoot, "StopRank", [&](pugi::xml_node row) {
    const Id stopId = fieldInt(row, "StopID", "a", 0);
    auto stopIt = outModel.stops.find(stopId);
    if (stopIt == outModel.stops.end()) {
      outDiag.danglingIds.push_back(stopId);
      return;
    }
    StopRankEntry e;
    e.rankId = fieldInt(row, "RankID", "d", 0);
    e.firstMappedDivisionNote =
        fieldInt(row, "MIDINoteNumOfFirstMappedDivisionInputNode", "h", 36);
    e.numMappedNotes = fieldInt(row, "NumberOfMappedDivisionInputNodes", "i", 61);
    e.midiIncrement = fieldInt(row, "MIDINoteNumIncrementFromDivisionToRank", "j", 0);
    e.alternateRankId = fieldInt(row, "AlternateRankID", "p", 0);
    // "m" in a compact definition: without it a set that offers its sampled
    // tremulant as an alternate rank -- Ashton's real/artificial selection
    // (#319) -- never switched to it.
    e.alternateSwitchId = fieldInt(row, "SwitchIDToSwitchToAlternateRank", "m", 0);
    e.retriggerOnAlternate = fieldBool(
        row, "RetriggerNotesWhenSwitchingBetweenNormalAndAlternateRanks", "n", false);
    // When the rank sounds: with the keys, or once as a key or the stop's
    // own switch moves (#998). Hebron, Mascioni and Klais write their key and
    // stop action noises this way.
    e.actionType = fieldInt(row, "ActionTypeCode", "f", StopRankEntry::kKeys);
    e.actionEffect = fieldInt(row, "ActionEffectCode", "g", StopRankEntry::kWhileEngaged);
    stopIt->second.ranks.push_back(e);
  });

  // ---- M1.3: Switch table ----
  forEachRow(odfRoot, "Switch", [&](pugi::xml_node row) {
    Switch sw;
    sw.switchId = fieldInt(row, "SwitchID", "a", 0);
    sw.name = field(row, "Name", "b");
    sw.latching = fieldBool(row, "Latching", "d", true);
    sw.defaultEngaged = fieldBool(row, "DefaultToEngaged", "e", false);
    sw.asgnCode = fieldInt(row, "DefaultInputOutputSwitchAsgnCode", "c", 0);
    sw.rememberState = fieldBool(row, "RememberStateFromLastLoad", "f", false);
    sw.computed = fieldBool(row, "MasterpieceComputed", nullptr, false);
    sw.clickable = fieldBool(row, "Clickable", "i", !isCompact(row));
    sw.accessibleForInput = fieldBool(row, "AccessibleForInput", "g", true);
    // [verified against the Nancy ODF] the console binding.
    sw.dispInstanceId = fieldInt(row, "Disp_ImageSetInstanceID", "k", 0);
    sw.dispIndexEngaged = fieldInt(row, "Disp_ImageSetIndexEngaged", "l", 0);
    sw.dispIndexDisengaged = fieldInt(row, "Disp_ImageSetIndexDisengaged", "m", 0);
    if (sw.switchId != 0) outModel.switches[sw.switchId] = sw;
    if (sw.defaultEngaged) outDiag.defaultEngagedSwitches.push_back(sw.switchId);
  });
  // A drawn switch that shows another one's state, written by the GrandOrgue
  // import for its reversible pistons (#587).
  forEachRow(odfRoot, "MasterpieceSwitchDisplay", [&](pugi::xml_node row) {
    const auto it = outModel.switches.find(fieldInt(row, "SwitchID", "a", 0));
    const Id shown = fieldInt(row, "ShownSwitchID", "b", 0);
    if (it != outModel.switches.end() && outModel.switches.count(shown) != 0)
      it->second.dispShownSwitchId = shown;
  });
  // What a general cancel does to a switch, written by the GrandOrgue import
  // from its GCState.
  forEachRow(odfRoot, "MasterpieceGeneralCancel", [&](pugi::xml_node row) {
    const auto it = outModel.switches.find(fieldInt(row, "SwitchID", "a", 0));
    const int state = fieldInt(row, "State", "b", 0);
    if (it != outModel.switches.end() && state >= -1 && state <= 1) it->second.cancelState = state;
  });
  // A GrandOrgue set's objects by section, for its MIDI settings (#865).
  forEachRow(odfRoot, "MasterpieceGrandOrgueObject", [&](pugi::xml_node row) {
    OrganModel::GrandOrgueObject object;
    const int kind = fieldInt(row, "Kind", "b", 0);
    object.id = fieldInt(row, "ObjectID", "c", 0);
    if (kind < OrganModel::GrandOrgueObject::Switch || kind > OrganModel::GrandOrgueObject::Keyboard) return;
    object.kind = static_cast<OrganModel::GrandOrgueObject::Kind>(kind);
    std::string section = field(row, "Section", "a");
    std::transform(section.begin(), section.end(), section.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (!section.empty()) outModel.grandOrgueObjects[section] = object;
  });
  const auto lowered = [](std::string t) {
    std::transform(t.begin(), t.end(), t.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return t;
  };
  forEachRow(odfRoot, "MasterpieceGrandOrgueRank", [&](pugi::xml_node row) {
    OrganModel::GrandOrgueRank r;
    r.rankId = fieldInt(row, "RankID", nullptr, 0);
    r.firstMidi = fieldInt(row, "FirstMidi", nullptr, 36);
    r.windchest = fieldInt(row, "Windchest", nullptr, 1);
    const std::string section = lowered(field(row, "Section", nullptr));
    if (!section.empty() && r.rankId != 0) outModel.grandOrgueRanks[section].push_back(r);
  });
  forEachRow(odfRoot, "MasterpieceGrandOrgueVoicing", [&](pugi::xml_node row) {
    OrganModel::GrandOrgueVoicing v;
    v.amplitude = fieldDouble(row, "Amplitude", nullptr, 100.0);
    v.gain = fieldDouble(row, "Gain", nullptr, 0.0);
    v.pitchTuning = fieldDouble(row, "PitchTuning", nullptr, 0.0);
    const std::string section = lowered(field(row, "Section", nullptr));
    if (!section.empty()) outModel.grandOrgueVoicing[section] = v;
  });

  // ---- M3.1: the wind system. Compartments, the pipes between them, and
  // (in the Pipe rows below) what each pipe draws. Nancy declares twelve
  // compartments including a 343 kg bellows, so this is real data rather than
  // a placeholder. ----
  forEachRow(odfRoot, "WindCompartment", [&](pugi::xml_node row) {
    WindCompartment wc;
    wc.compartmentId = fieldInt(row, "WindCompartmentID", "a", 0);
    if (wc.compartmentId == 0) return;
    wc.name = field(row, "Name", "b");
    // Absent is finite. Compact files write Y for the room and the blower and
    // nothing for the reservoirs and chests; reading absent as infinite gave
    // every compact organ a wind system with nothing in it to solve.
    wc.infiniteVolume = fieldBool(row, "InfiniteVolume", "c", false);
    wc.volumeM3 = fieldDouble(row, "StandardVolumeMetresCubed", "d", 0.0);
    wc.defaultPressureInches =
        fieldDouble(row, "DefaultAirPressureInches", "e", 0.0);
    wc.pressureOutputControlId =
        fieldInt(row, "PressureOutputContinuousControlID", "f", 0);
    wc.hasBellows = fieldBool(row, "Bellows_HasBellows", "g", false);
    wc.bellowsMassKg = fieldDouble(
        row, "Bellows_MassOfMovingBoardGivingRiseToInertiaKg", "p", 0.0);
    wc.bellowsDamping =
        fieldDouble(row, "Bellows_PositiveDampingCoefficient", "r", 0.0);
    wc.bellowsWidthM =
        fieldDouble(row, "Bellows_FrameBaseWidthMetres", "h", 0.0);
    wc.bellowsLengthM =
        fieldDouble(row, "Bellows_FrameBaseLengthMetres", "i", 0.0);
    wc.bellowsExtensionM =
        fieldDouble(row, "Bellows_MaximumExtensionMetres", "j", 0.0);
    wc.bellowsGravityMassKg =
        fieldDouble(row, "Bellows_MassOfMovingBoardActedOnByGravityKg", "n", 0.0);
    wc.bellowsShapeCode = fieldInt(row, "Bellows_ShapeCode", "l", 1);
    wc.bellowsHingeDistanceM =
        fieldDouble(row, "Bellows_DistOfCenOfMassOfMvgBrdFromAxisIfDiagTypMetres", "q", 0.0);
    wc.bellowsExtensionOutputControlId =
        fieldInt(row, "Bellows_ExtensionOutputContinuousControlID", "e1", 0);
    // A finite compartment with no volume cannot hold air; treating it as
    // finite would divide by zero in the solver.
    if (!wc.infiniteVolume && wc.volumeM3 <= 0.0) wc.infiniteVolume = true;
    outModel.wind[wc.compartmentId] = std::move(wc);
  });

  forEachRow(odfRoot, "WindCompartmentLinkage", [&](pugi::xml_node row) {
    WindCompartmentLink l;
    l.firstCompartmentId = fieldInt(row, "FirstWindCompartmentID", "a", 0);
    l.secondCompartmentId = fieldInt(row, "SecondWindCompartmentID", "b", 0);
    if (l.firstCompartmentId == 0 || l.secondCompartmentId == 0) return;
    l.name = field(row, "Name", "c");
    l.valveControlTypeCode = fieldInt(row, "ValveControlTypeCode", "d", isCompact(row) ? 1 : 0);
    l.valveSwitchId = fieldInt(row, "ValveControllingSwitchID", "e", 0);
    l.valveControlId =
        fieldInt(row, "ValveControllingContinuousControlID", "g", 0);
    l.valveOpenWhenEngaged =
        fieldBool(row, "ValveOpenIfControllingSwitchEngaged", "f", !isCompact(row));
    l.massFlowKgPerSec = fieldDouble(
        row, "MassFlowRateKilogramsPerSecAtReferencePressureDiff", "h", 0.0);
    l.refPressureInches =
        fieldDouble(row, "ReferencePressureDifferenceInches", "i", 1.0);
    if (l.refPressureInches <= 0.0) l.refPressureInches = 1.0;
    // The drift of the air through it (#807).
    l.flowRandom.on = fieldBool(row, "FlowRandomisation_RandomiseFlow", "j", false);
    if (l.flowRandom.on) {
      l.flowRandom.accel =
          fieldDouble(row, "FlowRandomisation_PositiveAcceleratingCoeff", "k", 0.0);
      l.flowRandom.damping = fieldDouble(row, "FlowRandomisation_PositiveDampingCoeff", "l", 0.0);
      l.flowRandom.fn = fieldInt(row, "FlowRandomisation_IndexGeneratingProbabilityFn", "m", 0);
      l.flowRandom.maxPct =
          fieldDouble(row, "FlowRandomisation_MaxFlowFluctuationPct", "n", 0.0);
    }
    for (Id id : {l.firstCompartmentId, l.secondCompartmentId})
      if (outModel.wind.count(id) == 0) outDiag.danglingIds.push_back(id);
    outModel.windLinks.push_back(l);
  });

  // ---- M3: ContinuousControlStageSwitch — a shoe position that moves a
  // switch. The crescendo is nothing else: one control with a row per step. ----
  forEachRow(odfRoot, "ContinuousControlStageSwitch", [&](pugi::xml_node row) {
    ContinuousControlStageSwitch st;
    st.controlId = fieldInt(row, "ContinuousControlID", "b", 0);
    st.controlledSwitchId = fieldInt(row, "ControlledSwitchID", "d", 0);
    if (st.controlId == 0 || st.controlledSwitchId == 0) return;
    st.value = fieldInt(row, "ContinuousControlValue", "c", 0);
    // A compact row writes these four only when they are N.
    const bool all = isCompact(row);
    st.engageWhenIncreasing = fieldBool(row, "EngageWhenValueIncreasing", "e", all);
    st.engageWhenDecreasing = fieldBool(row, "EngageWhenValueDecreasing", "f", all);
    st.disengageWhenIncreasing =
        fieldBool(row, "DisengageWhenValueIncreasing", "g", all);
    st.disengageWhenDecreasing =
        fieldBool(row, "DisengageWhenValueDecreasing", "h", all);
    if (outModel.switches.count(st.controlledSwitchId) == 0)
      outDiag.danglingIds.push_back(st.controlledSwitchId);
    outModel.controlStageSwitches.push_back(st);
  });

  // ---- M3: SwitchLinkage — the organ's own wiring between switches ----
  // The drawstop a player clicks is rarely the switch anything reads: it
  // drives an internal node through one of these. Without them a console
  // coupler moves on screen and couples nothing.
  forEachRow(odfRoot, "SwitchLinkage", [&](pugi::xml_node row) {
    SwitchLinkage l;
    l.sourceSwitchId = fieldInt(row, "SourceSwitchID", "a", 0);
    l.destSwitchId = fieldInt(row, "DestSwitchID", "b", 0);
    if (l.sourceSwitchId == 0 || l.destSwitchId == 0) return;
    l.conditionSwitchId = fieldInt(row, "ConditionSwitchID", "c", 0);
    l.sourceWhenEngaged = fieldBool(row, "SourceSwitchLinkIfEngaged", "d", true);
    l.conditionWhenEngaged =
        fieldBool(row, "ConditionSwitchLinkIfEngaged", "e", !isCompact(row));
    l.engageAction = fieldInt(row, "EngageLinkActionCode", "f", 1);
    l.disengageAction = fieldInt(row, "DisengageLinkActionCode", "g", 2);
    // Read by the event network only: whether a move of the condition switch
    // re-judges the wire, or only a move of its source does. Compact files
    // carry no letter for it that we know of; absent reads as yes.
    l.reevaluateOnCondition = fieldBool(row, "ReevaluateIfCondSwitchChangesState", nullptr, true);

    // Codes 1 and 4 engage the destination, 2 and 7 disengage it, 3 flips it
    // (a reversible piston). Anything
    // else is a latching or momentary behaviour we do not model, and treating
    // it as a plain follow would rewire the organ behind the player's back.
    for (int code : {l.engageAction, l.disengageAction})
      if (code != 1 && code != 2 && code != 3 && code != 4 && code != 7 &&
          std::find(outDiag.unmappedLinkageCodes.begin(),
                    outDiag.unmappedLinkageCodes.end(),
                    code) == outDiag.unmappedLinkageCodes.end())
        outDiag.unmappedLinkageCodes.push_back(code);

    for (Id id : {l.sourceSwitchId, l.destSwitchId, l.conditionSwitchId})
      if (id != 0 && outModel.switches.count(id) == 0)
        outDiag.switchLinkageDangling.push_back(id);

    outModel.switchLinkages.push_back(l);
  });

  // ---- A keyboard's division, from where its keys are wired ----
  // Version 3 of the format names no division on a keyboard row: its keys
  // reach their division only through their switches, key switch to division
  // input (Cembalo Mietke). Taken for a keyboard of no division, the manual
  // played every division at once and a coupler onto it reached none. A
  // keyboard with no hint and no plain key action of its own whose keys all
  // follow, unconditionally, the inputs of one division has that division.
  if (!outModel.keyboardKeys.empty() && !outModel.divisionInputs.empty()) {
    std::unordered_map<Id, Id> divisionOfInput;
    for (const auto& in : outModel.divisionInputs) divisionOfInput.emplace(in.switchId, in.divisionId);
    std::unordered_map<Id, std::vector<Id>> follows;
    for (const auto& l : outModel.switchLinkages)
      if (l.conditionSwitchId == 0 && l.sourceWhenEngaged && (l.engageAction == 1 || l.engageAction == 4) &&
          l.sourceSwitchId != l.destSwitchId)
        follows[l.sourceSwitchId].push_back(l.destSwitchId);
    std::unordered_set<Id> ownFlow;
    for (const auto& ka : outModel.keyActions)
      if (ka.conditionSwitchId == 0) ownFlow.insert(static_cast<Id>(ka.sourceKeyboard));
    std::unordered_map<Id, std::set<Id>> reachedBy;  // keyboard -> divisions its keys reach
    std::unordered_set<Id> partly;                   // keyboards with a key reaching none
    for (const auto& [keySwitch, key] : outModel.keyboardKeys) {
      const Id kb = static_cast<Id>(key.keyboardId);
      const auto kit = outModel.keyboards.find(kb);
      if (kit == outModel.keyboards.end() || kit->second.primaryDivisionHint != 0 || ownFlow.count(kb)) continue;
      std::set<Id> reached;
      std::vector<Id> todo{keySwitch};
      std::unordered_set<Id> seen{keySwitch};
      while (!todo.empty() && seen.size() < 256) {
        const Id at = todo.back();
        todo.pop_back();
        if (const auto in = divisionOfInput.find(at); in != divisionOfInput.end()) {
          reached.insert(in->second);
          continue;
        }
        if (const auto f = follows.find(at); f != follows.end())
          for (Id to : f->second)
            if (seen.insert(to).second) todo.push_back(to);
      }
      if (reached.empty()) partly.insert(kb);
      reachedBy[kb].insert(reached.begin(), reached.end());
    }
    for (const auto& [kb, divisions] : reachedBy) {
      if (divisions.size() != 1 || partly.count(kb)) continue;
      const Id division = *divisions.begin();
      const auto d = outModel.divisions.find(division);
      if (d == outModel.divisions.end()) continue;
      outModel.keyboards[kb].primaryDivisionHint = division;
      if (std::find(d->second.keyboardIds.begin(), d->second.keyboardIds.end(), kb) == d->second.keyboardIds.end())
        d->second.keyboardIds.push_back(kb);
    }
  }

  // ---- SwitchExclusiveSelectGroupElement: radio groups of switches (#814) ----
  {
    std::map<Id, std::vector<Id>> groups;
    forEachRow(odfRoot, "SwitchExclusiveSelectGroupElement", [&](pugi::xml_node row) {
      const Id switchId = fieldInt(row, "SwitchID", "a", 0);
      const Id groupId = fieldInt(row, "GroupID", "b", 0);
      if (switchId == 0 || groupId == 0) return;
      if (outModel.switches.count(switchId) == 0) {
        outDiag.switchLinkageDangling.push_back(switchId);
        return;
      }
      groups[groupId].push_back(switchId);
    });
    for (auto& [id, members] : groups)
      if (members.size() > 1) outModel.exclusiveGroups.push_back(std::move(members));
  }

  // ---- Stop -> Rank through Hint_PrimaryAssociatedRankID ----
  // A set — and every demo set that ships only part of its pipework — may
  // declare no StopRank rows at all and leave the stop's rank in this hint.
  // The reference converters follow it, and without it the stop draws, moves
  // its switch and plays nothing. It is applied only when the hinted rank's
  // pipes are NOT pallet-wired: those organs reach every pipe through the
  // switch network (key AND stop AND routing), and a synthesized direct path
  // would bypass the very wiring that decides when a pipe speaks. Ranks the
  // pallet index owns keep their wiring untouched.
  {
    std::unordered_set<Id> palletRanks;
    for (const auto& [rankId, rank] : outModel.ranks)
      for (const Pipe& p : rank.pipes)
        if (p.palletSwitchId != 0) {
          palletRanks.insert(rankId);
          break;
        }

    // The division's own keyboard gives the compass the hint maps over. A
    // division with no keyboard (or one of unstated size) gets Hauptwerk's
    // own default of 61 notes from 36, which is what an unstated StopRank
    // maps anyway.
    auto compassFor = [&outModel](Id divisionId, int& firstNote, int& numKeys) {
      firstNote = 36;
      numKeys = 61;
      const auto divIt = outModel.divisions.find(divisionId);
      if (divIt == outModel.divisions.end()) return;
      for (Id kbId : divIt->second.keyboardIds) {
        const auto kbIt = outModel.keyboards.find(kbId);
        if (kbIt == outModel.keyboards.end()) continue;
        if (kbIt->second.numKeys <= 0) continue;
        firstNote = kbIt->second.firstMidiNote;
        numKeys = kbIt->second.numKeys;
        return;
      }
    };

    int hintStops = 0;
    for (auto& [stopId, stop] : outModel.stops) {
      if (!stop.ranks.empty()) continue;
      if (stop.hintPrimaryRankId == 0) continue;
      const auto rankIt = outModel.ranks.find(stop.hintPrimaryRankId);
      if (rankIt == outModel.ranks.end()) {
        outDiag.danglingIds.push_back(stop.hintPrimaryRankId);
        continue;
      }
      // Only when the rank actually holds pipework. On every set surveyed the
      // hint names either a rank the demo does not ship (no Pipe rows) or one
      // the pallets own; mapping to an empty rank would sound nothing and
      // would erase the stopsWithoutRanks diagnostic that truthfully says the
      // stop can never play as installed.
      if (rankIt->second.pipes.empty()) continue;
      if (palletRanks.count(stop.hintPrimaryRankId) != 0) continue;
      StopRankEntry e;
      e.rankId = stop.hintPrimaryRankId;
      compassFor(stop.divisionId, e.firstMappedDivisionNote, e.numMappedNotes);
      stop.ranks.push_back(e);
      ++hintStops;
    }
    if (hintStops > 0)
      outDiag.warnings.emplace_back(
          std::to_string(hintStops) +
          " stop(s) reach their rank through Hint_PrimaryAssociatedRankID "
          "(no StopRank rows declared); the hint is followed as the reference "
          "converters do");
  }

  // ---- M1.3 validator: stops without StopRank rows (full ODF only;
  // CODM gains its rows at M1.5 compile time) ----
  for (const auto& [id, s] : outModel.stops)
    if (s.ranks.empty()) outDiag.stopsWithoutRanks.push_back(id);

  // ---- M2.2: Temperament table ----
  // The ODF may spell out twelve cent offsets, or just name a historical
  // tuning. A named tuning we do not know is reported rather than quietly
  // replaced with equal temperament, which would retune the organ silently.
  forEachRow(odfRoot, "Temperament", [&](pugi::xml_node row) {
    OrganTemperament t;
    t.temperamentId = fieldInt(row, "TemperamentID", "a", 0);
    t.name = field(row, "Name", "b");
    if (t.temperamentId == 0) return;

    // Explicit per-note offsets win over the name.
    static const char* const kNoteFields[12] = {
        "CentsOffsetC",  "CentsOffsetCsharp", "CentsOffsetD",  "CentsOffsetDsharp",
        "CentsOffsetE",  "CentsOffsetF",      "CentsOffsetFsharp", "CentsOffsetG",
        "CentsOffsetGsharp", "CentsOffsetA",  "CentsOffsetAsharp", "CentsOffsetB"};
    bool anyExplicit = false;
    std::vector<double> offsets(12, 0.0);
    for (int i = 0; i < 12; ++i) {
      const std::string raw = field(row, kNoteFields[i]);
      if (raw.empty()) continue;
      anyExplicit = true;
      offsets[static_cast<size_t>(i)] = std::strtod(raw.c_str(), nullptr);
    }

    if (anyExplicit) {
      t.centsOffset12 = std::move(offsets);
      t.resolved = true;
    } else if (const Temperament* lib = findTemperament(t.name)) {
      t.centsOffset12 = lib->centsOffset12;
      t.resolved = true;
    } else {
      // Unresolved: left empty so the solver falls back to equal temperament,
      // but recorded so the player is told the organ is not tuned as authored.
      if (std::find(outDiag.unknownTemperaments.begin(),
                    outDiag.unknownTemperaments.end(),
                    t.name) == outDiag.unknownTemperaments.end())
        outDiag.unknownTemperaments.push_back(t.name);
      outDiag.warnings.emplace_back(
          "Temperament '" + t.name + "' is not in the built-in library and the "
          "ODF gives no offsets; this organ will play in equal temperament");
    }
    if (outModel.defaultTemperamentId == 0)
      outModel.defaultTemperamentId = t.temperamentId;
    outModel.temperaments[t.temperamentId] = std::move(t);
  });

  // pipe-pitch-out-of-range: a pipe whose footage, tuning deviation and
  // temperament put it outside anything an organ can sound. Catches a
  // mis-declared harmonic number long before it becomes an aliasing scream.
  {
    Temperament tuning;
    const auto tIt = outModel.temperaments.find(outModel.defaultTemperamentId);
    if (tIt != outModel.temperaments.end() && tIt->second.resolved) {
      tuning.name = tIt->second.name;
      tuning.centsOffset12 = tIt->second.centsOffset12;
    }
    for (const auto& [rankId, rank] : outModel.ranks) {
      // Noise ranks are unpitched by construction — a piston click or a blower
      // has no note and no footage, and HW omits both fields. Running a pitch
      // check over them reports a fault that does not exist.
      if (rank.isNoise) continue;
      for (const auto& pipe : rank.pipes) {
        const double hz = pipeTargetHz(pipe.midiNote, pipe.basePitch64ftHarmonicNum,
                                       outModel.basePitchHz,
                                       pipe.baseTuningDeviationCents, tuning, 0);
        if (pipeHzInRange(hz)) continue;
        outDiag.pipesPitchOutOfRange.push_back(
            {pipe.pipeId, rankId, rank.name, pipe.midiNote,
             pipe.basePitch64ftHarmonicNum, hz});
      }
    }
  }

  // ---- M2.4: Noise table (key/stop/blower/tracker action noises) ----
  // A noise is an ordinary rank flagged so the engine can gate and route it
  // apart from speaking pipework. Options::includeKeyNoises drops them for
  // players who do not want mechanical sound.
  forEachRow(odfRoot, "Noise", [&](pugi::xml_node row) {
    const Id rankId = fieldInt(row, "RankID", "b", 0);
    auto it = outModel.ranks.find(rankId);
    if (it == outModel.ranks.end()) {
      if (rankId != 0) outDiag.danglingIds.push_back(rankId);
      return;
    }
    if (!opts.includeKeyNoises) {
      outModel.ranks.erase(it);
      return;
    }
    it->second.isNoise = true;
    it->second.noiseEffect = true;
    it->second.noiseTriggerSwitchId = fieldInt(row, "TriggerSwitchID", "c", 0);
    if (it->second.noiseTriggerSwitchId != 0 &&
        outModel.switches.count(it->second.noiseTriggerSwitchId) == 0)
      outDiag.danglingIds.push_back(it->second.noiseTriggerSwitchId);
  });

  // ---- M2.4: ContinuousControl (swell shoes, crescendo, generic controls) ----
  forEachRow(odfRoot, "ContinuousControl", [&](pugi::xml_node row) {
    ContinuousControl c;
    // [verified] HW calls this ControlID here, NOT ContinuousControlID —
    // the table name and the field name do not match, and the wrong guess
    // silently dropped every row.
    c.controlId = fieldInt(row, "ControlID", "a", 0);
    if (c.controlId == 0) c.controlId = fieldInt(row, "ContinuousControlID", nullptr, 0);
    c.name = field(row, "Name", "b");
    // The only code on the row is the default console/MIDI assignment, and it
    // is normally empty — HW controls are plain 0..127 with no declared range.
    c.typeCode = fieldInt(row, "DefaultInputOutputContinuousCtrlAsgnCode", "c", 0);
    c.defaultValue = fieldInt(row, "DefaultValue", "f", 0);
    c.minValue = 0;
    c.maxValue = 127;
    // ClickingHigherIncreasesValue is about mouse direction on the console
    // image, not about inverting the value, so it is deliberately not read
    // into `inverted` — that would silently reverse every shoe it appears on.
    // It belongs to the drawn control instead, below.
    c.inverted = false;

    // What makes a control something a player can move rather than a number
    // the organ keeps to itself. Only the drawn ones have an instance: Nancy
    // declares 1420 controls and draws 55.
    //
    // Compact rows had none of these letters, and read DefaultValue from d,
    // which is AccessibleForInput: no compact organ's shoe was tied to its
    // picture, so none could be dragged or seen to move. A compact file
    // writes h and i only as Y, so there absent means no; long-form files
    // keep the old default.
    const bool compactRow = std::string(row.name()) == "o";
    c.imageSetInstanceId = fieldInt(row, "ImageSetInstanceID", "j", 0);
    for (auto other = row.child("MasterpieceOtherInstanceID"); other;
         other = other.next_sibling("MasterpieceOtherInstanceID"))
      if (const int id = other.text().as_int(0); id > 0) c.otherInstanceIds.push_back(id);
    c.clickable = fieldBool(row, "Clickable", "h", !compactRow);
    c.clickingHigherIncreasesValue =
        fieldBool(row, "ClickingHigherIncreasesValue", "i", !compactRow);
    c.rememberState =
        fieldBool(row, "RememberStateFromLastLoad", "g", false);
    c.accessibleForInput = fieldBool(row, "AccessibleForInput", "d", false);
    if (c.controlId == 0) return;
    if (c.minValue > c.maxValue) {
      outDiag.warnings.emplace_back(
          "ContinuousControl " + std::to_string(c.controlId) +
          ": min above max; range swapped");
      std::swap(c.minValue, c.maxValue);
    }
    outModel.continuousControls[c.controlId] = std::move(c);
  });

  // ---- How a drawn control SHOWS its position ----
  // A staircase per image set: the frame to draw for each band of 0..127.
  // Keyed by image set rather than by control, so a hundred identical sliders
  // share one ladder.
  forEachRow(odfRoot, "ContinuousControlImageSetStage", [&](pugi::xml_node row) {
    const Id setId = fieldInt(row, "ImageSetID", "a", 0);
    if (setId == 0) return;
    ContinuousControlImageStage s;
    s.highestValue = fieldInt(row, "HighestContinuousControlValue", "b", 0);
    s.imageIndex = fieldInt(row, "ImageSetIndex", "c", 1);
    outModel.continuousControlStages[setId].push_back(s);
  });
  // The rows do NOT arrive in value order — a real set has the lowest band
  // last — and a lookup that walked them as written would pick the wrong
  // frame for most of the travel.
  for (auto& [setId, stages] : outModel.continuousControlStages) {
    (void)setId;
    std::sort(stages.begin(), stages.end(),
              [](const ContinuousControlImageStage& a,
                 const ContinuousControlImageStage& b) {
                return a.highestValue < b.highestValue;
              });
  }

  // ---- Two controls combined into a third ----
  // An organ builds a level out of several sliders this way: the audio-group
  // level times the noise level, renormalised. Without it, every level slider
  // on a set's own settings page moves a number that reaches no pipe.
  forEachRow(odfRoot, "ContinuousControlDoubleLinkage", [&](pugi::xml_node row) {
    ContinuousControlDoubleLinkage d;
    d.destControlId = fieldInt(row, "DestControl_ID", "i", 0);
    d.firstControlId = fieldInt(row, "FirstSourceControl_ID", "c", 0);
    d.secondControlId = fieldInt(row, "SecondSourceControl_ID", "f", 0);
    if (d.destControlId == 0 || d.firstControlId == 0 || d.secondControlId == 0)
      return;
    d.operationCode = fieldInt(row, "BinaryOperationCode", "b", isCompact(row) ? 3 : 0);
    d.firstCoefficient = fieldDouble(row, "FirstSourceControl_Coefficient", "e", 1.0);
    d.firstIncrement = fieldDouble(row, "FirstSourceControl_Increment", "d", 0.0);
    d.secondCoefficient = fieldDouble(row, "SecondSourceControl_Coefficient", "h", 1.0);
    d.secondIncrement = fieldDouble(row, "SecondSourceControl_Increment", "g", 0.0);
    // The coefficient is routinely absent, and 1.0 is the identity that means
    // "no renormalisation" — which is right for an add and wrong for nothing.
    d.destCoefficient = fieldDouble(row, "DestControl_Coefficient", "k", 1.0);
    d.destIncrement = fieldDouble(row, "DestControl_Increment", "j", 0.0);

    if ((d.operationCode < 1 || d.operationCode > 3) && d.operationCode != 7) {
      outDiag.warnings.emplace_back(
          "ContinuousControlDoubleLinkage into control " +
          std::to_string(d.destControlId) + ": unknown operation code " +
          std::to_string(d.operationCode) + "; the linkage is ignored");
      return;
    }
    outModel.controlDoubleLinkages.push_back(d);
  });

  // ---- M2.4: ContinuousControlLinkage (one control driving another) ----
  // The compact letters are not OdfEdit's for this table past h: real files
  // carry i only alongside a condition switch (its sense), j alone (invert),
  // and numbers in k and l -- -63.5 and 8 on every wind-gauge link, which
  // cannot be an invert flag. k is the increment and l the coefficient.
  forEachRow(odfRoot, "ContinuousControlLinkage", [&](pugi::xml_node row) {
    ContinuousControlLinkage l;
    l.linkageId = fieldInt(row, "ContinuousControlLinkageID", nullptr, 0);
    l.sourceControlId = fieldInt(row, "SourceControlID", "a", 0);
    l.destControlId = fieldInt(row, "DestControlID", "b", 0);
    l.conditionSwitchId = fieldInt(row, "ConditionSwitchID", "h", 0);
    // Absent is "while disengaged": compact files write i only as Y, and
    // only on linkages that have a condition. Long-form files always spell
    // it out, so the default only ever applies to compact ones.
    l.conditionWhenEngaged =
        fieldBool(row, "ConditionSwitchLinkIfEngaged", "i", false);
    l.invert = fieldBool(row, "InvertSourceControlValue", "j", false);
    l.increment = fieldDouble(row, "SourceControlValueIncrement", "k", 0.0);
    l.coefficient = fieldDouble(row, "SourceControlValueCoefficient", "l", 1.0);
    l.linkType = fieldInt(row, "LinkTypeCode", "d", 1);
    l.willisMsPerStep =
        fieldDouble(row, "WillisTypeIncSpeedInMillisecondsPerStepWithOneStepDiff", "e", 0.0);
    l.inertiaAccel = fieldDouble(row, "InertiaModelTypePositiveAcceleratingCoeff", "f", 0.0);
    l.inertiaDamping = fieldDouble(row, "InertiaModelTypePositiveDampingCoeff", "g", 0.0);
    for (Id ref : {l.sourceControlId, l.destControlId})
      if (ref != 0 && outModel.continuousControls.count(ref) == 0)
        outDiag.danglingIds.push_back(ref);
    if (l.conditionSwitchId != 0 &&
        outModel.switches.count(l.conditionSwitchId) == 0)
      outDiag.danglingIds.push_back(l.conditionSwitchId);
    outModel.controlLinkages.push_back(l);
  });

  // ---- Installation packages: where the audio actually lives ----
  // An ODF names the packages it is played from. Reporting a missing one by
  // name beats letting the organ load and come up mute, which is what happens
  // when every sample silently fails to resolve.
  forEachRow(odfRoot, "RequiredInstallationPackage", [&](pugi::xml_node row) {
    InstallationPackage pkg;
    pkg.packageId = fieldInt(row, "InstallationPackageID", "a", 0);
    pkg.name = field(row, "Name", "b");
    pkg.supplierName = field(row, "SupplierName", "e");  // "d" is SupplierID
    if (pkg.packageId == 0) return;
    if (!opts.organRootDir.empty()) {
      std::error_code ec;
      pkg.presentOnDisk = std::filesystem::is_directory(
          pathOf(opts.organRootDir) / "OrganInstallationPackages" /
              packageDirName(pkg.packageId),
          ec);
      if (!pkg.presentOnDisk && pkg.packageId == 1)
        // The standard components come with the program that plays the format,
        // with no sample set of their own: their key, stop and blower noises
        // are generated here.
        outDiag.warnings.emplace_back(
            "the organ uses the standard components (package 000001), which come with no sample set: "
            "its key action, stop action and blower noises are generated stand-ins");
      else if (!pkg.presentOnDisk)
        outDiag.warnings.emplace_back(
            "the organ is played from package " + packageDirName(pkg.packageId) +
            " (\"" + pkg.name + "\"" +
            (pkg.supplierName.empty() ? "" : " by " + pkg.supplierName) +
            "), which is not installed under OrganInstallationPackages");
    }
    outModel.packages[pkg.packageId] = std::move(pkg);
  });

  // ---- M2.3: Enclosure + EnclosurePipe (swell boxes) ----
  forEachRow(odfRoot, "Enclosure", [&](pugi::xml_node row) {
    Enclosure e;
    e.enclosureId = fieldInt(row, "EnclosureID", "a", 0);
    e.name = field(row, "Name", "b");
    // [verified] the shoe that drives this box.
    e.continuousControlId =
        fieldInt(row, "ShutterPositionContinuousControlID", "c", 0);
    if (e.continuousControlId == 0)
      e.continuousControlId = fieldInt(row, "ContinuousControlID", nullptr, 0);
    // An Enclosure row carries no filter numbers at all — the dictionary gives
    // it exactly three attributes (id, name, shutter control). The filter is
    // stated per pipe on EnclosurePipe and gathered there, below.
    if (e.enclosureId == 0) return;
    if (e.continuousControlId != 0 &&
        outModel.continuousControls.count(e.continuousControlId) == 0)
      outDiag.danglingIds.push_back(e.continuousControlId);
    outModel.enclosures[e.enclosureId] = std::move(e);
  });

  // EnclosurePipe rows say which pipework each box encloses. This is what
  // makes expression per rank rather than a filter over the whole organ: an
  // unenclosed Great must stay unenclosed while the Swell shades move.
  //
  // The row also carries the box's filter, stated against each pipe's own
  // pitch: OverallAttnDb is how much quieter the pipe is with the box shut,
  // and the two frequency pairs give the shape of its response — loudest at
  // MaxFreqHz, quietest at MinFreqHz, the lower by ExtraAttnAtMinDb. A
  // MinFreqHz above its MaxFreqHz is a low-pass, below it a high-pass. The
  // engine filters one bus per box rather than one filter per voice, so the
  // box takes the upper quartile of its pipes' frequencies and the mean of
  // their levels — the representative figure for the box — and the raw spread
  // stays in the file where a per-voice filter can use it later. Read as the
  // dictionary numbers them: c..h.
  {
    // Per enclosure, the six values from every row, for a median at the end.
    std::unordered_map<Id, std::vector<std::array<double, 6>>> shadeParams;
    forEachRow(odfRoot, "EnclosurePipe", [&](pugi::xml_node row) {
      const Id encId = fieldInt(row, "EnclosureID", "a", 0);
      auto it = outModel.enclosures.find(encId);
      if (it == outModel.enclosures.end()) {
        if (encId != 0) outDiag.danglingIds.push_back(encId);
        return;
      }
      ++it->second.numShades;
      const Id pipeId = fieldInt(row, "PipeID", "b", 0);
      if (pipeId != 0) {
        // A pipe in two boxes stands in both, their levels multiplied: a
        // GrandOrgue windchest group under a division box and a perspective
        // master. The first box keeps the pipe's place; the others follow.
        const auto existing = outModel.pipeEnclosure.find(pipeId);
        if (existing == outModel.pipeEnclosure.end()) {
          outModel.pipeEnclosure[pipeId] = encId;
        } else if (existing->second != encId) {
          auto& extra = outModel.pipeExtraEnclosures[pipeId];
          const auto at = std::lower_bound(extra.begin(), extra.end(), encId);
          if (at == extra.end() || *at != encId) extra.insert(at, encId);
        }
      }
      // A compact row leaves out whatever holds the format's default filter.
      const bool compact = isCompact(row);
      std::array<double, 6> v{
          fieldDouble(row, "FiltParamWhenClsd_OverallAttnDb", "c", compact ? 6.0 : 0.0),
          fieldDouble(row, "FiltParamWhenClsd_MaxFreqHz", "d", compact ? 1000.0 : 0.0),
          fieldDouble(row, "FiltParamWhenClsd_MinFreqHz", "e", compact ? 5500.0 : 0.0),
          fieldDouble(row, "FiltParamWhenClsd_ExtraAttnAtMinDb", "f", compact ? 12.0 : 0.0),
          fieldDouble(row, "FiltParamWhenOpen_MaxFreqHz", "g", compact ? 200.0 : 0.0),
          fieldDouble(row, "FiltParamWhenOpen_MinFreqHz", "h", compact ? 15000.0 : 0.0)};
      if (v[1] > 0.0 || v[4] > 0.0)
        shadeParams[encId].push_back(v);
    });

    for (auto& [encId, rows] : shadeParams) {
      auto encIt = outModel.enclosures.find(encId);
      if (encIt == outModel.enclosures.end() || rows.empty()) continue;
      // The 75th percentile, not the median. Each pipe's figure is stated
      // against its own pitch, so a box's values climb with the compass and
      // its median describes a pipe LOWER than most of what is heard: on
      // Bégard the open median is 1.7 kHz, which would leave a box that is
      // open sounding permanently closed. The upper quartile is the bus
      // filter's honest compromise — the open box stays close to
      // transparent, the closed one clearly shifted, and the numbers are
      // still the set's own (Bégard closed 932 Hz / open 3.7 kHz, against
      // invented 800 Hz / 12 kHz before). A per-pipe filter is the faithful
      // model and this is where it would go; see the Enclosure comment in
      // OrganModel.h.
      auto quantile = [&rows](size_t i, double q) {
        std::vector<double> col;
        col.reserve(rows.size());
        for (const auto& r : rows)
          if (r[i] > 0.0) col.push_back(r[i]);
        if (col.empty()) return 0.0;
        std::sort(col.begin(), col.end());
        const double pos = q * static_cast<double>(col.size() - 1);
        return col[static_cast<size_t>(pos + 0.5)];
      };
      Enclosure& e = encIt->second;
      // The closed response: loudest at MaxFreqHz, quietest at MinFreqHz,
      // ExtraAttnAtMinDb between them. A set that states one and not the
      // other still names a corner, and the shape falls back to the level
      // alone (a shelf of no depth), which is what the format asks for.
      const double closedMax = quantile(1, 0.75), closedMin = quantile(2, 0.75);
      if (closedMax > 0.0) e.closedMaxHz = closedMax;
      else if (closedMin > 0.0) e.closedMaxHz = closedMin;
      if (closedMin > 0.0) e.closedMinHz = closedMin;
      else e.closedMinHz = e.closedMaxHz;
      // The open response places the sweep's far end. Its depth is not
      // applied: a box fully open is meant to be out of the way, and the
      // format's open attenuation is always zero. Read as the filter's own
      // cutoff, the "when open" figures shut a swell that was wide open:
      // Klais Szikszó's open boxes sat at 100 Hz, and the shoe moved the
      // sound between 100 and 200 Hz (#205).
      const double openMax = quantile(4, 0.75), openMin = quantile(5, 0.75);
      if (openMax > 0.0) e.openMaxHz = openMax;
      if (openMin > 0.0) e.openMinHz = openMin;
      else e.openMinHz = e.openMaxHz;
      // The overall figure is the box's level, across the spectrum; the extra
      // is how much deeper the filter reaches at its quiet end. Added
      // together, a closed box sank by the extra at every frequency as well:
      // 9 dB too quiet on sets that state 3 and 9 (#366). An open box takes
      // the level off entirely.
      auto meanPositive = [&rows](size_t i) {
        double sum = 0.0;
        size_t n = 0;
        for (const auto& r : rows) {
          if (r[i] > 0.0) { sum += r[i]; ++n; }
        }
        return n > 0 ? sum / static_cast<double>(n) : 0.0;
      };
      e.closedAttnDb = -meanPositive(0);
      e.closedShelfDb = meanPositive(3);
      e.openAttnDb = 0.0;
      e.filterParamsFromPipes = true;
    }
  }

  // ---- M2.3: Tremulant table ----
  forEachRow(odfRoot, "Tremulant", [&](pugi::xml_node row) {
    Tremulant t;
    t.tremulantId = fieldInt(row, "TremulantID", "a", 0);
    t.name = field(row, "Name", "b");
    t.controllingSwitchId = fieldInt(row, "ControllingSwitchID", "c", 0);
    // The format's tables give the engaged rate no compact default, and real
    // compact rows leave it out (#822). Every such row writes 6.5 Hz for the
    // disengaged rate, so 6.5 Hz keeps the tremulant at one speed.
    t.engagedHz = fieldDouble(row, "FrequencyWhenEngagedHz", "d", isCompact(row) ? 6.5 : t.engagedHz);
    t.disengagedHz = fieldDouble(row, "FrequencyWhenDisengagedHz", "e",
                                 isCompact(row) ? 9.0 : t.disengagedHz);
    // StartRatePercent / StopRatePercent are how quickly the tremulant winds
    // up and down, which is what TremulantLfo::depthRampSeconds consumes.
    t.startPercent = fieldDouble(row, "StartRatePercent", "f", t.startPercent);
    t.stopPercent = fieldDouble(row, "StopRatePercent", "g", t.stopPercent);
    // The slow drift of the rate and the depth (#806).
    t.rateRandom.on = fieldBool(row, "FrequencyRandomisation_RandomiseFrequency", "h", false);
    if (t.rateRandom.on) {
      t.rateRandom.accel =
          fieldDouble(row, "FrequencyRandomisation_PositiveAcceleratingCoeff", "i", 0.0);
      t.rateRandom.damping =
          fieldDouble(row, "FrequencyRandomisation_PositiveDampingCoeff", "j", 0.0);
      t.rateRandom.fn =
          fieldInt(row, "FrequencyRandomisation_IndexGeneratingProbabilityFn", "k", 0);
      t.rateRandom.maxPct =
          fieldDouble(row, "FrequencyRandomisation_MaxFreqFluctuationPct", "l", 0.0);
    }
    t.depthRandom.on = fieldBool(row, "DepthRandomisation_RandomiseDepth", "m", false);
    if (t.depthRandom.on) {
      t.depthRandom.accel =
          fieldDouble(row, "DepthRandomisation_PositiveAcceleratingCoeff", "n", 0.0);
      t.depthRandom.damping =
          fieldDouble(row, "DepthRandomisation_PositiveDampingCoeff", "p", 0.0);
      t.depthRandom.fn =
          fieldInt(row, "DepthRandomisation_IndexGeneratingProbabilityFn", "q", 0);
      t.depthRandom.maxPct =
          fieldDouble(row, "DepthRandomisation_fMaxDepthFluctuationPct", "r", 0.0);
    }
    // There is NO depth field on the Tremulant row. HW puts modulation depth on
    // TremulantWaveformPipe, per pipe (AmplitudeModDepthAdjustDecibels), which
    // is a different model from one depth per tremulant. Linked below.
    t.waveformId = 0; // set from the TremulantWaveform table
    t.hasWaveform = false;
    if (t.tremulantId == 0) return;
    if (t.controllingSwitchId != 0 &&
        outModel.switches.count(t.controllingSwitchId) == 0)
      outDiag.danglingIds.push_back(t.controllingSwitchId);
    outModel.tremulants[t.tremulantId] = std::move(t);
  });

  // ---- M2.3: TremulantWaveform -> the tremulant it belongs to ----
  //
  // A tremulant can have many waveforms, not one. A set that samples the
  // tremulant pipe by pipe gives each its own: Hajós has 352 for a single
  // tremulant, one per note of each rank. Keeping only the last of them per
  // tremulant left every other pipe unable to find its tremulant, so those
  // pipes did not tremble at all, and each one was reported as a dangling id.
  std::unordered_map<Id, Id> tremOfWaveform;
  forEachRow(odfRoot, "TremulantWaveform", [&](pugi::xml_node row) {
    const Id waveformId = fieldInt(row, "TremulantWaveformID", "a", 0);
    // Field c, not b — b is the Name. Reading the tremulant id out of the name
    // field meant a waveform almost never found its tremulant, and the pipes
    // it modulates were never linked to anything.
    const Id tremId = fieldInt(row, "TremulantID", "c", 0);
    auto it = outModel.tremulants.find(tremId);
    if (it == outModel.tremulants.end()) {
      if (tremId != 0) outDiag.danglingIds.push_back(tremId);
      return;
    }
    if (waveformId == 0) return;
    tremOfWaveform[waveformId] = tremId;
    TremulantWaveform& wave = outModel.tremulantWaveforms[waveformId];
    wave.waveformId = waveformId;
    wave.tremulantId = tremId;
    wave.pitchAndFundamentalSampleId =
        fieldInt(row, "PitchAndFundamentalWaveformSampleID", "d", 0);
    wave.thirdHarmonicSampleId = fieldInt(row, "ThirdHarmonicWaveformSampleID", "e", 0);
    // The first waveform stands for the tremulant where one is wanted.
    if (!it->second.hasWaveform) {
      it->second.waveformId = waveformId;
      it->second.hasWaveform = true;
    }
  });

  // TremulantWaveformPipe says how far one tremulant moves one pipe. This is
  // the link between a tremulant and the pipework it actually reaches: a
  // tremulant belongs to a chest, and the stops on that chest wobble by
  // different amounts.
  {

    forEachRow(odfRoot, "TremulantWaveformPipe", [&](pugi::xml_node row) {
      const Id pipeId = fieldInt(row, "PipeID", "a", 0);
      const Id waveformId = fieldInt(row, "TremulantWaveformID", "b", 0);
      if (pipeId == 0 || waveformId == 0) return;
      const auto tremIt = tremOfWaveform.find(waveformId);
      if (tremIt == tremOfWaveform.end()) {
        outDiag.danglingIds.push_back(waveformId);
        return;
      }
      TremulantPipeMod mod;
      mod.tremulantId = tremIt->second;
      mod.waveformId = waveformId;
      mod.ampDepthDb =
          fieldDouble(row, "AmplitudeModDepthAdjustDecibels", "c", 0.0);
      mod.pitchDepthPct =
          fieldDouble(row, "PitchModDepthAdjustPercent", "d", isCompact(row) ? 100.0 : 0.0);
      outModel.tremulantPipes[pipeId] = mod;

      // The strongest depth any pipe uses is the tremulant's nominal depth,
      // which is what the "enabled but does nothing" check tests against.
      auto& t = outModel.tremulants[mod.tremulantId];
      t.depthPercent = std::max(t.depthPercent, 100.0 * tremulantAmpSwing(mod.ampDepthDb));
    });
  }

  // ---- M2.3/M2.4 validator queries ----
  // enclosure-without-shades: a box that encloses no pipework is inert, and a
  // dead swell pedal is the kind of fault a player notices before we do.
  for (const auto& [id, e] : outModel.enclosures)
    if (e.numShades == 0) outDiag.enclosuresWithoutShades.push_back(id);

  // trem-depth-zero-but-enabled: a tremulant wired to a drawstop but with no
  // depth does nothing when drawn.
  for (const auto& [id, t] : outModel.tremulants)
    if (t.controllingSwitchId != 0 && t.depthPercent == 0.0)
      outDiag.tremulantsDepthZero.push_back(id);

  // continuous-control-unmapped. The code here is HW's DEFAULT console/MIDI
  // assignment, and it is empty on most controls — that means "not assigned by
  // default", which is normal, not a fault. Flagging empty fired on all 1420
  // controls of the Nancy demo: noise, not signal. Only a code that is present
  // and that we have no behaviour for is worth reporting (ADR-002).
  for (const auto& [id, c] : outModel.continuousControls)
    if (c.typeCode != 0) outDiag.unmappedContinuousControls.push_back(id);

  // continuous-control-feedback-loop. This originally walked the linkage graph
  // for ANY cycle, which reported 124 loops on the Nancy demo — an organ that
  // works. Hauptwerk linkages are not a pure dataflow graph: they carry a
  // LinkTypeCode, condition switches and an inertia model, and mutually
  // referencing pairs are ordinary (a control and its inverse, for one). The
  // runtime settles them by bounded relaxation and cannot hang.
  //
  // What IS unambiguously broken is a control wired to itself, so that is all
  // this reports now. A general cycle is not a defect and saying so was wrong.
  for (const auto& l : outModel.controlLinkages)
    if (l.sourceControlId != 0 && l.sourceControlId == l.destControlId)
      outDiag.controlLinkageCycles.push_back(l.sourceControlId);

  // noise-rank-without-sample: a noise rank with no pipes (or pipes with no
  // layers) is silent; key/stop/blower noises are easy to declare and forget.
  for (const auto& [id, r] : outModel.ranks) {
    if (!r.isNoise) continue;
    bool hasAudio = false;
    for (const auto& pipe : r.pipes)
      for (const auto& layer : pipe.layers)
        if (!layer.attacks.empty()) { hasAudio = true; break; }
    if (!hasAudio) outDiag.noiseRanksWithoutSample.push_back(id);
  }

  // ---- M1.4: ImageSet table (shared artwork; elements carry bitmap files) ----
  forEachRow(odfRoot, "ImageSet", [&](pugi::xml_node row) {
    ImageSet set;
    set.imageSetId = fieldInt(row, "ImageSetID", "a", 0);
    set.name = field(row, "Name", "b");
    set.packageId = fieldInt(row, "InstallationPackageID", "c", 0);
    set.widthPx = fieldInt(row, "ImageWidthPixels", "d", 0);
    set.heightPx = fieldInt(row, "ImageHeightPixels", "e", 0);
    // The clickable sub-rectangle. Note these are NOT the width and height:
    // reading them as such would size a drawstop by its knob and a key by its
    // playable part.
    set.clickLeftPx =
        fieldInt(row, "ClickableAreaLeftRelativeXPosPixels", "f", isCompact(row) ? 0 : -1);
    set.clickRightPx = fieldInt(row, "ClickableAreaRightRelativeXPosPixels", "g", -1);
    set.clickTopPx =
        fieldInt(row, "ClickableAreaTopRelativeYPosPixels", "h", isCompact(row) ? 0 : -1);
    set.clickBottomPx =
        fieldInt(row, "ClickableAreaBottomRelativeYPosPixels", "i", -1);
    // Unstated left/top with a stated right/bottom means the area starts at
    // the image's own corner, which is how every real set writes it.
    if (set.clickRightPx > 0 && set.clickLeftPx < 0) set.clickLeftPx = 0;
    if (set.clickBottomPx > 0 && set.clickTopPx < 0) set.clickTopPx = 0;
    set.transparencyMaskFile = field(row, "TransparencyMaskBitmapFilename", "j");
    if (set.imageSetId != 0) outModel.imageSets[set.imageSetId] = std::move(set);
  });

  // ---- M1.4: ImageSetElement table (frames) ----
  forEachRow(odfRoot, "ImageSetElement", [&](pugi::xml_node row) {
    const Id setId = fieldInt(row, "ImageSetID", "a", 0);
    auto setIt = outModel.imageSets.find(setId);
    if (setIt == outModel.imageSets.end()) {
      outDiag.danglingIds.push_back(setId);
      return;
    }
    ImageSetElement el;
    // Hauptwerk's own default is 1, and sets rely on it: the Barton
    // theatre consoles write the index only on the second frame, so a
    // default of 0 left every "up" picture unreachable.
    el.index = fieldInt(row, "ImageIndexWithinSet", "b", 1);
    el.name = field(row, "Name", "c");
    el.bitmapFile = field(row, "BitmapFilename", "d");
    setIt->second.elements.push_back(std::move(el));
  });

  // ---- M1.4: DisplayPage table ----
  forEachRow(odfRoot, "DisplayPage", [&](pugi::xml_node row) {
    DisplayPage page;
    page.pageId = fieldInt(row, "PageID", "a", 0);
    page.name = field(row, "Name", "b");
    page.widthPx = fieldInt(row, "MasterpieceScreenWidth", nullptr, 0);
    page.heightPx = fieldInt(row, "MasterpieceScreenHeight", nullptr, 0);
    if (page.pageId != 0) outModel.displayPages[page.pageId] = std::move(page);
  });

  // ---- M1.4: ImageSetInstance table (placed controls; alt layouts in M4) ----
  forEachRow(odfRoot, "ImageSetInstance", [&](pugi::xml_node row) {
    const Id pageId = fieldInt(row, "DisplayPageID", "e", 0);
    const Id setId = fieldInt(row, "ImageSetID", "c", 0);
    auto pageIt = outModel.displayPages.find(pageId);
    if (pageIt == outModel.displayPages.end()) {
      outDiag.danglingIds.push_back(pageId);
      return;
    }
    if (setId != 0 && outModel.imageSets.count(setId) == 0) {
      outDiag.danglingIds.push_back(setId);
      return;
    }
    ImageSetInstance inst;
    inst.instanceId = fieldInt(row, "ImageSetInstanceID", "a", 0);
    inst.name = field(row, "Name", "b");
    inst.imageSetId = setId;
    inst.defaultImageIndex = fieldInt(row, "DefaultImageIndexWithinSet", "d", 0);
    // Absent means the default, and the default is 8: the format's own program
    // writes 8 into every layer a compact definition leaves out when it
    // rewrites it in full (Nancy). Guessing 3 put Nancy's compact Simple Jamb
    // tiles under its layer-6 picture, which then showed a fixed state that no
    // click changed (#53). Sets built on the custom-organ template write 1 for
    // page backgrounds and 2 for the panels on them and leave it out for the
    // labels that must show on top, which 8 still does; 12 is for controls.
    inst.layer = fieldInt(row, "ScreenLayerNumber", "f", 8);
    inst.leftPx = fieldInt(row, "LeftXPosPixels", "g", 0);
    inst.tileRightPx = fieldInt(row, "RightXPosPixelsIfTiling", "i", -1);
    inst.tileBottomPx = fieldInt(row, "BottomYPosPixelsIfTiling", "j", -1);
    inst.topPx = fieldInt(row, "TopYPosPixels", "h", 0);

    // The same thing on the set's other console layouts. Each alternate names
    // its own image set as well as its position, because a stop knob drawn for
    // a wide console is not the one drawn for a narrow one. The letter codes
    // skip 'o' — Hauptwerk's compact form never uses it, presumably because it
    // reads as a zero.
    static constexpr const char* kAltSet[3] = {
        "AlternateScreenLayout1_ImageSetID", "AlternateScreenLayout2_ImageSetID",
        "AlternateScreenLayout3_ImageSetID"};
    static constexpr const char* kAltLeft[3] = {
        "AlternateScreenLayout1_LeftXPosPixels",
        "AlternateScreenLayout2_LeftXPosPixels",
        "AlternateScreenLayout3_LeftXPosPixels"};
    static constexpr const char* kAltTop[3] = {
        "AlternateScreenLayout1_TopYPosPixels",
        "AlternateScreenLayout2_TopYPosPixels",
        "AlternateScreenLayout3_TopYPosPixels"};
    static constexpr const char* kAltRight[3] = {
        "AlternateScreenLayout1_RightXPosPixelsIfTiling",
        "AlternateScreenLayout2_RightXPosPixelsIfTiling",
        "AlternateScreenLayout3_RightXPosPixelsIfTiling"};
    static constexpr const char* kAltBottom[3] = {
        "AlternateScreenLayout1_BottomYPosPixelsIfTiling",
        "AlternateScreenLayout2_BottomYPosPixelsIfTiling",
        "AlternateScreenLayout3_BottomYPosPixelsIfTiling"};
    static constexpr const char* kAltCodes[3][5] = {
        {"k", "l", "m", "n", "p"},
        {"q", "r", "s", "t", "u"},
        {"v", "w", "x", "y", "z"}};

    for (int a = 0; a < 3; ++a) {
      auto& alt = inst.alternates[a];
      alt.imageSetId = fieldInt(row, kAltSet[a], kAltCodes[a][0], 0);
      if (alt.imageSetId == 0) continue; // this set does not offer that layout
      alt.leftPx = fieldInt(row, kAltLeft[a], kAltCodes[a][1], 0);
      alt.topPx = fieldInt(row, kAltTop[a], kAltCodes[a][2], 0);
      alt.tileRightPx = fieldInt(row, kAltRight[a], kAltCodes[a][3], -1);
      alt.tileBottomPx = fieldInt(row, kAltBottom[a], kAltCodes[a][4], -1);
      if (outModel.imageSets.count(alt.imageSetId) == 0)
        outDiag.danglingIds.push_back(alt.imageSetId);
    }

    pageIt->second.instances.push_back(std::move(inst));
  });

  // A switch drawn with a click area of a pixel or two, on every layout, is a
  // placeholder no player can hit. Hill's Great Mixture III is one drawstop
  // over three ranks; the second and third rank each carry a clickable switch
  // drawn as a one-pixel image. Taken for knobs, they stood in for the
  // drawstop, and General Cancel, which knows only the drawstop, left them
  // drawn (#832).
  {
    std::unordered_map<Id, const ImageSetInstance*> instances;
    for (const auto& [pid, page] : outModel.displayPages)
      for (const auto& inst : page.instances) instances.emplace(inst.instanceId, &inst);
    auto tiny = [&outModel](Id setId) {
      const auto it = outModel.imageSets.find(setId);
      if (it == outModel.imageSets.end()) return false;
      const ImageSet& s = it->second;
      const int left = std::max(0, s.clickLeftPx), top = std::max(0, s.clickTopPx);
      return (s.clickRightPx >= 0 && s.clickRightPx - left < 3) ||
             (s.clickBottomPx >= 0 && s.clickBottomPx - top < 3);
    };
    for (auto& [sid, sw] : outModel.switches) {
      if (sw.dispInstanceId == 0 || !sw.clickable) continue;
      const auto it = instances.find(sw.dispInstanceId);
      if (it == instances.end() || it->second->imageSetId == 0 || !tiny(it->second->imageSetId)) continue;
      bool anyHittable = false;
      for (const auto& alt : it->second->alternates)
        if (alt.imageSetId != 0 && !tiny(alt.imageSetId)) anyHittable = true;
      if (!anyHittable) sw.clickable = false;
    }
  }

  // ---- M1.4: TextInstance table ----
  forEachRow(odfRoot, "TextInstance", [&](pugi::xml_node row) {
    const Id pageId = fieldInt(row, "DisplayPageID", "e", 0);
    auto pageIt = outModel.displayPages.find(pageId);
    if (pageIt == outModel.displayPages.end()) {
      outDiag.danglingIds.push_back(pageId);
      return;
    }
    TextInstance t;
    t.textInstanceId = fieldInt(row, "TextInstanceID", "a", 0);
    t.name = field(row, "Name", "b");
    t.text = field(row, "Text", "d");
    t.styleId = fieldInt(row, "TextStyleID", "c", 0);
    t.xPx = fieldInt(row, "XPosPixels", "f", 0);
    t.yPx = fieldInt(row, "YPosPixels", "g", 0);
    t.boxWidthPx = fieldInt(row, "BoundingBoxWidthPixelsIfWordWrap", "h", 0);
    t.boxHeightPx = fieldInt(row, "BoundingBoxHeightPixelsIfWordWrap", "i", 0);
    // The flag and the ID are separate fields, and a set that fills in the ID
    // without setting the flag still means it.
    t.attachedInstanceId = fieldInt(row, "AttachedToImageSetInstanceID", "k", 0);
    if (!fieldBool(row, "AttachedToAnImageSetInstance", "j", true))
      t.attachedInstanceId = 0;
    t.posRelativeToInstance =
        fieldBool(row, "PosRelativeToTopLeftOfImageSetInstance", "l", false);
    // The other console layouts: text, style, position and box for each.
    static constexpr const char* kAltText[3][6] = {
        {"AlternateScreenLayout1_Text", "AlternateScreenLayout1_TextStyleID",
         "AlternateScreenLayout1_XPosPixels", "AlternateScreenLayout1_YPosPixels",
         "AlternateScreenLayout1_BoundingBoxWidthPixelsIfWordWrap",
         "AlternateScreenLayout1_BoundingBoxHeightPixelsIfWordWrap"},
        {"AlternateScreenLayout2_Text", "AlternateScreenLayout2_TextStyleID",
         "AlternateScreenLayout2_XPosPixels", "AlternateScreenLayout2_YPosPixels",
         "AlternateScreenLayout2_BoundingBoxWidthPixelsIfWordWrap",
         "AlternateScreenLayout2_BoundingBoxHeightPixelsIfWordWrap"},
        {"AlternateScreenLayout3_Text", "AlternateScreenLayout3_TextStyleID",
         "AlternateScreenLayout3_XPosPixels", "AlternateScreenLayout3_YPosPixels",
         "AlternateScreenLayout3_BoundingBoxWidthPixelsIfWordWrap",
         "AlternateScreenLayout3_BoundingBoxHeightPixelsIfWordWrap"}};
    static constexpr const char* kAltTextCodes[3][6] = {
        {"m", "n", "p", "q", "r", "s"},
        {"t", "u", "v", "w", "x", "y"},
        {"z", "a1", "b1", "c1", "d1", "e1"}};
    for (int a = 0; a < 3; ++a) {
      auto& alt = t.alternates[a];
      alt.text = field(row, kAltText[a][0], kAltTextCodes[a][0]);
      alt.styleId = fieldInt(row, kAltText[a][1], kAltTextCodes[a][1], 0);
      alt.xPx = fieldInt(row, kAltText[a][2], kAltTextCodes[a][2], 0);
      alt.yPx = fieldInt(row, kAltText[a][3], kAltTextCodes[a][3], 0);
      alt.boxWidthPx = fieldInt(row, kAltText[a][4], kAltTextCodes[a][4], 0);
      alt.boxHeightPx = fieldInt(row, kAltText[a][5], kAltTextCodes[a][5], 0);
    }
    pageIt->second.texts.push_back(std::move(t));
  });

  // ---- TextStyle: the font a TextInstance is drawn in ----
  // Defaults follow Hauptwerk's own: Arial, 10 pixels, normal weight, white,
  // centred both ways.
  forEachRow(odfRoot, "TextStyle", [&](pugi::xml_node row) {
    TextStyle t;
    t.styleId = fieldInt(row, "StyleID", "a", 0);
    if (t.styleId == 0) return;
    t.name = field(row, "Name", "b");
    t.faceWindows = field(row, "Face_WindowsName", "c");
    t.faceMac = field(row, "Face_MacName", "d");
    t.faceLinux = field(row, "Face_LinuxName", "e");
    t.sizePx = fieldInt(row, "Font_SizePixels", "f", 10);
    t.weightCode = fieldInt(row, "Font_WeightCode", "g", 2);
    t.italic = fieldBool(row, "Font_Italic", "h", false);
    t.underline = fieldBool(row, "Font_Underline", "i", false);
    // Absent fields are at their defaults, and the defaults are white and
    // centred: compact files omit a default and write everything else, so a
    // style for dark red spells out <k>0</k><l>0</l> and one that hangs its
    // text from the top spells out <n>1</n>. "Tab11Black/WhtTxt" names no
    // colour at all, and neither do the labels painted on dark stop tabs.
    t.red = fieldInt(row, "Colour_Red", "j", 255);
    t.green = fieldInt(row, "Colour_Green", "k", 255);
    t.blue = fieldInt(row, "Colour_Blue", "l", 255);
    t.hAlignCode = fieldInt(row, "HorizontalAlignmentCode", "m", 0);
    t.vAlignCode = fieldInt(row, "VerticalAlignmentCode", "n", 0);
    outModel.textStyles[t.styleId] = std::move(t);
  });

  // ---- M1.4 validator: missing images / empty pages / unreferenced sets ----
  if (!opts.organRootDir.empty()) {
    DiskIndex disk(opts.organRootDir);
    auto checkImage = [&](const std::string& rel) {
      if (rel.empty()) return;
      if (disk.missing(rel))
        outDiag.missingImageFiles.push_back(rel);
    };
    for (const auto& [id, set] : outModel.imageSets) {
      (void)id;
      checkImage(set.transparencyMaskFile);
      for (const auto& el : set.elements) checkImage(el.bitmapFile);
    }
  }
  for (const auto& [id, page] : outModel.displayPages)
    if (page.instances.empty() && page.texts.empty())
      outDiag.emptyDisplayPages.push_back(id);
  {
    std::unordered_set<Id> referenced;
    for (const auto& [id, page] : outModel.displayPages) {
      (void)id;
      for (const auto& inst : page.instances)
        if (inst.imageSetId != 0) referenced.insert(inst.imageSetId);
    }
    for (const auto& [id, set] : outModel.imageSets) {
      (void)set;
      if (referenced.count(id) == 0) outDiag.unreferencedImageSets.push_back(id);
    }
  }

  // ---- M1.5: Combination table ----
  forEachRow(odfRoot, "Combination", [&](pugi::xml_node row) {
    Combination c;
    c.combinationId = fieldInt(row, "CombinationID", "a", 0);
    c.name = field(row, "Name", "b");
    // Two things at once: 1-7 name a kind, 1xx/2xx/... name a specific piston
    // (the piston switches' own assignment codes: a general cancel is 100).
    //
    // A compact row letters these differently from the long form's order: c is
    // the activating switch, f AllowsCapture and g the type, as the format's
    // own program shows when it rewrites one in full (Nancy, #53). Read in the
    // long order, c gave the switch number as the type, and the piston was only
    // found when that switch's assignment code happened to equal its number
    // (Lemmer's do); Nancy's crescendo steps were wired to nothing. Some
    // compact files write no type at all (Hajos): for those the switch number
    // stays the type, which is how they were read before and how their pistons
    // and cancels were found.
    const bool compact = isCompact(row);
    if (compact) {
      c.activatingSwitchId = fieldInt(row, "ActivatingSwitchID", "c", 0);
      c.type = fieldInt(row, "CombinationTypeCode", "g", c.activatingSwitchId);
      c.canEngage = fieldBool(row, "CanEngageControlledSwitches", "d", true);
      c.canDisengage = fieldBool(row, "CanDisengageControlledSwitches", "e", true);
    } else {
      c.type = fieldInt(row, "CombinationTypeCode", "c", 0);
      c.activatingSwitchId = fieldInt(row, "ActivatingSwitchID", "d", 0);
      c.canEngage = fieldBool(row, "CanEngageControlledSwitches", "e", true);
      c.canDisengage = fieldBool(row, "CanDisengageControlledSwitches", "f", true);
    }
    // A cancel takes its behaviour from its TYPE, not from these flags.
    //
    // The flags are worth distrusting here. Lemmer sets exactly one of them to
    // N, and only on its four cancels — and under the field order the OdfEdit
    // dictionary gives, that one is "may not DISENGAGE", which would make a
    // cancel unable to cancel. The type codes are documented outright (6 is a
    // general cancel, 7 a divisional one, and the x00 members of the 1xx/2xx
    // families are cancels too), so the type decides and the flags do not get
    // to contradict it.
    if (c.isCancel()) {
      c.canEngage = false;
      c.canDisengage = true;
    }
    // AllowsCapture also carries a kind code (1 template, 2 general, ...) as
    // well as Y/N, so anything that is not an explicit N allows capture.
    c.allowsCapture = field(row, "AllowsCapture", compact ? "f" : "g") != "N";
    // Written by the GrandOrgue import for a manual's divisionals.
    c.divisionId = fieldInt(row, "DivisionID", nullptr, 0);
    if (c.combinationId != 0) outModel.combinations[c.combinationId] = std::move(c);
  });

  // A divisional the definition places in no division names it by its piston
  // code: the 2xx pistons belong to division 1, the 3xx to division 2, up to
  // the 8xx for division 7; the 1xx are the generals. Wildervank's "Div1
  // combination 01" is 201 and division 1 its PED; Lemmer's "Great 01" is 301
  // and division 2 its GREAT (#572).
  for (auto& [id, c] : outModel.combinations) {
    (void)id;
    if (c.divisionId != 0) continue;
    int code = c.type >= 100 ? c.type : 0;
    if (code == 0)
      if (const auto s = outModel.switches.find(c.activatingSwitchId); s != outModel.switches.end())
        code = s->second.asgnCode;
    const Id division = static_cast<Id>(code / 100 - 1);
    if (code >= 200 && code < 900 && outModel.divisions.count(division) != 0) c.divisionId = division;
  }

  // ---- M1.5: CombinationElement table (capture wiring; dangling = report) ----
  forEachRow(odfRoot, "CombinationElement", [&](pugi::xml_node row) {
    const Id comboId = fieldInt(row, "CombinationID", "b", 0);
    auto comboIt = outModel.combinations.find(comboId);
    if (comboIt == outModel.combinations.end()) {
      outDiag.danglingIds.push_back(comboId);
      return;
    }
    CombinationElement el;
    el.combinationId = comboId;
    el.controlledSwitchId = fieldInt(row, "ControlledSwitchID", "c", 0);
    el.capturedSwitchId = fieldInt(row, "CapturedSwitchID", "d", 0);
    // The state the organ shipped with, and a separate flag that flips it on
    // the way out. These are fields e and f — reading the stored state out of
    // f, as this did, both took the wrong field and inverted it, so every
    // piston would have recalled the opposite of what it was set to.
    el.storedEngaged = fieldBool(row, "InitialStoredStateIsEngaged", "e", false);
    el.invertWhenActivating =
        fieldBool(row, "InvertStoredStateWhenActivating", "f", false);
    el.memorySwitchId = fieldInt(row, "MemorySwitchID", "g", 0);
    if (el.memorySwitchId != 0 && outModel.switches.count(el.memorySwitchId) == 0) {
      outDiag.danglingIds.push_back(el.memorySwitchId);
      el.memorySwitchId = 0;
    }
    if (el.controlledSwitchId != 0 && outModel.switches.count(el.controlledSwitchId) == 0)
      outDiag.danglingIds.push_back(el.controlledSwitchId);
    if (el.capturedSwitchId != 0 && outModel.switches.count(el.capturedSwitchId) == 0)
      outDiag.danglingIds.push_back(el.capturedSwitchId);
    comboIt->second.elements.push_back(el);
  });

  latchDrawstops(outModel, outDiag);

  // Every field of a known table that holds a value and that no part of the
  // loader asked for. A field the format has and this player ignores is a
  // feature some organ uses and nobody has implemented yet.
  if (opts.reportUnreadFields) {
    fieldsAskedFor = nullptr;
    struct Unread { size_t rows = 0; std::vector<std::string> values; bool more = false; };
    std::map<std::string, Unread> unread;
    for (pugi::xml_node list : odfRoot.children()) {
      if (list.type() != pugi::node_element || lower(list.name()) != "objectlist")
        continue;
      const std::string table = list.attribute("ObjectType").value();
      if (knownTables().count(table) == 0) continue;
      for (pugi::xml_node row : list.children()) {
        if (row.type() != pugi::node_element) continue;
        for (pugi::xml_node f : row.children()) {
          if (f.type() != pugi::node_element) continue;
          const std::string key = table + "." + f.name();
          const std::string value = trim(f.child_value());
          if (asked.count(key) != 0 || value.empty()) continue;
          auto& u = unread[key];
          ++u.rows;
          if (std::find(u.values.begin(), u.values.end(), value) != u.values.end()) continue;
          if (u.values.size() < 3) u.values.push_back(value.substr(0, 24));
          else u.more = true;
        }
      }
    }
    // With the values it holds: a field that says the same thing in every
    // row is usually the format's default, which ignoring changes nothing.
    for (const auto& [key, u] : unread) {
      std::string line = key + " (" + std::to_string(u.rows) + " row(s): ";
      for (size_t i = 0; i < u.values.size(); ++i) line += (i ? ", " : "") + u.values[i];
      outDiag.unreadFields.push_back(line + (u.more ? ", ...)" : ")"));
    }
  }

  return outDiag.ok();
}

// ---- M1.5: CODM ObjectList compiler (MP-CODM-HWv9) ----
//
// CODM rows carry no UniqueID: Hauptwerk allocates object IDs when it compiles
// the custom-organ definition into a full model. We do the same, deterministically,
// from a per-table base plus the row ordinal, so a given CODM file always compiles
// to the same IDs (diffable validator output, and combination/voicing files stay
// valid across reloads).
namespace {

constexpr Id kCodmDivisionIdBase  = 1000;
constexpr Id kCodmKeyboardIdBase  = 1100;
constexpr Id kCodmRankIdBase      = 2000;
constexpr Id kCodmStopIdBase      = 3000;
constexpr Id kCodmSwitchIdBase    = 4000;
constexpr Id kCodmCouplerIdBase   = 5000;
constexpr Id kCodmTremulantIdBase = 6000;
constexpr Id kCodmTremSwitchBase  = 6500;
constexpr Id kCodmEnclosureIdBase = 7000;
constexpr Id kCodmWindIdBase      = 8000;

// A division named "pedal" becomes manual 0; the rest are numbered in file
// order (the CODM guide lists Pedal + Manual 1-6 as the standard set, but the
// row order is what fixes the console layout).
bool looksLikePedal(const std::string& name) {
  const std::string n = lower(name);
  return n.find("pedal") != std::string::npos || n.find("ped.") != std::string::npos;
}

} // namespace

bool parseCodm(const pugi::xml_node& odfRoot, const OdfLoader::Options& opts,
               OrganModel& model, OdfDiagnostics& diag) {
  (void)opts;

  auto noteUnhandled = [&](const std::string& table, const std::string& fieldName) {
    const std::string key = table + "." + fieldName;
    auto& v = diag.codmUnhandledFields;
    if (std::find(v.begin(), v.end(), key) == v.end()) v.push_back(key);
  };
  auto noteUnmapped = [&](const std::string& table) {
    auto& v = diag.codmUnmappedElements;
    if (std::find(v.begin(), v.end(), table) == v.end()) v.push_back(table);
  };
  // ADR-002: every field we did not consume is reported, never silently lost.
  auto reportUnconsumed = [&](const pugi::xml_node& row, const std::string& table,
                              const std::unordered_set<std::string>& handled) {
    for (pugi::xml_node f : row.children()) {
      if (f.type() != pugi::node_element) continue;
      if (handled.count(f.name()) == 0) noteUnhandled(table, f.name());
    }
  };

  // Registered CODM tables (codm-summary + guide prose), matched
  // case-insensitively (the guide shows both "division" and "CustomDisplayPage").
  auto isKnown = [](const std::string& t) {
    static const std::unordered_set<std::string> known = {
      "_general", "division", "rank", "stop", "stoprank", "coupler",
      "tremulant", "enclosure", "combination", "divisional", "general",
      "shortcutpiston", "reversiblepiston", "customdisplaypage",
      "customdisplaylabel", "customdisplaycontrolstyle",
      "customdisplaykeyboardstyle", "noise", "soundeffect", "package",
      "customorganrank", "customorgantremulantwaveformset",
      "tremulantwaveformset",
    };
    return known.count(t) != 0;
  };

  // Divisions must exist before stops and enclosures can attach to them, so the
  // compiler walks table-by-table in dependency order, not in file order.
  std::vector<pugi::xml_node> lists;
  for (pugi::xml_node list : odfRoot.children()) {
    if (list.type() != pugi::node_element) continue;
    if (lower(list.name()) != "objectlist") continue;
    const std::string type = lower(list.attribute("ObjectType").value());
    if (type.empty()) {
      diag.warnings.emplace_back("CODM: ObjectList without ObjectType (skipped)");
      continue;
    }
    if (!isKnown(type)) {
      diag.warnings.emplace_back("unknown CODM ObjectType preserved (forward-compat): " + type);
      continue;
    }
    lists.push_back(list);
  }

  auto forEachCodmRow = [&](const char* table,
                            const std::function<void(const pugi::xml_node&, int)>& fn) {
    int ordinal = 0;
    for (const pugi::xml_node& list : lists) {
      if (lower(list.attribute("ObjectType").value()) != table) continue;
      for (pugi::xml_node row : list.children()) {
        if (row.type() != pugi::node_element) continue;
        fn(row, ordinal++);
      }
    }
  };

  // ---- _general [guide]: UniqueOrganID + organ Name ----
  forEachCodmRow("_general", [&](const pugi::xml_node& row, int) {
    model.uniqueOrganId = fieldInt(row, "UniqueOrganID", nullptr, model.uniqueOrganId);
    const std::string n = field(row, "Name");
    if (!n.empty() && model.organName.empty()) model.organName = n;
    reportUnconsumed(row, "_general", {"UniqueOrganID", "Name"});
  });

  // ---- division [guide]: Name + windchest pressure drop ----
  // Each division also gets one keyboard (the CODM console is one manual per
  // division) and one wind compartment when a pressure drop is declared.
  int manualCounter = 0;
  std::vector<Id> divisionOrder; // file order -> division id, for stop/coupler lookup
  forEachCodmRow("division", [&](const pugi::xml_node& row, int ordinal) {
    Division d;
    d.divisionId = kCodmDivisionIdBase + ordinal;
    d.name = field(row, "Name");
    d.manualNumber = looksLikePedal(d.name) ? 0 : ++manualCounter;

    Keyboard kb;
    kb.keyboardId = kCodmKeyboardIdBase + ordinal;
    kb.name = d.name.empty() ? ("Keyboard " + std::to_string(ordinal + 1)) : d.name;
    // CODM console defaults: 32-note pedalboard, 61-note manuals, both from C1.
    kb.numKeys = (d.manualNumber == 0) ? 32 : 61;
    kb.firstMidiNote = 36;
    d.keyboardIds.push_back(kb.keyboardId);
    model.keyboards[kb.keyboardId] = std::move(kb);

    const double dropPct =
        fieldDouble(row, "WindModel_WindchestPressureDropPctAtMaxLoad", nullptr, -1.0);
    if (dropPct >= 0.0) {
      WindCompartment wc;
      wc.compartmentId = kCodmWindIdBase + ordinal;
      wc.name = d.name;
      // A declared pressure drop means the chest is modelled, not infinite.
      wc.infiniteVolume = (dropPct == 0.0);
      wc.defaultPressureInches = 1.0;
      model.wind[wc.compartmentId] = std::move(wc);
    }

    divisionOrder.push_back(d.divisionId);
    reportUnconsumed(row, "division",
                     {"Name", "WindModel_WindchestPressureDropPctAtMaxLoad"});
    model.divisions[d.divisionId] = std::move(d);
  });

  // ---- rank [guide]: Name + pitch/footage + tremulant code ----
  forEachCodmRow("rank", [&](const pugi::xml_node& row, int ordinal) {
    Rank r;
    r.rankId = kCodmRankIdBase + ordinal;
    r.name = field(row, "Name");
    const int outHarm =
        fieldInt(row, "Pitch_RankBaseOutputPitch64ftHarmonicNum", nullptr, 8);
    const int recHarm = fieldInt(
        row, "Samples_RankBasePitch64ftHarmNumIfAssumedTunedToConcertPitch", nullptr,
        outHarm);
    // Pipes come from the sample-set install, not from the CODM row: the row
    // only declares the rank's pitch contract, which every pipe inherits. The
    // contract is parked on a template SampleRef keyed by rank id so M2 pipe
    // generation reads it from one place.
    SampleRef pitchContract;
    pitchContract.sampleId = r.rankId;
    pitchContract.rankBasePitch64ftHarmonicNum = recHarm;
    model.samples[r.rankId] = pitchContract;
    if (outHarm != recHarm)
      diag.warnings.emplace_back(
          "CODM rank '" + r.name + "': output pitch 64ft harmonic " +
          std::to_string(outHarm) + " differs from sample-assumed " +
          std::to_string(recHarm) + " (transposed rank)");

    reportUnconsumed(row, "rank",
                     {"Name", "Pitch_RankBaseOutputPitch64ftHarmonicNum",
                      "Samples_RankBasePitch64ftHarmNumIfAssumedTunedToConcertPitch",
                      "Trem_TremulantCode"});
    model.ranks[r.rankId] = std::move(r);
  });

  // ---- stop [guide]: Name (+ optional explicit division / assignment code) ----
  forEachCodmRow("stop", [&](const pugi::xml_node& row, int ordinal) {
    Stop s;
    s.stopId = kCodmStopIdBase + ordinal;
    s.name = field(row, "Name");
    s.defaultAsgnCode = fieldInt(row, "DefaultInputOutputAsgnCode", nullptr, 0);
    const int explicitDiv = fieldInt(row, "DivisionID", nullptr, 0);
    if (explicitDiv > 0 && explicitDiv <= static_cast<int>(divisionOrder.size())) {
      s.divisionId = divisionOrder[static_cast<size_t>(explicitDiv - 1)];
    } else if (s.defaultAsgnCode != 0) {
      const int di = mp::codm::captureDivisionForStopCode(s.defaultAsgnCode);
      if (di >= 0 && di < static_cast<int>(divisionOrder.size()))
        s.divisionId = divisionOrder[static_cast<size_t>(di)];
      else
        diag.unmappedAsgnCodes.push_back(s.defaultAsgnCode);
    }
    if (s.divisionId == 0 && !divisionOrder.empty()) {
      // Nothing in the row pins the stop to a division. Rather than drop it,
      // park it on the first division and say so (ADR-002).
      s.divisionId = divisionOrder.front();
      diag.warnings.emplace_back(
          "CODM stop '" + s.name +
          "': no DivisionID/assignment code; parked on first division");
    }
    // Every CODM stop gets the drawstop switch the player pulls.
    Switch sw;
    sw.switchId = kCodmSwitchIdBase + ordinal;
    sw.name = s.name;
    model.switches[sw.switchId] = sw;
    s.controllingSwitchId = sw.switchId;

    // StopRank rows arrive with the sample-set install, not from CODM.
    if (s.ranks.empty()) diag.stopsWithoutRanks.push_back(s.stopId);

    reportUnconsumed(row, "stop", {"Name", "DivisionID", "DefaultInputOutputAsgnCode"});
    model.stops[s.stopId] = std::move(s);
  });

  // ---- coupler [guide]: Name (+ code) -> Switch + KeyAction ----
  forEachCodmRow("coupler", [&](const pugi::xml_node& row, int ordinal) {
    Switch sw;
    sw.switchId = kCodmCouplerIdBase + ordinal;
    sw.name = field(row, "Name");
    sw.isCoupler = true;
    model.switches[sw.switchId] = sw;

    KeyAction ka;
    ka.id = kCodmCouplerIdBase + ordinal;
    ka.conditionSwitchId = sw.switchId;
    ka.actionType = 1;
    const int code = fieldInt(row, "Coupler_CouplerCode", nullptr, 0);
    if (code != 0 && mp::codm::captureDivisionForCouplerCode(code) == -1)
      diag.unmappedActionTypes.push_back(code);
    // Source/destination divisions come from the coupler-code table, which is
    // M3 work; the linkage is recorded now so the switch is never orphaned.
    model.keyActions.push_back(ka);

    reportUnconsumed(row, "coupler", {"Name", "Coupler_CouplerCode"});
  });

  // ---- tremulant [guide]: Name (+ rates) ----
  forEachCodmRow("tremulant", [&](const pugi::xml_node& row, int ordinal) {
    Tremulant t;
    t.tremulantId = kCodmTremulantIdBase + ordinal;
    t.name = field(row, "Name");
    t.engagedHz = fieldDouble(row, "Trem_EngagedRateHz", nullptr, t.engagedHz);
    t.disengagedHz = fieldDouble(row, "Trem_DisengagedRateHz", nullptr, t.disengagedHz);
    model.tremulants[t.tremulantId] = t;

    Switch sw;
    sw.switchId = kCodmTremSwitchBase + ordinal;
    sw.name = t.name;
    sw.isTremulant = true;
    model.switches[sw.switchId] = std::move(sw);

    reportUnconsumed(row, "tremulant",
                     {"Name", "Trem_EngagedRateHz", "Trem_DisengagedRateHz"});
  });

  // ---- enclosure [guide]: Name + Encl_EnclosureCode ----
  forEachCodmRow("enclosure", [&](const pugi::xml_node& row, int ordinal) {
    Enclosure e;
    e.enclosureId = kCodmEnclosureIdBase + ordinal;
    e.name = field(row, "Name");
    // Encl_EnclosureCode selects which console shoe drives this enclosure. The
    // code-to-shoe table is HW-licensed detail (M2 verification); the raw code
    // is kept as the continuous-control id so nothing is lost.
    e.continuousControlId = fieldInt(row, "Encl_EnclosureCode", nullptr, 0);
    model.enclosures[e.enclosureId] = std::move(e);

    reportUnconsumed(row, "enclosure", {"Name", "Encl_EnclosureCode"});
  });

  // ---- customdisplaypage [guide]: DisplayPageID + Name ----
  forEachCodmRow("customdisplaypage", [&](const pugi::xml_node& row, int) {
    DisplayPage page;
    page.pageId = fieldInt(row, "DisplayPageID", nullptr, 0);
    page.name = field(row, "Name");
    reportUnconsumed(row, "customdisplaypage", {"DisplayPageID", "Name"});
    if (page.pageId != 0) model.displayPages[page.pageId] = std::move(page);
  });

  // ---- registered but not yet compiled ----
  // Tables whose semantics still need licensed-install verification. Their rows
  // are reported field by field, so the remaining gap is an explicit checklist.
  static const char* const kPending[] = {
      "stoprank", "combination", "divisional", "general", "shortcutpiston",
      "reversiblepiston", "customdisplaylabel", "customdisplaycontrolstyle",
      "customdisplaykeyboardstyle", "noise", "soundeffect", "package",
      "customorganrank", "customorgantremulantwaveformset", "tremulantwaveformset"};
  for (const char* table : kPending) {
    bool any = false;
    forEachCodmRow(table, [&](const pugi::xml_node& row, int) {
      any = true;
      reportUnconsumed(row, table, {});
    });
    if (any) noteUnmapped(table);
  }

  // MP-CODM-HWv9 fixed defaults (CodmCompiler): setter + jamb/divisional rules.
  mp::codm::applyCodmDefaults(model, diag);
  return diag.ok();
}

namespace {

// The definition's grandparent, unless the immediate parent is itself named
// OrganDefinitions (case-insensitively -- these sets are authored on
// Windows), in which case its parent is the root. A loose ODF with neither
// falls back to its own containing directory.
std::filesystem::path organRootFrom(const std::filesystem::path& odfPath) {
  std::filesystem::path root = odfPath.parent_path();
  const std::string name = lower(utf8Of(root.filename()));
  if (name == "organdefinitions") root = root.parent_path();
  return root;
}

bool hasInstallationPackages(const std::filesystem::path& root) {
  std::error_code ec;
  return std::filesystem::is_directory(root / "OrganInstallationPackages", ec);
}

} // namespace

std::string restoreLogicalOdfPath(
    const std::string& odfPath,
    const std::vector<std::string>& libraryRoots) {
  namespace fs = std::filesystem;

  std::error_code ec;
  const fs::path selected =
      fs::weakly_canonical(pathOf(odfPath), ec);

  if (ec) return odfPath;

  for (const auto& root : libraryRoots) {
    const fs::path logicalDefinitions =
        pathOf(root) / "OrganDefinitions";

    ec.clear();
    if (!fs::is_directory(logicalDefinitions, ec))
      continue;

    ec.clear();
    const fs::path physicalDefinitions =
        fs::weakly_canonical(logicalDefinitions, ec);

    if (ec)
      continue;

    const fs::path relative =
        selected.lexically_relative(physicalDefinitions);

    if (relative.empty() || relative.is_absolute())
      continue;

    bool escapes = false;
    for (const auto& part : relative) {
      if (part == "..") {
        escapes = true;
        break;
      }
    }

    if (escapes)
      continue;

    const fs::path candidate =
        logicalDefinitions / relative;

    ec.clear();
    if (fs::is_regular_file(candidate, ec))
      return utf8Of(candidate);
  }

  return odfPath;
}

std::string findLibraryHolding(const std::vector<std::string>& roots,
                               const OrganModel& model) {
  // The package folders the samples name: a Hauptwerk definition by number,
  // a GrandOrgue one written over an unpacked Hauptwerk set by the path
  // itself, "OrganInstallationPackages\002512\Pipe\050-d.wav" (krasnit,
  // D#1214). Such a file saved away from the set loaded silent.
  std::vector<std::string> wanted;
  const auto want = [&wanted](std::string digits) {
    if (digits.size() < 6) digits.insert(0, 6 - digits.size(), '0');
    if (std::find(wanted.begin(), wanted.end(), digits) == wanted.end()) wanted.push_back(digits);
  };
  static const std::string kPackages = "organinstallationpackages/";
  for (const auto& [id, ref] : model.samples) {
    (void)id;
    if (ref.installationPackageId > 0) {
      want(std::to_string(ref.installationPackageId));
    } else {
      std::string rel = lower(ref.fileName);
      std::replace(rel.begin(), rel.end(), '\\', '/');
      if (rel.rfind(kPackages, 0) == 0) {
        const auto end = rel.find('/', kPackages.size());
        const std::string digits = rel.substr(kPackages.size(), end == std::string::npos ? 0 : end - kPackages.size());
        if (!digits.empty() && std::all_of(digits.begin(), digits.end(), [](char c) { return c >= '0' && c <= '9'; }))
          want(digits);
      }
    }
    if (wanted.size() >= 4) break; // four is plenty to tell libraries apart
  }
  if (wanted.empty()) return {};

  std::error_code ec;
  for (const auto& root : roots) {
    const std::filesystem::path packages =
        pathOf(root) / "OrganInstallationPackages";
    if (!std::filesystem::is_directory(packages, ec)) continue;
    bool all = true;
    for (const auto& digits : wanted) {
      if (!std::filesystem::is_directory(packages / digits, ec)) {
        all = false;
        break;
      }
    }
    if (all) return root;
  }
  return {};
}

std::string deriveOrganRoot(const std::string& odfPath) {
  const std::filesystem::path odf = pathOf(odfPath);
  // A GrandOrgue set's paths are relative to the .organ file's own folder.
  if (isGrandOrgueDefinition(odfPath)) return utf8Of(odf.parent_path());
  // A jOrgan organ's samples are the WAV files its translation wrote.
  if (isJOrganDisposition(odfPath)) return jorganWorkFolder(odfPath);
  const std::filesystem::path logicalRoot = organRootFrom(odf);
  if (hasInstallationPackages(logicalRoot)) return utf8Of(logicalRoot);

  // The logical root has no OrganInstallationPackages sibling. A set whose
  // folders are linked in from elsewhere can hand back a path whose textual
  // parent is not where the packages live, so the search widens:
  //
  //   * the same path with its symlinks resolved -- OrganDefinitions moved to
  //     another drive and linked back in resolves to where it really is;
  //   * the ancestors of both, because a link can land the definition several
  //     levels below the folder that holds the packages.
  //
  // A set that genuinely has no packages keeps the logical answer, so nothing
  // about a loose ODF changes.
  std::error_code ec;
  std::vector<std::filesystem::path> starts{logicalRoot};
  const std::filesystem::path canonicalOdf =
      std::filesystem::weakly_canonical(odf, ec);
  if (!ec && canonicalOdf != odf) starts.push_back(organRootFrom(canonicalOdf));

  // Four levels is past any layout we have seen and stops well short of a
  // drive's root, where a stray folder of that name would be someone else's.
  constexpr int kMaxAncestors = 4;
  for (const auto& start : starts) {
    std::filesystem::path dir = start;
    for (int up = 0; up <= kMaxAncestors; ++up) {
      if (hasInstallationPackages(dir)) return utf8Of(dir);
      const std::filesystem::path parent = dir.parent_path();
      if (parent.empty() || parent == dir) break;
      dir = parent;
    }
  }
  return utf8Of(logicalRoot);
}

} // namespace mp
