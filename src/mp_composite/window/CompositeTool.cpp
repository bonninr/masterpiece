// The composite organ window in the program: it plays through the player that
// is there, and gives the player's organ back when it closes.
#include "InstallComposite.h"

#include "CompositeWindow.h"
#include "mp_audio/DataFolder.h"
#include "mp_audio/MasterpieceProcessor.h"
#include "mp_core/OdfLoader.h"
#include "mp_ui/Ui.h"

#include <map>
#include <set>

namespace composite {
namespace {

// Four notes of a scale's chord, one after another, and the stop goes in again.
class Phrase final : public juce::Timer {
 public:
  // Inside the keys that sound: a descant or a bass alone has few.
  Phrase(mp::MasterpieceProcessor& p, bool pedal, int first = 0, int last = 127)
      : proc_(p), keyboard_(pedal ? 1 : 2), base_(std::max(first, std::min(pedal ? 36 : 60, last - 12))), last_(last) {
    startTimer(400);
  }
  ~Phrase() override { silence(); }
  void timerCallback() override {
    static constexpr int kSteps[] = {0, 4, 7, 12};
    startTimer(step_ < 3 && base_ + kSteps[step_ + 1] <= last_ ? 450 : 1600);
    if (step_ < 4 && base_ + kSteps[step_] <= last_) {
      proc_.pressKeyDirect(keyboard_, base_ + kSteps[step_], true);
      down_.push_back(base_ + kSteps[step_]);
      ++step_;
      return;
    }
    silence();
    stopTimer();
  }

 private:
  void silence() {
    for (const int n : down_) proc_.pressKeyDirect(keyboard_, n, false);
    down_.clear();
  }
  mp::MasterpieceProcessor& proc_;
  mp::Id keyboard_;
  int base_, last_, step_ = 0;
  std::vector<int> down_;
};
std::unique_ptr<Phrase> phrase;

class PlayerHere final : public Player {
 public:
  PlayerHere(mp::MasterpieceProcessor& p, std::function<void(const juce::File&)> load) : proc_(p), load_(std::move(load)) {}
  void play(const juce::File& definition) override {
    leave();
    before_ = juce::File();
    load_(definition);
  }
  void hear(const Voice& v, std::function<void()> then) override {
    const Voice wanted = v;  // it may be the one held
    leave();
    wanted_ = wanted;
    then_ = std::move(then);
    settle(wanted_.definition);
    if (!proc_.isPassingOrgan(proc_.loadedOrganFile())) before_ = proc_.loadedOrganFile();
    proc_.setPassingOrgan(wanted_.definition);
    load_(wanted_.definition);
  }
  // An organ without settings of its own opens silent, with the Organ settings
  // window first: right for a whole composite, and not for one voice.
  void settle(const juce::File& definition) const {
    const juce::File own = proc_.settingsFileFor(definition);
    if (own.existsAsFile()) return;
    own.getParentDirectory().createDirectory();
    own.replaceWithText("# Masterpiece per-organ settings\n", false, false, "\n");
  }
  const Voice* heard() const override { return ready_ ? &wanted_ : nullptr; }

  void trim(const Composite& c, const SourceShelf& shelf, const Stop& stop, bool original) override {
    if (!ready_) return;
    shapeSoon(c, shelf, stop, original);
    mp::VoicingSet& set = proc_.voicing().live();
    const mp::VoicingSet before = set;
    set.clear();
    for (const CompileReport::Part& p : wanted_.parts) {
      const auto rank = proc_.organModel().ranks.find(p.rank);
      if (original || p.part >= static_cast<int>(stop.ranks.size()) || rank == proc_.organModel().ranks.end()) continue;
      const RankUse& u = stop.ranks[static_cast<size_t>(p.part)];
      set.setRank(p.rank, of(stop.levelDb + u.levelDb, stop.cents + u.cents));
      if (u.pipes.empty()) continue;
      for (const mp::Pipe& pipe : rank->second.pipes)
        if (const auto t = u.pipes.find(pipe.midiNote); t != u.pipes.end()) set.setPipe(pipe.pipeId, of(t->second.levelDb, t->second.cents));
    }
    if (values(before.ranks()) == values(set.ranks()) && values(before.pipes()) == values(set.pipes())) return;
    proc_.voicingChanged();
    // A pipe takes its pitch as it starts to speak.
    if (down_ >= 0 && (cents(before.ranks()) != cents(set.ranks()) || cents(before.pipes()) != cents(set.pipes()))) {
      proc_.pressKeyDirect(keyboard(), down_, false);
      proc_.pressKeyDirect(keyboard(), down_, true);
    }
  }
  void key(int note, bool down) override {
    if (!ready_) return;
    phrase = nullptr;
    proc_.pressKeyDirect(keyboard(), note, down);
    down_ = down ? note : -1;
  }
  int lastKey() const override { return proc_.lastKeyPressed(); }
  juce::uint32 keysPressed() const override { return proc_.keysPressed(); }

