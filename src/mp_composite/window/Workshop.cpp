#include "Workshop.h"

#include "mp_audio/DataFolder.h"
#include "mp_audio/WavPackFormat.h"
#include "mp_archive/OrganArchive.h"
#include "mp_core/LoadPriority.h"
#include "mp_core/OdfLoader.h"

namespace composite {

namespace {

std::string plain(const juce::File& f) { return f.getFullPathName().toStdString(); }

bool isDefinition(const juce::File& f) {
  const juce::String n = f.getFileName().toLowerCase();
  return n.endsWith(".organ_hauptwerk_xml") || n.endsWith(".customorgan_hauptwerk_xml") || n.endsWith(".organ.hauptwerk.xml") ||
         n.endsWith(".customorgan.hauptwerk.xml") || n.endsWith(".organ");
}

// The folders Masterpiece on this computer keeps its organs in, from its own
// settings, which are only read; and the archives it plays organs from.
struct Installed {
  juce::StringArray folders;
  juce::Array<juce::File> archives;
};
Installed installedInMasterpiece() {
  Installed all;
  const auto place = [](juce::File::SpecialLocationType t) { return juce::File::getSpecialLocation(t); };
  const auto add = [&all](const juce::File& f) {
    if (f.isDirectory()) all.folders.addIfNotAlreadyThere(f.getFullPathName());
  };
  const juce::File data = mp::dataFolder();
  juce::File organs = place(juce::File::userDocumentsDirectory).getChildFile("Masterpiece").getChildFile("Organs"), cache;
  juce::StringArray lines;
  lines.addLines(data.getChildFile("settings.mpglobal").loadFileAsString());
  for (const juce::String& line : lines) {
    const juce::String key = line.upToFirstOccurrenceOf(" ", false, false), value = line.fromFirstOccurrenceOf(" ", false, false).trim();
    if (!juce::File::isAbsolutePath(value)) continue;
    // One it unpacked from an archive is no library.
    if (key == "library" && mp::readArchiveMarker(value.toStdString()).empty()) add(juce::File(value));
    else if (key == "organsfolder") organs = juce::File(value);
    else if (key == "cachedir") cache = juce::File(value);
  }
  add(organs);
  add(place(juce::File::userHomeDirectory).getChildFile("Hauptwerk").getChildFile("HauptwerkSampleSetsAndComponents"));
  for (const juce::File& root : {data, cache})
    if (root != juce::File())
      for (const juce::File& dir : root.getChildFile("Packaged").findChildFiles(juce::File::findDirectories, false))
        if (const juce::String archive = str(mp::readArchiveMarker(plain(dir))); juce::File::isAbsolutePath(archive) && juce::File(archive).existsAsFile())
          all.archives.addIfNotAlreadyThere(juce::File(archive));
  return all;
}

// The first volume of an archive in parts stands for all of them.
bool isFirstArchive(const juce::File& f) {
  const juce::String n = f.getFileName().toLowerCase();
  if (n.endsWith(".orgue")) return true;
  if (!n.endsWith(".rar") && !n.endsWith(".comppkg_hauptwerk_rar")) return false;
  const int part = n.lastIndexOf(".part");
  return part < 0 || n.substring(part + 5).getIntValue() <= 1;
}

}  // namespace

Workshop::Workshop(juce::File folder) : folder_(std::move(folder)) {
  folder_.createDirectory();
  places_.addLines(folder_.getChildFile("organ-folders.txt").loadFileAsString());
  places_.removeEmptyStrings();
  if (const int size = folder_.getChildFile("bench-size.txt").loadFileAsString().getIntValue(); size > 0) benchGigabytes_ = size;
  benchFolder_ = folder_.getChildFile("bench");
  if (const juce::String place = folder_.getChildFile("bench-folder.txt").loadFileAsString().trim(); juce::File::isAbsolutePath(place)) benchFolder_ = juce::File(place);
  composite_ = Composite::make("New composite", 3);
  // The work of the last session, saved or not.
  const juce::File kept = folder_.getChildFile("work.mpcomposite");
  std::string error;
  Composite c;
  if (kept.existsAsFile() && Composite::load(plain(kept), c, error)) {
    composite_ = std::move(c);
    juce::StringArray about;
    about.addLines(folder_.getChildFile("work.txt").loadFileAsString());
    file_ = about[0].isNotEmpty() ? juce::File(about[0]) : juce::File();
    changed_ = about[1] == "changed";
  }
  openMissing({});
  findOrgans();
}

Workshop::~Workshop() {
  leaving_ = true;
  ++wanted_;
  stopTimer();
  benchPool_.removeAllJobs(true, 60000);
  pool_.removeAllJobs(true, 60000);
  keepWork();
}

template <typename Then>
void Workshop::post(Then then) {
  juce::MessageManager::callAsync([self = juce::WeakReference<Workshop>(this), then = std::move(then)]() mutable {
    if (self != nullptr) then(*self);
  });
}

void Workshop::run(const juce::String& what, std::function<void()> work) {
  ++jobs_;
  if (what.isNotEmpty()) busy_ = what;
  progress_ = -1.0;
  sendChangeMessage();
  pool_.addJob([this, work = std::move(work)] {
    mp::runBehindTheDesktop();  // the organ goes on playing meanwhile
    if (!leaving_) work();
    post([](Workshop& w) {
      if (--w.jobs_ == 0) w.busy_.clear();
      w.progress_ = -1.0;
      w.sendChangeMessage();
    });
  });
}

std::string Workshop::cache() const { return plain(folder_.getChildFile("cache")); }

const SourceOrgan* Workshop::organ(int source) const {
  const auto it = shelf_.find(source);
  return it != shelf_.end() ? it->second.get() : nullptr;
}

void Workshop::tell(const juce::String& text) {
  message_ = text;
  if (text.isNotEmpty()) juce::Logger::writeToLog("composite: " + text);
  sendChangeMessage();
}

void Workshop::select(Selection s) {
  if (s.kind == Selection::Kind::Division) target_ = s.id;
  if (s.kind == Selection::Kind::Stops)
    if (const Stop* stop = s.stops.empty() ? nullptr : composite_.stop(s.stops.front())) target_ = stop->division;
  if (s == selection_) return;
  selection_ = std::move(s);
  sendChangeMessage();
}

int Workshop::target() const {
  if (const Division* d = composite_.division(target_); d != nullptr) return d->id;
  for (const Division& d : composite_.divisions)
    if (!d.pedal) return d.id;
  return composite_.divisions.empty() ? 0 : composite_.divisions.front().id;
}

bool Workshop::edit(const std::function<bool(Composite&)>& change, const juce::String& merge) {
  const Composite before = composite_;
  if (!change(composite_)) {
    composite_ = before;
    return false;
  }
  const juce::uint32 now = juce::Time::getMillisecondCounter();
  if (merge.isEmpty() || merge != lastMerge_ || now - lastMergeAt_ > 1500) history_.remember(before);
  lastMerge_ = merge;
  lastMergeAt_ = now;
  touched();
  return true;
}

void Workshop::undo() {
  if (!history_.undo(composite_)) return;
  lastMerge_.clear();
  touched();
}

void Workshop::redo() {
  if (!history_.redo(composite_)) return;
  lastMerge_.clear();
  touched();
}

void Workshop::touched() {
  changed_ = true;
  // What is no longer there cannot stay selected.
  Selection s = selection_;
  std::erase_if(s.stops, [this](int id) { return composite_.stop(id) == nullptr; });
  if ((s.kind == Selection::Kind::Stops && s.stops.empty()) || (s.kind == Selection::Kind::Division && composite_.division(s.id) == nullptr) ||
      (s.kind == Selection::Kind::Source && composite_.source(s.id) == nullptr))
    s = {};
  selection_ = std::move(s);
  sendChangeMessage();
  startTimer(180);
}

void Workshop::timerCallback() {
  stopTimer();
  keepWork();
  check();
}

void Workshop::showOn(bool on) {
  showsOn_ = on;
  check();
}

void Workshop::keepWork() {
  std::string error;
  if (!composite_.save(plain(folder_.getChildFile("work.mpcomposite")), error)) juce::Logger::writeToLog("composite: " + str(error));
  folder_.getChildFile("work.txt").replaceWithText(file_.getFullPathName() + "\n" + (changed_ ? "changed" : "saved") + "\n", false, false, "\n");
}

CompileOptions Workshop::options(const juce::File& folder) const {
  CompileOptions o;
  if (folder != juce::File()) o.folder = plain(folder);
  juce::StringArray places = places_;
  places.addArray(installedPlaces_);
  places.removeDuplicates(true);
  for (const juce::String& p : places) o.packagePlaces.push_back(p.toStdString());
  o.known = known_;
  o.cache = cache();
  return o;
}

// The whole compiler, writing nothing: the counts, the warnings and the page
// are then those of the definition to come.
void Workshop::check() {
  const int ticket = ++wanted_;
  run({}, [this, ticket, c = composite_, shelf = shelf_, on = showsOn_, o = options({})]() mutable {
    if (ticket != wanted_) return;
    StockArt none;
    HwDocument out;
    o.selfTest = false;
    o.lookAgain = false;
    CompileReport report;
    compile(c, shelf, none, o, out, report);
    if (ticket != wanted_) return;
    juce::Image page = art_.pageImage(report.layout, on);
    post([ticket, report = std::move(report), page](Workshop& w) mutable {
      if (ticket != w.wanted_) return;
      w.report_ = std::move(report);
      w.page_ = page;
      w.sendChangeMessage();
    });
  });
}

void Workshop::start(const juce::String& name, int manuals) {
  history_.clear();
  composite_ = Composite::make(name.toStdString(), manuals);
  shelf_.clear();
  selection_ = {};
  target_ = 0;
  file_ = juce::File();
  message_.clear();
  touched();
  changed_ = false;
}

void Workshop::open(const juce::File& from) {
  Composite c;
  std::string error;
  if (!Composite::load(plain(from), c, error)) {
    tell(from.getFileName() + ": " + str(error));
    return;
  }
  history_.clear();
  composite_ = std::move(c);
  shelf_.clear();
  selection_ = {};
  target_ = 0;
  file_ = from;
  message_.clear();
  openMissing([this] { changed_ = false; });
}

void Workshop::openMissing(std::function<void()> then) {
  run("Opening the sources", [this, then = std::move(then), c = composite_] {
    SourceShelf shelf;
    std::vector<std::string> errors;
    openShelf(c, cache(), shelf, errors);
    post([then, shelf = std::move(shelf), errors = std::move(errors), id = c.packageId](Workshop& w) mutable {
      if (w.composite_.packageId != id) return;  // another composite by now
      const bool was = w.changed_;
      for (auto& [source, organ] : shelf) w.shelf_[source] = organ;
      juce::StringArray lines;
      for (const std::string& e : errors) lines.add(str(e));
      if (!lines.isEmpty()) w.tell(lines.joinIntoString("; "));
      w.touched();
      w.changed_ = was;
      if (then) then();
    });
  });
}

juce::File Workshop::suggestedFile() const {
  const juce::String name = str(safeFileName(composite_.name));
  const juce::File home = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("Masterpiece").getChildFile("Composites");
  juce::File folder = home.getChildFile(name);
  for (int n = 2; folder.getChildFile(name + ".mpcomposite").existsAsFile(); ++n) folder = home.getChildFile(name + " " + juce::String(n));
  return folder.getChildFile(name + ".mpcomposite");
}

bool Workshop::save(const juce::File& to) {
  const juce::File target = to != juce::File() ? to : file_ != juce::File() ? file_ : suggestedFile();
  target.getParentDirectory().createDirectory();
  std::string error;
  if (!composite_.save(plain(target), error)) {
    tell("Not saved: " + str(error));
    return false;
  }
  file_ = target;
  changed_ = false;
  keepWork();
  tell("Saved in " + target.getFullPathName());
  return true;
}

void Workshop::addOrgan(const juce::File& definition, const juce::String& inside, Choose choose) {
  run("Opening " + definition.getFileName(), [this, definition, inside, choose = std::move(choose)] {
    const OpenProgress progress = [this](double p) {
      progress_ = p;
      post([](Workshop& w) { w.sendChangeMessage(); });
      return !leaving_.load();
    };
    std::string error;
    if (isArchive(plain(definition)) && inside.isEmpty()) {
      std::vector<std::string> in;
      if (!definitionsIn(plain(definition), cache(), in, error, progress) || in.empty()) {
        post([text = definition.getFileName() + ": " + (error.empty() ? juce::String("no organ definition inside") : str(error))](Workshop& w) {
          w.tell(text);
        });
        return;
      }
      if (in.size() > 1) {
        juce::StringArray names;
        for (const std::string& n : in) names.add(str(n));
        post([definition, names, choose](Workshop& w) {
          choose(names, [self = juce::WeakReference<Workshop>(&w), definition, names, choose](int which) {
            if (self != nullptr && which >= 0 && which < names.size()) self->addOrgan(definition, names[which], choose);
          });
        });
        return;
      }
    }
    auto organ = std::make_shared<SourceOrgan>();
    if (!openSource(plain(definition), inside.toStdString(), cache(), *organ, error, progress)) {
      post([text = definition.getFileName() + ": " + str(error)](Workshop& w) { w.tell(text); });
      return;
    }
    post([organ](Workshop& w) {
      int id = 0;
      w.edit([&](Composite& c) {
        id = c.addSource(*organ);
        return id != 0;
      });
      if (id == 0) return;
      w.shelf_[id] = organ;
      w.selection_ = {Selection::Kind::Source, id, {}};
      w.tell(str(organ->name) + ": " + juce::String(static_cast<int>(organ->stops.size())) + " stops, " +
             juce::String(static_cast<int>(organ->ranks.size())) + " ranks");
    });
  });
}

void Workshop::add(const std::vector<Pick>& picks, int division, int position) {
  if (picks.empty()) return;
  std::vector<int> made;
  juce::StringArray problems;
  const int manual = target();
  edit([&](Composite& c) {
    int pedal = manual;
    for (const Division& d : c.divisions)
      if (d.pedal) pedal = d.id;
    for (const Pick& p : picks) {
      const SourceOrgan* from = organ(p.source);
      if (from == nullptr) continue;
      const auto home = [&](long long sourceDivision) {
        if (division != 0) return division;
        for (const SourceDivision& d : from->divisions)
          if (d.id == sourceDivision && d.pedal) return pedal;
        const Division* m = c.division(manual);
        if (m == nullptr || !m->pedal) return manual;
        for (const Division& d : c.divisions)
          if (!d.pedal) return d.id;
        return manual;
      };
      std::string error;
      std::vector<int> now;
      switch (p.what) {
        case Pick::What::Organ: now = c.addOrgan(shelf_, p.source); break;
        case Pick::What::Division: now = c.addDivision(shelf_, p.source, p.id, home(p.id)); break;
        case Pick::What::Stop:
          if (const SourceStop* s = from->stop(p.id))
            if (const int id = c.addStop(shelf_, p.source, p.id, home(s->divisionId), error)) now.push_back(id);
          break;
        case Pick::What::Rank:
          if (const int id = c.addRank(shelf_, p.source, p.id, division != 0 ? division : manual, error)) now.push_back(id);
          break;
      }
      if (!error.empty()) problems.addIfNotAlreadyThere(str(error));
      if (position >= 0)
        for (const int id : now)
          if (c.moveStop(id, c.stop(id)->division, position)) ++position;
      made.insert(made.end(), now.begin(), now.end());
    }
    if (!addFrom_.empty())
      for (const std::string& other : positionsIn(shelf_))
        if (other != addFrom_) c.usePosition(shelf_, made, other, false);
    return !made.empty();
  });
  if (!made.empty()) select({Selection::Kind::Stops, 0, made});
  tell(problems.isEmpty() ? juce::String(static_cast<int>(made.size())) + (made.size() == 1 ? " stop added" : " stops added")
                          : problems.joinIntoString("; "));
}

void Workshop::compileTo(std::function<void(const juce::File&)> play) {
  if (!save()) return;
  run("Compiling " + str(composite_.name), [this, play = std::move(play), c = composite_, shelf = shelf_, file = file_,
                                            o = options(file_.getParentDirectory())]() mutable {
    const std::unique_ptr<ConsoleArt> art = artFor(c.console.style);
    HwDocument out;
    CompileReport report;
    const bool ok = compile(c, shelf, *art, o, out, report);
    std::string error;
    // With the numbers the compiler gave its ranks.
    if (ok) c.save(plain(file), error);
    juce::Logger::writeToLog("composite: " + str(report.text()));
    post([play, ok, ranks = c.rankIds, report = std::move(report)](Workshop& w) mutable {
      if (!ok) {
        w.tell("Not compiled: " + (report.errors.empty() ? juce::String("see the log") : str(report.errors.front())));
        return;
      }
      w.composite_.rankIds = std::move(ranks);
      juce::StringArray missing;
      for (const auto& p : report.packages)
        if (p.id != 0 && p.folder.empty() && p.archive.empty()) missing.add(str(p.name).isEmpty() ? juce::String(p.id) : str(p.name));
      const juce::File definition(str(report.definition));
      w.tell(missing.isEmpty() ? "Compiled: " + definition.getFullPathName()
                               : "Compiled. Packages not found in the organ folders: " + missing.joinIntoString(", "));
      play(definition);
    });
  });
}

Composite Workshop::alone() const {
  Composite one = Composite::make("Audition", 1);
  one.sources = composite_.sources;
  one.groups = composite_.groups;
  // The elements come live, from the player's trim().
  for (SoundGroup& g : one.groups) g.sound.clear();
  for (SourceRef& s : one.sources) s.sound.clear();
  one.tuning = composite_.tuning;
  one.windAsRecorded = composite_.windAsRecorded;
  one.pistons = {};
  one.pistons.generals = one.pistons.divisionals = 0;
  one.pistons.reversibles = one.pistons.sequencer = false;
  one.console.style = one.console.couplers = "tab";
  one.console.width = 1280;
  one.console.height = 800;
  return one;
}

void Workshop::audition(const Pick& pick, Hear play) {
  const SourceOrgan* from = organ(pick.source);
  if (from == nullptr || composite_.source(pick.source) == nullptr) return;
  Voice voice;
  if (const SourceStop* s = pick.what == Pick::What::Stop ? from->stop(pick.id) : nullptr)
    for (const SourceDivision& d : from->divisions)
      if (d.id == s->divisionId) voice.pedal = d.pedal;
  Composite one = alone();
  std::string error;
  const int division = voice.pedal ? 1 : 2;
  const int made = pick.what == Pick::What::Stop ? one.addStop(shelf_, pick.source, pick.id, division, error)
                                                 : one.addRank(shelf_, pick.source, pick.id, division, error);
  if (made == 0) {
    tell(str(error));
    return;
  }
  listen(std::move(one), std::move(voice), std::move(play));
}

void Workshop::audition(int stop, Hear play) {
  const Stop* s = composite_.stop(stop);
  if (s == nullptr) return;
  const Division* d = composite_.division(s->division);
  Voice voice;
  voice.stop = stop;
  voice.pedal = d != nullptr && d->pedal;
  Composite one = alone();
  Stop bare = *s;
  bare.division = voice.pedal ? 1 : 2;
  bare.cellX = bare.cellY = -1;
  bare.levelDb = bare.cents = 0.0;
  bare.sound.clear();
  for (RankUse& u : bare.ranks) {
    u.levelDb = u.cents = 0.0;
    u.pipes.clear();
    u.sound.clear();
  }
  one.stops.push_back(std::move(bare));
  listen(std::move(one), std::move(voice), std::move(play));
}

void Workshop::listen(Composite one, Voice voice, Hear play) {
  int first = 127, last = 0;
  for (const Stop& s : one.stops)
    for (const RankUse& u : s.ranks)
      for (const NoteRange& r : u.ranges) first = std::min(first, r.first), last = std::max(last, r.first + r.notes - 1);
  if (first <= last) voice.firstKey = first, voice.lastKey = last;
  const int ticket = ++listening_;
  const juce::File folder = folder_.getChildFile("audition");
  run("Preparing the voice", [this, ticket, one = std::move(one), voice = std::move(voice), shelf = shelf_, folder, play = std::move(play),
                              o = options(folder)]() mutable {
    if (ticket != listening_) return;
    // The places of another voice's packages say nothing of this one's.
    for (const char* old : {"package-folders.txt", "joined-packages.txt"}) folder.getChildFile(old).deleteFile();
    asked_ = absent_ = 0;
    o.atHand = [this](const auto& archive, const auto& files) { return atHand(archive, files); };
    const std::unique_ptr<ConsoleArt> art = artFor(one.console.style);
    HwDocument out;
    CompileReport report;
    const bool ok = compile(one, shelf, *art, o, out, report);
    voice.samples = asked_;
    voice.absent = absent_;
    post([ok, ticket, voice = std::move(voice), play, report = std::move(report)](Workshop& w) mutable {
      if (ticket != w.listening_) return;  // another one was asked for meanwhile
      if (!ok) {
        w.tell("Not to be heard: " + (report.errors.empty() ? juce::String("see the log") : str(report.errors.front())));
        return;
      }
      juce::StringArray missing;
      for (const auto& p : report.packages)
        if (p.id != 0 && p.folder.empty() && p.archive.empty()) missing.add(str(p.name).isEmpty() ? juce::String(p.id) : str(p.name));
      if (!missing.isEmpty()) {
        w.tell("Its samples are not in the organ folders: " + missing.joinIntoString(", "));
        return;
      }
      if (voice.absent != 0 && voice.absent == voice.samples) {
        juce::StringArray archives;
        for (const auto& p : report.packages)
          if (!p.archive.empty()) archives.addIfNotAlreadyThere(juce::File(str(p.archive)).getFileName());
        w.tell("None of its samples is in " + archives.joinIntoString(", ") + ": the source was made for another edition of the set");
        return;
      }
      voice.definition = juce::File(str(report.definition));
      voice.parts = std::move(report.parts);
      play(voice);
    });
  });
}

namespace {

// A sample file, its channels in one, with where its sustain ends.
struct Wave {
  std::vector<float> x;
  double rate = 0.0;
  juce::int64 loopStart = 0, loopEnd = 0, cue = 0;
};

bool readWave(juce::AudioFormatManager& formats, const juce::File& file, Wave& w) {
  const std::unique_ptr<juce::AudioFormatReader> r(formats.createReaderFor(file));
  if (r == nullptr || r->lengthInSamples <= 0 || r->sampleRate <= 0.0) return false;
  const int n = static_cast<int>(std::min<juce::int64>(r->lengthInSamples, static_cast<juce::int64>(r->sampleRate * 40.0)));
  const int channels = std::max(1, std::min(2, static_cast<int>(r->numChannels)));
  juce::AudioBuffer<float> b(channels, n);
  if (!r->read(&b, 0, n, 0, true, true)) return false;
  w.x.assign(static_cast<size_t>(n), 0.0f);
  for (int c = 0; c < channels; ++c)
    for (int i = 0; i < n; ++i) w.x[static_cast<size_t>(i)] += b.getSample(c, i) / static_cast<float>(channels);
  w.rate = r->sampleRate;
  w.loopStart = r->metadataValues.getValue("Loop0Start", "0").getLargeIntValue();
  w.loopEnd = r->metadataValues.getValue("Loop0End", "0").getLargeIntValue();
  w.cue = r->metadataValues.getValue("Cue0Offset", "0").getLargeIntValue();
  return true;
}

double middleOf(std::vector<double> v) {
  std::sort(v.begin(), v.end());
  return v.empty() ? 0.0 : v[v.size() / 2];
}

}  // namespace

void Workshop::measure() {
  // A stop for every rank in use, with three of the notes it is played on.
  Composite one = alone();
  one.windAsRecorded = false;
  one.groups.clear();
  for (SourceRef& s : one.sources) s.positions.clear(), s.levelDb = s.cents = 0.0;
  std::map<std::pair<int, long long>, std::set<int>> notes;
  for (const Stop& s : composite_.stops)
    for (const RankUse& u : s.ranks) {
      const SourceOrgan* o = organ(u.source);
      if (u.off || o == nullptr || o->rank(u.rank) == nullptr || o->rank(u.rank)->noise) continue;
      for (const NoteRange& r : u.ranges)
        for (int i = 0; i < r.notes; ++i) notes[{u.source, u.rank}].insert(r.first + i + r.shift);
    }
  std::map<int, std::pair<int, long long>> asked;
  for (const auto& [rank, all] : notes) {
    const std::vector<int> v(all.begin(), all.end());
    Stop s;
    s.id = one.nextStop++;
    s.name = "Rank " + std::to_string(rank.second);
    s.division = 2;
    RankUse u;
    u.source = rank.first;
    u.rank = rank.second;
    std::set<int> three;
    for (const double at : {0.25, 0.5, 0.75}) three.insert(v[static_cast<size_t>(at * static_cast<double>(v.size() - 1))]);
    int key = 40;
    for (const int note : three) u.ranges.push_back({key, 1, note - key}), ++key;
    s.ranks.push_back(std::move(u));
    asked[s.id] = rank;
    one.stops.push_back(std::move(s));
  }
  if (asked.empty()) {
    tell("There is no rank to measure yet");
    return;
  }
  const juce::File folder = folder_.getChildFile("measure");
  run("Measuring " + juce::String(static_cast<int>(asked.size())) + " ranks",
      [this, one = std::move(one), asked = std::move(asked), shelf = shelf_, folder, o = options(folder)]() mutable {
        for (const char* old : {"package-folders.txt", "joined-packages.txt"}) folder.getChildFile(old).deleteFile();
        o.atHand = [this](const auto& archive, const auto& files) { return atHand(archive, files); };
        const std::unique_ptr<ConsoleArt> art = artFor("stock");
        HwDocument out;
        CompileReport report;
        const bool ok = compile(one, shelf, *art, o, out, report);
        Figures found;
        int unread = 0;
        mp::OrganModel m;
        mp::OdfDiagnostics d;
        mp::OdfLoader loader;
        if (ok && loader.loadFromXmlString(out.toText(), "measure", mp::OdfLoader::Options{}, m, d)) {
          std::map<long long, juce::File> packages;
          for (const auto& p : report.packages)
            if (!p.folder.empty()) packages[p.id] = juce::File(str(p.folder)).getChildFile("OrganInstallationPackages").getChildFile(juce::String(p.id).paddedLeft('0', 6));
          const auto fileOf = [&](const mp::SampleRef& s) {
            const juce::String name = str(s.fileName).replaceCharacter('\\', '/');
            if (juce::File::isAbsolutePath(name)) return juce::File(name);
            const auto it = packages.find(static_cast<long long>(s.installationPackageId));
            return it != packages.end() ? it->second.getChildFile(name) : juce::File();
          };
          juce::AudioFormatManager formats;
          formats.registerBasicFormats();
          formats.registerFormat(new mp::WavPackAudioFormat(), false);
          size_t done = 0;
          for (const CompileReport::Part& part : report.parts) {
            if (leaving_) return;
            progress_ = static_cast<double>(++done) / static_cast<double>(report.parts.size());
            const auto rank = m.ranks.find(part.rank);
            const auto whose = asked.find(part.stop);
            if (rank == m.ranks.end() || whose == asked.end()) continue;
            std::vector<double> levels, brights, seconds;
            bool anyRelease = false;
            for (const mp::Pipe& p : rank->second.pipes) {
              if (p.layers.empty() || p.layers.front().attacks.empty()) continue;
              const mp::PipeLayer& l = p.layers.front();
              const double hz = 440.0 * std::pow(2.0, (p.midiNote - 69) / 12.0) * p.basePitch64ftHarmonicNum / 8.0;
              Wave w;
              const juce::File attack = fileOf(l.attacks.front().sample);
              if (!readWave(formats, attack, w)) {
                ++unread;
                continue;
              }
              const size_t n = w.x.size();
              size_t from = w.loopStart > 0 ? static_cast<size_t>(w.loopStart) : static_cast<size_t>(w.rate * 0.4);
              if (from + 4096 > n) from = n / 3;
              const size_t count = std::min(n - from, static_cast<size_t>(w.rate));
              double db = 0.0, bright = 0.0;
              if (measureTone(w.x.data() + from, count, w.rate, hz, db, bright)) levels.push_back(db + l.gainDb), brights.push_back(bright);
              // The release after a long note tells the room.
              const mp::ReleaseSample* longest = nullptr;
              for (const mp::ReleaseSample& r : l.releases)
                if (longest == nullptr || r.holdTimeMsHigh > longest->holdTimeMsHigh) longest = &r;
              if (longest == nullptr) continue;
              anyRelease = true;
              Wave tail;
              const juce::File release = fileOf(longest->sample);
              if (release != attack && !readWave(formats, release, tail)) {
                ++unread;
                continue;
              }
              const Wave& t = release == attack ? w : tail;
              const bool marked = longest->loadStartValue > 0 || longest->loadStartType > 0;
              const size_t start = !marked ? 0 : t.cue > 0 ? static_cast<size_t>(t.cue) : t.loopEnd > 0 ? static_cast<size_t>(t.loopEnd) : 0;
              if (start >= t.x.size() || (release == attack && start == 0)) continue;
              if (const double s = decaySeconds(t.x.data() + start, t.x.size() - start, t.rate); s > 0.0) seconds.push_back(s);
            }
            RankFigures figures;
            figures.tone = !levels.empty();
            figures.silent = !anyRelease;
            figures.levelDb = middleOf(levels);
            figures.brightDb = middleOf(brights);
            figures.seconds = middleOf(seconds);
            if (figures.tone || figures.seconds > 0.0) found[whose->second] = figures;
          }
        }
        post([ok, unread, asked = asked.size(), found = std::move(found), error = report.errors.empty() ? std::string() : report.errors.front()](Workshop& w) mutable {
          if (!ok) {
            w.tell("Not measured: " + str(error));
            return;
          }
          juce::String text = juce::String(static_cast<int>(found.size())) + " of " + juce::String(static_cast<int>(asked)) + " ranks measured";
          if (unread > 0) text << "; " << unread << " samples are not in the organ folders or cannot be read";
          w.figures_ = std::move(found);
          ++w.figuresCount_;
          w.tell(text);
        });
      });
}

SampleBench Workshop::bench() const {
  return {plain(benchFolder_), cache(), static_cast<int64_t>(benchGigabytes_) << 30};
}

// On the background thread. A solid archive's pass goes on after the voice's
// own samples are there, on the bench's thread.
std::string Workshop::atHand(const std::string& archive, const std::vector<std::pair<long long, std::string>>& files) {
  struct Pass {
    juce::WaitableEvent done;
    std::atomic<bool> there{false};
    std::string root, error;
  };
  const auto pass = std::make_shared<Pass>();
  std::vector<SampleBench::File> wanted;
  for (const auto& [package, path] : files) wanted.push_back({package, path});
  const int ticket = listening_;
  progress_ = 0.0;
  benchPool_.addJob([this, pass, archive, wanted = std::move(wanted), ticket, bench = bench()]() mutable {
    std::string root, error;
    size_t gone = 0;
    asked_ += wanted.size();
    const bool ok = bench.fetch(
        archive, wanted, root, error,
        [this, ticket, pass](double p) {
          if (!pass->there) progress_ = p >= 0.0 ? p : progress_.load();
          return !leaving_ && ticket == listening_;
        },
        [this, pass, &root, &gone] {
          absent_ += gone;
          pass->root = root;
          pass->there = true;
          pass->done.signal();
        },
        &gone);
    if (pass->there) return;
    absent_ += gone;
    pass->error = ok ? std::string() : error;
    pass->done.signal();
  });
  while (!pass->done.wait(200) && !leaving_) {}
  progress_ = -1.0;
  if (pass->there) return pass->root;
  if (!pass->error.empty() && ticket == listening_) post([text = str(pass->error)](Workshop& w) { w.tell(text); });
  return {};
}

void Workshop::setBenchGigabytes(int gigabytes) {
  benchGigabytes_ = juce::jlimit(1, 2000, gigabytes);
  folder_.getChildFile("bench-size.txt").replaceWithText(juce::String(benchGigabytes_) + "\n", false, false, "\n");
  sendChangeMessage();
}

void Workshop::setBenchFolder(const juce::File& folder) {
  if (folder == benchFolder_ || !folder.isDirectory()) return;
  clearBench();
  benchFolder_ = folder;
  folder_.getChildFile("bench-folder.txt").replaceWithText(folder.getFullPathName() + "\n", false, false, "\n");
  sendChangeMessage();
}

void Workshop::clearBench() {
  ++listening_;
  benchPool_.addJob([this, bench = bench()]() mutable {
    bench.clear();
    post([left = bench.held()](Workshop& w) { w.tell(left == 0 ? juce::String("The samples out of archives are cleared") : juce::File::descriptionOfSizeInBytes(left) + " still in use"); });
  });
}

void Workshop::setPlaces(const juce::StringArray& places) {
  places_ = places;
  known_ = std::make_shared<KnownPackages>();
  folder_.getChildFile("organ-folders.txt").replaceWithText(places_.joinIntoString("\n") + "\n", false, false, "\n");
  findOrgans();
  check();
}

void Workshop::findOrgans() {
  run("Looking for organs", [this, places = places_]() mutable {
    const Installed installed = installedInMasterpiece();
    places.addArray(installed.folders);
    places.removeDuplicates(true);
    juce::Array<juce::File> found = installed.archives;
    const std::function<void(const juce::File&, int)> look = [&](const juce::File& dir, int depth) {
      if (leaving_) return;
      for (const juce::File& f : dir.findChildFiles(juce::File::findFiles, false))
        if (isDefinition(f) || isFirstArchive(f)) found.addIfNotAlreadyThere(f);
      if (depth > 0)
        for (const juce::File& d : dir.findChildFiles(juce::File::findDirectories, false))
          // The packages hold samples by the thousand and no definition.
          if (!d.getFileName().equalsIgnoreCase("OrganInstallationPackages")) look(d, depth - 1);
    };
    for (const juce::String& p : places) look(juce::File(p), 3);
    found.sort();
    post([found, folders = installed.folders](Workshop& w) {
      w.found_ = found;
      w.installedPlaces_ = folders;
    });
  });
}

}  // namespace composite
