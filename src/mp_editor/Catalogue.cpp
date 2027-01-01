#include "Catalogue.h"

#include "../mp_audio/SampleLibrary.h"
#include "../mp_control/OrganTrial.h"
#include "../mp_core/DivisionGround.h"
#include "../mp_core/OdfLoader.h"
#include "../mp_core/PathCase.h"
#include "../mp_core/Utf8Path.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <map>
#include <optional>
#include <set>

namespace mp::editor {

namespace {

// Goes up when a list says something else: the old ones are made again.
constexpr int kVersion = 1;

juce::String str(const std::string& s) { return juce::String::fromUTF8(s.c_str(), static_cast<int>(s.size())); }
std::string pathOf(const juce::File& f) { return f.getFullPathName().replaceCharacter('\\', '/').toStdString(); }

// The stops of an organ by division, in the order of their numbers.
std::vector<const Stop*> inOrder(const OrganModel& m) {
  std::vector<const Stop*> out;
  for (const auto& [id, stop] : m.stops) out.push_back(&stop);
  std::sort(out.begin(), out.end(), [](const Stop* a, const Stop* b) { return std::pair(a->divisionId, a->stopId) < std::pair(b->divisionId, b->stopId); });
  return out;
}

bool isThere(const OrganModel& m, const std::string& root, const Rank& rank) {
  for (const auto& pipe : rank.pipes)
    for (const auto& layer : pipe.layers) {
      if (layer.generated) return true;
      if (layer.attacks.empty() || layer.attacks.front().sample.fileName.empty()) continue;
      const SampleRef& s = layer.attacks.front().sample;
      std::string folder = root;
      if (const auto own = m.packageFolders.find(s.installationPackageId); own != m.packageFolders.end()) {
        folder = own->second;
      } else if (s.installationPackageId > 0) {
        char digits[48];
        std::snprintf(digits, sizeof digits, "/OrganInstallationPackages/%06d", s.installationPackageId);
        folder += digits;
      }
      std::string name = s.fileName;
      std::replace(name.begin(), name.end(), '\\', '/');
      std::error_code ec;
      return std::filesystem::is_regular_file(resolvePathIgnoringCase(mp::pathOf(folder) / mp::pathOf(name)), ec);
    }
  return false;
}

// Stops taken from an organ name it.
void name(Shelf& shelf) {
  for (auto& s : shelf.stops)
    for (auto& p : s.ranks) p.source = {shelf.name, shelf.file, shelf.organId};
}

}  // namespace

Catalogue::Catalogue(juce::File folder, std::function<void()> changed) : juce::Thread("Organ lists"), folder_(std::move(folder)), changed_(std::move(changed)) {}

Catalogue::~Catalogue() {
  signalThreadShouldExit();
  cancelPendingUpdate();
  stopThread(60000);
}

juce::String Catalogue::whyNot(const Shelf& shelf) {
  if (shelf.why == "missing") return TRANS("The samples of this organ are not installed.");
  if (shelf.why == "encrypted") return TRANS("The samples of this organ are encrypted.");
  if (shelf.why == "empty") return TRANS("This organ has no stops to use.");
  return str(shelf.why);
}

Shelf Catalogue::read(const juce::File& organ, const std::vector<std::string>& libraries, bool recipes) {
  Shelf out;
  out.kind = Shelf::Kind::Installed;
  out.name = organ.getFileNameWithoutExtension().toStdString();
  out.file = pathOf(organ);
  OdfLoader::Options opts;
  opts.organRootDir = deriveOrganRoot(out.file);
  opts.recipes = recipes;
  OrganModel m;
  OdfDiagnostics diag;
  if (!OdfLoader().load(out.file, opts, m, diag)) {
    out.why = diag.errors.empty() ? "missing" : diag.errors.front();
    return out;
  }
  if (!m.organName.empty()) out.name = m.organName;
  out.organId = m.uniqueOrganId;
  std::string root = m.edited != nullptr && !m.edited->baseFile.empty() ? deriveOrganRoot(m.edited->baseFile) : opts.organRootDir;
  std::error_code ec;
  if (!std::filesystem::is_directory(mp::pathOf(root) / "OrganInstallationPackages", ec))
    if (const auto elsewhere = findLibraryHolding(libraries, m); !elsewhere.empty()) root = elsewhere;

  OrganTrial trial(m);
  OrganWiring wiring(m);
  std::map<Id, DivisionGround> grounds;
  std::map<Id, bool> there;  // by rank
  bool missing = false;
  for (const Stop* stop : inOrder(m)) {
    std::vector<NewStop::Part> parts;
    std::vector<std::string> names;
    if (stop->divisionId != 0 && grounds.count(stop->divisionId) == 0) grounds[stop->divisionId] = wiring.groundOf(stop->divisionId);
    const auto& ground = grounds[stop->divisionId];
    for (const auto& e : trial.ranksOf(*stop)) {
      const auto rank = m.ranks.find(e.rankId);
      if (rank == m.ranks.end() || rank->second.isNoise || rank->second.noiseEffect || rank->second.pipes.empty()) continue;
      const auto [here, fresh] = there.try_emplace(e.rankId);
      if (fresh) here->second = isThere(m, root, rank->second);
      if (!here->second) {
        missing = true;
        continue;
      }
      NewStop::Part p;
      p.made.rank = e.rankId;
      p.made.rankName = rank->second.name;
      const int last = e.firstMappedDivisionNote + e.numMappedNotes - 1;
      // The whole of its own keyboard is the whole of another's.
      const bool ends = ground.plays() && last < ground.highest;
      if (ends || (ground.plays() && e.firstMappedDivisionNote > ground.lowest)) p.firstKey = std::clamp(e.firstMappedDivisionNote, 0, 127);
      if (ends) p.keys = std::clamp(e.numMappedNotes, 1, 128);
      if (e.midiIncrement != 0) p.shift = e.midiIncrement;
      parts.push_back(std::move(p));
      names.push_back(rank->second.name);
    }
    if (parts.empty()) continue;
    const auto d = m.divisions.find(stop->divisionId);
    out.stops.push_back(offered(stop->name, d != m.divisions.end() ? d->second.name : std::string(), std::move(parts), names));
  }
  if (const auto share = encryptedShare(m, nullptr); share.wanted > 0 && share.encrypted == share.wanted) {
    out.stops.clear();
    out.why = "encrypted";
  } else if (out.stops.empty()) {
    out.why = missing ? "missing" : "empty";
  }
  name(out);
  return out;
}

// ------------------------------------------------------------- the lists kept

juce::File Catalogue::listOf(const juce::File& organ) const { return folder_.getChildFile(juce::String::toHexString(organ.getFullPathName().hashCode64()) + ".json"); }

bool Catalogue::load(const juce::File& list, const juce::File& organ, Shelf& out) {
  const auto v = juce::JSON::parse(list);
  if (static_cast<int>(v["version"]) != kVersion || v["file"].toString() != organ.getFullPathName() || static_cast<juce::int64>(v["size"]) != organ.getSize() ||
      static_cast<juce::int64>(v["time"]) != organ.getLastModificationTime().toMilliseconds())
    return false;
  out.name = v["name"].toString().toStdString();
  out.organId = static_cast<int>(v["id"]);
  out.why = v["why"].toString().toStdString();
  const auto* stops = v["stops"].getArray();
  if (stops == nullptr) return false;
  for (const auto& s : *stops) {
    std::vector<NewStop::Part> parts;
    std::vector<std::string> names;
    if (const auto* ranks = s["ranks"].getArray())
      for (const auto& r : *ranks) {
        NewStop::Part p;
        p.made.rank = static_cast<int>(r["rank"]);
        p.made.rankName = r["name"].toString().toStdString();
        if (r.hasProperty("from")) p.firstKey = std::clamp(static_cast<int>(r["from"]), 0, 127);
        if (r.hasProperty("keys")) p.keys = std::clamp(static_cast<int>(r["keys"]), 1, 128);
        if (r.hasProperty("shift")) p.shift = std::clamp(static_cast<int>(r["shift"]), -127, 127);
        names.push_back(p.made.rankName);
        parts.push_back(std::move(p));
      }
    out.stops.push_back(offered(s["name"].toString().toStdString(), s["division"].toString().toStdString(), std::move(parts), names));
  }
  name(out);
  return true;
}

void Catalogue::save(const juce::File& list, const juce::File& organ, const Shelf& shelf) {
  auto* all = new juce::DynamicObject();
  const juce::var v(all);
  all->setProperty("version", kVersion);
  all->setProperty("file", organ.getFullPathName());
  all->setProperty("size", organ.getSize());
  all->setProperty("time", organ.getLastModificationTime().toMilliseconds());
  all->setProperty("name", str(shelf.name));
  all->setProperty("id", shelf.organId);
  all->setProperty("why", str(shelf.why));
  juce::Array<juce::var> stops;
  for (const auto& s : shelf.stops) {
    auto* one = new juce::DynamicObject();
    stops.add(juce::var(one));
    one->setProperty("name", str(s.name));
    one->setProperty("division", str(s.division));
    juce::Array<juce::var> ranks;
    for (const auto& p : s.ranks) {
      auto* r = new juce::DynamicObject();
      ranks.add(juce::var(r));
      r->setProperty("rank", p.made.rank);
      r->setProperty("name", str(p.made.rankName));
      if (p.firstKey) r->setProperty("from", *p.firstKey);
      if (p.keys) r->setProperty("keys", *p.keys);
      if (p.shift) r->setProperty("shift", *p.shift);
    }
    one->setProperty("ranks", ranks);
  }
  all->setProperty("stops", stops);
  list.getParentDirectory().createDirectory();
  list.replaceWithText(juce::JSON::toString(v, true), false, false, "\n");
}

// ----------------------------------------------------------------- the thread

void Catalogue::look(const juce::Array<juce::File>& organs, const std::vector<juce::File>& libraries, bool recipes) {
  std::vector<Shelf> now;
  std::vector<std::string> toRead;
  for (const auto& organ : organs) {
    const std::string file = pathOf(organ);
    // One that was read since the program started may have changed since.
    Shelf shelf;
    shelf.kind = Shelf::Kind::Installed;
    shelf.file = file;
    shelf.name = organ.getFileNameWithoutExtension().toStdString();
    if (!load(listOf(organ), organ, shelf)) {
      shelf.stops.clear();
      shelf.why.clear();
      shelf.reading = true;
      toRead.push_back(file);
    }
    now.push_back(std::move(shelf));
  }
  std::sort(now.begin(), now.end(), [](const Shelf& a, const Shelf& b) { return str(a.name).compareNatural(str(b.name)) < 0; });
  shelves_ = std::move(now);
  if (isThreadRunning()) {
    // It goes on with the ones asked for now.
    const std::lock_guard<std::mutex> lock(mutex_);
    if (!ending_) {
      toRead_ = std::move(toRead);
      return;
    }
  }
  if (toRead.empty()) return;
  waitForThreadToExit(-1);
  ending_ = false;
  libraries_.clear();
  for (const auto& l : libraries) libraries_.push_back(pathOf(l));
  recipes_ = recipes;
  toRead_ = std::move(toRead);
  startThread(juce::Thread::Priority::low);
}

void Catalogue::run() {
  while (!threadShouldExit()) {
    std::string file;
    {
      const std::lock_guard<std::mutex> lock(mutex_);
      ending_ = toRead_.empty();
      if (ending_) return;
      file = std::move(toRead_.front());
      toRead_.erase(toRead_.begin());
    }
    const juce::File organ(str(file));
    Shelf shelf = read(organ, libraries_, recipes_);
    save(listOf(organ), organ, shelf);
    {
      const std::lock_guard<std::mutex> lock(mutex_);
      done_.push_back(std::move(shelf));
    }
    triggerAsyncUpdate();
  }
}

bool Catalogue::waitForTest(int milliseconds) {
  const bool all = waitForThreadToExit(milliseconds);
  cancelPendingUpdate();
  handleAsyncUpdate();
  return all;
}

void Catalogue::handleAsyncUpdate() {
  std::vector<Shelf> done;
  {
    const std::lock_guard<std::mutex> lock(mutex_);
    done.swap(done_);
  }
  bool any = false;
  for (auto& shelf : done)
    for (auto& at : shelves_)
      if (at.file == shelf.file) {
        at = shelf;
        any = true;
      }
  if (any && changed_) changed_();
}

}  // namespace mp::editor