  // The window goes: the organ that played before the stops listened to.
  void goBack() {
    const bool passing = proc_.isPassingOrgan(proc_.loadedOrganFile());
    leave();
    const juce::File organ = std::exchange(before_, juce::File());
    if (passing && organ.existsAsFile()) load_(organ);
  }

  void loaded() {
    ready_ = wanted_.definition != juce::File() && proc_.loadedOrganFile() == wanted_.definition;
    if (!ready_) return;
    std::string error;
    recorded_ = {};
    if (!HwDocument::readFile(wanted_.definition.getFullPathName().toStdString(), recorded_, error)) juce::Logger::writeToLog("composite: " + str(error));
    shaped_.clear();
    // What another voice left there is not this one's.
    proc_.voicing().live().clear();
    proc_.voicingChanged();
    for (const auto& [id, stop] : proc_.organModel().stops) proc_.setStopEngaged(id, true);
    phrase = std::make_unique<Phrase>(proc_, wanted_.pedal, wanted_.firstKey, wanted_.lastKey);
    if (const auto then = std::exchange(then_, nullptr)) then();
  }

 private:
  // The elements of each of the voice's pipes, a moment after the last
  // change: a fader's way would otherwise ask for every step.
  void shapeSoon(const Composite& c, const SourceShelf& shelf, const Stop& stop, bool original) {
    std::map<long long, std::pair<Sound, std::map<int, Sound>>> ranks;
    std::string text;
    for (const CompileReport::Part& p : wanted_.parts) {
      if (original || p.part >= static_cast<int>(stop.ranks.size())) continue;
      const RankUse& u = stop.ranks[static_cast<size_t>(p.part)];
      auto& [whole, pipes] = ranks[p.rank];
      whole = c.soundOf(shelf, stop, u);
      text += std::to_string(p.rank) + ":" + whole.text();
      for (const auto& [note, t] : u.pipes)
        if (!t.sound.plain()) {
          pipes[note] = t.sound;
          text += "," + std::to_string(note) + ":" + t.sound.text();
        }
      text += ";";
      if (whole.plain() && pipes.empty()) ranks.erase(p.rank);
    }
    if (ranks.empty()) text.clear();
    if (text == shaped_) return;
    shaped_ = text;
    const int ticket = ++shaping_;
    juce::Timer::callAfterDelay(60, [this, ticket, alive = std::weak_ptr<int>(alive_), ranks = std::move(ranks)] {
      if (alive.expired() || ticket != shaping_ || !ready_) return;
      applyShape(ranks);
    });
  }

  // Through Masterpiece's own loader, so that a voice sounds here as it will
  // in the composite.
  void applyShape(const std::map<long long, std::pair<Sound, std::map<int, Sound>>>& ranks) {
    HwDocument doc = recorded_;
    static const Column pipeId = column("Pipe_SoundEngine01", "PipeID"), rankId = column("Pipe_SoundEngine01", "RankID"),
                        note = column("Pipe_SoundEngine01", "NormalMIDINoteNumber"), layerPipe = column("Pipe_SoundEngine01_Layer", "PipeID"),
                        layerId = column("Pipe_SoundEngine01_Layer", "LayerID"), releaseLayer = column("Pipe_SoundEngine01_ReleaseSample", "LayerID");
    std::map<long long, std::pair<Sound, int>> pipes, layers;
    if (Table* t = doc.table("Pipe_SoundEngine01"))
      for (Row& r : t->rows) {
        const auto it = ranks.find(rankId.integer(r));
        if (it == ranks.end()) continue;
        const int n = static_cast<int>(note.integer(r, 60));
        Sound s = it->second.first;
        if (const auto own = it->second.second.find(n); own != it->second.second.end()) s.add(own->second);
        shape(s, r);
        pipes[pipeId.integer(r)] = {std::move(s), n};
      }
    if (Table* t = doc.table("Pipe_SoundEngine01_Layer"))
      for (Row& r : t->rows)
        if (const auto it = pipes.find(layerPipe.integer(r)); it != pipes.end()) {
          shapeLayer(it->second.first, r);
          layers[layerId.integer(r)] = it->second;
        }
    if (Table* t = doc.table("Pipe_SoundEngine01_ReleaseSample"))
      for (Row& r : t->rows)
        if (const auto it = layers.find(releaseLayer.integer(r)); it != layers.end()) shapeRelease(it->second.first, r, it->second.second);
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader loader;
    if (!loader.loadFromXmlString(doc.toText(), "voice", mp::OdfLoader::Options{}, m, d)) return;
    proc_.takePipeSounds(m);
    // A pipe takes them as it starts to speak.
    if (down_ >= 0) {
      proc_.pressKeyDirect(keyboard(), down_, false);
      proc_.pressKeyDirect(keyboard(), down_, true);
    }
  }

