#include "MastersynthHooks.h"

#include <map>
#include <memory>

#include "LiveVoices.h"
#include "OrganEditor.h"
#include "SyntheticRoom.h"
#include "StopTypes.h"
#include "SynthOrgan.h"
#include "mp_audio/DataFolder.h"
#include "mp_audio/MasterpieceProcessor.h"
#include "mp_ui/Settings.h"
#include "mp_ui/MixerStrip.h"
#include "mp_ui/Ui.h"

namespace mastersynth {
namespace {

constexpr int kFormatVersion = 4;  // 4: drawstop places; 3: stop types, footage in harmonics of 64'
constexpr const char* kDefaultStem = "Symphonic";

// The organ sources and pipe data: the source tree first, so an edit to
// data/ applies at the next organ load; else the copy next to the program.
juce::File dataDir() {
  const auto exeDir = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
  for (const auto& d : {juce::File(MS_SOURCE_DIR).getChildFile("data"), exeDir.getChildFile("data")})
    if (d.getChildFile("stop-types.json").existsAsFile()) return d;
  return {};
}

std::string stemOf(const juce::File& source) {
  return source.getFileName().upToFirstOccurrenceOf(".synth.organ", false, true).toStdString();
}

juce::Array<juce::File> sources(const juce::File& dir) {
  return dir.findChildFiles(juce::File::findFiles, false, "*.synth.organ");
}

}  // namespace

void beginSession() {
  mp::setDataFolder(juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Mastersynth"));
  // Pipes from the model: no settings about samples.
  mp::ui::setSampleSettingsShown(false);
  // Mastersynth organs only: a *.synth.organ source opens its playable copy.
  mp::ui::setOrganGate([](const juce::File& chosen, juce::String& refusal) {
    if (const auto organ = gateOrgan(chosen); organ != juce::File()) return organ;
    refusal = definesSynthStop(chosen)
                  ? TRANS("Mastersynth opens the organs in the data folder beside the program. "
                          "Copy %1 there to play it.").replace("%1", chosen.getFileName())
                  : TRANS("%1 is not a Mastersynth organ: it defines no synthetic stop.")
                        .replace("%1", chosen.getFileName());
    return juce::File();
  });
}

juce::File defaultOrgan() {
  const auto dir = dataDir();
  organ::StopTypes types;
  if (dir == juce::File() || !types.load(dir)) {
    juce::Logger::writeToLog("mastersynth: no stop types or pipe data (data/)");
    return {};
  }
  const auto organs = mp::dataFolder().getChildFile("organs");
  juce::File chosen;
  for (const auto& src : sources(dir)) {
    const auto stem = stemOf(src);
    const auto organ = organs.getChildFile(juce::String(stem) + ".organ");
    const auto files = organs.getChildFile(juce::String(stem));
    const auto stamp = files.getChildFile("version.txt");
    const juce::String want = "format " + juce::String(kFormatVersion) + " " + types.fingerprint() + " " +
                              juce::String(src.getSize()) + " " + juce::String(src.getLastModificationTime().toMilliseconds());
    if (!(organ.existsAsFile() && stamp.loadFileAsString() == want)) {
      juce::Logger::writeToLog("mastersynth: writing " + juce::String(stem));
      if (files.isDirectory()) files.deleteRecursively();
      files.createDirectory();
      const auto ex = organ::expand(src.loadFileAsString(), types, stem);
      for (const auto& t : ex.unknownTypes) juce::Logger::writeToLog("mastersynth: unknown stop type " + juce::String(t));
      bool ok = true;
      for (const auto& [key, pipes] : ex.ranks)
        ok = ok && organ::writeSilentWav(organs.getChildFile(juce::String(key)));
      if (!ok || !organ.replaceWithData(ex.odf.data(), ex.odf.size())) continue;
      stamp.replaceWithText(want);
    }
    if (chosen == juce::File() || stem == kDefaultStem) chosen = organ;
  }
  return chosen;
}

bool definesSynthStop(const juce::File& file) {
  juce::StringArray lines;
  file.readLines(lines);
  for (const auto& l : lines)
    if (l.trimStart().startsWith("StopType=")) return true;
  return false;
}

juce::File gateOrgan(const juce::File& chosen) {
  if (chosen.getFileName().endsWithIgnoreCase(".synth.organ")) {
    defaultOrgan();  // every source brought up to date
    const auto organ =
        mp::dataFolder().getChildFile("organs").getChildFile(juce::String(stemOf(chosen)) + ".organ");
    return organ.existsAsFile() ? organ : juce::File();
  }
  // A playable copy this program wrote.
  if (chosen.isAChildOf(mp::dataFolder().getChildFile("organs")) && chosen.hasFileExtension("organ"))
    return chosen;
  return {};
}

juce::File resolveOrgan(const juce::File& named) {
  // Every source is written again when it changed, whichever organ opens.
  const auto fallback = defaultOrgan();
  if (named == juce::File()) return fallback;
  if (named.getFileName().endsWithIgnoreCase(".synth.organ")) {
    const auto organ = mp::dataFolder().getChildFile("organs").getChildFile(juce::String(stemOf(named)) + ".organ");
    if (organ.existsAsFile()) return organ;
  }
  return named;
}

namespace {

constexpr const char* kRoomName = "room-synthetic.wav";

// A room in data/ beside the program wins; otherwise the player's data folder
// holds one, written on the first start.
juce::File roomFile() {
  const auto dir = dataDir();
  if (dir != juce::File() && dir.getChildFile(kRoomName).existsAsFile()) return dir.getChildFile(kRoomName);
  const auto own = mp::dataFolder().getChildFile(kRoomName);
  if (!own.existsAsFile() && !writeSyntheticRoom(own))
    juce::Logger::writeToLog("mastersynth: could not write the synthetic room " + own.getFullPathName());
  return own;
}

void applyRoom(mp::MasterpieceProcessor& proc, bool reload) {
  // The synthetic room when the organ has no reverb of its own: a dry
  // synthetic organ sounds like a box.
  // A room the player chose stays; switching it off is kept as off.
  const auto room = roomFile();
  // On a data change only our own room is loaded again.
  if (reload ? proc.convolver().impulseResponseFile().getFileName() == kRoomName
             : !proc.convolver().hasImpulseResponse()) {
    if (room.existsAsFile() && proc.convolver().loadImpulseResponse(room)) {
      proc.convolver().setMix(0.50f);
      proc.convolver().setEnabled(true);
      juce::Logger::writeToLog("mastersynth: synthetic room " + room.getFullPathName());
    } else {
      juce::Logger::writeToLog("mastersynth: the synthetic room did not load: " + room.getFullPathName());
    }
  } else if (!reload) {
    juce::Logger::writeToLog("mastersynth: the organ keeps its room " +
                             proc.convolver().impulseResponseFile().getFullPathName());
  }
}

// Every data file's size and time: what the voicing is built from.
juce::String dataStamp() {
  juce::String stamp;
  const auto dir = dataDir();
  for (const auto& f : dir.findChildFiles(juce::File::findFiles, false, "*"))
    stamp << f.getFileName() << ":" << f.getSize() << ":" << f.getLastModificationTime().toMilliseconds() << ";";
  return stamp;
}

void voice(mp::MasterpieceProcessor& proc);

// Edit data/ (speech.json, stop-types.json, styles.json, the pipe tables, the
// room) and the organ revoices itself within a second: no rebuild, no reload.
class DataWatch final : public juce::Timer {
public:
  explicit DataWatch(mp::MasterpieceProcessor& p) : proc_(p), stamp_(dataStamp()) { startTimer(1000); }
  void timerCallback() override {
    const auto now = dataStamp();
    if (now == stamp_) return;
    const bool roomChanged = roomOf(now) != roomOf(stamp_);
    stamp_ = now;
    juce::Logger::writeToLog("mastersynth: data changed, revoicing");
    if (roomChanged) applyRoom(proc_, true);
    voice(proc_);
  }

private:
  static juce::String roomOf(const juce::String& stamp) {
    return stamp.fromFirstOccurrenceOf("room-synthetic.wav:", false, false).upToFirstOccurrenceOf(";", false, false);
  }
  mp::MasterpieceProcessor& proc_;
  juce::String stamp_;

public:
  // The editor wrote and revoiced already: no second revoicing.
  void resync() { stamp_ = dataStamp(); }
};

std::unique_ptr<DataWatch> watch;

}  // namespace

namespace detail {
juce::File sourcesDir() { return dataDir(); }
void revoice(mp::MasterpieceProcessor& proc) {
  voice(proc);
  if (watch) watch->resync();
}
}  // namespace detail

void attachSynth(mp::MasterpieceProcessor& proc) {
  applyRoom(proc, false);
  voice(proc);
  if (!watch) watch = std::make_unique<DataWatch>(proc);
}

namespace {

void voice(mp::MasterpieceProcessor& proc) {
  auto live = std::make_shared<live::Organ>();
  organ::StopTypes types;
  const auto dir = dataDir();
  if (dir != juce::File() && types.load(dir)) {
    std::map<std::string, std::map<int, ms::PipeParams>> ranks;
    for (const auto& src : sources(dir)) {
      auto ex = organ::expand(src.loadFileAsString(), types, stemOf(src));
      ranks.merge(ex.ranks);
    }
    const auto& model = proc.organModel();
    // A loaded pipe is live when its first attack names a live rank's file;
    // its key picks the parameters.
    for (const auto& [rankId, rank] : model.ranks)
      for (const auto& pipe : rank.pipes) {
        if (pipe.layers.empty() || pipe.layers.front().attacks.empty()) continue;
        const auto ref = model.samples.find(pipe.layers.front().attacks.front().sample.sampleId);
        if (ref == model.samples.end()) continue;
        const auto r = ranks.find(organ::rankKeyOf(ref->second.fileName));
        if (r == ranks.end()) continue;
        const auto k = r->second.find(pipe.midiNote);
        if (k != r->second.end()) live->pipes[pipe.pipeId].params = k->second;
      }
  }
  live::normalise(*live);
  juce::Logger::writeToLog("mastersynth: " + juce::String(static_cast<int>(live->pipes.size())) + " live pipes");
  proc.suspendProcessing(true);
  live::setOrgan(live->pipes.empty() ? nullptr : std::shared_ptr<const live::Organ>(live));
  proc.suspendProcessing(false);
}

}  // namespace

namespace {

// The top band's faders with their marks and slot lit brighter: on the dark
// band the engine's grey marks were hard to see.
class BrightFaderLook final : public mp::FaderLook {
public:
  void drawLinearSlider(juce::Graphics& g, int x, int y, int w, int h, float sliderPos, float minPos, float maxPos,
                        juce::Slider::SliderStyle style, juce::Slider& s) override {
    mp::FaderLook::drawLinearSlider(g, x, y, w, h, sliderPos, minPos, maxPos, style, s);
    if (style != juce::Slider::LinearHorizontal) return;
    const float alpha = s.isEnabled() ? 1.0f : 0.45f;
    const float cy = static_cast<float>(y) + static_cast<float>(h) / 2.0f;
    const juce::Rectangle<float> slot(minPos - 3.0f, cy - 2.0f, maxPos - minPos + 6.0f, 4.0f);
    g.setColour(juce::Colour(0xff6c6f77).withMultipliedAlpha(alpha));
    g.drawRoundedRectangle(slot.translated(0.0f, 0.5f), 2.5f, 1.0f);
    const auto& props = s.getProperties();
    if (const auto* ticks = props["ticks"].getArray()) {
      const double unity = props.getWithDefault("unity", 0.0);
      g.setColour(juce::Colour(0xffb9bcc4).withMultipliedAlpha(alpha));
      for (const auto& t : *ticks) {
        const double v = t;
        if (std::abs(v - unity) < 1.0e-6) continue;
        const float px = static_cast<float>(s.getPositionOfValue(v));
        if (std::abs(px - sliderPos) < 9.0f) continue;  // under the cap
        g.fillRect(px - 0.5f, slot.getY() - 4.0f, 1.0f, 3.0f);
        g.fillRect(px - 0.5f, slot.getBottom() + 1.0f, 1.0f, 3.0f);
      }
    }
  }
};

// The room's wet level, 0..100 %, in the top band: the volume bar keeps the
// left half of its room and this takes the right half.
class ReverbSlider final : public juce::Component, private juce::ComponentListener, private juce::Timer {
public:
  ReverbSlider(juce::Component& editor, mp::MasterpieceProcessor& p) : editor_(editor), proc_(p) {
    edit_.setButtonText(TRANS("Edit organ"));
    edit_.setTooltip(TRANS("Voice this organ's stops: every change is saved to its file and heard at once"));
    edit_.onClick = [this] { openOrganEditor(editor_, proc_); };
    addAndMakeVisible(edit_);
    label_.setText("Reverb", juce::dontSendNotification);
    label_.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(label_);
    slider_.setRange(0.0, 100.0, 1.0);
    slider_.setTextValueSuffix(" %");
    slider_.setTextBoxStyle(juce::Slider::TextBoxRight, false, 48, 20);
    slider_.setValue(proc_.convolver().mix() * 100.0, juce::dontSendNotification);
    slider_.onValueChange = [this] {
      proc_.convolver().setMix(static_cast<float>(slider_.getValue() / 100.0));
      proc_.convolver().setEnabled(slider_.getValue() > 0.0);
    };
    juce::Array<juce::var> marks;
    for (int v = 0; v <= 100; v += 25) marks.add(v);
    slider_.getProperties().set("ticks", marks);
    slider_.getProperties().set("unity", -1.0);
    slider_.setLookAndFeel(&look_);
    addAndMakeVisible(slider_);
    editor_.addAndMakeVisible(this);
    editor_.addComponentListener(this);
    startTimer(500);
    place();
  }
  ~ReverbSlider() override {
    editor_.removeComponentListener(this);
    if (bar_ != nullptr) bar_->removeComponentListener(this);
    if (volume_ != nullptr) volume_->setLookAndFeel(nullptr);
    slider_.setLookAndFeel(nullptr);
  }
  void resized() override {
    auto r = getLocalBounds().reduced(0, 6);
    edit_.setBounds(r.removeFromLeft(96).reduced(2, 0));
    label_.setBounds(r.removeFromLeft(54));
    slider_.setBounds(r);
  }

private:
  static mp::ui::TopBar* findBar(juce::Component& c) {
    for (auto* child : c.getChildren()) {
      if (auto* bar = dynamic_cast<mp::ui::TopBar*>(child)) return bar;
      if (auto* bar = findBar(*child)) return bar;
    }
    return nullptr;
  }
  void componentMovedOrResized(juce::Component&, bool, bool) override { place(); }
  // The editor lays the bar out again on every resize; split what it gave.
  void place() {
    if (placing_) return;
    const juce::ScopedValueSetter<bool> guard(placing_, true);
    if (bar_ == nullptr && (bar_ = findBar(editor_)) != nullptr) {
      bar_->addComponentListener(this);
      for (auto* child : bar_->getChildren())
        if (auto* fader = dynamic_cast<juce::Slider*>(child)) {
          volume_ = fader;
          volume_->setLookAndFeel(&look_);
        }
    }
    if (bar_ == nullptr || bar_->getParentComponent() == nullptr) {
      setVisible(false);
      return;
    }
    auto whole = bar_->getBounds();
    if (whole.getWidth() != split_.getWidth() / 2 || whole.getPosition() != split_.getPosition())
      split_ = whole;  // a fresh layout: the bar's full room
    const auto half = split_.getWidth() / 2;
    bar_->setBounds(split_.withWidth(half));
    const auto mine = juce::Rectangle<int>(split_.getX() + half, split_.getY(), split_.getWidth() - half, split_.getHeight());
    if (getParentComponent() != bar_->getParentComponent()) bar_->getParentComponent()->addAndMakeVisible(this);
    setBounds(mine);
    setVisible(true);
    toFront(false);
  }
  // A loaded organ may bring its own mix: follow it unless the player is dragging.
  void timerCallback() override {
    if (!slider_.isMouseButtonDown())
      slider_.setValue(proc_.convolver().mix() * 100.0, juce::dontSendNotification);
    if (bar_ == nullptr) place();
  }
  juce::Component& editor_;
  mp::MasterpieceProcessor& proc_;
  mp::ui::TopBar* bar_ = nullptr;
  juce::Slider* volume_ = nullptr;
  BrightFaderLook look_;
  juce::Rectangle<int> split_;
  bool placing_ = false;
  juce::Label label_;
  juce::TextButton edit_;
  juce::Slider slider_{juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight};
};

std::unique_ptr<ReverbSlider> reverbSlider;

void releaseUi() {
  closeOrganEditor();
  reverbSlider.reset();
  watch.reset();
}

}  // namespace

void attachUi(juce::Component& editor, mp::MasterpieceProcessor& proc) {
  if (!reverbSlider) reverbSlider = std::make_unique<ReverbSlider>(editor, proc);
}

void endSession() { releaseUi(); }

}  // namespace mastersynth