  using Voicings = std::unordered_map<mp::Id, mp::PipeVoicing>;
  static mp::PipeVoicing of(double levelDb, double tuning) {
    mp::PipeVoicing v;
    v.gainDb = static_cast<float>(levelDb);
    v.tuningCents = static_cast<float>(tuning);
    return v;
  }
  static std::map<mp::Id, std::pair<float, float>> values(const Voicings& all) {
    std::map<mp::Id, std::pair<float, float>> out;
    for (const auto& [id, v] : all) out[id] = {v.gainDb, v.tuningCents};
    return out;
  }
  static std::map<mp::Id, float> cents(const Voicings& all) {
    std::map<mp::Id, float> out;
    for (const auto& [id, v] : all)
      if (v.tuningCents != 0.0f) out[id] = v.tuningCents;
    return out;
  }
  mp::Id keyboard() const { return wanted_.pedal ? 1 : 2; }
  void leave() {
    phrase = nullptr;
    if (ready_ && down_ >= 0) proc_.pressKeyDirect(keyboard(), down_, false);
    down_ = -1;
    ready_ = false;
    wanted_ = {};
    then_ = nullptr;
  }
  mp::MasterpieceProcessor& proc_;
  std::function<void(const juce::File&)> load_;
  Voice wanted_;
  juce::File before_;
  std::function<void()> then_;
  bool ready_ = false;
  int down_ = -1;
  HwDocument recorded_;  // the voice's definition, no element set
  std::string shaped_;
  int shaping_ = 0;
  std::shared_ptr<int> alive_ = std::make_shared<int>(0);
};
// The outputs the composite asks for, beside its definition.
void route(mp::MasterpieceProcessor& proc) {
  const juce::File file = proc.loadedOrganFile().getParentDirectory().getSiblingFile(kOutputsFile);
  if (!file.existsAsFile()) return;
  juce::StringArray lines;
  lines.addLines(file.loadFileAsString());
  std::vector<std::pair<mp::Id, std::variant<mp::BusId, int>>> routes;
  std::set<int> missing;
  const auto& buses = proc.mixer().buses;
  for (const juce::String& line : lines) {
    const mp::Id rank = line.upToFirstOccurrenceOf("\t", false, false).getIntValue();
    const int output = line.fromFirstOccurrenceOf("\t", false, false).getIntValue();
    if (rank == 0 || output <= 0 || proc.organModel().ranks.count(rank) == 0) continue;
    if (std::any_of(buses.begin(), buses.end(), [&](const mp::MixerBus& b) { return b.id.value == output; })) routes.emplace_back(rank, mp::BusId{output});
    else missing.insert(output);
  }
  if (!routes.empty()) proc.setRankRoutes(routes);
  for (const int n : missing)
    juce::Logger::writeToLog("composite: the composite asks for output " + juce::String(n) + ", and the player has " + juce::String(static_cast<int>(buses.size())));
}

class Tool final : public mp::ui::CompositeTool {
 public:
  Tool(mp::ui::MasterpieceEditor& editor, mp::MasterpieceProcessor& proc)
      : proc_(proc),
        player_(proc, [at = juce::Component::SafePointer<mp::ui::MasterpieceEditor>(&editor)](const juce::File& organ) {
          if (at != nullptr) at->loadOrgan(organ);
        }),
        window_(mp::dataFolder().getChildFile("composite"), player_) {
    window_.onClose = [this] { show(false); };
  }
  ~Tool() override { phrase = nullptr; }
  void show(bool on) override {
    window_.setVisible(on);
    if (on) window_.toFront(true);
    else player_.goBack();
  }
  bool isShown() const override { return window_.isVisible(); }
  void organLoaded() override {
    phrase = nullptr;
    route(proc_);
    player_.loaded();
  }

 private:
  mp::MasterpieceProcessor& proc_;
  PlayerHere player_;
  CompositeWindow window_;
};

}  // namespace

void install() {
  mp::ui::compositeMaker() = [](mp::ui::MasterpieceEditor& editor, mp::MasterpieceProcessor& proc) -> std::unique_ptr<mp::ui::CompositeTool> {
    return std::make_unique<Tool>(editor, proc);
  };
}

}  // namespace composite
