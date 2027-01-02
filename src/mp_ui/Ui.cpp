#include "Ui.h"
#include "LockUi.h"
#include "CalloutGrip.h"

#include <algorithm>
#include <map>
#include <set>
#include <utility>
#include <vector>
#include "Settings.h"
#include "OrganSettings.h"
#include "MidiEventDialog.h"
#include "../mp_archive/OrganArchive.h"
#include "../mp_audio/SystemMemory.h"

#include "LaunchJob.h"
#include "LoadingDialog.h"
#include "OpenWindow.h"
#include "InstallWindow.h"
#include "Mobile.h"
#include "Styles.h"
#include "TextRoom.h"
#include "PerformanceCheckWindow.h"
#include "Announce.h"

#include <future>

namespace mp::ui {
namespace {

// The Audio tab's compressor block: its switch, five setting rows and the
// high-pass row, 26 pixels each with a gap above.
constexpr int kCompressorHeight = 6 + 26 + 6 * 30;

// The output presets' names, spelled out so that they are translated.
juce::String outputPresetName(size_t i) {
  switch (i) {
    case 0: return TRANS("Both off");
    case 1: return TRANS("Limiter only");
    case 2: return TRANS("Gentle");
    case 3: return TRANS("Small speakers");
    case 4: return TRANS("Laptop speakers");
    case 5: return TRANS("Headphones, quiet practice");
    default: return juce::String(kOutputDynamicsPresets[i].name);
  }
}

// Divisions are numbered from the pedal upward in Hauptwerk; show that order
// with a readable name rather than a raw id.
juce::String divisionLabel(const MasterpieceProcessor& proc, Id divisionId) {
  const auto& divs = proc.organModel().divisions;
  const auto it = divs.find(divisionId);
  if (it != divs.end() && !it->second.name.empty())
    return juce::String(it->second.name);
  return TRANS("Division %1").replace("%1", juce::String(divisionId));
}

constexpr int kStopHeight = 30;
// The tile's height at each of the stop list's sizes (fabiomancini67, #1271):
// as drawn, then tall enough for a fingertip on a touch screen.
constexpr int kStopHeights[] = {kStopHeight, 46, 62};
constexpr int kHeaderHeight = 24;
constexpr int kJambWidth = 320;
// A grid of stop tiles rather than bars the width of the window: as many
// columns as fit at this width.
constexpr int kTileWidth = 190;
constexpr int kGap = 4;

// The key that opens the stop list from the console: the platform's command
// key (Ctrl, or Cmd on a Mac) with L. The letter's code is the same on every
// platform, in whichever case the keyboard layout gives.
bool isStopListKey(const juce::KeyPress& key) {
  if (!key.getModifiers().isCommandDown()) return false;
  const int code = key.getKeyCode();
  return code == 'l' || code == 'L';
}

int columnsFor(int width) { return juce::jmax(1, (width - 8 + kGap) / (kTileWidth + kGap)); }

// The figures behind a load stopped for memory, as a closing sentence of its
// message (#1277): what the system had free, or how the limit was shared
// between the voices and the samples.
juce::String memoryStopFigures(const MasterpieceProcessor::LoadResult& r) {
  const auto gb = [](int64_t bytes) { return juce::String(static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0), 1); };
  if (r.memoryLow && r.freeBytes >= 0 && r.samplesBytes >= 0)
    return "\n\n" + TRANS("When it stopped, %1 GB was free for programs, and the samples read so far took %2 GB.")
                        .replace("%1", gb(r.freeBytes))
                        .replace("%2", gb(r.samplesBytes));
  if (!r.memoryLow && r.limitBytes > 0 && r.voicesBytes >= 0)
    return "\n\n" + TRANS("Of the %1 GB limit, the voices take %2 GB, which leaves %3 GB for the samples.")
                        .replace("%1", gb(r.limitBytes))
                        .replace("%2", gb(r.voicesBytes))
                        .replace("%3", gb(std::max<int64_t>(0, r.limitBytes - r.voicesBytes)));
  return {};
}

// A warning that the log explains further, with a button that opens the
// log's folder. A path alone was taken for one that does not exist: the
// folder is hidden on Windows (AppData) and on a Mac (Library), and after a
// restart the run in question has moved to masterpiece.previous.log.
void showWithLog(const juce::String& title, const juce::String& message) {
  juce::File log;
  if (auto* file = dynamic_cast<juce::FileLogger*>(juce::Logger::getCurrentLogger()))
    log = file->getLogFile();
  if (log == juce::File() || kMobile) {
    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, title, message);
    return;
  }
  juce::AlertWindow::showOkCancelBox(
      juce::MessageBoxIconType::WarningIcon, title,
      message + "\n\n" +
          TRANS("The details are in the log, %1. If Masterpiece has been started again since, "
                "they are in masterpiece.previous.log beside it.")
              .replace("%1", log.getFileName()),
      TRANS("Show the log"), TRANS("OK"), nullptr,
      juce::ModalCallbackFunction::create([log](int choice) {
        if (choice == 1) log.revealToUser();
      }));
}

} // namespace

// ------------------------------------------------------------------ jamb

void StopButton::setStopName(const juce::String& name, const juce::String& division) {
  accessibleName_ = division.isNotEmpty() ? name + ", " + division : name;
  // The title is what the accessibility layer reads; the tile keeps the
  // stop's own name on it.
  setTitle(accessibleName_);
}

void StopButton::accessibleToggle() {
  if (!isEnabled()) return;
  // The state changes and the click follows, so the stop is drawn the way a
  // click on the tile draws it.
  setToggleState(!getToggleState(), juce::sendNotification);
}

bool StopButton::keyPressed(const juce::KeyPress& key) {
  if (isEnabled() && (key.isKeyCode(juce::KeyPress::spaceKey) ||
                      key.isKeyCode(juce::KeyPress::returnKey))) {
    // As a click on the tile, and at once: the stop is drawn before the key
    // comes up.
    accessibleToggle();
    return true;
  }
  if (onArrowKey && (key.isKeyCode(juce::KeyPress::leftKey) ||
                     key.isKeyCode(juce::KeyPress::rightKey) ||
                     key.isKeyCode(juce::KeyPress::upKey) ||
                     key.isKeyCode(juce::KeyPress::downKey))) {
    onArrowKey(*this, key);
    return true;
  }
  return juce::TextButton::keyPressed(key);
}

void StopButton::mouseDown(const juce::MouseEvent& e) {
  if (e.mods.isPopupMenu()) {
    longPress_.end();
    if (onMidiMenu) onMidiMenu(*this);
    return;
  }
  // The main window's Touch screen setting: a finger held still opens the
  // MIDI menu, and the stop moves as the finger lifts.
  if (mainTouch() && onMidiMenu) {
    longPress_.onHeld = [this] {
      setState(juce::Button::buttonNormal);
      if (onMidiMenu) onMidiMenu(*this);
    };
    longPress_.begin(e.getPosition(), this);
  }
  juce::TextButton::mouseDown(e);
}

void StopButton::mouseUp(const juce::MouseEvent& e) {
  if (e.mods.isPopupMenu()) return;
  longPress_.end();
  // Held for its menu: the stop stays as it was.
  if (longPress_.held()) {
    setState(juce::Button::buttonNormal);
    return;
  }
  // A drag that went across other stops has set them all; letting go is not
  // a click as well.
  if (std::exchange(draggedAcross_, false)) {
    setState(juce::Button::buttonNormal);
    return;
  }
  juce::TextButton::mouseUp(e);
}

void StopButton::mouseDrag(const juce::MouseEvent& e) {
  if (e.mods.isPopupMenu()) return;
  if (longPress_.waiting()) longPress_.moved(e.getPosition());
  if (onDragAcross && onDragAcross(*this, e)) {
    draggedAcross_ = true;
    return;
  }
  juce::TextButton::mouseDrag(e);
}

std::unique_ptr<juce::AccessibilityHandler> StopButton::createAccessibilityHandler() {
  return std::make_unique<ToggleAccessibilityHandler>(*this, *this);
}

StopJamb::StopJamb(MasterpieceProcessor& p) : proc_(p) { rebuild(); }

void StopJamb::rebuild() {
  entries_.clear();
  headers_.clear();
  if (proc_.organLoading()) return;  // the stops are the loader's until the load ends

  Id lastDivision = -1;
  for (const auto& s : proc_.stopList()) {
    if (s.divisionId != lastDivision) {
      auto header = std::make_unique<juce::Label>();
      header->setText(divisionLabel(proc_, s.divisionId),
                      juce::dontSendNotification);
      header->setFont(juce::Font(juce::FontOptions(15.0f, juce::Font::bold)));
      header->setColour(juce::Label::textColourId, juce::Colours::orange);
      addAndMakeVisible(*header);
      headers_.push_back(std::move(header));
      lastDivision = s.divisionId;
    }

    Entry e;
    e.stopId = s.stopId;
    e.divisionId = s.divisionId;
    e.playable = s.playable;
    e.name = juce::String(s.name);
    e.division = divisionLabel(proc_, s.divisionId);
    e.button = std::make_unique<StopButton>(juce::String(s.name));
    e.button->setClickingTogglesState(true);
    e.button->setToggleState(proc_.shownStopOut(s.stopId),
                             juce::dontSendNotification);
    // What a screen reader reads: the stop and the division it is in.
    e.button->setStopName(e.name, e.division);
    // Drawn reads as drawn at a glance: ivory with dark lettering, like a
    // stop face, against the dark of one pushed in.
    e.button->setColour(juce::TextButton::buttonColourId, juce::Colour(0xff2a2f3a));
    e.button->setColour(juce::TextButton::textColourOffId, juce::Colour(0xffb9c2d0));
    e.button->setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xffeee3c6));
    e.button->setColour(juce::TextButton::textColourOnId, juce::Colour(0xff1b1e24));
    e.button->setEnabled(s.playable);
    if (s.playable && !proc_.stopLoaded(s.stopId)) {
      e.button->setAlpha(0.45f);
      e.button->setTooltip(TRANS("Not loaded: chosen in Organ settings, Stops"));
    }
    if (!s.playable) {
      // Say WHY rather than just greying it: on a demo set this is the single
      // most confusing thing about the instrument.
      e.button->setTooltip(TRANS("This stop's ranks ship no pipes in this sample set"));
      // And say it to a screen reader too, which reads no tooltip.
      e.button->setDescription(TRANS("Not available"));
    }
    const Id id = s.stopId;
    auto* raw = e.button.get();
    e.button->onClick = [this, id, raw] {
      proc_.setStopEngaged(id, raw->getToggleState());
    };
    e.button->onArrowKey = [this](StopButton& from, const juce::KeyPress& key) {
      moveFocus(from, key);
    };
    e.button->onDragAcross = [this](StopButton& from, const juce::MouseEvent& m) {
      return dragAcross(from, m);
    };
    // Mapped on the drawstop the console draws for it, as on a panel page (#555).
    if (const Id sw = proc_.stopKnobFor(id); sw != 0) {
      e.button->onMidiMenu = [this, sw](StopButton& b) {
        showSwitchMidiMenu(proc_, sw, b.getScreenBounds(), nullptr);
      };
    }
    addAndMakeVisible(*e.button);
    entries_.push_back(std::move(e));
  }

  // The program couplers, in a section of their own after the organ's own.
  if (!proc_.programCouplerList().empty()) {
    auto header = std::make_unique<juce::Label>();
    header->setText(proc_.programCouplers() ? TRANS("Extra couplers") : TRANS("Bass and melody couplers"),
                    juce::dontSendNotification);
    header->setFont(juce::Font(juce::FontOptions(15.0f, juce::Font::bold)));
    header->setColour(juce::Label::textColourId, juce::Colours::orange);
    addAndMakeVisible(*header);
    headers_.push_back(std::move(header));
    for (const auto& pc : proc_.programCouplerList()) {
      const auto& model = proc_.organModel();
      const auto it = model.switches.find(pc.switchId);
      Entry e;
      e.stopId = 0;
      e.switchId = pc.switchId;
      e.divisionId = 0;  // a group of its own
      e.playable = true;
      e.name = juce::String(it != model.switches.end() ? it->second.name : std::string());
      e.division = proc_.programCouplers() ? TRANS("Extra couplers") : TRANS("Bass and melody couplers");
      e.button = std::make_unique<StopButton>(e.name);
      e.button->setClickingTogglesState(true);
      e.button->setToggleState(proc_.shownSwitchEngaged(pc.switchId),
                               juce::dontSendNotification);
      // Read by a screen reader as the stops are: the coupler and its section.
      e.button->setStopName(e.name, e.division);
      e.button->setColour(juce::TextButton::buttonColourId, juce::Colour(0xff2a2f3a));
      e.button->setColour(juce::TextButton::textColourOffId, juce::Colour(0xffb9c2d0));
      e.button->setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xffeee3c6));
      e.button->setColour(juce::TextButton::textColourOnId, juce::Colour(0xff1b1e24));
      const Id id = pc.switchId;
      auto* raw = e.button.get();
      e.button->onClick = [this, id, raw] {
        proc_.setSwitchEngaged(id, raw->getToggleState());
      };
      e.button->onArrowKey = [this](StopButton& from, const juce::KeyPress& key) {
        moveFocus(from, key);
      };
      e.button->onDragAcross = [this](StopButton& from, const juce::MouseEvent& m) {
        return dragAcross(from, m);
      };
      e.button->onMidiMenu = [this, id](StopButton& b) {
        showSwitchMidiMenu(proc_, id, b.getScreenBounds(), nullptr);
      };
      addAndMakeVisible(*e.button);
      entries_.push_back(std::move(e));
    }
  }

  // Height is content-driven; the Viewport scrolls it.
  const int width = getWidth() > 0 ? getWidth() : kJambWidth;
  setSize(width, heightFor(width));
  resized();
}

void StopJamb::refresh() {
  for (auto& e : entries_) {
    const bool on = e.switchId != 0 ? proc_.shownSwitchEngaged(e.switchId)
                                    : proc_.shownStopOut(e.stopId);
    if (e.button->getToggleState() == on) continue;
    e.button->setToggleState(on, juce::dontSendNotification);
    // A stop changed by a piston, a combination or MIDI: the screen reader
    // is told, so a player who cannot see the console knows what moved.
    // Nothing is said while no screen reader runs (Announce.h).
    announce((on ? TRANS("%1 drawn") : TRANS("%1 not drawn")).replace("%1", e.button->accessibleName()));
  }
}

void StopJamb::focusFirstStop() {
  if (entries_.empty()) return;
  entries_.front().button->grabKeyboardFocus();
}

StopButton* StopJamb::stopButtonAt(int index) {
  if (index < 0 || index >= static_cast<int>(entries_.size())) return nullptr;
  return entries_[static_cast<size_t>(index)].button.get();
}

bool StopJamb::dragAcross(StopButton& from, const juce::MouseEvent& e) {
  // One drag across the list draws or retires every stop it passes (#637).
  // It takes over once it leaves the first stop: that one changes then, and
  // sets the way for the rest.
  auto& drag = from.drag;
  if (drag.on == nullptr || drag.began != e.mouseDownTime) drag = {e.mouseDownTime, -1, &from};
  auto* under = dynamic_cast<StopButton*>(getComponentAt(e.getEventRelativeTo(this).getPosition()));
  if (drag.state < 0) {
    if (under == nullptr || under == &from || scroll_->moved(e)) return false;
    drag.state = from.getToggleState() ? 0 : 1;
    if (from.isEnabled()) from.setToggleState(drag.state == 1, juce::sendNotification);
  }
  // Each stop is set once as the pointer enters it: the state shown lags a
  // moment behind a change.
  if (under == nullptr || std::exchange(drag.on, under) == under) return true;
  if (under->isEnabled() && under->getToggleState() != (drag.state == 1))
    under->setToggleState(drag.state == 1, juce::sendNotification);
  return true;
}

void StopJamb::moveFocus(StopButton& from, const juce::KeyPress& key) {
  // Left and right move one stop along the list; up and down move a row of
  // the grid, so the columns follow the width.
  const int columns = columnsFor(getWidth());
  int step = 0;
  if (key.isKeyCode(juce::KeyPress::leftKey)) step = -1;
  else if (key.isKeyCode(juce::KeyPress::rightKey)) step = 1;
  else if (key.isKeyCode(juce::KeyPress::upKey)) step = -columns;
  else if (key.isKeyCode(juce::KeyPress::downKey)) step = columns;
  else return;

  const auto it = std::find_if(entries_.begin(), entries_.end(),
                               [&](const Entry& e) { return e.button.get() == &from; });
  if (it == entries_.end()) return;
  const int index = static_cast<int>(std::distance(entries_.begin(), it));
  const int target = index + step;
  if (target < 0 || target >= static_cast<int>(entries_.size())) return;
  entries_[static_cast<size_t>(target)].button->grabKeyboardFocus();
}

int StopJamb::stopHeight() const {
  return kStopHeights[std::clamp(proc_.stopListSize(), 0, MasterpieceProcessor::kMaxViewSize)];
}

int StopJamb::heightFor(int width) const {
  const int columns = columnsFor(width);
  int height = 8;
  size_t i = 0;
  while (i < entries_.size()) {
    const Id division = entries_[i].divisionId;
    size_t n = 0;
    while (i + n < entries_.size() && entries_[i + n].divisionId == division) ++n;
    height += kHeaderHeight + static_cast<int>((n + columns - 1) / columns) * (stopHeight() + kGap);
    i += n;
  }
  return height;
}

void StopJamb::resized() {
  const int columns = columnsFor(getWidth());
  const int tile = juce::jmax(80, (getWidth() - 8 - (columns - 1) * kGap) / columns);
  int y = 4;
  size_t headerIndex = 0;
  size_t i = 0;
  while (i < entries_.size()) {
    const Id division = entries_[i].divisionId;
    if (headerIndex < headers_.size())
      headers_[headerIndex++]->setBounds(4, y, getWidth() - 8, kHeaderHeight);
    y += kHeaderHeight;
    int column = 0;
    for (; i < entries_.size() && entries_[i].divisionId == division; ++i) {
      entries_[i].button->setBounds(4 + column * (tile + kGap), y, tile, stopHeight());
      if (++column == columns) {
        column = 0;
        y += stopHeight() + kGap;
      }
    }
    if (column != 0) y += stopHeight() + kGap;
  }
}

void StopJamb::paint(juce::Graphics& g) { g.fillAll(tone(juce::Colour(0xff20232a))); }

// ------------------------------------------------------------ expression

ExpressionBar::ExpressionBar(MasterpieceProcessor& p) : proc_(p) { rebuild(); }

void ExpressionBar::rebuild() {
  shoes_.clear();
  labels_.clear();
  if (proc_.organLoading()) return;  // as the stops above

  const auto& model = proc_.organModel();
  // One shoe per enclosure. Continuous controls that no enclosure uses are
  // console animation, not expression, and would only clutter this.
  std::vector<std::pair<Id, juce::String>> shoes;
  for (const auto& [id, enc] : model.enclosures) {
    (void)id;
    if (enc.continuousControlId == 0) continue;
    // A level, not a swell: the organ remembers it from one session to the
    // next, which it never does for a shoe, and draws it on a page of its own
    // where it is set (#137: fifteen audio-group and noise levels pushed
    // Saint-Jean-de-Luz's two swell pedals out of this strip).
    if (const auto c = model.continuousControls.find(enc.continuousControlId);
        c != model.continuousControls.end() && c->second.rememberState &&
        c->second.imageSetInstanceId != 0)
      continue;
    // The shoe the player moves, which may be upstream of the shutters.
    // The part of the name that tells two boxes apart. Nancy calls hers
    // "Enclosure R" and "Enclosure PO", and a column this narrow cut both to
    // "Enclosur..." -- two sliders that looked like one control twice (#53).
    juce::String name(enc.name);
    for (const char* word : {"Enclosure", "enclosure", "Swell box", "Swell"})
      if (name.startsWith(word) && name.length() > juce::String(word).length())
        name = name.substring(juce::String(word).length()).trim();
    shoes.emplace_back(proc_.playerControlFor(enc.continuousControlId),
                       name.isEmpty() ? juce::String(TRANS("Swell")) : name);
  }
  std::sort(shoes.begin(), shoes.end());
  // Two boxes worked by one shoe are one slider.
  shoes.erase(std::unique(shoes.begin(), shoes.end(),
                          [](const auto& a, const auto& b) { return a.first == b.first; }),
              shoes.end());

  for (const auto& [controlId, name] : shoes) {
    auto label = std::make_unique<juce::Label>();
    label->setText(name, juce::dontSendNotification);
    label->setJustificationType(juce::Justification::centred);
    label->setMinimumHorizontalScale(0.6f);
    label->setColour(juce::Label::textColourId, juce::Colours::lightgrey);
    addAndMakeVisible(*label);
    labels_.push_back(std::move(label));

    auto slider = std::make_unique<Shoe>(proc_, controlId);
    slider->setRange(0.0, 127.0, 1.0);
    // The organ's own name for the control, which is the long one: "01.
    // Enclosure Recit expressif".
    {
      const auto& controls = proc_.organModel().continuousControls;
      const auto cit = controls.find(controlId);
      if (cit != controls.end() && !cit->second.name.empty()) {
        juce::String full(juce::CharPointer_UTF8(cit->second.name.c_str()));
        if (full.initialSectionContainingOnly("0123456789").isNotEmpty() && full.contains(". "))
          full = full.fromFirstOccurrenceOf(". ", false, false);
        slider->setTooltip(full);
        labels_.back()->setTooltip(full);
      }
    }
    slider->setValue(proc_.continuousControlValue(controlId), juce::dontSendNotification);
    const Id id = controlId;
    auto* raw = slider.get();
    slider->onValueChange = [this, id, raw] {
      proc_.setContinuousControl(id, static_cast<int>(raw->getValue()));
    };
    addAndMakeVisible(*slider);
    shoes_.push_back(std::move(slider));
  }
  resized();
}

void ExpressionBar::Shoe::mouseDown(const juce::MouseEvent& e) {
  if (!e.mods.isPopupMenu()) {
    juce::Slider::mouseDown(e);
    return;
  }
  // At the pointer, not beside the slider: the strip runs the height of the
  // window, and a menu placed against all of it can open far from the click.
  showControlMidiMenu(proc_, controlId_,
                      {e.getScreenX(), e.getScreenY(), 1, 1}, nullptr);
}

void ExpressionBar::refresh() {
  for (auto& s : shoes_) {
    if (s->isMouseButtonDown()) continue;  // the player has it in hand
    const int v = proc_.continuousControlValue(s->controlId());
    if (static_cast<int>(s->getValue()) != v)
      s->setValue(v, juce::dontSendNotification);
  }
}

void ExpressionBar::resized() {
  if (shoes_.empty()) return;
  auto r = getLocalBounds().reduced(4);
  const int w = juce::jmax(40, r.getWidth() / static_cast<int>(shoes_.size()));
  for (size_t i = 0; i < shoes_.size(); ++i) {
    auto col = r.removeFromLeft(w);
    labels_[i]->setBounds(col.removeFromBottom(18));
    shoes_[i]->setBounds(col);
  }
}

// --------------------------------------------------------------- top bar

namespace {
// Where the lamps change colour. An organ sits loud for long stretches, so
// amber has to mean "loud and fine" rather than "nearly clipping", or it is
// lit the whole time and says nothing.
constexpr int kMeterSegments = 14;
constexpr float kMeterFloorDb = -48.0f;
constexpr int kFirstAmber = 9;
constexpr int kFirstRed = 12;
// The last lamp says one thing: the sound went over full scale. It stays lit
// for two seconds, 20 looks.
constexpr int kOverLamp = kMeterSegments - 1;
constexpr int kOverTicks = 20;
} // namespace

// Ten looks a second: the peak it reads already falls slowly, and a lamp that
// moves repaints the bar it sits in.
LevelMeter::LevelMeter(MasterpieceProcessor& p) : proc_(p) {
  for (int c = 0; c < 2; ++c) oversSeen_[c] = proc_.outputOvers(c);
  setTooltip(TRANS("Output level. The last lamp lights when the sound goes over full scale and is cut, which is heard as a rattle: lower the volume, or turn on the output limiter."));
  startTimerHz(10);
}
LevelMeter::~LevelMeter() { stopTimer(); }

void LevelMeter::timerCallback() { look(); }

void LevelMeter::look() {
  bool changed = false;
  for (int c = 0; c < 2; ++c) {
    const bool was = over(c);
    if (const uint32_t n = proc_.outputOvers(c); n != oversSeen_[c]) {
      oversSeen_[c] = n;
      overTicks_[c] = kOverTicks;
    } else if (overTicks_[c] > 0) {
      --overTicks_[c];
    }
    changed = changed || was != over(c);
    const float db =
        juce::Decibels::gainToDecibels(proc_.outputPeak(c), kMeterFloorDb);
    const int lit = juce::jlimit(
        0, kOverLamp,
        juce::roundToInt((db - kMeterFloorDb) / -kMeterFloorDb * kMeterSegments));
    if (lit != lit_[c]) {
      lit_[c] = lit;
      changed = true;
    }
  }
  // Only when a lamp actually moved: the console behind this is expensive to
  // repaint and a silent organ should cost nothing.
  if (changed) repaint();

  // Dark for two seconds, it looks four times a second; a lamp lit, ten.
  if (lit_[0] > 0 || lit_[1] > 0 || over(0) || over(1)) {
    darkTicks_ = 0;
    if (getTimerInterval() != 100) startTimer(100);
  } else if (getTimerInterval() != 250 && ++darkTicks_ >= 20) {
    startTimer(250);
  }
}

void LevelMeter::paint(juce::Graphics& g) {
  auto r = getLocalBounds().reduced(1);
  const int rowH = r.getHeight() / 2;
  const float segW = r.getWidth() / static_cast<float>(kMeterSegments);

  for (int c = 0; c < 2; ++c) {
    const int y = r.getY() + c * rowH;
    for (int s = 0; s < kMeterSegments; ++s) {
      const bool on = s == kOverLamp ? over(c) : s < lit_[c];
      juce::Colour col = s == kOverLamp     ? juce::Colour(0xffff2020)
                         : s >= kFirstRed   ? juce::Colour(0xffe05555)
                         : s >= kFirstAmber ? juce::Colour(0xffe0b155)
                                            : juce::Colour(0xff5fd07a);
      // Unlit lamps stay visible but dark, so the meter reads as a scale
      // rather than appearing and disappearing.
      g.setColour(on ? col : col.withAlpha(0.33f));
      g.fillRect(juce::Rectangle<float>(r.getX() + s * segW, float(y) + 1.0f,
                                        segW - 1.5f, float(rowH) - 2.0f));
    }
  }
}

TopBar::TopBar(MasterpieceProcessor& p)
    : proc_(p), meter_(p) {
  addAndMakeVisible(meter_);
  addAndMakeVisible(volume_);
  // The readout is given a fixed, modest width. Left to itself it takes a
  // proportion of the slider, which on a narrow bar leaves a track too short
  // to aim at.
  volume_.setTextBoxStyle(juce::Slider::TextBoxRight, false, 58, 20);
  volume_.setRange(-40.0, 24.0, 0.1);
  volume_.setTextValueSuffix(" dB");
  volume_.setSkewFactor(1.0);
  // The desk's fader, a slim grey cap with a light green line, marked every 10 dB
  // and at 0 dB. A double-click puts it back at 0 dB.
  styleFader(volume_, {-30.0, -20.0, -10.0, 0.0, 10.0, 20.0}, 0.0, juce::Colour(0xff9be89b));
  // A small cap with a bevel, as the mixer's faders have, and marks that
  // stand out on the dark bar.
  volume_.getProperties().set("longCap", true);
  volume_.getProperties().set("brightTicks", true);
  volume_.setDoubleClickReturnValue(true, 0.0);
  if (auto* gain = proc_.apvts().getRawParameterValue("masterGain"))
    volume_.setValue(juce::Decibels::gainToDecibels(gain->load(), -40.0f),
                     juce::dontSendNotification);
  volume_.onValueChange = [this] {
    // -40 dB is the bottom of the slider and means silence, not 0.01.
    const auto db = static_cast<float>(volume_.getValue());
    const float g = db <= -40.0f ? 0.0f : juce::Decibels::decibelsToGain(db);
    if (auto* p = proc_.apvts().getParameter("masterGain"))
      p->setValueNotifyingHost(p->convertTo0to1(g));
    // Marks the gain alone as needing a write, flushed on the editor's timer
    // below. Does NOT call proc_.markSettingsDirty(): that flag drives a
    // rewrite of the whole per-organ file from the live engine state, which
    // would also commit whatever was changed in Settings and left there
    // unsaved — turning a knob here would make "Keep changes" a lie. The
    // fader gets its own flag and its own writer that touches only the
    // "gain" line.
    proc_.markMasterGainDirty();
  };

  addAndMakeVisible(status_);
  status_.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
}

namespace {
bool& pairingOpen() {
  static bool open = false;
  return open;
}

// Handed to the pairing window, which calls it once as it closes.
struct PairingClosed final : juce::ModalComponentManager::Callback {
  void modalStateFinished(int) override { pairingOpen() = false; }
};
}  // namespace

bool openPairingOnce(const std::function<bool(juce::ModalComponentManager::Callback*)>& open) {
  if (pairingOpen()) return false;
  pairingOpen() = true;
  // The window owns the callback from here, and deletes it even when it
  // cannot open.
  if (!open(new PairingClosed())) pairingOpen() = false;
  return pairingOpen();
}

bool guardPairingButton(juce::AudioDeviceSelectorComponent& selector) {
  // The selector keeps its button private; it is the one with this tooltip,
  // JUCE's own text, translated the way the selector translates it.
  const juce::String tooltip = juce::translate("Scan for bluetooth MIDI devices");
  for (auto* child : selector.getChildren()) {
    auto* button = dynamic_cast<juce::TextButton*>(child);
    if (button == nullptr || button->getTooltip() != tooltip)
      continue;
    button->onClick = [] { openBluetoothMidiPairing(); };
    return true;
  }
  return false;
}

void openBluetoothMidiPairing() {
  auto open = [](juce::ModalComponentManager::Callback* closed) {
    return juce::BluetoothMidiDevicePairingDialogue::open(closed);
  };
  // The selector's own steps: ask for the permission first where it is not
  // yet given.
  if (juce::RuntimePermissions::isGranted(juce::RuntimePermissions::bluetoothMidi)) {
    openPairingOnce(open);
    return;
  }
  juce::RuntimePermissions::request(juce::RuntimePermissions::bluetoothMidi, [open](bool) {
    if (juce::RuntimePermissions::isGranted(juce::RuntimePermissions::bluetoothMidi))
      openPairingOnce(open);
  });
}

namespace {

// The compressor's transfer curve: input level across, output level up, both
// in dBFS. The straight line is no compression; the curve bends at the
// threshold, and the make-up gain lifts it. A dot marks the level the
// detector hears now, and a bar under it the reduction it makes.
class CompressorCurve final : public juce::Component, public juce::SettableTooltipClient {
public:
  explicit CompressorCurve(OutputCompressor& c) : c_(c) {
    setTooltip(TRANS("Input level across, output level up. The dot is the level "
                     "heard now; the red bar under it is the reduction."));
  }

  static constexpr float kLowDb = -60.0f;
  static constexpr float kHighDb = 6.0f;

  void paint(juce::Graphics& g) override {
    const auto area = getLocalBounds().toFloat().reduced(1.0f);
    g.setColour(tone(juce::Colour(0xff15171c)));
    g.fillRect(area);
    const auto x = [&](float db) {
      return area.getX() + area.getWidth() * (db - kLowDb) / (kHighDb - kLowDb);
    };
    const auto y = [&](float db) {
      return area.getBottom() - area.getHeight() * (std::clamp(db, kLowDb, kHighDb) - kLowDb) / (kHighDb - kLowDb);
    };
    // A line every 12 dB, and 0 dBFS a little brighter.
    for (float db = -48.0f; db <= 0.0f; db += 12.0f) {
      g.setColour(tone(db == 0.0f ? juce::Colour(0xff4a505c) : juce::Colour(0xff2a2e36)));
      g.drawVerticalLine(juce::roundToInt(x(db)), area.getY(), area.getBottom());
      g.drawHorizontalLine(juce::roundToInt(y(db)), area.getX(), area.getRight());
    }
    g.setColour(tone(juce::Colour(0xff3a3f4a)));
    g.drawLine(x(kLowDb), y(kLowDb), x(kHighDb), y(kHighDb), 1.0f);

    const bool on = c_.enabled();
    juce::Path curve;
    for (int i = 0; i <= 132; ++i) {
      const float in = kLowDb + (kHighDb - kLowDb) * static_cast<float>(i) / 132.0f;
      const float px = x(in), py = y(c_.outputDbFor(in));
      if (i == 0) curve.startNewSubPath(px, py);
      else curve.lineTo(px, py);
    }
    g.setColour(tone(on ? juce::Colour(0xff7fb2ff) : juce::Colour(0xff5a606c)));
    g.strokePath(curve, juce::PathStrokeType(2.0f));

    const float level = c_.detectorLevelDb();
    if (on && level > kLowDb) {
      const float in = std::min(level, kHighDb);
      const float out = c_.outputDbFor(in);
      const float straight = in + c_.makeupDb();
      g.setColour(tone(juce::Colour(0xffe05050)));
      g.fillRect(juce::Rectangle<float>(x(in) - 2.0f, y(straight), 4.0f,
                                        std::max(0.0f, y(out) - y(straight))));
      g.setColour(tone(juce::Colours::white));
      g.fillEllipse(x(in) - 4.0f, y(out) - 4.0f, 8.0f, 8.0f);
    }
    g.setColour(tone(juce::Colour(0xff3a3f4a)));
    g.drawRect(area, 1.0f);
  }

private:
  OutputCompressor& c_;
};

}  // namespace

AudioSettingsPanel::AudioSettingsPanel(juce::AudioDeviceManager& devices,
                                       MasterpieceProcessor& p)
    // The audio device only: MIDI inputs, the MIDI output and Bluetooth
    // pairing are on the MIDI tab (#680).
    : proc_(p), devices_(devices), selector_(devices, 0, 0, 1, MasterpieceProcessor::kMaxOutputChannels, false, false, true, false) {
  addAndMakeVisible(selector_);
  addAndMakeVisible(latency_);
  // One button for the engine settings; the driver and buffer stay the player's.
  autoSetup_.setTooltip(TRANS("Measures this computer on a generated organ, silently, and sets the engine settings "
                              "that give the most voices. Your audio settings stay as they are. Close web "
                              "browsers and other heavy programs first."));
  autoSetup_.onClick = [this] {
    if (autoWindow_ == nullptr) autoWindow_ = std::make_unique<BenchCheckWindow>(proc_);
    auto* w = static_cast<BenchCheckWindow*>(autoWindow_.get());
    showFloating(*w, true, juce::Process::isForegroundProcess());
    if (!w->running()) w->start();
  };
  addChildComponent(autoSetup_);
  autoSetup_.setVisible(automaticSetupOffered());
  latency_.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
  latency_.setTooltip(TRANS("The buffer size sets the delay between a key and its sound. How many "
                            "pipes can sound is the polyphony, in Organ settings, Loading."));
  devices_.addChangeListener(this);
  showLatency();
  addAndMakeVisible(keepAwake_);
  addAndMakeVisible(level_);
  const float db = proc_.speakerKeepAlive();
  keepAwake_.setToggleState(db < 0.0f, juce::dontSendNotification);
  keepAwake_.setTooltip(
      TRANS("For a battery speaker that switches itself off after a few seconds of "
            "silence and swallows the first notes while it wakes. Plays a 20 Hz tone "
            "too low and too quiet to hear under the organ, so the line is never "
            "silent."));
  level_.setRange(-80.0, -40.0, 1.0);
  styleFader(level_, fader::evenTicks(-80.0, -40.0), fader::kNoUnity);
  level_.setTextValueSuffix(" dB");
  level_.setValue(db < 0.0f ? db : -60.0, juce::dontSendNotification);
  level_.setTooltip(TRANS("Raise it if the speaker still goes to sleep; lower it if "
                          "you can hear it."));
  level_.setEnabled(keepAwake_.getToggleState());
  keepAwake_.onClick = [this] { apply(); };
  level_.onDragEnd = [this] { apply(); };
  level_.onValueChange = [this] {
    if (!level_.isMouseButtonDown()) apply();
  };

  addAndMakeVisible(startVolumeLabel_);
  startVolumeLabel_.setText(TRANS("Starting volume"), juce::dontSendNotification);
  startVolumeLabel_.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
  addAndMakeVisible(startVolume_);
  // -40 dB is silence, as at the bottom of the top bar's slider.
  startVolume_.setRange(-40.0, 0.0, 1.0);
  styleFader(startVolume_, {-40.0, -30.0, -20.0, -10.0, 0.0}, 0.0, fader::kMaster);
  startVolume_.setTextValueSuffix(" dB");
  startVolume_.setValue(proc_.startVolume(), juce::dontSendNotification);
  startVolume_.setTooltip(TRANS("The master volume each time the program starts, and the most a new organ "
                                "starts at. An organ with a volume of its own loads at that."));
  const auto keepStart = [this] { proc_.setStartVolume(static_cast<float>(startVolume_.getValue())); };
  startVolume_.onDragEnd = keepStart;
  startVolume_.onValueChange = [this, keepStart] {
    if (!startVolume_.isMouseButtonDown()) keepStart();
  };

  // The peak limiter on the output, under the device.
  addAndMakeVisible(limiterOn_);
  limiterOn_.setToggleState(proc_.limiterEnabled(), juce::dontSendNotification);
  limiterOn_.setTooltip(
      TRANS("Holds the output below the ceiling. It works on the signal "
            "after the master fader and adds no delay."));
  limiterOn_.onClick = [this] {
    proc_.setLimiterEnabled(limiterOn_.getToggleState());
    updateLimiterControls();
    showPreset();
  };

  addAndMakeVisible(ceilingLabel_);
  ceilingLabel_.setText(TRANS("Ceiling"), juce::dontSendNotification);
  ceilingLabel_.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
  addAndMakeVisible(ceiling_);
  ceiling_.setRange(-12.0, -0.1, 0.1);
  styleFader(ceiling_, {-12.0, -9.0, -6.0, -3.0, -1.0}, fader::kNoUnity, fader::kMaster);
  ceiling_.setValue(proc_.limiterCeilingDb(), juce::dontSendNotification);
  ceiling_.setTextValueSuffix(" dBFS");
  ceiling_.setTooltip(TRANS("The level the output is held under. A little "
                             "below full scale leaves the converters something "
                             "to work with."));
  ceiling_.onValueChange = [this] {
    // The value reaches the limiter at once, so the player hears it while it
    // moves; the settings file is written when the drag ends.
    proc_.limiter().setCeilingDb(static_cast<float>(ceiling_.getValue()));
    if (!ceiling_.isMouseButtonDown())
      proc_.setLimiterCeilingDb(static_cast<float>(ceiling_.getValue()));
    showPreset();
  };
  ceiling_.onDragEnd = [this] {
    proc_.setLimiterCeilingDb(static_cast<float>(ceiling_.getValue()));
  };

  addAndMakeVisible(releaseLabel_);
  releaseLabel_.setText(TRANS("Release"), juce::dontSendNotification);
  releaseLabel_.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
  addAndMakeVisible(release_);
  release_.setRange(50.0, 1000.0, 10.0);
  styleFader(release_, {50.0, 250.0, 500.0, 750.0, 1000.0}, fader::kNoUnity, fader::kMaster);
  release_.setValue(proc_.limiterReleaseMs(), juce::dontSendNotification);
  release_.setTextValueSuffix(" ms");
  release_.setTooltip(TRANS("How long the gain takes to come back after a "
                             "peak. A short one lets the level come back at "
                             "once, a long one holds it down for longer."));
  release_.onValueChange = [this] {
    proc_.limiter().setReleaseMs(static_cast<float>(release_.getValue()));
    if (!release_.isMouseButtonDown())
      proc_.setLimiterReleaseMs(static_cast<float>(release_.getValue()));
    showPreset();
  };
  release_.onDragEnd = [this] {
    proc_.setLimiterReleaseMs(static_cast<float>(release_.getValue()));
  };
  updateLimiterControls();

  // One menu for the compressor and the limiter together.
  addAndMakeVisible(presetLabel_);
  presetLabel_.setText(TRANS("Output preset"), juce::dontSendNotification);
  presetLabel_.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
  addAndMakeVisible(preset_);
  for (size_t i = 0; i < kOutputDynamicsPresets.size(); ++i)
    preset_.addItem(outputPresetName(i), static_cast<int>(i) + 1);
  preset_.setTextWhenNothingSelected(TRANS("Own settings"));
  preset_.setTooltip(TRANS("Sets the compressor and the limiter together. The "
                           "compressing presets leave the bass out of the level "
                           "the compressor listens to, so the pedal sounds in full."));
  preset_.onChange = [this] {
    const int i = preset_.getSelectedId() - 1;
    if (i < 0) return;
    proc_.applyOutputDynamicsPreset(i);
    showSettings();
  };

  addAndMakeVisible(compressorOn_);
  compressorOn_.setToggleState(proc_.compressorEnabled(), juce::dontSendNotification);
  compressorOn_.setTooltip(
      TRANS("Brings the loud passages towards the quiet ones, and the make-up "
            "gain lifts the whole: small speakers can play louder without a "
            "full organ reaching the limiter. It works after the master fader, "
            "ahead of the limiter."));
  compressorOn_.onClick = [this] {
    proc_.setCompressorEnabled(compressorOn_.getToggleState());
    updateCompressorControls();
    showPreset();
  };
  addAndMakeVisible(reduction_);
  reduction_.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
  reduction_.setJustificationType(juce::Justification::centredRight);
  reduction_.setTooltip(TRANS("How far the compressor holds the level down now, "
                              "before the make-up gain."));

  auto& c = proc_.compressor();
  setUpRow(threshold_, TRANS("Threshold"), -40.0, 0.0, 0.5, c.thresholdDb(), " dBFS",
           TRANS("The level the compression begins at."),
           [this](float v) { proc_.compressor().setThresholdDb(v); });
  setUpRow(ratio_, TRANS("Ratio"), 1.5, 10.0, 0.1, c.ratio(), ":1",
           TRANS("How much a level over the threshold is held down: at 3:1, "
                 "3 dB over comes out 1 dB over."),
           [this](float v) { proc_.compressor().setRatio(v); });
  setUpRow(attack_, TRANS("Attack"), 1.0, 100.0, 1.0, c.attackMs(), " ms",
           TRANS("How long the gain takes to come down. A longer one lets "
                 "the speech of the pipes through."),
           [this](float v) { proc_.compressor().setAttackMs(v); });
  setUpRow(compressorRelease_, TRANS("Release"), 50.0, 1000.0, 10.0, c.releaseMs(), " ms",
           TRANS("How long the gain takes to come back."),
           [this](float v) { proc_.compressor().setReleaseMs(v); });
  setUpRow(makeup_, TRANS("Make-up gain"), 0.0, 18.0, 0.5, c.makeupDb(), " dB",
           TRANS("Lifts the whole output after the compression. The limiter "
                 "still holds the peaks under its ceiling."),
           [this](float v) { proc_.compressor().setMakeupDb(v); });

  addAndMakeVisible(highPassLabel_);
  highPassLabel_.setText(TRANS("Bass left out"), juce::dontSendNotification);
  highPassLabel_.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
  addAndMakeVisible(highPass_);
  for (size_t i = 0; i < OutputCompressor::kHighPassChoices.size(); ++i) {
    const int hz = OutputCompressor::kHighPassChoices[i];
    highPass_.addItem(hz == 0 ? TRANS("None") : TRANS("Below %1 Hz").replace("%1", juce::String(hz)),
                      static_cast<int>(i) + 1);
  }
  highPass_.setTooltip(TRANS("The compressor does not hear the bass below this "
                             "pitch, so a 32' or a full pedal does not turn the "
                             "manuals down. The bass itself sounds in full."));
  highPass_.onChange = [this] {
    const int i = highPass_.getSelectedId() - 1;
    if (i < 0) return;
    proc_.compressor().setDetectorHighPassHz(OutputCompressor::kHighPassChoices[static_cast<size_t>(i)]);
    proc_.compressorSettingsChanged();
    showPreset();
  };

  curve_ = std::make_unique<CompressorCurve>(proc_.compressor());
  addAndMakeVisible(*curve_);

  showSettings();
  startTimerHz(10);
  setSize(500, 510);
}


void AudioSettingsPanel::setUpRow(Row& row, const juce::String& name, double lo, double hi,
                                  double step, double value, const juce::String& suffix,
                                  const juce::String& tip, std::function<void(float)> set) {
  addAndMakeVisible(row.label);
  row.label.setText(name, juce::dontSendNotification);
  row.label.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
  addAndMakeVisible(row.slider);
  row.slider.setRange(lo, hi, step);
  styleFader(row.slider, fader::evenTicks(lo, hi), lo <= 0.0 && hi >= 0.0 ? 0.0 : fader::kNoUnity, fader::kMaster);
  row.slider.setValue(value, juce::dontSendNotification);
  row.slider.setTextValueSuffix(suffix);
  row.slider.setTooltip(tip);
  // As for the limiter: heard at once, written when the drag ends.
  auto* slider = &row.slider;
  row.slider.onValueChange = [this, slider, set] {
    set(static_cast<float>(slider->getValue()));
    if (!slider->isMouseButtonDown()) proc_.compressorSettingsChanged();
    showPreset();
  };
  row.slider.onDragEnd = [this] { proc_.compressorSettingsChanged(); };
}

void AudioSettingsPanel::showSettings() {
  limiterOn_.setToggleState(proc_.limiterEnabled(), juce::dontSendNotification);
  ceiling_.setValue(proc_.limiterCeilingDb(), juce::dontSendNotification);
  release_.setValue(proc_.limiterReleaseMs(), juce::dontSendNotification);
  const auto& c = proc_.compressor();
  compressorOn_.setToggleState(c.enabled(), juce::dontSendNotification);
  threshold_.slider.setValue(c.thresholdDb(), juce::dontSendNotification);
  ratio_.slider.setValue(c.ratio(), juce::dontSendNotification);
  attack_.slider.setValue(c.attackMs(), juce::dontSendNotification);
  compressorRelease_.slider.setValue(c.releaseMs(), juce::dontSendNotification);
  makeup_.slider.setValue(c.makeupDb(), juce::dontSendNotification);
  const auto& hp = OutputCompressor::kHighPassChoices;
  const auto at = std::find(hp.begin(), hp.end(), c.detectorHighPassHz());
  highPass_.setSelectedId(at == hp.end() ? 0 : static_cast<int>(at - hp.begin()) + 1,
                          juce::dontSendNotification);
  updateLimiterControls();
  updateCompressorControls();
  showPreset();
}

void AudioSettingsPanel::showPreset() {
  preset_.setSelectedId(proc_.outputDynamicsPreset() + 1, juce::dontSendNotification);
}

void AudioSettingsPanel::updateCompressorControls() {
  const bool on = compressorOn_.getToggleState();
  for (auto* row : {&threshold_, &ratio_, &attack_, &compressorRelease_, &makeup_})
    row->slider.setEnabled(on);
  highPass_.setEnabled(on);
  reduction_.setVisible(on);
  if (curve_ != nullptr) curve_->repaint();
}

void AudioSettingsPanel::timerCallback() {
  // The curve follows the settings as they move, and the live level.
  if (curve_ != nullptr && curve_->isShowing()) curve_->repaint();
  if (!compressorOn_.getToggleState()) return;
  reduction_.setText(TRANS("Reduction %1 dB")
                         .replace("%1", juce::String(proc_.compressor().gainReductionDb(), 1)),
                     juce::dontSendNotification);
}

AudioSettingsPanel::~AudioSettingsPanel() {
  stopTimer();
  devices_.removeChangeListener(this);
}

void AudioSettingsPanel::changeListenerCallback(juce::ChangeBroadcaster*) {
  showLatency();
  resized();  // another device type can bring more rows
}

void AudioSettingsPanel::showLatency() {
  auto* dev = devices_.getCurrentAudioDevice();
  const double rate = dev != nullptr ? dev->getCurrentSampleRate() : 0.0;
  if (dev == nullptr || rate <= 0.0) {
    latency_.setText({}, juce::dontSendNotification);
    return;
  }
  const int buffer = dev->getCurrentBufferSizeSamples();
  const int output = juce::jmax(0, dev->getOutputLatencyInSamples());
  auto ms = [rate](int samples) { return juce::String(juce::roundToInt(1000.0 * samples / rate)); };
  // The room corrections' filter delay (#1434), every pair's.
  const int correction = proc_.roomCorrectionLatency();
  if (correction > 0) {
    latency_.setText(TRANS("Note delay: %1 ms (buffer %2 ms, output %3 ms, room correction %4 ms)")
                         .replace("%1", ms(buffer + output + correction))
                         .replace("%2", ms(buffer))
                         .replace("%3", ms(output))
                         .replace("%4", ms(correction)),
                     juce::dontSendNotification);
    return;
  }
  latency_.setText(TRANS("Note delay: %1 ms (buffer %2 ms, output %3 ms)")
                       .replace("%1", ms(buffer + output))
                       .replace("%2", ms(buffer))
                       .replace("%3", ms(output)),
                   juce::dontSendNotification);
}

void AudioSettingsPanel::apply() {
  level_.setEnabled(keepAwake_.getToggleState());
  proc_.setSpeakerKeepAlive(keepAwake_.getToggleState()
                                ? static_cast<float>(level_.getValue())
                                : 0.0f);
}

int AudioSettingsPanel::contentHeight() const {
  return selector_.getHeight() + 32 + 40 + 34 + 34 + kCompressorHeight + 10 + 96 + 12;
}

void AudioSettingsPanel::updateLimiterControls() {
  // The two settings belong to the limiter, so they are greyed out while it
  // is off. Their values are kept either way.
  const bool on = limiterOn_.getToggleState();
  ceiling_.setEnabled(on);
  release_.setEnabled(on);
}

void AudioSettingsPanel::resized() {
  auto r = getLocalBounds();

  // The device selector sizes itself to its rows, which differ by device
  // type; the rest of the tab follows straight under it.
  selector_.setBounds(r);
  r.removeFromTop(selector_.getHeight());
  {
    auto row = r.removeFromTop(32).reduced(12, 2);
    autoSetup_.setBounds(row.removeFromRight(160));
    latency_.setBounds(row);
  }
  auto keep = r.removeFromTop(40).reduced(12, 6);
  keepAwake_.setBounds(keep.removeFromLeft(240));
  level_.setBounds(keep);
  const int names = columnFor({&startVolumeLabel_, &presetLabel_, &threshold_.label, &ratio_.label, &attack_.label,
                               &compressorRelease_.label, &makeup_.label, &highPassLabel_, &ceilingLabel_, &releaseLabel_},
                              110, juce::jmax(110, r.getWidth() / 4));
  auto start = r.removeFromTop(34).reduced(12, 4);
  startVolumeLabel_.setBounds(start.removeFromLeft(names));
  start.removeFromLeft(6);
  startVolume_.setBounds(start.removeFromLeft(240));

  // The preset, then the compressor: its switch with the reduction beside
  // it, a row per setting, and the detector's high-pass.
  auto top = r.removeFromTop(34).reduced(12, 4);
  presetLabel_.setBounds(top.removeFromLeft(names));
  top.removeFromLeft(6);
  preset_.setBounds(top.removeFromLeft(240));
  auto comp = r.removeFromTop(kCompressorHeight).reduced(12, 0);
  // The curve to the right of the rows, square, where the window has room.
  {
    auto side = comp.withTrimmedLeft(names + 6 + 240 + 16).withTrimmedTop(6 + 26 + 4);
    const int size = std::min(side.getWidth(), side.getHeight());
    curve_->setVisible(size >= 100);
    curve_->setBounds(side.withSize(size, size));
  }
  comp.removeFromTop(6);
  auto head = comp.removeFromTop(26);
  reduction_.setBounds(head.removeFromRight(150));
  compressorOn_.setBounds(head);
  for (auto* row : {&threshold_, &ratio_, &attack_, &compressorRelease_, &makeup_}) {
    comp.removeFromTop(4);
    auto line = comp.removeFromTop(26);
    row->label.setBounds(line.removeFromLeft(names));
    line.removeFromLeft(6);
    row->slider.setBounds(line.removeFromLeft(240));
  }
  comp.removeFromTop(4);
  auto line = comp.removeFromTop(26);
  highPassLabel_.setBounds(line.removeFromLeft(names));
  line.removeFromLeft(6);
  highPass_.setBounds(line.removeFromLeft(240));
  r.removeFromTop(10);

  // The limiter: the switch, then the ceiling and the release on a row each.
  auto block = r.removeFromTop(96).reduced(12, 0);
  limiterOn_.setBounds(block.removeFromTop(26));
  block.removeFromTop(6);
  auto row = block.removeFromTop(26);
  ceilingLabel_.setBounds(row.removeFromLeft(names));
  row.removeFromLeft(6);
  ceiling_.setBounds(row.removeFromLeft(240));
  row = block.removeFromTop(26);
  releaseLabel_.setBounds(row.removeFromLeft(names));
  row.removeFromLeft(6);
  release_.setBounds(row.removeFromLeft(240));
}

void TopBar::setStatus(const juce::String& text) {
  // Loading an organ restores its own volume, so the slider has to follow the
  // parameter rather than only drive it. Skipped while the player is dragging.
  if (!volume_.isMouseButtonDown())
    if (auto* g = proc_.apvts().getRawParameterValue("masterGain")) {
      const double db = juce::Decibels::gainToDecibels(g->load(), -40.0f);
      if (std::abs(db - volume_.getValue()) > 0.05)
        volume_.setValue(db, juce::dontSendNotification);
    }

  status_.setText(text, juce::dontSendNotification);
  // Cut short on a narrow window; whole on hover (#90).
  status_.setTooltip(text);
}

void TopBar::paint(juce::Graphics& g) {
  if (!meter_.isVisible()) return;
  const float x = static_cast<float>(volume_.getRight() + meter_.getX()) / 2.0f;
  const auto h = static_cast<float>(getHeight());
  g.setColour(tone(juce::Colour(0xff0a0b0d)));
  g.fillRect(x - 1.0f, h * 0.25f, 1.0f, h * 0.5f);
  g.setColour(tone(juce::Colour(0xff4a4e56)));
  g.fillRect(x, h * 0.25f, 1.0f, h * 0.5f);
}

void TopBar::resized() {
  auto r = getLocalBounds().reduced(4);
  r.removeFromLeft(6);
  // The fader stretches with the room the console's buttons leave: from a
  // width a hand can still set a level on (#90: too small to use) up to a
  // generous one. The meter keeps its width until the fader is at its
  // narrowest, then gives way first.
  const int room = r.getWidth();
  // The meter gives way first, from the fader's comfortable width; only then
  // does the fader shrink further, down to its narrowest.
  const int meterW = juce::jlimit(0, 112, room - kFaderComfortWidth - 8);
  const int volumeW = juce::jlimit(kFaderMinWidth, 320, room - meterW - 8);
  volume_.setBounds(r.removeFromLeft(volumeW));
  r.removeFromLeft(8);
  // Beside the fader it answers for: the two are read together.
  meter_.setVisible(meterW >= 40);
  meter_.setBounds(r.removeFromLeft(meterW).reduced(0, 5));
}

// ---------------------------------------------------------------- top band

int textButtonTextWidth(juce::TextButton& b) {
  // 32 is the button's height once placed: the band's 36, less 2 a side.
  return juce::GlyphArrangement::getStringWidthInt(b.getLookAndFeel().getTextButtonFont(b, 32), b.getButtonText());
}

TopBandLayout layoutTopBand(juce::Rectangle<int>& area, const std::array<int, kMenuCount>& menuText, bool mobile,
                            const std::vector<TopBarItem>* asked) {
  TopBandLayout out;
  // Each menu as wide as its own name, in every language: a width fitted to
  // the longest English name left the short ones padded and the band too wide
  // for one row at 1240 pixels. A fingertip wide on a phone or tablet.
  int menuWidths[kMenuCount] = {};
  const auto measureMenus = [&](int widest) {
    const int least = mobile ? 84 : 52;
    int sum = 0;
    for (size_t i = 0; i < menuText.size(); ++i) {
      menuWidths[i] = menuText[i] < 0 ? 0 : juce::jlimit(least, juce::jmax(least, widest), menuText[i] + kMenuPadding);
      sum += menuWidths[i];
    }
    return sum;
  };
  std::vector<TopBarItem> items;
  if (asked != nullptr) items = *asked;
  else
    for (const auto& key : standardTopBar()) items.push_back({key, 0});
  // The volume stretches; every other control keeps its width.
  int fixed = 0, others = 0, volumeAt = -1;
  for (size_t i = 0; i < items.size(); ++i) {
    if (items[i].width <= 0) items[i].width = topBarItemWidth(items[i].key, mobile);
    if (items[i].key == "volume") {
      volumeAt = static_cast<int>(i);
    } else {
      fixed += items[i].width;
      ++others;
    }
  }
  out.items.resize(items.size());

  auto row = area.removeFromTop(kTopBandHeight);
  // Whole names where the row has the room. In a shorter one the long names
  // are held to kMenuMaxWidth.
  const int roomForMenus = row.getWidth() - (volumeAt >= 0 ? TopBar::kMinWidth : 0);
  int spare = roomForMenus - fixed - measureMenus(row.getWidth());
  if (spare < 0) spare = roomForMenus - fixed - measureMenus(kMenuMaxWidth);
  if (spare < 0 && others > 0 && measureMenus(row.getWidth()) > roomForMenus) measureMenus(kMenuMaxWidth);
  for (size_t i = 0; i < menuText.size(); ++i) out.menus[i] = row.removeFromLeft(menuWidths[i]);
  // From a 1024-pixel window up the standard band is one row: functional.ui.
  // top-band-one-row holds every language to it. Narrower, the buttons on
  // the right left the fader too little room (#53): the menus and the
  // fader take a row of their own.
  if (spare < 0 && others > 0) {
    out.stacked = true;
    if (volumeAt >= 0) out.items[static_cast<size_t>(volumeAt)] = row;
    row = area.removeFromTop(kTopBandHeight);
  }
  int spaces = 0;
  for (const auto& item : items) spaces += item.key == kTopBarSpace ? 1 : 0;
  const bool volumeHere = volumeAt >= 0 && !out.stacked;
  int free = row.getWidth() - fixed;
  int volume = 0;
  if (volumeHere) {
    volume = juce::jmax(0, spaces > 0 ? juce::jmin(free, TopBar::kFullWidth) : free);
    free -= volume;
  }
  // More controls than two rows hold: all of them narrower alike.
  const int room = row.getWidth();
  const bool tight = free < 0 && fixed > 0;
  // Under the menus the controls keep to the right, where they are on one row.
  if (out.stacked && spaces == 0 && free > 0) row.removeFromLeft(free);
  int spacesLeft = spaces;
  int taken = 0;
  for (size_t i = 0; i < items.size(); ++i) {
    if (static_cast<int>(i) == volumeAt) {
      if (volumeHere) out.items[i] = row.removeFromLeft(volume);
      continue;
    }
    int w = items[i].width;
    if (tight) {
      // Shared out by where each ends, so the last one reaches the edge.
      const int from = taken * room / fixed;
      taken += w;
      w = taken * room / fixed - from;
    }
    if (items[i].key == kTopBarSpace && free > 0) {
      const int share = free / spacesLeft--;
      free -= share;
      w += share;
    }
    out.items[i] = row.removeFromLeft(w);
  }
  for (size_t i = 0; i < items.size(); ++i) {
    auto at = out.items[i];
    const auto& key = items[i].key;
    if (key == "volume") out.bar = at;
    else if (key == "set") out.setter = at;
    else if (key == "tuning") out.tuning = at;
    else if (key == "save") out.save = at;
    else if (key == "panic") out.panic = at;
    else if (key == "frame") {
      // The sequencer: previous, the frame it is on, next.
      const int stepW = juce::jmin(mobile ? 44 : 30, at.getWidth() / 3);
      out.stepPrev = at.removeFromLeft(stepW);
      out.stepNext = at.removeFromRight(stepW);
      out.stepFrame = at;
    }
  }
  return out;
}

void TuningButton::paintButton(juce::Graphics& g, bool highlighted, bool down) {
  if (step_.isEmpty()) {
    juce::TextButton::paintButton(g, highlighted, down);
    return;
  }
  auto& lf = getLookAndFeel();
  lf.drawButtonBackground(g, *this, findColour(getToggleState() ? buttonOnColourId : buttonColourId), highlighted,
                          down);
  const auto colour = styledColour(*this, getToggleState() ? textColourOnId : textColourOffId)
                          .withMultipliedAlpha(isEnabled() ? 1.0f : 0.5f);
  g.setColour(colour);
  // The name keeps the button's font, a little smaller to leave the step a
  // line of its own below it.
  auto area = getLocalBounds().reduced(4, 1);
  const auto stepArea = area.removeFromBottom(juce::jmax(9, area.getHeight() * 3 / 10));
  g.setFont(lf.getTextButtonFont(*this, area.getHeight()).withHeight(juce::jmin(14.0f, area.getHeight() * 0.75f)));
  g.drawFittedText(getButtonText(), area, juce::Justification::centredBottom, 1);
  g.setColour(colour.withMultipliedAlpha(0.8f));
  g.setFont(juce::Font(juce::FontOptions(juce::jmin(11.0f, stepArea.getHeight() * 1.0f))));
  g.drawFittedText(step_, stepArea, juce::Justification::centredTop, 1);
}

// ---------------------------------------------------------------- editor

// The organ file dialog. Its own method rather than a lambda in the member
// list, because the first-run wizard needs the same door.
#if JUCE_IOS
void MasterpieceEditor::askForFolderOf(const juce::File& package, bool graphicsOnly, bool settingsFirst) {
  juce::Component::SafePointer<MasterpieceEditor> self(this);
  juce::AlertWindow::showOkCancelBox(
      juce::MessageBoxIconType::QuestionIcon, TRANS("The rest of %1").replace("%1", package.getFileName()),
      TRANS("%1 is one part of a set of several files. Choose the folder that holds "
            "all of them, and Masterpiece reads the set from there.")
          .replace("%1", package.getFileName()),
      TRANS("Choose the folder"), TRANS("Cancel"), nullptr,
      juce::ModalCallbackFunction::create([self, package, graphicsOnly, settingsFirst](int ok) {
        if (self == nullptr || ok == 0) return;
        self->chooser_ = std::make_unique<juce::FileChooser>(TRANS("Choose the folder that holds the set"),
                                                             package.getParentDirectory());
        self->chooser_->launchAsync(
            juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
            [self, package, graphicsOnly, settingsFirst](const juce::FileChooser& fc) {
              if (self == nullptr) return;
              const auto picked = fc.getURLResult();
              if (picked.isEmpty()) return;
              const auto folder = holdPickedAccess(picked);
              // The package by the same name in the folder now lent, which is
              // the one picked when the folder is the one that holds it.
              const auto inFolder = folder.getChildFile(package.getFileName());
              const auto target = inFolder.existsAsFile() ? inFolder : package;
              juce::MessageManager::callAsync([self, target, graphicsOnly, settingsFirst] {
                if (self != nullptr) self->loadOrgan(target, graphicsOnly, settingsFirst);
              });
            });
      }));
}
#endif

void MasterpieceEditor::showOpenMenu() {
  // The favourites in a window of their own, searched, ordered and named by
  // the player, with the file dialog one button away (#250, #276). With no
  // favourite yet it goes straight to the dialog.
  juce::Component::SafePointer<MasterpieceEditor> safe(this);
  OpenPanel::show(
      proc_,
      [safe](const juce::File& f) {
        if (safe != nullptr) safe->loadOrgan(f);
      },
      [safe] {
        if (safe != nullptr) safe->chooseAndLoadOrgan();
      },
      onBeforeFirstLoad ? std::function<void(const juce::File&)>([safe](const juce::File& f) {
        if (safe != nullptr) safe->loadOrgan(f, false, true);
      })
                        : std::function<void(const juce::File&)>());
}

void MasterpieceEditor::chooseAndLoadOrgan(const juce::File& startIn) {
  // The extension pattern names the format because that IS the file name on
  // disk; the prompt does not, because the player is choosing an organ.
  // On a phone or tablet an organ comes as one package: a RAR or a .orgue.
  // A loose installation is thousands of files, which is slow to bring onto
  // the device and slow to read there through the system's document layer.
  // Where the last organ was chosen from, unless the caller names a folder:
  // the next organ is usually beside the last one (#251).
  const juce::File start = startIn != juce::File() ? startIn : proc_.openFolder();
  chooser_ = std::make_unique<juce::FileChooser>(
      kMobile ? TRANS("Choose an organ package") : TRANS("Choose an organ definition file"), start,
      kMobile ? "*.rar;*.orgue"
              : "*.Organ_Hauptwerk_xml;*.CustomOrgan_Hauptwerk_xml;*.Organ.Hauptwerk.xml;"
                "*.CustomOrgan.Hauptwerk.xml;*.organ;*.disposition;*.rar;*.CompPkg_Hauptwerk_rar;*.orgue");
  auto flags = juce::FileBrowserComponent::openMode |
               juce::FileBrowserComponent::canSelectFiles;
 #if JUCE_MAC
  // Allow tagged folders to be selected in the native panel's search results.
  // A folder is a navigation destination, never an organ definition.
  flags |= juce::FileBrowserComponent::canSelectDirectories;
 #endif
  chooser_->launchAsync(flags,
                        [this](const juce::FileChooser& fc) {
                         #if JUCE_IOS
                          // Lent by the Files app: held and read where it is.
                          const auto picked = fc.getURLResult();
                          if (picked.isEmpty()) return;
                          const auto f = holdPickedAccess(picked);
                          if (!f.existsAsFile()) {
                            showWithLog(TRANS("Could not open the organ"),
                                        TRANS("The Files app did not lend this document to Masterpiece."));
                            return;
                          }
                         #else
                          const auto f = fc.getResult();
                         #endif
                         #if JUCE_MAC
                          if (f.isDirectory()) {
                            // Replacing chooser_ must wait until its callback returns.
                            juce::MessageManager::callAsync(
                                [safe = juce::Component::SafePointer<MasterpieceEditor>(this), f] {
                                  if (safe != nullptr) safe->chooseAndLoadOrgan(f);
                                });
                            return;
                          }
                         #endif
                          // Some Android pickers hand back a plain path in the
                          // shared storage, which the system shows but will not
                          // let the app read (Android 13 and later, #966): such a
                          // file goes the document's way, below, like any other.
                          const bool readable = f.existsAsFile()
                                               #if JUCE_ANDROID
                                                && juce::FileInputStream(f).openedOk()
                                               #endif
                                                ;
                          if (readable) {
                            if (!isMobilePackage(f.getFileName())) return;
                           #if !JUCE_IOS && !JUCE_ANDROID
                            proc_.setOpenFolder(f.getParentDirectory());
                           #endif
                            loadOrgan(f);
                            return;
                          }
                         #if JUCE_ANDROID
                          // A document from Android's picker, not a path:
                          // copied into the app's storage, then opened.
                          const auto url = fc.getURLResult();
                          if (url.isEmpty()) return;
                          importDocument(url, [safe = juce::Component::SafePointer<MasterpieceEditor>(this)](
                                                  juce::File copy) {
                            if (safe != nullptr && copy.existsAsFile()) safe->loadOrgan(copy);
                          });
                         #endif
                        });
}

// The six menus for the menu bar: each built as it opens, so its ticks are
// current, and its choice acted on as under the button.
// The menu bar drawn in the font of the buttons it stands for, each name in
// the width the band gave it: its own font left Window and Help cut off, and
// widths of its own cut the last menu in German, Czech, Italian and Dutch.
class MenuBarLook final : public FollowingLook {
public:
  explicit MenuBarLook(juce::TextButton& like) : like_(like) {}
  void setWidths(const std::array<juce::Rectangle<int>, kMenuCount>& cells) {
    for (size_t i = 0; i < cells.size(); ++i) widths_[i] = cells[i].getWidth();
  }
  juce::Font getMenuBarFont(juce::MenuBarComponent&, int, const juce::String&) override {
    return like_.getLookAndFeel().getTextButtonFont(like_, 32);
  }
  int getMenuBarItemWidth(juce::MenuBarComponent&, int index, const juce::String&) override {
    return juce::isPositiveAndBelow(index, static_cast<int>(kMenuCount)) ? widths_[static_cast<size_t>(index)] : 0;
  }

private:
  juce::TextButton& like_;
  std::array<int, kMenuCount> widths_{};
};

class MasterpieceEditor::TopMenus final : public juce::MenuBarModel {
public:
  explicit TopMenus(MasterpieceEditor& e) : editor_(e) {}
  juce::StringArray getMenuBarNames() override {
    return {TRANS("File"), TRANS("Organ"), TRANS("View"), TRANS("Settings"), TRANS("Window"), TRANS("Help")};
  }
  juce::PopupMenu getMenuForIndex(int index, const juce::String&) override {
    if (index < 0 || index >= static_cast<int>(kMenuCount)) return {};
    auto choice = editor_.topMenu(static_cast<size_t>(index));
    acts_[static_cast<size_t>(index)] = std::move(choice.act);
    return choice.menu;
  }
  void menuItemSelected(int id, int index) override {
    if (index >= 0 && index < static_cast<int>(kMenuCount) && acts_[static_cast<size_t>(index)])
      acts_[static_cast<size_t>(index)](id);
  }

private:
  MasterpieceEditor& editor_;
  std::array<std::function<void(int)>, kMenuCount> acts_;
};

KeyStrip::KeyStrip(MasterpieceProcessor& p)
    : juce::MidiKeyboardComponent(p.keyboardState(), juce::MidiKeyboardComponent::horizontalKeyboard), proc_(p) {}

void KeyStrip::play(Id keyboard) {
  const int channel = proc_.clickChannelForKeyboard(keyboard);
  const Id itself = channel > 0 ? 0 : keyboard;
  if (itself != itself_) {
    for (const auto& [finger, note] : pressed_) proc_.pressKeyDirect(itself_, note, false);
    pressed_.clear();
    itself_ = itself;
  }
  if (channel > 0) setMidiChannel(channel);
}

bool KeyStrip::pressItself(int note, int finger) {
  if (itself_ == 0) return false;
  const auto held = pressed_.find(finger);
  if (held != pressed_.end() && held->second == note) return true;
  if (held != pressed_.end()) proc_.pressKeyDirect(itself_, held->second, false);
  pressed_[finger] = note;
  proc_.pressKeyDirect(itself_, note, true);
  return true;
}

bool KeyStrip::mouseDownOnKey(int note, const juce::MouseEvent& e) { return !pressItself(note, e.source.getIndex()); }

bool KeyStrip::mouseDraggedToKey(int note, const juce::MouseEvent& e) { return !pressItself(note, e.source.getIndex()); }

void KeyStrip::mouseUp(const juce::MouseEvent& e) {
  juce::MidiKeyboardComponent::mouseUp(e);
  const auto held = pressed_.find(e.source.getIndex());
  if (held == pressed_.end()) return;
  proc_.pressKeyDirect(itself_, held->second, false);
  pressed_.erase(held);
}

// The letters play on a channel: with none they are the window's shortcuts.
bool KeyStrip::keyPressed(const juce::KeyPress& key) {
  return itself_ == 0 && juce::MidiKeyboardComponent::keyPressed(key);
}

bool KeyStrip::keyStateChanged(bool isKeyDown) {
  return itself_ == 0 && juce::MidiKeyboardComponent::keyStateChanged(isKeyDown);
}

MasterpieceEditor::MasterpieceEditor(MasterpieceProcessor& p)
    : juce::AudioProcessorEditor(p),
      proc_(p),
      openedInLoad_(p.organLoading()),
      top_(p),
      console_(p),
      jamb_(p),
      playerBar_(p),
      topBarExtras_(p, *this),
      expression_(p),
      keyboard_(p) {
  showingSwell_ = p.showExpressionPedals();
  // The sliders' track colour comes with the style (Styles.cpp, #486). The
  // app sets the style at startup; a plugin, with its first window.
  if (!juce::JUCEApplicationBase::isStandaloneApp())
    applyStyle(StyleParts::fromString(p.styleSetting()), p.textFontSetting());
  // Dialogs open in the middle of this window.
  setDialogCentre(this);
  setRememberWindowPlaces(proc_.rememberWindowPlaces());
  console_.setTouchInput(proc_.touchScreen() || touchInput());
  setMainTouch(proc_.touchScreen());
  juce::Desktop::getInstance().addGlobalMouseListener(&wheelFocus_);

  // The licence question, asked from the loading thread before a sample is
  // read (#164). The box belongs to the message thread, so it is shown there
  // and the load waits for the answer. A window gone, or a question never
  // answered because the program is closing, is a no. So is a load cancelled
  // while it waits: the program closing waits for the load in turn. A
  // plugin's window can go in the middle of it: nothing here reads it then.
  const juce::Component::SafePointer<MasterpieceEditor> me(this);
  const auto* const progress = &proc_.loadProgress();
  proc_.licenceAsker = [self = me, progress](const std::string& organ, const std::string& who) {
    auto answer = std::make_shared<std::promise<bool>>();
    auto future = answer->get_future();
    juce::MessageManager::callAsync([self, answer, organ, who] {
      if (self == nullptr) {
        answer->set_value(false);
        return;
      }
      self->askLicenceQuestion(juce::String(organ), juce::String(who),
                               [answer](bool yes) { answer->set_value(yes); });
    });
    while (future.wait_for(std::chrono::milliseconds(50)) != std::future_status::ready)
      if (progress->isCancelled()) return false;
    try {
      return future.get();
    } catch (const std::future_error&) {
      return false;
    }
  };
  // Part of the set encrypted (#1775), asked the same way. Unanswered, the
  // box loads the rest after its countdown, as loads did before it asked.
  proc_.encryptedAsker = [self = me, progress](const std::string& organ, int encrypted, int wanted,
                                               const std::vector<std::string>& ranks) {
    auto answer = std::make_shared<std::promise<bool>>();
    auto future = answer->get_future();
    juce::StringArray names;
    for (const auto& r : ranks) names.add(juce::String::fromUTF8(r.c_str()));
    juce::MessageManager::callAsync([self, answer, organ, encrypted, wanted, names] {
      if (self == nullptr) {
        answer->set_value(true);
        return;
      }
      self->askEncryptedQuestion(juce::String::fromUTF8(organ.c_str()), encrypted, wanted, names,
                                 [answer](bool yes) { answer->set_value(yes); });
    });
    while (future.wait_for(std::chrono::milliseconds(50)) != std::future_status::ready)
      if (progress->isCancelled()) return false;
    try {
      return future.get();
    } catch (const std::future_error&) {
      return false;
    }
  };
  // The package question, asked the same way: a composite plays a package
  // that was not found beside it, and the player may point to it.
  proc_.packageAsker = [self = me, progress](const std::string& package, const std::string& name,
                                             const std::string& start) -> std::string {
    auto answer = std::make_shared<std::promise<std::string>>();
    auto future = answer->get_future();
    juce::MessageManager::callAsync([self, answer, package, name, start] {
      if (self == nullptr) {
        answer->set_value({});
        return;
      }
      self->askForPackage(juce::String(package), juce::String::fromUTF8(name.c_str()),
                          juce::File(juce::String::fromUTF8(start.c_str())),
                          [answer](const juce::String& path) { answer->set_value(path.toStdString()); });
    });
    while (future.wait_for(std::chrono::milliseconds(50)) != std::future_status::ready)
      if (progress->isCancelled()) return {};
    try {
      return future.get();
    } catch (const std::future_error&) {
      return {};
    }
  };
  addAndMakeVisible(top_);
  addChildComponent(learnToast_);
  shownLearned_ = proc_.learnedCount();
  // A learn onto a message that already works another control asks (#1654).
  proc_.setAskOnLearnConflict(true);
  // A thin line along the bottom, the whole width of the window, instead of
  // whatever the top bar's buttons left of it.
  auto& statusLine = top_.statusLabel();
  addAndMakeVisible(statusLine);
  resetCounters_.setButtonText(TRANS("Reset"));
  resetCounters_.setTooltip(TRANS("Clear the highest voice count and the late blocks"));
  resetCounters_.onClick = [this] { proc_.resetCounters(); };
  addAndMakeVisible(resetCounters_);
  // Beside the progress of an organ played while it loads.
  addChildComponent(cancelFill_);
  cancelFill_.setButtonText(TRANS("Cancel loading"));
  cancelFill_.setTooltip(TRANS("Stops the load. The pipes not loaded stay silent."));
  cancelFill_.onClick = [this] {
    proc_.stopLoadingSamples();
    status_ += "  -  " + TRANS("INCOMPLETE (load cancelled)");
    cancelFill_.setVisible(false);
    resized();
  };
  // A newer version, said at the right of that line for 30 s (UpdateCheck).
  addChildComponent(updateNotice_);
  addChildComponent(startScreen_);
  startScreen_.onLoad = [this](const juce::File& f) { loadOrgan(f); };
  startScreen_.onSettings = [this](const juce::File& f) {
    if (onBeforeFirstLoad) loadOrgan(f, false, true);
    else if (onOrganSettings) onOrganSettings();
  };
  startScreen_.onOpen = [this] { showOpenMenu(); };
  updateNotice_.onShownOrHidden = [this] { resized(); };
  updateNotice_.isLoading = [this] { return loading_; };
  statusLine.setFont(juce::Font(juce::FontOptions(13.0f)));
  statusLine.setColour(juce::Label::backgroundColourId, juce::Colour(0xff15171c));
  statusLine.setBorderSize(juce::BorderSize<int>(0, 8, 0, 8));

  // The organ's own console when the set ships artwork; the plain jamb
  // otherwise, and on demand. A set without artwork must still be playable.
  addAndMakeVisible(consoleView_);
  consoleHolder_.addAndMakeVisible(console_);
  consoleView_.setViewedComponent(&consoleHolder_, false);
  addAndMakeVisible(pageTabs_);
  pageTabs_.addChangeListener(this);
  pageTabs_.onPopup = [this](int tab) {
    const int pageTabs = static_cast<int>(pageTabPages_.size());
    if (tab >= pageTabs) {
      // A panel's tab: its name.
      const int at = tab - pageTabs;
      if (at < 0 || at >= static_cast<int>(panelTabs_.size())) return;
      const int panel = panelTabs_[static_cast<size_t>(at)];
      juce::PopupMenu menu;
      // As on a page's tab, above what changes the panel itself (#1857).
      if (!kMobile) menu.addItem(3, TRANS("Detach"));
      menu.addItem(4, TRANS("Hide this tab"));
      menu.addSeparator();
      menu.addItem(1, TRANS("Rename %1...").replace("%1", panels_[static_cast<size_t>(panel)]->title()));
      menu.addItem(2, TRANS("Delete %1").replace("%1", panels_[static_cast<size_t>(panel)]->title()));
      showMenu(menu, juce::PopupMenu::Options(), [this, panel](int choice) {
        if (choice == 1 && panel < static_cast<int>(panels_.size()))
          panels_[static_cast<size_t>(panel)]->askForTitle();
        else if (choice == 2) deletePanel(panel);
        else if (choice == 3) setPanelDetached(panel, true);
        else if (choice == 4) setPanelTabHidden(panel, true);
      });
      return;
    }
    if (tab < 0) return;
    const int page = pageTabPages_[static_cast<size_t>(tab)];
    juce::PopupMenu menu;
    if (pagesCanFloat()) {
      const bool open = pageWindowFor(page) != nullptr;
      // Detach, as the panel's own button says for the same thing.
      menu.addItem(1, open ? TRANS("Bring window to the front") : TRANS("Detach"));
      // A set can draw its pages again for another screen shape -- Buckeburg's
      // jambs in portrait -- and a window of its own can show that one while
      // the main window keeps its layout.
      if (!open && console_.layoutCount() > 1)
        for (int l = 0; l < console_.layoutCount(); ++l)
          menu.addItem(10 + l, TRANS("Detach, %1").replace("%1", layoutName(l)));
      if (open) menu.addItem(2, TRANS("Close window"));
    }
    // A page the player never uses off the strip; the View menu brings it
    // back (#1293). The last page keeps its tab.
    if (pageTabs > 1) menu.addItem(3, TRANS("Hide this tab"));
    if (menu.getNumItems() == 0) return;
    showMenu(menu, juce::PopupMenu::Options(), [this, page](int choice) {
      if (choice == 1) openPageWindow(page);
      if (choice == 2) closePageWindow(pageWindowFor(page));
      if (choice == 3) hidePageTab(page);
      if (choice >= 10) openPageWindow(page, {}, choice - 10);
    });
  };
  for (auto* b : {&fileMenu_, &organMenu_, &viewMenu_, &settingsButton_, &windowMenu_, &helpMenu_}) {
    addAndMakeVisible(*b);
    b->setTriggeredOnMouseDown(true);
  }
  fileMenu_.onClick = [this] { showTopMenu(0); };
  organMenu_.onClick = [this] { showTopMenu(1); };
  viewMenu_.onClick = [this] { showTopMenu(2); };
  settingsButton_.onClick = [this] { showTopMenu(3); };
  windowMenu_.onClick = [this] { showTopMenu(4); };
  helpMenu_.onClick = [this] { showTopMenu(5); };
  // A computer has a menu bar (#1397): the Mac's own at the top of the
  // screen for the application, one along the window elsewhere and in a
  // plug-in. A phone or tablet keeps the buttons, sized for a finger.
  if (!kMobile) {
    menuModel_ = std::make_unique<TopMenus>(*this);
#if JUCE_MAC
    if (juce::JUCEApplicationBase::isStandaloneApp()) {
      juce::MenuBarModel::setMacMainMenu(menuModel_.get());
      macMenuBar_ = true;
    }
#endif
    if (!macMenuBar_) {
      menuLook_ = std::make_unique<MenuBarLook>(fileMenu_);
      menuBar_ = std::make_unique<juce::MenuBarComponent>(menuModel_.get());
      menuBar_->setLookAndFeel(menuLook_.get());
      addAndMakeVisible(*menuBar_);
    }
    for (auto* b : {&fileMenu_, &organMenu_, &viewMenu_, &settingsButton_, &windowMenu_, &helpMenu_})
      b->setVisible(false);
  }
  addChildComponent(fullScreenBack_);
  addChildComponent(exitFullScreen_);
  exitFullScreen_.setTooltip(TRANS("Or press Escape or F11"));
  exitFullScreen_.onClick = [this] { setFullScreen(false); };
  fullScreenWatch_.tick = [this] { watchFullScreenMouse(); };

  // The sequencer. Held with "Set", stepping CAPTURES the frame it lands on,
  // which is how a registration is built for a piece.
  addChildComponent(manual_);
  // The item is a keyboard; the channel it plays on is looked up, so the two
  // cannot drift apart.
  manual_.onChange = [this] { keyboard_.play(static_cast<Id>(manual_.getSelectedId())); };

  addAndMakeVisible(setter_);
  setter_.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xffb0402c));
  setter_.onClick = [this] {
    if (proc_.captureMode()) {
      proc_.setCaptureMode(false);
      top_.setStatus(TRANS("Set is off: pistons recall again"));
      return;
    }
    if (combinationsHeld(proc_)) return;
    const auto where = proc_.storeTargetName();
    if (!proc_.storeIntoTarget()) {
      top_.setStatus(TRANS("Choose a piston or a step first; then Set stores what is drawn into it"));
      return;
    }
    proc_.saveCombinationsIfDirty();
    top_.setStatus(TRANS("Stored in %1").replace("%1", juce::String(where)));
  };

  addChildComponent(playerBar_);
  const auto showBar = [this](bool on) {
    proc_.setShowPlayerBar(on);
    resized();
  };
  playerBar_.onClose = [showBar] { showBar(false); };
  addChildComponent(openPlayerBar_);
  openPlayerBar_.setTitle(TRANS("Open the player bar"));
  openPlayerBar_.setTooltip(TRANS("Open the player bar"));
  openPlayerBar_.onClick = [showBar] { showBar(true); };
  playerBar_.onStatus = [this](const juce::String& line) { top_.setStatus(line); };
  topBarExtras_.onStatus = [this](const juce::String& line) { top_.setStatus(line); };
  topBarExtras_.onLocked = [this] { endSetup(); };
  topBarExtras_.onMinimise = [this] {
    if (onMinimise) onMinimise();
  };
  topBarExtras_.onFullScreenPressed = [this] { setFullScreen(!fullScreen_); };
  topBarExtras_.onMetronomeWindow = [this] { showMetronome(true); };
  topBarExtras_.onStatistics = [this] { toggleStatistics(); };

  addAndMakeVisible(stepPrev_);
  stepPrev_.onClick = [this] { proc_.stepperPrev(); };
  addAndMakeVisible(stepNext_);
  stepNext_.onClick = [this] { proc_.stepperNext(); };
  addAndMakeVisible(stepFrame_);
  stepFrame_.setJustificationType(juce::Justification::centred);
  stepFrame_.setColour(juce::Label::textColourId, juce::Colour(0xffb9c2d0));
  stepFrame_.setTooltip(TRANS("The sequencer's frame, out of the frames that hold a registration. "
                              "Click to go to a frame by its number"));
  stepFrame_.setMouseCursor(juce::MouseCursor::PointingHandCursor);
  stepFrame_.onClick = [this] { askForFrame(proc_); };
  stepFrame_.onRightClick = [this] { showFrameMenu(proc_, stepFrame_); };

  addAndMakeVisible(panicButton_);
  panicButton_.onClick = [this] {
    proc_.releaseAllKeys();
    if (onPanic) onPanic();
  };
  // Panic from a piston (#1776): what it is mapped to, Learn, Clear and the
  // MIDI window, as a piston's own menu has. A right-click used to press it.
  panicButton_.onRightClick = [this] {
    if (settingsHeld(proc_)) return;
    const auto& map = std::as_const(proc_).midiMap();
    // A right-click while a learn is armed backs out of it.
    if (map.learning()) {
      proc_.cancelLearn();
      return;
    }
    juce::PopupMenu menu;
    const auto existing = map.bindingsFor(MidiTargetKind::Panic, 0);
    const auto sendsAndKeys = MidiEventDialog::sendAndKeyLines(map, MidiTargetKind::Panic, 0);
    const bool mapped = !existing.empty() || !sendsAndKeys.isEmpty();
    if (!mapped) menu.addSectionHeader(TRANS("Not mapped"));
    for (const MidiBinding* binding : existing) menu.addSectionHeader(MidiEventDialog::describeBinding(*binding));
    for (const auto& line : sendsAndKeys) menu.addSectionHeader(line);
    menu.addSeparator();
    menu.addItem(1, TRANS("Learn"));
    menu.addSeparator();
    menu.addItem(2, TRANS("MIDI window..."));
    menu.addItem(3, TRANS("Clear mapping"), mapped);
    juce::Component::SafePointer<MasterpieceEditor> self(this);
    showMenu(menu, juce::PopupMenu::Options().withTargetComponent(&panicButton_), [self](int choice) {
      if (self == nullptr) return;
      if (choice == 1) self->proc_.beginLearn(MidiTargetKind::Panic, 0, false);
      else if (choice == 2) MidiEventDialog::show(self->proc_, MidiTargetKind::Panic, 0, TRANS("Panic"));
      else if (choice == 3) self->proc_.clearObjectMapping(MidiTargetKind::Panic, 0);
    });
  };
  addAndMakeVisible(saveStateButton_);
  saveStateButton_.onClick = [this] {
    if (settingsHeld(proc_)) return;
    top_.setStatus(proc_.saveEverything() ? TRANS("All settings saved") : TRANS("Could not save"));
  };

  makeCombinations();

  addAndMakeVisible(tuningButton_);
  tuningButton_.setTooltip(TRANS("Temperament, pitch and transposer for this organ"));
  tuningButton_.onClick = [this] {
    // Opened from the Organ menu while the bar does not hold the button: by
    // the menu itself.
    const auto& from = tuningButton_.getBounds().isEmpty() ? organMenu_ : static_cast<juce::Button&>(tuningButton_);
    popUp(std::make_unique<TuningPanel>(proc_), from.getScreenBounds(), &proc_);
  };


  // The stop list's place on the toolbar is Panels' (#276): a panel shows
  // the same stops, arranged and named as the player likes. The plain list
  // stays as what an organ with no console artwork shows.

  addAndMakeVisible(jambView_);
  jambView_.setViewedComponent(&jamb_, false);

  // Scrollbars, made to stop shouting.
  //
  // JUCE's default thumb is a bright blue bar the full height of the window.
  // Next to an organ console that reads as a control -- a fader down the side
  // of the instrument -- rather than as a scrollbar, and it is the first thing
  // the eye goes to in a window whose subject is the artwork.
  //
  // The console never needs one at all: the artwork is scaled to fit, so it
  // cannot overflow. The stop list genuinely scrolls, and keeps a slim, dark
  // vertical one; its content is sized to the viewport width, so the
  // horizontal bar only ever appeared as a stub.
  consoleView_.setScrollBarsShown(false, false);
  jambView_.setScrollBarsShown(true, false);
  jambView_.setScrollBarThickness(CalloutGrip::kScrollBar);
  for (auto* bar : {&jambView_.getVerticalScrollBar(),
                    &jambView_.getHorizontalScrollBar()}) {
    bar->setColour(juce::ScrollBar::thumbColourId, juce::Colour(0xff4c5464));
    bar->setColour(juce::ScrollBar::trackColourId, juce::Colour(0xff20232a));
    bar->setColour(juce::ScrollBar::backgroundColourId, juce::Colour(0xff20232a));
  }
  addChildComponent(expression_);  // shown by the Swell toggle
  addAndMakeVisible(keyboard_);
  keyboard_.setAvailableRange(24, 108);
  keyboard_.setOctaveForMiddleC(4);

  setSize(1280, 760);
  setResizable(true, true);
  top_.setStatus(TRANS("No organ loaded."));
  // The controller profiles a learn from a pad looks in (#1652).
  proc_.setDeviceProfiles(ControllersPanel::loadProfiles());
  startTimerHz(4);
}

void MasterpieceEditor::WheelFocus::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails&) {
  auto* slider = dynamic_cast<juce::Slider*>(e.eventComponent);
  // The value box under the pointer is the slider's own child.
  if (slider == nullptr && e.eventComponent != nullptr)
    slider = dynamic_cast<juce::Slider*>(e.eventComponent->getParentComponent());
  if (slider == nullptr || !slider->isEnabled() || !slider->isShowing() || slider->hasKeyboardFocus(true)) return;
  slider->setWantsKeyboardFocus(true);
  slider->grabKeyboardFocus();
}

MasterpieceEditor::~MasterpieceEditor() {
  // A panel open over this window writes to it as it closes.
  closeCallOutsOf(&proc_);
  if (perfCheckWindow_ != nullptr) static_cast<PerformanceCheckWindow&>(*perfCheckWindow_).stop();
  // What was set, learned or moved in the last moment, which the timer has
  // not written yet.
  if (!proc_.organLoading()) proc_.saveEverythingPending();
  proc_.saveGlobalIfDirty();
  proc_.setAskOnLearnConflict(false);
  proc_.resolveLearnConflict(MasterpieceProcessor::LearnChoice::Cancel);
#if JUCE_MAC
  if (macMenuBar_) juce::MenuBarModel::setMacMainMenu(nullptr);
#endif
  menuBar_.reset();
  juce::Desktop::getInstance().removeGlobalMouseListener(&wheelFocus_);
  stopTimer();
  if (dialogCentre() == this) setDialogCentre(nullptr);
  proc_.licenceAsker = nullptr;
  proc_.encryptedAsker = nullptr;
  proc_.packageAsker = nullptr;
  if (keyWindow_ != nullptr) keyWindow_->removeKeyListener(this);
  if (combinations_ != nullptr) combinations_->removeKeyListener(this);
  if (loading_) {
    // In the middle of a load, which goes on when this is a plugin's window.
    // The pages' windows were put away for it, and their places written: the
    // organ coming in has its own. The loading window goes with this one.
    loading_ = false;
    delete loadWindow_.getComponent();
  } else {
    // Where the page windows are, for the next time; then they go, before the
    // console they share a processor with. The panels' windows too: one moved
    // a moment before quitting has not written its place yet.
    rememberPageWindows();
    for (size_t i = 0; i < panelWindows_.size(); ++i)
      if (panelWindows_[i] != nullptr) savePanelPlace(static_cast<int>(i));
  }
  pageWindows_.clear();
  if (proc_.organLoading()) return;
  proc_.saveSettingsIfDirty();
  // A level moved in the last second before quitting.
  proc_.saveRememberedStateIfPending();
}

void MasterpieceEditor::parentHierarchyChanged() {
  auto* top = getTopLevelComponent();
  if (top == keyWindow_.getComponent()) return;
  if (keyWindow_ != nullptr) keyWindow_->removeKeyListener(this);
  keyWindow_ = top;
  if (top != nullptr && top != this) top->addKeyListener(this);
  else if (top == this) addKeyListener(this);
}

bool MasterpieceEditor::keyPressed(const juce::KeyPress& key, juce::Component*) {
  // F11 goes in and out of full screen, and Escape out of it.
  if (onFullScreen && key == juce::KeyPress(juce::KeyPress::F11Key)) {
    setFullScreen(!fullScreen_);
    return true;
  }
  if (topBarEditor_ != nullptr && key == juce::KeyPress(juce::KeyPress::escapeKey)) {
    arrangeTopBar(false);
    return true;
  }
  if (fullScreen_ && key == juce::KeyPress(juce::KeyPress::escapeKey)) {
    setFullScreen(false);
    return true;
  }
  // The plain stop list, for a player who cannot see the console: the same
  // place the console's own panel piston goes.
  if (isStopListKey(key)) {
    toggleStopList();
    return true;
  }
  if (!proc_.applyKeyShortcut(key.getTextDescription().toStdString())) return false;
  console_.repaint();
  for (const auto& w : pageWindows_) w->repaint();
  return true;
}

juce::ResizableWindow* MasterpieceEditor::menuTarget(const std::vector<juce::ResizableWindow*>& detached,
                                                     const juce::Component* active) {
  if (active == nullptr) return nullptr;
  for (auto* w : detached)
    if (w != nullptr && w == active) return w;
  return nullptr;
}

juce::ResizableWindow* MasterpieceEditor::frontDetachedWindow() const {
  std::vector<juce::ResizableWindow*> detached;
  for (const auto& w : pageWindows_) detached.push_back(w.get());
  for (const auto& w : panelWindows_) detached.push_back(w.get());
  return menuTarget(detached, juce::TopLevelWindow::getActiveTopLevelWindow());
}

PanelView* MasterpieceEditor::frontPanelView() const {
  auto* front = frontDetachedWindow();
  for (size_t i = 0; front != nullptr && i < panelWindows_.size(); ++i)
    if (panelWindows_[i].get() == front) return panels_[i].get();
  return nullptr;
}

void MasterpieceEditor::setFullScreen(bool on) {
  if (on == fullScreen_) return;
  arrangeTopBar(false);
  fullScreen_ = on;
  fullScreenBand_ = false;
  fullScreenAway_ = 0;
  if (onFullScreen) onFullScreen(on);
  if (on)
    fullScreenWatch_.startTimerHz(10);
  else
    fullScreenWatch_.stopTimer();
  resized();
}

void MasterpieceEditor::readTopBarSetting() {
  topBarSeen_ = proc_.topBar();
  topBarKeys_.clear();
  for (const auto& key : readTopBar(topBarSeen_))
    // The player bar has Set and the frame: they show once. The arranging
    // view shows the bar whole.
    if (topBarOffers(key) &&
        !(proc_.showPlayerBar() && topBarEditor_ == nullptr && (key == "set" || key == "frame")))
      topBarKeys_.push_back(key);
  // The way to open the lock is always there, on a bar arranged without it too.
  lockSeen_ = proc_.settingsLock().on();
  if (lockSeen_ && std::find(topBarKeys_.begin(), topBarKeys_.end(), "lock") == topBarKeys_.end())
    topBarKeys_.push_back("lock");
  topBarExtras_.show(topBarKeys_);
  topBarExtras_.refresh(fullScreen_);
}

void MasterpieceEditor::arrangeTopBar(bool on) {
  if (on == (topBarEditor_ != nullptr)) return;
  if (!on) {
    topBarEditor_.reset();
    resized();
    return;
  }
  if (settingsHeld(proc_, [safe = juce::Component::SafePointer<MasterpieceEditor>(this)] {
        if (safe != nullptr) safe->arrangeTopBar(true);
      }))
    return;
  // Full screen the bar comes and goes with the mouse: it is arranged in a
  // window.
  if (fullScreen_) return;
  topBarEditor_ = std::make_unique<TopBarEditor>();
  topBarEditor_->onChange = [this](const std::vector<std::string>& keys) {
    // A control this window cannot offer stays in the setting, at the end.
    auto all = keys;
    for (const auto& key : readTopBar(proc_.topBar()))
      if (!topBarOffers(key) && std::find(all.begin(), all.end(), key) == all.end()) all.push_back(key);
    proc_.setTopBar(writeTopBar(all));
    readTopBarSetting();
    resized();
  };
  // After the press that ends it is over: the button goes with its view.
  topBarEditor_->onDone = [safe = juce::Component::SafePointer<MasterpieceEditor>(this)] {
    juce::MessageManager::callAsync([safe] {
      if (safe != nullptr) safe->arrangeTopBar(false);
    });
  };
  addAndMakeVisible(*topBarEditor_);
  resized();
}

void MasterpieceEditor::watchFullScreenMouse() {
  if (!fullScreen_ || !isShowing()) return;
  const auto at = getLocalPoint(nullptr, juce::Desktop::getMousePosition());
  const bool across = at.x >= 0 && at.x < getWidth();
  if (!fullScreenBand_) {
    // At the top edge: the band comes over the console.
    if (across && at.y <= 1) {
      fullScreenBand_ = true;
      fullScreenAway_ = 0;
      resized();
    }
    return;
  }
  // It stays while the mouse is on it or one of its menus is open, and goes
  // under a second after the mouse has left it.
  const bool onBand = across && at.y <= fullScreenBandBottom_;
  const bool menuOpen = juce::ModalComponentManager::getInstance()->getNumModalComponents() > 0;
  if (onBand || menuOpen) {
    fullScreenAway_ = 0;
    return;
  }
  if (++fullScreenAway_ < 8) return;
  fullScreenBand_ = false;
  resized();
}

void MasterpieceEditor::toggleCombinations() {
  if (combinations_ == nullptr) return;
  combinations_->showOrHide(!combinations_->isVisible());
}

void MasterpieceEditor::loadOrgan(const juce::File& requested, bool graphicsOnly, bool settingsFirst) {
  // The organ's files are not here -- its drive unplugged -- but a copy of its
  // definition was kept with its cache: open that (#90).
  juce::File odf = requested;
  if (!odf.existsAsFile())
    if (const auto copy = MasterpieceProcessor::portableCopyFor(odf); copy.existsAsFile()) {
      juce::Logger::writeToLog("load: " + requested.getFullPathName() +
                               " is not there; opening its kept copy " + copy.getFullPathName());
      odf = copy;
    }
  if (loading_) return;  // one load at a time; the dialog is the interlock

  // Reading the file list and extracting the definition/artwork can both
  // take time. Show the same dialog used later for loading its samples.
  if (mp::isOrganArchive(odf.getFullPathName().toStdString())) {
    loading_ = true;
    proc_.beginPackageLoad(odf);
    top_.setStatus(TRANS("Opening %1...").replace("%1", odf.getFileName()));
    showLoadingDialog(odf.getFileName());
    const juce::Component::SafePointer<MasterpieceEditor> began(this);
    auto* processor = &proc_;
    launchJob([began, processor, alive = proc_.aliveToken(), odf, graphicsOnly, settingsFirst] {
      juce::String error;
      juce::Array<juce::File> definitions;
      // As for a load: what throws here ends it as a failed one.
      try {
        definitions = processor->openPackagedOrgan(odf, error);
      } catch (const std::bad_alloc&) {
        error = "out of memory: the system refused memory while opening this archive";
      } catch (const std::exception& e) {
        error = juce::String::fromUTF8(e.what());
      }
      juce::MessageManager::callAsync([began, processor, alive, odf, graphicsOnly, settingsFirst, definitions, error] {
        const juce::Component::SafePointer<MasterpieceEditor> self(loadEndsIn(began, *processor, alive));
        if (self == nullptr) return;
        self->loading_ = false;
        if (self->loadWindow_ != nullptr) {
          delete self->loadWindow_.getComponent();
          self->loadWindow_ = nullptr;
        }
        if (error == "cancelled") {
          self->top_.setStatus(TRANS("Archive opening cancelled"));
          if (self->proc_.loadedOrganFile() == juce::File())
            self->startScreen_.show(odf, StartScreen::Reason::Cancelled);
          return;
        }
        // Opened, but with files that did not read: said, and the load goes on.
        if (!definitions.isEmpty() && error.isNotEmpty())
          showWithLog(TRANS("%1 is damaged").replace("%1", odf.getFileName()), error);
        if (definitions.size() == 1) {
          self->loadOrgan(definitions.getFirst(), graphicsOnly, settingsFirst);
        } else if (definitions.size() > 1) {
          self->chooseDefinition(definitions, graphicsOnly, settingsFirst);
        } else {
          self->status_ = TRANS("Failed to open %1").replace("%1", odf.getFileName());
          self->top_.setStatus(self->status_);
         #if JUCE_IOS
          // One volume of a set, lent on its own: the others are beside it but
          // out of reach until the folder holding them is lent too (#197).
          if (error.contains("multi-volume")) {
            self->askForFolderOf(odf, graphicsOnly, settingsFirst);
            return;
          }
         #endif
          showWithLog(TRANS("Could not open %1").replace("%1", odf.getFileName()), error);
        }
      });
    });
    return;
  }

  // The first time an organ is loaded, the engine settings come first: they
  // decide how much memory it will take -- 16-bit samples, mono, streamed
  // releases -- and they only act at load time. Closing them starts the load.
  // The Settings button of the Open window asks for the same on any load.
  if (!graphicsOnly && onBeforeFirstLoad && (settingsFirst || !proc_.settingsFileFor(odf).existsAsFile())) {
    // The organ is read first, without its audio: the console is up in
    // seconds, and Organ settings can then show this organ's own stops and
    // what each would cost. Closing them loads the audio.
    //
    // The window can also close because the application is quitting: then
    // there is nothing to load into, and perhaps no editor left.
    juce::Component::SafePointer<MasterpieceEditor> self(this);
    afterLoad_ = [self, odf] {
      if (self == nullptr || !self->onBeforeFirstLoad) return;
      self->onBeforeFirstLoad([self, odf] {
        if (self == nullptr || juce::MessageManager::getInstance()->hasStopMessageBeenSent())
          return;
        self->startLoad(odf, false);
      });
    };
    startLoad(odf, true);
    return;
  }
  startLoad(odf, graphicsOnly);
}

void MasterpieceEditor::loadFromAfar(const juce::File& odf) {
  if (loading_) return;
  juce::ModalComponentManager::getInstance()->cancelAllModalComponents();
  // Once what it closed is gone.
  juce::MessageManager::callAsync([self = juce::Component::SafePointer<MasterpieceEditor>(this), odf] {
    if (self != nullptr) self->loadOrgan(odf);
  });
}

void MasterpieceEditor::showLoadingDialog(const juce::String& name) {
  // The load runs on its own thread and the message loop keeps running, so
  // the window paints and the Cancel button answers. Doing this work on the
  // message thread is what used to whiten the window for minutes and let
  // Windows offer to kill the program.
  auto dialog = std::make_unique<LoadingDialog>(proc_, name);
  dialog->onCancel = [&proc = proc_] { proc.cancelLoad(); };
  // Closed while the load runs is a Cancel: the load ends as a cancelled one,
  // and its end finds no window left to close.
  juce::Component::SafePointer<MasterpieceEditor> self(this);
  dialog->onClosed = [self] {
    if (self != nullptr && self->loading_) self->proc_.cancelLoad();
  };
  dialog->setSize(460, 190);

  juce::DialogWindow::LaunchOptions opts;
  opts.content.setOwned(dialog.release());
  opts.dialogTitle = TRANS("Loading");
  opts.dialogBackgroundColour = juce::Colour(0xff15171c);
  // No escape-to-close and no title-bar close: leaving this window while the
  // load runs would strand it with nothing watching and no way back.
  opts.escapeKeyTriggersCloseButton = false;
  opts.useNativeTitleBar = true;
  opts.resizable = false;
  loadWindow_ = launchDialog(opts, true, &proc_);
  if (loadWindow_ != nullptr) loadWindow_->getProperties().set(kStaysOpen, true);
}

MasterpieceEditor* MasterpieceEditor::loadEndsIn(const juce::Component::SafePointer<MasterpieceEditor>& began,
                                                 const MasterpieceProcessor& proc,
                                                 const std::weak_ptr<std::atomic<bool>>& alive) {
  if (began != nullptr) return began.getComponent();
  const auto there = alive.lock();
  if (there == nullptr || !there->load() || !proc.openWindow) return nullptr;
  auto* window = dynamic_cast<MasterpieceEditor*>(proc.openWindow());
  return window != nullptr && window->loading_ ? window : nullptr;
}

void MasterpieceEditor::startLoad(const juce::File& odf, bool graphicsOnly) {
  if (loading_) return;
  // First: the stops a performance check drew are not the player's.
  if (perfCheckWindow_ != nullptr) static_cast<PerformanceCheckWindow&>(*perfCheckWindow_).stop();
  // What was set or learned a moment ago is the organ's being left: its files
  // take it now, the tab Learn MIDI in turn waits for with the message it had.
  // A question about a learned message goes with that organ.
  if (learnInTurn_ != nullptr) learnInTurn_->panel().stop();
  proc_.saveEverythingPending();
  proc_.resolveLearnConflict(MasterpieceProcessor::LearnChoice::Cancel);
  loading_ = true;
  startScreen_.hide();
  closePageWindowsForLoad();
  // The settings windows and the Every pipe window, open beside the console,
  // show the organ being left.
  closeModelessDialogs(true, &proc_);
  for (const auto& panel : panels_) panel->letGo();
  console_.freeze();
  top_.setStatus(TRANS("Loading %1...").replace("%1", odf.getFileName()));

  showLoadingDialog(odf.getFileName());

  const juce::Component::SafePointer<MasterpieceEditor> began(this);
  auto& proc = proc_;
  proc.announceLoad();
  launchJob([began, &proc, alive = proc.aliveToken(), odf, graphicsOnly] {
    // A load that throws ends as a failed one. JUCE catches what leaves this
    // thread, and the loading dialog then stayed open for good.
    MasterpieceProcessor::LoadResult result;
    try {
      result = proc.loadOrgan(odf, /*maxFramesPerSample*/ 0, graphicsOnly);
      if (result.ok) proc.openSwellBoxes();
    } catch (const std::exception& e) {
      result.ok = false;
      result.error = e.what();
      juce::Logger::writeToLog("load: stopped: " + juce::String::fromUTF8(e.what()));
    }
    // Everything past here touches components, so it belongs to the message
    // thread. The lambda copies what it needs; the loader thread ends here.
    // The window may have closed during the load, and a plugin's opened again.
    juce::MessageManager::callAsync([began, &proc, alive, odf, graphicsOnly, result] {
      if (auto* window = loadEndsIn(began, proc, alive)) window->finishLoad(odf, graphicsOnly, result);
    });
  });
}

// The publisher's licence, asked for once per organ (ADR-003). Masterpiece
// cannot check it: the player says whether they hold one that lets them play
// the set here. Cancel is the default -- Escape, Enter, closing the box -- and
// leaves the licensed samples out.
void MasterpieceEditor::askForLicence() {
  // Asked after a load that left the licensed samples out: a yes loads the
  // organ again, with them. A load asks before reading any (licenceAsker), so
  // this is for a load that could not, and for the Settings menu.
  juce::Component::SafePointer<MasterpieceEditor> self(this);
  askLicenceQuestion(juce::String(proc_.organModel().organName), juce::String(proc_.licencePublisher()),
                     [self](bool yes) {
                       if (self == nullptr) return;
                       if (!yes) {
                         self->top_.setStatus(self->status_ + "  -  " + TRANS("licensed samples not loaded"));
                         return;
                       }
                       juce::Logger::writeToLog("licence: the player confirmed a licence for this organ");
                       self->proc_.setLicenceConfirmed(true);
                       self->proc_.saveSettingsIfDirty();
                       self->reloadOrgan();
                     });
}

void MasterpieceEditor::askLicenceQuestion(const juce::String& organName, const juce::String& who,
                                           std::function<void(bool)> answered) {
  const juce::String organ = organName.isEmpty() ? TRANS("This organ") : organName;
  const juce::String from = who.isEmpty() ? TRANS("its publisher") : who;
  // Built by hand: a stock two-button box gives Enter to the first button and
  // Escape to the second, and neither order makes Cancel answer both. Here
  // Enter, Escape and closing the box all cancel; only a click on Load loads.
  auto* box = new juce::AlertWindow(
      TRANS("A licence is needed for these samples"),
      TRANS("%1 requires a licence from its publisher to use its samples. "
            "Masterpiece cannot check that licence.\n\n"
            "Load its samples only if your licence from %2 allows you to play this set "
            "in this program. Your answer is saved for this organ and can be withdrawn "
            "from the Organ menu, Licence accepted.")
          .replace("%1", who.isEmpty() ? organ : TRANS("%1, from %2,").replace("%1", organ).replace("%2", who))
          .replace("%2", from),
      juce::MessageBoxIconType::QuestionIcon, this);
  box->addButton(TRANS("Load the samples"), 1);
  box->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey),
                 juce::KeyPress(juce::KeyPress::returnKey));
  box->enterModalState(true, juce::ModalCallbackFunction::create([answered](int result) {
                         answered(result == 1);
                       }),
                       true);  // deleted when dismissed
}

namespace {
// The missing-package box: with no answer in ten seconds, the organ plays
// without the package, as on its last button. A console started unattended
// opens its organ with no one at the screen.
class PackageAlert final : public juce::AlertWindow, private juce::Timer {
public:
  using juce::AlertWindow::AlertWindow;
  static constexpr int kSeconds = 10;
  // The last button's words, with the seconds left. The button is sized for
  // the first, widest, figure.
  static juce::String playWithout(int seconds) {
    return TRANS("Play without it (%1 s)").replace("%1", juce::String(seconds));
  }
  void startCountdown() {
    left_ = kSeconds;
    showLeft();
    startTimer(1000);
  }

private:
  void timerCallback() override {
    if (--left_ > 0) {
      showLeft();
      return;
    }
    stopTimer();
    juce::Logger::writeToLog("package: no answer in " + juce::String(kSeconds) +
                             " s; the organ plays without it");
    exitModalState(0);
  }
  void showLeft() {
    if (auto* b = getButton(getNumButtons() - 1)) b->setButtonText(playWithout(left_));
  }
  int left_ = kSeconds;
};

// The encrypted-samples box: with no answer in ten seconds, the rest of the
// organ loads, as on its first button.
class LoadRestAlert final : public juce::AlertWindow, private juce::Timer {
public:
  using juce::AlertWindow::AlertWindow;
  static constexpr int kSeconds = 10;
  static juce::String loadRest(int seconds) {
    return TRANS("Load the rest (%1 s)").replace("%1", juce::String(seconds));
  }
  void startCountdown() {
    left_ = kSeconds;
    showLeft();
    startTimer(1000);
  }

private:
  void timerCallback() override {
    if (--left_ > 0) {
      showLeft();
      return;
    }
    stopTimer();
    juce::Logger::writeToLog("load: no answer in " + juce::String(kSeconds) +
                             " s; the samples that are not encrypted load");
    exitModalState(1);
  }
  void showLeft() {
    if (auto* b = getButton(0)) b->setButtonText(loadRest(left_));
  }
  int left_ = kSeconds;
};
}  // namespace

void MasterpieceEditor::askEncryptedQuestion(const juce::String& organName, int encrypted, int wanted,
                                             const juce::StringArray& ranks, std::function<void(bool)> answered) {
  const juce::String organ = organName.isEmpty() ? TRANS("This organ") : organName;
  // A few names say which part it is; a long list says nothing more.
  constexpr int kNames = 8;
  juce::StringArray shown;
  for (int i = 0; i < ranks.size() && i < kNames; ++i) shown.add(ranks[i]);
  juce::String which = shown.joinIntoString(", ");
  if (ranks.size() > kNames)
    which << ", " << TRANS("and %1 more").replace("%1", juce::String(ranks.size() - kNames));
  auto* box = new LoadRestAlert(
      TRANS("Encrypted samples in this organ"),
      TRANS("%1 of the %2 samples of %3 are encrypted (.hbw/.hbx) for the program the set was made for. "
            "Masterpiece cannot play them, and their pipes stay silent. Ranks with encrypted samples: %4.\n\n"
            "The other samples load and play. To leave the encrypted ranks out, stop the load and clear "
            "them in Organ settings, Stops, ranks and perspectives. Loading the rest is saved for this "
            "organ; the question comes back when more encrypted samples join the load.")
          .replace("%1", juce::String(encrypted))
          .replace("%2", juce::String(wanted))
          .replace("%3", organ)
          .replace("%4", which),
      juce::MessageBoxIconType::WarningIcon, this);
  box->addButton(LoadRestAlert::loadRest(LoadRestAlert::kSeconds), 1, juce::KeyPress(juce::KeyPress::returnKey));
  box->addButton(TRANS("Stop the load"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
  box->startCountdown();
  box->enterModalState(true, juce::ModalCallbackFunction::create([answered](int result) { answered(result == 1); }),
                       true);  // deleted when dismissed
}

void MasterpieceEditor::askForPackage(const juce::String& package, const juce::String& name, const juce::File& start,
                                      std::function<void(const juce::String&)> answered) {
  auto* box = new PackageAlert(
      TRANS("A package this organ plays is missing"),
      (TRANS("This organ plays package %1, \"%2\", which is not in its folder, a folder in it, nor the package "
             "folder.\n\nChoose the archive of that package, or the folder that holds it. The choice is kept "
             "for this organ. A package folder for every organ is set in Settings > General.") +
       "\n\n" + TRANS("To install a package from its archive, open File, Install organ."))
          .replace("%1", package)
          .replace("%2", name.isEmpty() ? TRANS("no name given") : name),
      juce::MessageBoxIconType::QuestionIcon, this);
  box->addButton(TRANS("Choose an archive..."), 1);
  box->addButton(TRANS("Choose a folder..."), 2);
  box->addButton(PackageAlert::playWithout(PackageAlert::kSeconds), 0, juce::KeyPress(juce::KeyPress::escapeKey));
  box->startCountdown();
  juce::Component::SafePointer<MasterpieceEditor> self(this);
  box->enterModalState(
      true, juce::ModalCallbackFunction::create([self, answered, start](int result) {
        if (result == 0 || self == nullptr) {
          answered({});
          return;
        }
        const bool folder = result == 2;
        // The chooser is made on a message of its own, once the box has gone
        // (#591). On Linux the chooser is a zenity or kdialog process, and
        // JUCE hands it the active window, read as the chooser is made, as the
        // window to stay with. Made in the box's own callback, that window is
        // the box, which is deleted as the callback returns, and the chooser
        // was left tied to a window that no longer exists.
        juce::MessageManager::callAsync([self, answered, start, folder] {
          if (self == nullptr) {
            answered({});
            return;
          }
          self->packageChooser_ = std::make_unique<juce::FileChooser>(
              folder ? TRANS("The folder that holds the package") : TRANS("The package's archive"),
              start.isDirectory() ? start : juce::File::getSpecialLocation(juce::File::userHomeDirectory),
              folder ? juce::String() : "*.rar;*.zip;*.7z");
          const int flags = juce::FileBrowserComponent::openMode |
                            (folder ? juce::FileBrowserComponent::canSelectDirectories
                                    : juce::FileBrowserComponent::canSelectFiles);
          self->packageChooser_->launchAsync(flags, [answered](const juce::FileChooser& chooser) {
            answered(chooser.getResult() == juce::File() ? juce::String()
                                                        : chooser.getResult().getFullPathName());
          });
        });
      }),
      true);  // deleted when dismissed
}

// The message-thread half of a load: close the dialog, then either report the
// failure or build the console from the model that is now in place.
void MasterpieceEditor::chooseDefinition(const juce::Array<juce::File>& definitions,
                                         bool graphicsOnly, bool settingsFirst) {
  top_.setStatus(TRANS("These packages hold several organs: choose one"));
  const juce::File last = MasterpieceProcessor::rememberedDefinition(definitions);
  juce::Array<juce::File> order;
  if (last != juce::File()) order.add(last);
  for (const auto& d : definitions)
    if (d != last) order.add(d);

  juce::PopupMenu menu;
  menu.addSectionHeader(TRANS("Which organ?"));
  for (int i = 0; i < order.size(); ++i)
    menu.addItem(i + 1, MasterpieceProcessor::organTitle(order[i]) +
                            (order[i] == last ? "  " + TRANS("(last opened)") : juce::String()));
  juce::Component::SafePointer<MasterpieceEditor> self(this);
  showMenu(menu, juce::PopupMenu::Options().withTargetComponent(&top_),
                     [self, order, graphicsOnly, settingsFirst](int choice) {
                       if (self == nullptr) return;
                       if (choice < 1 || choice > order.size()) {
                         self->top_.setStatus(TRANS("No organ opened"));
                         return;
                       }
                       self->loadOrgan(order[choice - 1], graphicsOnly, settingsFirst);
                     });
}

namespace {

// A small square with an arrow out of its corner, on every page tab: the
// page can go to a window of its own. A right-click on the tab does the
// same, but nobody finds a right-click; the icon is there to be seen.
class PopOutIcon : public juce::Button {
public:
  PopOutIcon() : juce::Button("pop out") {
    setSize(popOutIconWidth(touchInput()), 16);
    setTooltip(TRANS("Open this page in its own window, to move to another screen"));
  }
  void setOut(bool out) {
    if (out_ == out) return;
    out_ = out;
    setTooltip(out ? TRANS("Close this page's window and bring it back here")
                   : TRANS("Open this page in its own window, to move to another screen"));
    repaint();
  }
  void paintButton(juce::Graphics& g, bool over, bool) override {
    // A square of 16 pixels at most in the middle, however wide the target.
    const float side = static_cast<float>(juce::jmin(getWidth(), getHeight(), 16));
    const auto r = getLocalBounds().toFloat().withSizeKeepingCentre(side, side).reduced(3.0f);
    const auto colour = out_ ? juce::Colour(0xffe6cf7a)
                             : (over ? juce::Colours::white : juce::Colour(0xff9aa3b2));
    g.setColour(tone(colour));
    const auto box = r.withTrimmedTop(3.0f).withTrimmedRight(3.0f);
    if (out_) g.fillRoundedRectangle(box, 1.5f);
    else g.drawRoundedRectangle(box, 1.5f, 1.2f);
    juce::Path arrow;
    arrow.startNewSubPath(box.getCentreX(), box.getCentreY());
    arrow.lineTo(r.getRight(), r.getY());
    g.strokePath(arrow, juce::PathStrokeType(1.4f));
    juce::Path head;
    head.addTriangle(r.getRight(), r.getY(), r.getRight() - 4.5f, r.getY(), r.getRight(), r.getY() + 4.5f);
    g.fillPath(head);
  }

private:
  bool out_ = false;
};

}  // namespace

void MasterpieceEditor::addPopOutIcons() {
  if (!pagesCanFloat()) return;
  for (int i = 0; i < static_cast<int>(pageTabPages_.size()) && i < pageTabs_.getNumTabs(); ++i) {
    auto* icon = new PopOutIcon();
    icon->onClick = [this, page = pageTabPages_[static_cast<size_t>(i)]] {
      if (auto* w = pageWindowFor(page)) closePageWindow(w);
      else openPageWindow(page);
    };
    // Owned by the tab from here.
    pageTabs_.getTabButton(i)->setExtraComponent(icon, juce::TabBarButton::afterText);
  }
  refreshPopOutIcons();
}

void MasterpieceEditor::refreshPopOutIcons() {
  for (int i = 0; i < static_cast<int>(pageTabPages_.size()) && i < pageTabs_.getNumTabs(); ++i)
    if (auto* button = pageTabs_.getTabButton(i))
      if (auto* icon = dynamic_cast<PopOutIcon*>(button->getExtraComponent()))
        icon->setOut(pageWindowFor(pageTabPages_[static_cast<size_t>(i)]) != nullptr);
}

PageWindow* MasterpieceEditor::pageWindowFor(int page) const {
  for (const auto& w : pageWindows_)
    if (w->page() == page) return w.get();
  return nullptr;
}

juce::String MasterpieceEditor::layoutName(int layout) const {
  const auto& m = proc_.organModel();
  juce::String name = layout == 0 ? TRANS("main layout") : TRANS("alternate layout %1").replace("%1", juce::String(layout));
  if (layout >= 0 && layout < 4 && m.consoleHeightPx[layout] > m.consoleWidthPx[layout] &&
      m.consoleWidthPx[layout] > 0)
    name = TRANS("%1 (portrait)").replace("%1", name);
  return name;
}

void MasterpieceEditor::openPageWindow(int page, juce::Rectangle<int> bounds, int layout,
                                       bool borderless, bool touch) {
  if (auto* open = pageWindowFor(page)) {
    open->toFront(true);
    return;
  }
  const auto& m = proc_.organModel();
  auto window = std::make_unique<PageWindow>(proc_, page, console_.layout(),
                                             m.organName.empty() ? juce::String("Masterpiece")
                                                                 : juce::String(m.organName),
                                             layout);
  // A portrait layout goes to a portrait screen, when there is one.
  const int shown = layout >= 0 ? layout : console_.layout();
  const bool portrait = shown >= 0 && shown < 4 && m.consoleHeightPx[shown] > m.consoleWidthPx[shown];
  const auto& displays = juce::Desktop::getInstance().getDisplays();
  if (!bounds.isEmpty() && rememberWindowPlaces() && displays.getDisplayForRect(bounds) != nullptr &&
      displays.getTotalBounds(true).intersects(bounds)) {
    window->setBounds(bounds);
    keepOnScreen(*window);
  } else {
    // Its last size, when places are not kept.
    if (!bounds.isEmpty()) window->setSize(bounds.getWidth(), bounds.getHeight());
    // A screen other than this window's, if there is one: that is what the
    // window is for. Otherwise beside this one, a little down and across.
    const auto* here = displays.getDisplayForRect(getScreenBounds());
    const juce::Displays::Display* other = nullptr;
    for (const auto& d : displays.displays)
      if (portrait && d.userArea.getHeight() > d.userArea.getWidth()) {
        other = &d;
        break;
      }
    if (other == nullptr)
      for (const auto& d : displays.displays)
        if (here == nullptr || d.userArea != here->userArea) {
          other = &d;
          break;
        }
    const auto area = (other != nullptr ? other->userArea : (here != nullptr ? here->userArea
                                                                            : getScreenBounds()))
                          .reduced(40);
    const int w = juce::jmin(window->getWidth(), area.getWidth());
    const int h = juce::jmin(window->getHeight(), area.getHeight());
    const int offset = other != nullptr ? 0 : 40 * static_cast<int>(pageWindows_.size() + 1);
    window->setBounds(area.getX() + offset, area.getY() + offset, w, h);
  }
  if (borderless) window->setBorderless(true);
  window->setTouch(touch);
  window->onClosed = [this](PageWindow* w) {
    // Not from inside the window's own callback.
    juce::Component::SafePointer<MasterpieceEditor> self(this);
    juce::MessageManager::callAsync([self, w] {
      if (self != nullptr) self->closePageWindow(w);
    });
  };
  window->onPlaced = [this] { rememberPageWindows(); };
  // Shortcuts work from a page on another screen as well.
  window->addKeyListener(this);
  showInPlace(*window);
  pageWindows_.push_back(std::move(window));
  rememberPageWindows();
  refreshPopOutIcons();
}

void MasterpieceEditor::closePageWindow(PageWindow* window) {
  int page = -1;
  for (auto it = pageWindows_.begin(); it != pageWindows_.end(); ++it)
    if (it->get() == window) {
      page = (*it)->page();
      pageWindows_.erase(it);
      break;
    }
  rememberPageWindows();
  refreshPopOutIcons();
  // The page goes back where it came from: its tab, shown, in this window.
  if (console_.hasArtwork()) showPage(page);
}

void MasterpieceEditor::rememberPageWindows() {
  std::vector<MasterpieceProcessor::PagePlace> places;
  for (const auto& w : pageWindows_) {
    const auto b = w->getBounds();
    places.push_back({w->page(), b.getX(), b.getY(), b.getWidth(), b.getHeight(), w->layout(),
                       w->borderless(), w->touch()});
  }
  proc_.setPageWindowPlaces(std::move(places));
}

void MasterpieceEditor::closePageWindowsForLoad() {
  if (pageWindows_.empty()) return;
  // Written to the organ being left, now, before the load changes which
  // organ the settings file is.
  rememberPageWindows();
  proc_.saveSettingsIfDirty();
  pageWindows_.clear();
}

// Only in the program itself. A plugin that opens windows of its own fights
// the host, which arranges the plugin's window and expects it to be the only
// one; there the pages stay tabs.
bool MasterpieceEditor::pagesCanFloat() const {
  return proc_.wrapperType == juce::AudioProcessor::wrapperType_Undefined ||
         proc_.wrapperType == juce::AudioProcessor::wrapperType_Standalone;
}

void MasterpieceEditor::restorePageWindows() {
  if (!pagesCanFloat()) return;
  // A copy: each window opened writes the list again.
  const auto places = proc_.pageWindowPlaces();
  for (const auto& p : places)
    if (p.page >= 0 && p.page < console_.pageCount())
      openPageWindow(p.page, {p.x, p.y, p.w, p.h}, p.layout, p.borderless, p.touch);
}

namespace {
// The recorder's own window: shown and hidden, never modal, so the console
// stays playable while it records.
class RecorderWindow : public juce::DocumentWindow {
public:
  explicit RecorderWindow(MasterpieceProcessor& p)
      : juce::DocumentWindow(TRANS("Recorder"), juce::Colour(0xff15171c), juce::DocumentWindow::closeButton) {
    setUsingNativeTitleBar(true);
    auto* panel = new RecorderPanel(p);
    setContentOwned(panel, false);
    setResizable(false, false);
    // The window is as wide as the buttons ask for: the labels are longer in
    // some languages than in others (#429).
    setSize(juce::jmax(420, panel->preferredWidth()), 420);
    fitToScreen(*this);
  }
  void closeButtonPressed() override { showFloating(*this, false, false); }
};

// The metronome's own window: never modal, so stops and couplers can be
// drawn while it is open (#1180).
class MetronomeWindow : public juce::DocumentWindow {
public:
  explicit MetronomeWindow(MasterpieceProcessor& p)
      : juce::DocumentWindow(TRANS("Metronome"), juce::Colour(0xff15171c), juce::DocumentWindow::closeButton),
        proc_(p) {
    setUsingNativeTitleBar(true);
    setContentOwned(new MetronomePanel(p), false);
    setResizable(false, false);
    setSize(470, 360);
    fitToScreen(*this);
  }
  void closeButtonPressed() override {
    keepPlace();
    proc_.rememberMetronome();
    showFloating(*this, false, false);
  }
  void moved() override {
    juce::DocumentWindow::moved();
    if (isVisible()) keepPlace();
  }
  // Where the player put it, for the next time it opens (#1415).
  void keepPlace() {
    MasterpieceProcessor::WindowPlace place;
    place.x = getX();
    place.y = getY();
    place.w = getWidth();
    place.h = getHeight();
    proc_.setMetronomeWindowPlace(place);
  }

private:
  MasterpieceProcessor& proc_;
};
}  // namespace

void MasterpieceEditor::showMetronome(bool show) {
  if (metronomeWindow_ == nullptr) {
    if (!show) return;
    metronomeWindow_ = std::make_unique<MetronomeWindow>(proc_);
    // Where the player last put it; the first time, below the tuner's place
    // at the main window's top left.
    const auto b = getScreenBounds();
    const auto& place = proc_.metronomeWindowPlace();
    if (!kMobile) {
      // A place on a screen no longer there is forgotten. JUCE gives the
      // nearest display for any point, so the test is whether a display
      // holds the window's title bar: one unplugged left the window there,
      // out of reach (lecchu74, D#1648).
      const juce::Point<int> grip(place.x + 40, place.y + 20);
      const auto& displays = juce::Desktop::getInstance().getDisplays().displays;
      const bool onScreen = place.w > 0 && std::any_of(displays.begin(), displays.end(), [grip](const auto& d) {
                              return d.userArea.contains(grip);
                            });
      if (onScreen) metronomeWindow_->setTopLeftPosition(place.x, place.y);
      else metronomeWindow_->setTopLeftPosition(b.getX() + 40, b.getY() + 140);
      keepOnScreen(*metronomeWindow_);
    }
  }
  if (!show) proc_.rememberMetronome();
  showFloating(*metronomeWindow_, show, juce::Process::isForegroundProcess());
}

void MasterpieceEditor::toggleRecorder() {
  if (recorderWindow_ == nullptr) {
    recorderWindow_ = std::make_unique<RecorderWindow>(proc_);
    // Beside the main window, at its top right, where it hides the least.
    const auto b = getScreenBounds();
    if (!kMobile)
      recorderWindow_->setTopLeftPosition(b.getRight() - recorderWindow_->getWidth() - 20, b.getY() + 80);
  }
  showFloating(*recorderWindow_, !recorderWindow_->isVisible(),
               juce::Process::isForegroundProcess());
}

void MasterpieceEditor::toggleVirtualDisplays() {
  if (virtualDisplaysWindow_ == nullptr) {
    virtualDisplaysWindow_ = std::make_unique<VirtualDisplaysWindow>(proc_);
    const auto b = getScreenBounds();
    if (!kMobile) virtualDisplaysWindow_->setTopLeftPosition(b.getX() + 60, b.getY() + 100);
    keepWindowPlace(*virtualDisplaysWindow_, "virtual-displays");  // where the player last left it (#1723)
  }
  showFloating(*virtualDisplaysWindow_, !virtualDisplaysWindow_->isVisible(), juce::Process::isForegroundProcess());
}

void MasterpieceEditor::endSetup() {
  proc_.cancelMidiCapture();
  arrangeTopBar(false);
  for (auto& p : panels_) p->stopEditing();
  for (juce::DocumentWindow* w : std::initializer_list<juce::DocumentWindow*>{
           controllersWindow_.get(), learnInTurn_.get(), consoleProfile_.get(), profileMatches_.get()})
    if (w != nullptr && w->isVisible()) w->closeButtonPressed();
}

void MasterpieceEditor::toggleControllers() {
  if (controllersWindow_ == nullptr || !controllersWindow_->isVisible())
    if (settingsHeld(proc_, [safe = juce::Component::SafePointer<MasterpieceEditor>(this)] {
          if (safe != nullptr) safe->toggleControllers();
        }))
      return;
  if (controllersWindow_ == nullptr) {
    controllersWindow_ = std::make_unique<ControllersWindow>(proc_);
    const auto b = getScreenBounds();
    if (!kMobile) controllersWindow_->setTopLeftPosition(b.getX() + 80, b.getY() + 80);
    keepWindowPlace(*controllersWindow_, "controllers");  // where the player last left it (#1723)
  }
  showFloating(*controllersWindow_, !controllersWindow_->isVisible(), juce::Process::isForegroundProcess());
}

void MasterpieceEditor::toggleStatistics() {
  if (statisticsWindow_ == nullptr) {
    statisticsWindow_ = std::make_unique<StatisticsWindow>(proc_);
    const auto b = getScreenBounds();
    if (!kMobile) statisticsWindow_->setTopLeftPosition(b.getRight() - statisticsWindow_->getWidth() - 40, b.getY() + 80);
    keepWindowPlace(*statisticsWindow_, "statistics");  // where the player last left it (#1723)
  }
  showFloating(*statisticsWindow_, !statisticsWindow_->isVisible(), juce::Process::isForegroundProcess());
}

void MasterpieceEditor::toggleMidiMonitor() {
  if (midiMonitorWindow_ == nullptr) {
    midiMonitorWindow_ = std::make_unique<MidiMonitorWindow>(proc_);
    const auto b = getScreenBounds();
    if (!kMobile) midiMonitorWindow_->setTopLeftPosition(b.getX() + 60, b.getY() + 120);
    keepWindowPlace(*midiMonitorWindow_, "midi-monitor");
  }
  showFloating(*midiMonitorWindow_, !midiMonitorWindow_->isVisible(), juce::Process::isForegroundProcess());
}

void MasterpieceEditor::toggleTuner() {
  if (tunerWindow_ == nullptr) {
    tunerWindow_ = std::make_unique<TunerWindow>(proc_);
    // At the main window's top left, clear of the recorder at its top right.
    const auto b = getScreenBounds();
    if (!kMobile) tunerWindow_->setTopLeftPosition(b.getX() + 40, b.getY() + 80);
    keepWindowPlace(*tunerWindow_, "tuner");  // where the player last left it (#1723)
  }
  showFloating(*tunerWindow_, !tunerWindow_->isVisible(), juce::Process::isForegroundProcess());
}

void MasterpieceEditor::togglePerfCheck() {
  if (perfCheckWindow_ == nullptr) {
    perfCheckWindow_ = std::make_unique<PerformanceCheckWindow>(proc_);
    const auto b = getScreenBounds();
    if (!kMobile) perfCheckWindow_->setTopLeftPosition(b.getX() + 60, b.getY() + 100);
    keepWindowPlace(*perfCheckWindow_, "performance-check");  // where the player last left it (#1723)
  }
  if (perfCheckWindow_->isVisible()) perfCheckWindow_->closeButtonPressed();
  else showFloating(*perfCheckWindow_, true, juce::Process::isForegroundProcess());
}

void MasterpieceEditor::runFirstPerfCheck() {
  // Two seconds for the audio to settle after the load; then the bench
  // organ, measured on an engine of its own while this organ waits.
  juce::Component::SafePointer<MasterpieceEditor> self(this);
  juce::Timer::callAfterDelay(2000, [self] {
    if (self == nullptr || self->loading_ || !automaticSetupOffered()) return;
    if (self->benchWindow_ == nullptr) {
      self->benchWindow_ = std::make_unique<BenchCheckWindow>(self->proc_);
      const auto b = self->getScreenBounds();
      self->benchWindow_->setTopLeftPosition(b.getX() + 60, b.getY() + 100);
    }
    showFloating(*self->benchWindow_, true, juce::Process::isForegroundProcess());
    self->benchWindow_->start();
  });
}

void MasterpieceEditor::toggleSplitKeyboard() {
  if (splitWindow_ == nullptr) {
    splitWindow_ = std::make_unique<SplitKeyboardWindow>(proc_);
    const auto b = getScreenBounds();
    if (!kMobile) splitWindow_->setTopLeftPosition(b.getX() + 40, b.getY() + 80);
    keepWindowPlace(*splitWindow_, "split-keyboard");  // where the player last left it (#1723)
  }
  showFloating(*splitWindow_, !splitWindow_->isVisible(), juce::Process::isForegroundProcess());
}

void MasterpieceEditor::toggleCouplers() {
  if (couplersWindow_ == nullptr) {
    couplersWindow_ = std::make_unique<CouplersWindow>(proc_);
    couplersWindow_->panel().onExtraCouplers = [this] { toggleProgramCouplers(); };
    couplersWindow_->panel().onBassCouplers = [this] { toggleBassCouplers(); };
    // Beside the main window, at its top right, where it hides the least.
    const auto b = getScreenBounds();
    if (!kMobile)
      couplersWindow_->setTopLeftPosition(b.getRight() - couplersWindow_->getWidth() - 20, b.getY() + 80);
    keepWindowPlace(*couplersWindow_, "couplers");  // where the player last left it (#1723)
  }
  showFloating(*couplersWindow_, !couplersWindow_->isVisible(), juce::Process::isForegroundProcess());
}

void MasterpieceEditor::showLearnInTurn() {
  if (learnInTurn_ == nullptr) {
    learnInTurn_ = std::make_unique<LearnInTurnWindow>(proc_);
    const auto b = getScreenBounds();
    if (!kMobile) learnInTurn_->setTopLeftPosition(b.getRight() - learnInTurn_->getWidth() - 20, b.getY() + 80);
    keepWindowPlace(*learnInTurn_, "learn-in-turn");  // where the player last left it (#1723)
  }
  showFloating(*learnInTurn_, true, juce::Process::isForegroundProcess());
}

void MasterpieceEditor::showConsoleProfile() {
  if (consoleProfile_ == nullptr) {
    consoleProfile_ = std::make_unique<ConsoleProfileWindow>(proc_);
    consoleProfile_->panel().onMapNow = [this] { showProfileMatches(); };
    const auto b = getScreenBounds();
    if (!kMobile) consoleProfile_->setTopLeftPosition(b.getX() + 40, b.getY() + 80);
  } else {
    consoleProfile_->panel().reload();
  }
  showFloating(*consoleProfile_, true, juce::Process::isForegroundProcess());
}

void MasterpieceEditor::showProfileMatches() {
  if (profileMatches_ == nullptr) {
    profileMatches_ = std::make_unique<ProfileMatchWindow>(proc_);
    const auto b = getScreenBounds();
    if (!kMobile)
      profileMatches_->setTopLeftPosition(b.getRight() - profileMatches_->getWidth() - 20, b.getY() + 80);
  } else {
    profileMatches_->panel().refresh();
  }
  showFloating(*profileMatches_, true, juce::Process::isForegroundProcess());
}

void MasterpieceEditor::offerConsoleProfile() {
  // Once per profile and organ: again only after the profile changes.
  const auto file = activeConsoleProfile();
  ConsoleProfile profile;
  if (!file.existsAsFile() || !loadConsoleProfile(file, profile)) return;
  const auto stamp = profileStampFor(file, profile);
  if (organProfileStamp(proc_) == stamp) return;
  if (profileMatches_ == nullptr) {
    profileMatches_ = std::make_unique<ProfileMatchWindow>(proc_);
    const auto b = getScreenBounds();
    if (!kMobile)
      profileMatches_->setTopLeftPosition(b.getRight() - profileMatches_->getWidth() - 20, b.getY() + 80);
  }
  auto& panel = profileMatches_->panel();
  panel.refresh();
  const int strong = panel.applyStrong();
  setOrganProfileStamp(proc_, stamp);
  juce::Logger::writeToLog("console profile: " + juce::String(strong) + " mapped, " +
                           juce::String(panel.matchCount()) + " to confirm");
  // What was mapped without asking is shown, so it can be checked (#1012):
  // each tab and the control it now works. The window opens whenever
  // anything was mapped, and not only for matches left to confirm.
  if (strong == 0 && panel.matchCount() == 0) return;
  juce::String note = TRANS("%1 mapped from the profile: %2.")
                          .replace("%1", juce::String(strong))
                          .replace("%2", panel.appliedStrong().joinIntoString(", "));
  if (panel.matchCount() > 0) note << " " << TRANS("Tick the matches below to map them too.");
  panel.setNote(note);
  showFloating(*profileMatches_, true, juce::Process::isForegroundProcess());
}

void MasterpieceEditor::reloadOrgan() {
  const juce::File odf = proc_.loadedOrganFile();
  if (odf == juce::File()) return;
  if (!odf.existsAsFile() && !MasterpieceProcessor::portableCopyFor(odf).existsAsFile()) {
    // Its drive is away: a load would take the organ in memory too.
    juce::AlertWindow::showMessageBoxAsync(
        juce::MessageBoxIconType::WarningIcon, TRANS("Reload organ"),
        TRANS("Not found: %1").replace("%1", odf.getFullPathName()) + "\n\n" +
            TRANS("The organ goes on playing from memory. Connect its drive to load it again."));
    return;
  }
  loadOrgan(odf);
}

void MasterpieceEditor::makeCombinations() {
  // In the middle of a load its pistons are the loader's: made once it ends.
  if (combinations_ != nullptr || proc_.organLoading()) return;
  combinations_ = std::make_unique<CombinationsWindow>(proc_);
  // Shortcuts work while the combinations window has the focus too (#1510).
  combinations_->addKeyListener(this);
}

// The tabs, the panels, the manuals and the view of the organ now open: after
// a load, and for a plugin's window opened again.
void MasterpieceEditor::takeInOrgan() {
  loadPanels();
  rebuildPageTabs();
  if (consoleProfile_ != nullptr) consoleProfile_->panel().reload();
  if (profileMatches_ != nullptr) {
    profileMatches_->panel().setNote({});
    profileMatches_->panel().refresh();
  }
#if MP_HAS_SCORE
  if (score_ != nullptr) score_->organLoaded();
#endif
  addPopOutIcons();
  restorePageWindows();

  // A set with no console artwork opens on the stop list rather than on an
  // empty picture.
  // A set that ships for several console sizes lets the player pick. Rebuilt
  // per organ, because the count is the organ's.
  layoutNames_.clear();
  for (int i = 0; i < console_.layoutCount(); ++i) {
    juce::String name = i == 0 ? TRANS("Console: main")
                               : TRANS("Console: alt %1").replace("%1", juce::String(i));
    if (console_.isPortrait(i)) name = TRANS("%1 (portrait)").replace("%1", name);
    layoutNames_.add(name);
  }
  shapeTall_ = -1;  // the new organ's layout is chosen for the window's shape

  // Which manual the on-screen keys play. Named by division, because "Grand
  // Orgue" means something to a player and "channel 3" does not.
  manual_.clear(juce::dontSendNotification);
  // Keyed by KEYBOARD, not by channel. A ComboBox ticks every item sharing the
  // selected id, so two manuals answering to one channel used to look like
  // three selected at once and left one of them unreachable -- which is
  // exactly what a saved mapping with three manuals on channel 1 produced.
  // Keyboard ids are unique by construction.
  for (Id kb : proc_.playableKeyboards())
    manual_.addItem(juce::String(proc_.keyboardName(kb)), static_cast<int>(kb));
  if (manual_.getNumItems() > 0) {
    // The organ's preferred manual: the widest compass when declared, else
    // the unenclosed manual shipping the most pipework. On a set that
    // declares no compass (Nancy) widest-of-nothing is the pedal, which is
    // how the piano ends up playing the one division with no stops drawn.
    int best = manual_.getItemId(0);
    if (const Id def = proc_.preferredKeyboard())
      if (manual_.indexOfItemId(static_cast<int>(def)) >= 0)
        best = static_cast<int>(def);
    manual_.setSelectedId(best, juce::dontSendNotification);
    keyboard_.play(static_cast<Id>(best));
  }

  // The on-screen keyboard stays hidden on every organ, including the sets
  // whose manuals are backdrop photos and draw no clickable keys. It used to
  // force itself on for those, on the reasoning that it was the only thing
  // playable with a mouse -- but a mouse is not how this is played, and the
  // strip sat across the bottom of every console that happened to be
  // photographed that way. The Keys button is there when it is wanted.

  // A new organ brings its own console; the plain stop list is asked for
  // again if the player wants it. The tab strip shows the page drawn.
  underList_ = baseView();
  setView(baseView());
  // Every organ on its stops, when the player wants it so: the first panel
  // that is a tab here.
  if (proc_.organsOpenOn() != OrgansOpenOn::Console)
    for (size_t i = 0; i < panels_.size(); ++i)
      if (panelWindows_[i] == nullptr && !panels_[i]->layout().tabHidden) {
        setView({MainView::Kind::Panel, static_cast<int>(i)});
        return;
      }
  // The tab the player last used on this organ, as they left it (#1271).
  if (const auto last = proc_.lastTab(); last.isNotEmpty())
    if (const int tab = pageTabs_.getTabNames().indexOf(last); tab > 0 && pageTabs_.isVisible()) {
      pageTabs_.setCurrentTabIndex(tab, false);
      changeListenerCallback(&pageTabs_);
    }
}

void MasterpieceEditor::showOpenOrgan() {
  if (loading_) return;
  // Opened in the middle of a load: this window shows it, from its first tick
  // on, and the organ once it ends (loadEndsIn).
  const bool joins = proc_.loadUnderWay();
  if (proc_.organLoading()) {
    console_.freeze();  // the model is the loader's
  } else {
    if (openedInLoad_) {
      // The load ended while this window was being made.
      jamb_.rebuild();
      expression_.rebuild();
      console_.rebuild();
      makeCombinations();
    }
    if (proc_.loadedOrganFile() != juce::File()) {
      consoleOdf_ = proc_.loadedOrganFile();
      takeInOrgan();
      const auto& m = proc_.organModel();
      status_ = TRANS("%1 stops").replace("%1", juce::String(m.stops.size())) + ", " +
                TRANS("%1 ranks").replace("%1", juce::String(m.ranks.size()));
      top_.setStatus(status_);
    }
  }
  if (joins) loading_ = joinsLoad_ = true;
}

void MasterpieceEditor::finishLoad(const juce::File& odf, bool graphicsOnly,
                                   const MasterpieceProcessor::LoadResult& result) {
  loading_ = false;
  makeCombinations();
  updateNotice_.loadFinished();
  // Taken now so a failed load does not leave it waiting for the next one.
  auto then = std::move(afterLoad_);
  afterLoad_ = nullptr;
  const auto silent = std::exchange(silentBecause_, std::nullopt);
  auto closeLoadWindow = [this] {
    if (loadWindow_ != nullptr) {
      delete loadWindow_.getComponent();
      loadWindow_ = nullptr;
    }
  };

  if (!result.ok) {
    closeLoadWindow();
    // Cancelling is a choice, not a fault, and must not look like one.
    status_ = result.error == "cancelled"
                  ? TRANS("Load cancelled - no organ is loaded")
                  : TRANS("Failed to load %1: %2")
                        .replace("%1", odf.getFileName())
                        .replace("%2", juce::String(result.error));
    top_.setStatus(status_);
    // Stopping at the memory limit is the one failure a player can fix from
    // here, so it is said in full rather than left in the status line.
    if (result.memoryLow)
      juce::AlertWindow::showMessageBoxAsync(
          juce::MessageBoxIconType::WarningIcon, TRANS("Not enough memory for this organ"),
          TRANS("%1 was not loaded: this computer had too little memory free for its "
                "samples.\n\nIts console is shown without sound. Close other programs, or "
                "leave out perspectives or stops in the Organ menu, Loading, or in Settings > "
                "Sample loading load 16-bit samples, hold samples compressed or stream the "
                "release tails.")
                  .replace("%1", MasterpieceProcessor::organTitle(odf)) +
              memoryStopFigures(result));
    else if (result.outOfMemory)
      juce::AlertWindow::showMessageBoxAsync(
          juce::MessageBoxIconType::WarningIcon, TRANS("Not enough memory for this organ"),
          TRANS("%1 was not loaded: its samples need more than the memory limit (%2 GB).\n\n"
                "Its console is shown without sound. Leave out perspectives or stops in the "
                "Organ menu, Loading, or in Settings > Sample loading load 16-bit samples, "
                "stream the release tails, load in mono or preload less of each sample -- or "
                "raise the memory limit in Settings > Performance, if this computer has the "
                "memory to spare.")
              .replace("%1", MasterpieceProcessor::organTitle(odf))
              .replace("%2", juce::String(proc_.memoryLimitBytes() / (1024.0 * 1024.0 * 1024.0), 1)) +
              memoryStopFigures(result));
    // The organ's console, without its audio, so the way out is on screen
    // (#53: the only way back was deleting the organ's settings file). The
    // same after Cancel, which is often a load taking too much (#90). Once:
    // a console-only load reads no samples, and never comes back here.
    const bool cancelled = result.error == "cancelled";
    if ((result.outOfMemory || cancelled) && !graphicsOnly && odf.existsAsFile()) {
      silentBecause_ = cancelled ? StartScreen::Reason::Cancelled : StartScreen::Reason::Memory;
      loadOrgan(odf, true);
      return;
    }
    // Whatever organ is left, or none: drawn from the model as it now is. The
    // one before plays on when the file could not be read, its pages on other
    // screens with it.
    jamb_.rebuild();
    expression_.rebuild();
    console_.rebuild();
    if (combinations_ != nullptr) combinations_->panel().rebuild();
    if (couplersWindow_ != nullptr) couplersWindow_->panel().rebuild();
    if (learnInTurn_ != nullptr) learnInTurn_->panel().rebuild();
    if (proc_.loadedOrganFile() != juce::File()) restorePageWindows();
    return;
  }
  // A licence confirmed during this load is the organ's from now on: saved
  // once the organ is in place, so the next load does not ask again.
  if (result.licenceAsked || result.encryptedAsked) proc_.saveSettingsIfDirty();

  // Timed separately from the model: this is where the console artwork is
  // actually decoded, and on a set with a thousand bitmaps it can dominate a
  // load that has no audio in it at all.
  // The loading window stays up through it, saying so: it runs on this
  // thread, nothing paints meanwhile, and a window closed first left seconds
  // with the program looking stuck.
  proc_.beginConsoleBuild();
  if (loadWindow_ != nullptr)
    if (auto* dialog = dynamic_cast<LoadingDialog*>(loadWindow_->getContentComponent()))
      dialog->refreshNow();
  const double artStart = juce::Time::getMillisecondCounterHiRes();
  jamb_.rebuild();
  expression_.rebuild();
  // Each organ opens on its first console page, whichever page the one
  // before it was showing (#1138). The same organ loaded again, after a
  // setting or the licence answer, stays on its page.
  if (odf != consoleOdf_) console_.startOnFirstPage();
  consoleOdf_ = odf;
  console_.rebuild();
  if (combinations_ != nullptr) {
    combinations_->panel().rebuild();
    // Opened only as the player last left it. It used to open by itself on
    // any organ without pistons of its own, so it would be found, and popped
    // up on nearly every Open (#90); the Combinations button finds it.
    combinations_->place(getScreenBounds(), false);
  }
  if (couplersWindow_ != nullptr) couplersWindow_->panel().rebuild();
  if (learnInTurn_ != nullptr) learnInTurn_->panel().rebuild();
  juce::Logger::writeToLog(
      "load: artwork       " +
      juce::String(juce::Time::getMillisecondCounterHiRes() - artStart, 1) +
      " ms");
  proc_.endConsoleBuild();
  // Samples still to come are the status bar's to show: the console is the
  // player's from here (#1862).
  closeLoadWindow();

  takeInOrgan();
  offerConsoleProfile();

  // The organ's name is in the window title, so the bar says what the title
  // cannot: how much instrument arrived, and whether it has any audio.
  const auto& m = proc_.organModel();
  // Each part is a sentence of its own, so a language can word and order it
  // as it needs to; they are joined by commas.
  juce::StringArray parts;
  parts.add(TRANS("%1 stops").replace("%1", juce::String(m.stops.size())));
  parts.add(TRANS("%1 ranks").replace("%1", juce::String(m.ranks.size())));
  if (graphicsOnly) {
    // "0 samples (0 MB)" reads as a set that failed to load. Say what was
    // actually asked for, so a silent console is not mistaken for a broken one.
    parts.add(TRANS("graphics only - no audio loaded"));
  } else {
    parts.add(TRANS("%1 samples (%2 MB)")
                  .replace("%1", juce::String(result.samples.loaded))
                  .replace("%2", juce::String(proc_.sampleLibrary().residentBytes() / (1024 * 1024))));
    // Which ones, in the log: a count alone says nothing to act on (#90).
    for (const auto& f : result.samples.missingFiles)
      juce::Logger::writeToLog("samples: missing " + juce::String(f));
    if (result.samples.missingFileCount > static_cast<int>(result.samples.missingFiles.size()))
      juce::Logger::writeToLog("samples: and " +
                               juce::String(result.samples.missingFileCount - static_cast<int>(result.samples.missingFiles.size())) +
                               " more missing");
    for (const auto& f : result.samples.failedFiles) {
      const auto why = result.samples.failedWhy.find(f);
      juce::Logger::writeToLog("samples: unreadable " + juce::String(f) +
                               (why != result.samples.failedWhy.end() ? ": " + juce::String(why->second) : juce::String()));
    }
    if (result.samples.standIns > 0)
      juce::Logger::writeToLog("samples: " + juce::String(result.samples.standIns) +
                               " standard noises played as generated ones");
    if (result.samples.missing > 0)
      parts.add(TRANS("%1 missing (named in the log)").replace("%1", juce::String(result.samples.missing)));
    if (result.samples.failed > 0)
      parts.add(TRANS("%1 unreadable (named in the log)").replace("%1", juce::String(result.samples.failed)));
    if (result.samples.encrypted > 0)
      parts.add(TRANS("%1 encrypted").replace("%1", juce::String(result.samples.encrypted)));
    if (result.samples.licensed > 0)
      parts.add(TRANS("%1 awaiting a licence").replace("%1", juce::String(result.samples.licensed)));
  }
  status_ = parts.joinIntoString(", ");
  if (!graphicsOnly && result.incomplete)
    status_ += "  -  " + (result.stoppedByPlayer ? TRANS("INCOMPLETE (load cancelled)")
                          : result.memoryLow     ? TRANS("INCOMPLETE (memory low)")
                                                 : TRANS("INCOMPLETE (memory limit)"));
  const int percent = result.samples.wanted > 0
                          ? juce::roundToInt(100.0 * result.samples.loaded / result.samples.wanted)
                          : 0;
  if (!graphicsOnly && result.incomplete && result.stoppedByPlayer) {
    // Cancel keeps what was read: the status line says how much, and the
    // stops whose samples arrived play.
  } else if (!graphicsOnly && result.incomplete && result.memoryLow) {
    juce::AlertWindow::showMessageBoxAsync(
        juce::MessageBoxIconType::WarningIcon, TRANS("Only part of this organ fits"),
        TRANS("%1 of %2 samples (%3%) were loaded before the memory free on this computer ran "
              "low. Loading stopped there, with %4 GB kept free for the program and the "
              "system. The organ plays, but some stops or notes will be silent.\n\n"
              "To load all of it: close other programs, leave out perspectives or stops in "
              "Organ settings, or load 16-bit samples, hold samples compressed or stream the "
              "release tails in Settings > Sample loading.")
            .replace("%1", juce::String(result.samples.loaded))
            .replace("%2", juce::String(result.samples.wanted))
            .replace("%3", juce::String(percent))
            .replace("%4", juce::String(mp::memoryReserveBytes() / (1024.0 * 1024.0 * 1024.0), 1)) +
            memoryStopFigures(result));
  } else if (!graphicsOnly && result.incomplete) {
    juce::AlertWindow::showMessageBoxAsync(
        juce::MessageBoxIconType::WarningIcon, TRANS("Only part of this organ fits"),
        TRANS("%1 of %2 samples (%3%) were loaded before the memory limit (%4 GB) was "
              "reached. The organ plays, but some stops or notes will be silent.\n\n"
              "To load all of it: leave out perspectives or stops in Organ settings, load "
              "16-bit samples or stream the release tails in Settings > Sample loading, or "
              "raise the limit in Settings > Performance if this computer has the memory to spare.")
            .replace("%1", juce::String(result.samples.loaded))
            .replace("%2", juce::String(result.samples.wanted))
            .replace("%3", juce::String(percent))
            .replace("%4", juce::String(proc_.memoryLimitBytes() / (1024.0 * 1024.0 * 1024.0), 1)) +
            memoryStopFigures(result));
  } else if (!graphicsOnly && result.samples.licensed > 0 && !proc_.licenceConfirmed()) {
    // Asked already, before any sample was read, and answered no: said, not
    // asked again. Only a load that could not ask is asked now.
    if (result.licenceAsked) top_.setStatus(status_ + "  -  " + TRANS("licensed samples not loaded"));
    else askForLicence();
  } else if (!graphicsOnly && result.samples.loaded == 0 && result.samples.encrypted > 0) {
    juce::AlertWindow::showMessageBoxAsync(
        juce::MessageBoxIconType::WarningIcon, TRANS("This organ's samples are encrypted"),
        TRANS("All %1 of its samples are encrypted (.hbw/.hbx) for the program they were made "
              "for, and Masterpiece cannot play them. The console loads, but the organ "
              "makes no sound.")
            .replace("%1", juce::String(result.samples.encrypted)));
  } else if (!graphicsOnly && result.samples.otherCompressed > 0) {
    juce::AlertWindow::showMessageBoxAsync(
        juce::MessageBoxIconType::WarningIcon, TRANS("This organ's samples are in another program's format"),
        TRANS("%1 of its samples are stored in the compressed format of the program the set was made for, "
              "which Masterpiece cannot read. The pipes they belong to are silent. Samples installed as "
              "uncompressed WAV files play in Masterpiece.")
            .replace("%1", juce::String(result.samples.otherCompressed)));
  } else if (!graphicsOnly && result.samples.failed > 0) {
    // The organ plays, with holes in it. Without this the only sign was a
    // line in the log and pipes that stay silent for no visible reason.
    juce::String which;
    for (size_t i = 0; i < result.samples.failedFiles.size() && i < 3; ++i)
      which << juce::String(result.samples.failedFiles[i]) << "\n";
    juce::String fix =
        which.contains(" is damaged") || which.contains(": damaged")
            ? TRANS("The archive they come from is damaged, usually by a download that was cut "
                    "short or corrupted. Test it in 7-Zip or WinRAR, and download it again.")
            : TRANS("The files are damaged or not sample files Masterpiece can read. Installing "
                    "the organ again usually puts them right.");
    // No plurals in the translation files: one sentence for a single file,
    // another for several.
    showWithLog(TRANS("Some samples could not be read"),
                (result.samples.failed == 1
                     ? TRANS("1 sample file was unreadable, so the pipes it belongs to are silent. "
                             "The organ plays without it.")
                     : TRANS("%1 sample files were unreadable, so the pipes they belong to are "
                             "silent. The organ plays without them.")
                           .replace("%1", juce::String(result.samples.failed))) +
                    "\n\n" + which + "\n" + fix);
  } else if (!graphicsOnly && result.samples.missing > 0) {
    // Files the definition names and the disk does not have: an organ
    // installed in part, or a package left out. Only the log said so, and
    // the stops with none of their samples stayed still under a click (#1211).
    juce::String which;
    for (size_t i = 0; i < result.samples.missingFiles.size() && i < 3; ++i)
      which << juce::String(result.samples.missingFiles[i]) << "\n";
    showWithLog(TRANS("Some samples are missing"),
                (result.samples.missingFileCount == 1
                     ? TRANS("1 sample file named by the organ was not found, so the pipes it belongs "
                             "to are silent. A stop with none of its samples does not respond.")
                     : TRANS("%1 sample files named by the organ were not found, so the pipes they "
                             "belong to are silent. A stop with none of its samples does not respond.")
                           .replace("%1", juce::String(result.samples.missingFileCount))) +
                    "\n\n" + which + "\n" +
                    TRANS("The organ was installed in part, or a package it needs is missing. "
                          "Installing the organ again, with every package it needs, usually puts it right."));
  }
  // Said once per organ while the program runs: the file is the player's and
  // stays as it is, so the player is the one to decide (#1640).
  if (const int unknown = proc_.midiMapUnknownManuals(); unknown > 0) {
    static std::set<juce::String> told;
    if (told.insert(odf.getFullPathName()).second)
      juce::AlertWindow::showMessageBoxAsync(
          juce::MessageBoxIconType::InfoIcon, TRANS("Check the MIDI mapping"),
          (unknown == 1 ? TRANS("The saved MIDI mapping for this organ has 1 assignment to a manual this "
                                "organ does not have.")
                        : TRANS("The saved MIDI mapping for this organ has %1 assignments to manuals this "
                                "organ does not have.")
                              .replace("%1", juce::String(unknown))) +
              "\n\n" +
              TRANS("These assignments do nothing, and the file is left as it is. You can change the "
                    "assignments in the Organ menu, MIDI."));
  }
  top_.setStatus(status_);

  if (onOrganLoaded)
    onOrganLoaded(m.organName.empty()
                      ? MasterpieceProcessor::organTitle(odf)
                      : juce::String(m.organName));
  if (!graphicsOnly) MasterpieceProcessor::rememberDefinition(odf);
  if (!graphicsOnly && perfCheckAfterLoad_) {
    perfCheckAfterLoad_ = false;
    runFirstPerfCheck();
  }
  if (silent) startScreen_.show(odf, *silent);
  if (then) then();
}

void MasterpieceEditor::paint(juce::Graphics& g) {
  g.fillAll(windowBackground());
}

void MasterpieceEditor::showUpdateNotice(const juce::String& latest) { updateNotice_.show(latest); }

void MasterpieceEditor::resized() {
  // The band and the status line take their room from `r`; full screen, the
  // console keeps the whole window and the band is laid over it.
  auto r = getLocalBounds();
  auto statusStrip = r.removeFromBottom(20);
  if (updateNotice_.isVisible()) {
    // Clear of the window's resize corner, which covers the strip's last
    // pixels and would hide the notice's close button.
    auto noticeArea = statusStrip;
    noticeArea.removeFromRight(20);
    updateNotice_.setBounds(noticeArea.removeFromRight(std::min(updateNotice_.preferredWidth(), noticeArea.getWidth())));
    statusStrip.setRight(updateNotice_.getX());
  }
  resetCounters_.setBounds(statusStrip.removeFromLeft(juce::jmin(statusStrip.getWidth(),
                                                                  textButtonTextWidth(resetCounters_) + 16)));
  if (cancelFill_.isVisible())
    cancelFill_.setBounds(statusStrip.removeFromLeft(juce::jmin(statusStrip.getWidth(), textButtonTextWidth(cancelFill_) + 16)));
  // The way back to a closed player bar, clear of the window's corner grip.
  openPlayerBar_.setVisible(!proc_.showPlayerBar() && !fullScreen_);
  if (openPlayerBar_.isVisible()) {
    statusStrip.removeFromRight(20);
    openPlayerBar_.setBounds(statusStrip.removeFromRight(juce::jmin(statusStrip.getWidth(), 40)));
  }
  top_.statusLabel().setBounds(statusStrip);

  // One band for every control. These are the editor's own children rather
  // than the bar's, so they are placed into the right of the same strip and
  // the bar lays itself out in whatever is left -- no reparenting, and the
  // status line absorbs the difference.
  juce::TextButton* const menuButtons[] = {&fileMenu_,       &organMenu_,  &viewMenu_,
                                           &settingsButton_, &windowMenu_, &helpMenu_};
  std::array<int, kMenuCount> menuText{};
  for (size_t i = 0; i < menuText.size(); ++i)
    menuText[i] = macMenuBar_ ? -1 : textButtonTextWidth(*menuButtons[i]);
  readTopBarSetting();
  std::vector<TopBarItem> barItems;
  for (const auto& key : topBarKeys_) barItems.push_back({key, topBarExtras_.width(key, kMobile)});
  const auto band = layoutTopBand(r, menuText, kMobile, &barItems);
  for (size_t i = 0; i < topBarKeys_.size(); ++i)
    if (auto* c = topBarExtras_.find(topBarKeys_[i])) c->setBounds(band.items[i].reduced(2));
  for (size_t i = 0; i < menuText.size(); ++i) menuButtons[i]->setBounds(band.menus[i].reduced(2));
  if (menuBar_ != nullptr) {
    static_cast<MenuBarLook&>(*menuLook_).setWidths(band.menus);
    menuBar_->setBounds(band.menus.front().getUnion(band.menus.back()).reduced(0, 2));
    menuBar_->resized();  // in a bar of the same size too
  }
  panicButton_.setBounds(band.panic.reduced(2));
  saveStateButton_.setBounds(band.save.reduced(2));
  tuningButton_.setBounds(band.tuning.reduced(2));
  stepNext_.setBounds(band.stepNext.reduced(2));
  stepFrame_.setBounds(band.stepFrame.reduced(2));
  stepPrev_.setBounds(band.stepPrev.reduced(2));
  setter_.setBounds(band.setter.reduced(2));
  top_.setBounds(band.bar);

  fullScreenBack_.setVisible(fullScreen_ && fullScreenBand_);
  exitFullScreen_.setVisible(fullScreen_ && fullScreenBand_);
  if (fullScreen_) {
    std::vector<juce::Component*> bandParts = {&top_,        &fileMenu_,     &organMenu_,      &viewMenu_,
                                               &settingsButton_, &windowMenu_, &helpMenu_,     &panicButton_,
                                               &saveStateButton_, &tuningButton_, &stepPrev_,  &stepFrame_,
                                               &stepNext_,   &setter_};
    for (const auto& key : topBarKeys_)
      if (auto* c = topBarExtras_.find(key)) bandParts.push_back(c);
    top_.statusLabel().setBounds({});
    resetCounters_.setBounds({});
    cancelFill_.setBounds({});
    updateNotice_.setBounds({});
    if (fullScreenBand_) {
      // The band over the top of the console, and the way out under its
      // right end.
      const int bandBottom = r.getY();
      fullScreenBack_.setBounds(0, 0, getWidth(), bandBottom);
      fullScreenBack_.toFront(false);
      for (auto* c : bandParts) c->toFront(false);
      if (menuBar_ != nullptr) menuBar_->toFront(false);
      const int w = textButtonTextWidth(exitFullScreen_) + 24;
      exitFullScreen_.setBounds(getWidth() - w - 8, bandBottom + 6, w, 28);
      exitFullScreen_.toFront(false);
      fullScreenBandBottom_ = exitFullScreen_.getBottom() + 6;
    } else {
      for (auto* c : bandParts) c->setBounds({});
      if (menuBar_ != nullptr) menuBar_->setBounds({});
      fullScreenBandBottom_ = 0;
    }
    // A newer version shows here too, at the top right over the console: its
    // 30 seconds used to run out with no place on the screen.
    if (updateNotice_.isVisible()) {
      const int w = std::min(updateNotice_.preferredWidth(), getWidth() - 16);
      updateNotice_.setBounds(getWidth() - w - 8, fullScreenBandBottom_ + 6, w, 24);
      updateNotice_.toFront(false);
    }
    r = getLocalBounds();
  }

  // The arranging view lies over the bar and, for as long as it is open,
  // over the top of the console.
  if (topBarEditor_ != nullptr) {
    std::vector<std::string> offered;
    for (const auto& key : topBarCatalogue())
      if (topBarOffers(key)) offered.push_back(key);
    const int bandBottom = band.stacked ? 2 * kTopBandHeight : kTopBandHeight;
    topBarEditor_->setBar(topBarKeys_, band.items, bandBottom, std::move(offered));
    topBarEditor_->setBounds(0, 0, getWidth(), topBarEditor_->heightFor(getWidth()));
    topBarEditor_->toFront(false);
  }

  // The player bar takes the bottom of the window, full screen too: the
  // console and the keyboard share what is left.
  playerBar_.setVisible(proc_.showPlayerBar());
  if (playerBar_.isVisible()) {
    playerBar_.setBounds(r.removeFromBottom(PlayerBar::heightIn(getHeight())));
    playerBar_.toFront(false);
    playerBar_.showFrame(stepFrame_);
  }

  // The tabs keep a strip of their own, and only when there is more than one
  // page to choose between -- so a single-page organ shows one row in total.
  bool otherTabs = !panelTabs_.empty();
#if MP_HAS_SCORE
  otherTabs = otherTabs || scoreTab_ >= 0;
#endif
  pageTabs_.setVisible(view_.kind != MainView::Kind::StopList &&
                       (console_.pageCount() > 1 || otherTabs));
  if (pageTabs_.isVisible()) pageTabs_.setBounds(r.removeFromTop(28));

  startScreen_.setBounds(r);

  manual_.setVisible(showingKeyboard_ && manual_.getNumItems() > 1);
  keyboard_.setVisible(showingKeyboard_);
  if (showingKeyboard_) {
    auto keys = r.removeFromBottom(96);
    if (manual_.isVisible())
      manual_.setBounds(keys.removeFromTop(24).removeFromLeft(200).reduced(2));
    keyboard_.setBounds(keys);
    // Size the keys to the window rather than leaving a blank half: the
    // default key width leaves the component short of its own bounds.
    if (keys.getWidth() > 0)
      keyboard_.setKeyWidth(juce::jmax(
          8.0f, static_cast<float>(keys.getWidth()) / 52.0f));
  }
  // Collapsed, the strip takes no width at all -- it used to remove 120px
  // whether or not the organ had a single enclosure to show in it.
  const bool swellVisible = showingSwell_ && expression_.shoeCount() > 0;
  expression_.setVisible(swellVisible);
  if (swellVisible) expression_.setBounds(r.removeFromRight(120));

  for (size_t i = 0; i < panels_.size(); ++i)
    if (panelWindows_[i] == nullptr) panels_[i]->setVisible(false);
#if MP_HAS_SCORE
  if (score_ != nullptr && scoreWindow_ == nullptr) score_->setVisible(false);
#endif
  // What the view says, and only that. setView() has checked that a panel or
  // the score shown here is not in a window of its own.
  const MainView view = showable(view_);
  if (view.kind == MainView::Kind::Panel) {
    consoleView_.setVisible(false);
    jambView_.setVisible(false);
    auto& panel = *panels_[static_cast<size_t>(view.panel)];
    panel.setBounds(r);
    panel.setVisible(true);
    return;
  }
#if MP_HAS_SCORE
  if (view.kind == MainView::Kind::Score) {
    consoleView_.setVisible(false);
    jambView_.setVisible(false);
    score_->setBounds(r);
    score_->setVisible(true);
    return;
  }
#endif
  // The plain list of stops, over the console or in place of a console the
  // organ does not draw: the way in for a player who cannot see the console.
  const bool console = view.kind == MainView::Kind::Console;
  consoleView_.setVisible(console);
  jambView_.setVisible(!console);
  if (console) {
    // The layout follows the shape of the room the console has (#366): a
    // portrait layout when it is taller than it is wide, the main one when
    // it is wider. A layout chosen by hand holds until the shape turns.
    if (console_.layoutCount() > 1 && !r.isEmpty()) {
      const int tall = r.getHeight() > r.getWidth() ? 1 : 0;
      if (tall != shapeTall_) {
        shapeTall_ = tall;
        const int chosen = console_.layoutForShape(tall == 1);
        if (chosen != console_.layout()) {
          console_.setLayout(chosen);
        }
      }
    }
    // Scale the artwork to fit rather than scrolling a 1536x864 console
    // through a smaller window. JUCE routes mouse events back through the
    // transform, so drawstops stay clickable at any zoom.
    const auto art = console_.artworkBounds();
    consoleArea_ = r;
    if (art.getWidth() <= 0 || art.getHeight() <= 0) {
      consoleHolder_.setSize(console_.getRight(), console_.getBottom());
      consoleView_.setBounds(r);
    } else {
      console_.setTransform({});
      console_.setBounds(0, 0, art.getRight(), art.getBottom());
      // Scale UP as well as down. The old cap at 1.0 meant a console drawn
      // smaller than the window sat at its native size with a band of dead
      // background beside it, which read as part of the program rather than
      // as empty space.
      //
      // Uniformly, and never to fill the width exactly: the console is a
      // photograph of a real instrument, so stretching it to the window's
      // aspect would visibly distort the case and the keys. Whichever
      // dimension runs out first sets the size. A small panel of its own is
      // magnified as the console is, and no further.
      const float scale = console_.fitScale(r, proc_.smallPagesFill());
      // The artwork is drawn from its own top-left, so a page whose drawing
      // does not start at the origin keeps no band of nothing beside it.
      console_.setTransform(ConsoleView::artworkTransform(art, scale));

      // Centre by moving the VIEWPORT, not the console inside it: a viewport
      // positions its own viewed component, so a translation applied to the
      // console is overwritten the moment the viewport lays out. Sizing the
      // viewport to the scaled artwork and centring that leaves the spare
      // width split evenly either side instead of banked in one strip.
      const int w = juce::roundToInt(static_cast<float>(art.getWidth()) * scale);
      const int h = juce::roundToInt(static_cast<float>(art.getHeight()) * scale);
      consoleHolder_.setBounds(0, 0, w, h);
      consoleView_.setViewPosition(0, 0);
      consoleView_.setBounds(
          r.withSizeKeepingCentre(juce::jmin(w, r.getWidth()),
                                  juce::jmin(h, r.getHeight())));
    }
  } else {
    jambView_.setBounds(r);
    const int jambWidth = jambView_.getWidth() - 12;
    jamb_.setSize(jambWidth, jamb_.heightFor(jambWidth));
  }
}

// ---- panels (#237) ---------------------------------------------------------

void MasterpieceEditor::loadPanels() {
  for (auto& w : panelWindows_) w.reset();
  for (auto& p : panels_) removeChildComponent(p.get());
  panels_.clear();
  panelWindows_.clear();
  // The panels are read again: none of them is on screen.
  if (view_.kind == MainView::Kind::Panel) view_ = baseView();
  if (underList_.kind == MainView::Kind::Panel) underList_ = baseView();
  auto layouts = loadPanelLayouts(proc_);
  // An organ with no panel gets one when every organ opens on its stops. It
  // is written down once the player saves it.
  const auto openOn = proc_.organsOpenOn();
  juce::Rectangle<int> beside;
  if (layouts.empty() && openOn != OrgansOpenOn::Console && proc_.loadedOrganFile() != juce::File()) {
    if (openOn == OrgansOpenOn::TwoPanels && pagesCanFloat()) beside = besideScreen();
    if (const auto sections = panelSections(proc_); !sections.empty())
      layouts = openingPanels(sections, !beside.isEmpty());
  }
  for (size_t i = 0; i < layouts.size(); ++i) {
    panels_.push_back(std::make_unique<PanelView>(proc_, static_cast<int>(i), layouts[i]));
    panelWindows_.emplace_back();
    auto* view = panels_.back().get();
    const int index = static_cast<int>(i);
    wirePanel(index);
    addChildComponent(*view);
    if (layouts[i].detached && !kMobile) setPanelDetached(index, true);
    if (auto& w = panelWindows_[i]; w != nullptr && !beside.isEmpty()) w->setBounds(beside);
  }
}

juce::Rectangle<int> MasterpieceEditor::besideScreen() const {
  const auto& displays = juce::Desktop::getInstance().getDisplays();
  const auto* here = displays.getDisplayForRect(getScreenBounds());
  // A title bar above it, and the frame at its edges.
  for (const auto& d : displays.displays)
    if (here != nullptr && &d != here) return d.userArea.reduced(8).withTrimmedTop(32);
  return {};
}

void MasterpieceEditor::rebuildPageTabs() {
  // What the window shows stays as it was once the tabs are made again: a
  // panel put back from its window, or a tab renamed, leaves it where it was.
  // A panel or the score gone into a window of its own leaves the base view.
  pageTabs_.clearTabs();
  pageTabPages_.clear();
  for (int i = 0; i < console_.pageCount(); ++i)
    if (!proc_.tabHidden(console_.pageName(i))) pageTabPages_.push_back(i);
  // Every page hidden: all come back, so the strip always has the console.
  if (pageTabPages_.empty())
    for (int i = 0; i < console_.pageCount(); ++i) pageTabPages_.push_back(i);
  for (int page : pageTabPages_)
    addStyledTab(pageTabs_, console_.pageName(page), juce::Colour(0xff2a2f3a));
  panelTabs_.clear();
  for (size_t i = 0; i < panels_.size(); ++i)
    if (panelWindows_[i] == nullptr && !panels_[i]->layout().tabHidden) {
      panelTabs_.push_back(static_cast<int>(i));
      addStyledTab(pageTabs_, panels_[i]->title(), juce::Colour(0xff3a3326));
    }
#if MP_HAS_SCORE
  scoreTab_ = -1;
  if (score_ != nullptr && scoreWindow_ == nullptr) {
    scoreTab_ = pageTabs_.getNumTabs();
    addStyledTab(pageTabs_, TRANS("Score"), juce::Colour(0xff26333a));
  }
#endif
  underList_ = showable(underList_);
  setView(view_);
  // The tabs were made again: their pop-out icons with them.
  addPopOutIcons();
  resized();
}

void MasterpieceEditor::hidePageTab(int page) {
  if (page < 0 || page >= console_.pageCount() || pageTabPages_.size() < 2) return;
  proc_.setTabHidden(console_.pageName(page), true);
  // Off the page hidden, to the first page still on the strip.
  if (view_.kind == MainView::Kind::Console && console_.currentPage() == page)
    for (int p : pageTabPages_)
      if (p != page) {
        console_.setPage(p);
        break;
      }
  rebuildPageTabs();
}

void MasterpieceEditor::setPanelTabHidden(int index, bool hidden) {
  if (index < 0 || index >= static_cast<int>(panels_.size())) return;
  auto& panel = *panels_[static_cast<size_t>(index)];
  if (panel.layout().tabHidden == hidden) return;
  panel.setTabHidden(hidden);
  auto layouts = loadPanelLayouts(proc_);
  if (index < static_cast<int>(layouts.size())) {
    layouts[static_cast<size_t>(index)].tabHidden = hidden;
    savePanelLayouts(proc_, layouts);
  }
  rebuildPageTabs();
}

void MasterpieceEditor::savePanels() {
  std::vector<PanelLayout> layouts;
  for (size_t i = 0; i < panels_.size(); ++i) {
    if (auto& w = panelWindows_[i]; w != nullptr) panels_[i]->setWindowBounds(w->getBounds());
    layouts.push_back(panels_[i]->layout());
  }
  if (savePanelLayouts(proc_, layouts))
    for (auto& p : panels_) p->markSaved();
}

void MasterpieceEditor::savePanelPlace(int index) {
  // During a load the layouts are the next organ's.
  if (loading_ || index < 0 || index >= static_cast<int>(panels_.size())) return;
  auto& window = panelWindows_[static_cast<size_t>(index)];
  if (window == nullptr) return;
  const auto b = window->getBounds();
  panels_[static_cast<size_t>(index)]->keepWindowPlace(b);
  auto layouts = loadPanelLayouts(proc_);
  if (index >= static_cast<int>(layouts.size())) return;
  auto& l = layouts[static_cast<size_t>(index)];
  if (l.x == b.getX() && l.y == b.getY() && l.w == b.getWidth() && l.h == b.getHeight()) return;
  l.x = b.getX();
  l.y = b.getY();
  l.w = b.getWidth();
  l.h = b.getHeight();
  savePanelLayouts(proc_, layouts);
}

void MasterpieceEditor::addPanel() {
  if (static_cast<int>(panels_.size()) >= kMaxPanels) return;
  const int index = static_cast<int>(panels_.size());
  panels_.push_back(std::make_unique<PanelView>(proc_, index, PanelLayout{}));
  panelWindows_.emplace_back();
  auto* view = panels_.back().get();
  wirePanel(index);
  addChildComponent(*view);
  savePanels();
  rebuildPageTabs();
  // Straight to the new panel's tab, from the stop list too.
  setView({MainView::Kind::Panel, index});
}

void MasterpieceEditor::wirePanel(int index) {
  auto& view = *panels_[static_cast<size_t>(index)];
  view.setIndex(index);
  view.onSave = [this] { savePanels(); };
  view.onRenamed = [this, index] {
    if (auto& w = panelWindows_[static_cast<size_t>(index)]; w != nullptr)
      w->setName(juce::String(proc_.organModel().organName) + " - " +
                 panels_[static_cast<size_t>(index)]->title());
    rebuildPageTabs();
  };
  view.onDetachToggle = [this, index] {
    setPanelDetached(index, panelWindows_[static_cast<size_t>(index)] == nullptr);
  };
}

void MasterpieceEditor::deletePanel(int index) {
  if (index < 0 || index >= static_cast<int>(panels_.size()) || settingsHeld(proc_)) return;
  panelWindows_[static_cast<size_t>(index)].reset();
  removeChildComponent(panels_[static_cast<size_t>(index)].get());
  panels_.erase(panels_.begin() + index);
  panelWindows_.erase(panelWindows_.begin() + index);
  // The panels after it move up a place: from a panel, back to the base view.
  if (view_.kind == MainView::Kind::Panel) view_ = baseView();
  if (underList_.kind == MainView::Kind::Panel) underList_ = baseView();
  // The remaining panel is renumbered; its callbacks name its new place.
  for (size_t i = 0; i < panels_.size(); ++i) wirePanel(static_cast<int>(i));
  savePanels();
  rebuildPageTabs();
}

void MasterpieceEditor::setPanelDetached(int index, bool detached) {
  if (index < 0 || index >= static_cast<int>(panels_.size()) || kMobile) return;
  auto& view = *panels_[static_cast<size_t>(index)];
  auto& window = panelWindows_[static_cast<size_t>(index)];
  if (detached && window == nullptr) {
    removeChildComponent(&view);
    view.setDetached(true);
    window = std::make_unique<PanelWindow>(
        juce::String(proc_.organModel().organName) + " - " + view.title(), view);
    window->onClose = [this, index] { setPanelDetached(index, false); };
    // Found by its window: a panel deleted before it moves the others along.
    window->onPlaced = [this, w = window.get()] {
      for (size_t i = 0; i < panelWindows_.size(); ++i)
        if (panelWindows_[i].get() == w) savePanelPlace(static_cast<int>(i));
    };
    window->addKeyListener(this);
    view.setVisible(true);
    showInPlace(*window);
  } else if (!detached && window != nullptr) {
    view.setWindowBounds(window->getBounds());
    window->clearContentComponent();
    window.reset();
    view.setDetached(false);
    addChildComponent(view);
  }
  rebuildPageTabs();
}

#if MP_HAS_SCORE
namespace {
// The score panel's window: every button, maximise included. Closing it puts
// the panel back among the tabs.
class ScoreWindow : public juce::DocumentWindow {
public:
  ScoreWindow(const juce::String& title, juce::Component& content, std::function<void()> onClose)
      : juce::DocumentWindow(title, juce::Colour(0xff15171c), juce::DocumentWindow::allButtons),
        onClose_(std::move(onClose)) {
    setUsingNativeTitleBar(true);
    setResizable(true, true);
    setContentNonOwned(&content, false);
  }
  void closeButtonPressed() override {
    if (onClose_) onClose_();
  }

private:
  std::function<void()> onClose_;
};
}  // namespace

void MasterpieceEditor::showScore() {
  if (score_ == nullptr) {
    score_ = std::make_unique<ScorePanel>(proc_);
    score_->setDetachable(!kMobile);
    score_->onDetachToggle = [this] { setScoreDetached(scoreWindow_ == nullptr); };
    addChildComponent(*score_);
    rebuildPageTabs();
  }
  if (scoreWindow_ != nullptr) {
    scoreWindow_->toFront(true);
    return;
  }
  setView({MainView::Kind::Score, -1});
}

void MasterpieceEditor::setScoreDetached(bool detached) {
  if (score_ == nullptr || kMobile) return;
  if (detached && scoreWindow_ == nullptr) {
    removeChildComponent(score_.get());
    score_->setDetached(true);
    scoreWindow_ = std::make_unique<ScoreWindow>(
        juce::String(proc_.organModel().organName) + " - " + TRANS("Score"), *score_,
        [this] { setScoreDetached(false); });
    if (scoreWindowBounds_.getWidth() > 100) scoreWindow_->setBounds(scoreWindowBounds_);
    else scoreWindow_->centreWithSize(1100, 760);
    // Over the console's window, when the player asks (#1012).
    // Above the console only: not over other programs (#1427).
    auto keepOnTop = [this](bool top) {
      if (scoreWindow_ == nullptr) return;
      if (top)
        scoreWindow_->getProperties().set(kFollowsFront, true);
      else
        scoreWindow_->getProperties().remove(kFollowsFront);
      scoreWindow_->setAlwaysOnTop(top && juce::Process::isForegroundProcess());
    };
    keepOnTop(score_->keptOnTop());
    score_->onKeepOnTop = keepOnTop;
    score_->setVisible(true);
    scoreWindow_->setVisible(true);
    // The score's tab goes: from it, back to the base view.
    rebuildPageTabs();
  } else if (!detached && scoreWindow_ != nullptr) {
    scoreWindowBounds_ = scoreWindow_->getBounds();
    scoreWindow_->clearContentComponent();
    scoreWindow_.reset();
    score_->setDetached(false);
    addChildComponent(*score_);
    rebuildPageTabs();
    showScore();
  }
}
#endif

void MasterpieceEditor::showPanel(int index) {
  if (index < 0 || index >= static_cast<int>(panels_.size())) return;
  if (auto& w = panelWindows_[static_cast<size_t>(index)]; w != nullptr) {
    w->toFront(true);
    return;
  }
  // A hidden panel chosen in the View menu gets its tab back.
  setPanelTabHidden(index, false);
  // From the stop list too, and from the plain list of an organ without
  // artwork.
  setView({MainView::Kind::Panel, index});
}

void MasterpieceEditor::togglePanel() {
  if (panels_.empty()) {
    addPanel();
    return;
  }
  if (view_.kind == MainView::Kind::Panel) {
    // Back to the console page that was showing, or to the plain list of an
    // organ that draws no console.
    setView(baseView());
    return;
  }
  showPanel(0);
}

// ---- the main window's view ------------------------------------------------

MasterpieceEditor::MainView MasterpieceEditor::baseView() const {
  // Before any organ, the console's place, as it always was.
  const bool organ = proc_.loadedOrganFile() != juce::File();
  return {console_.hasArtwork() || !organ ? MainView::Kind::Console : MainView::Kind::StopList, -1};
}

MasterpieceEditor::MainView MasterpieceEditor::showable(MainView view) const {
  switch (view.kind) {
    case MainView::Kind::Console:
      return baseView();
    case MainView::Kind::StopList:
      return view;
    case MainView::Kind::Panel:
      if (view.panel >= 0 && view.panel < static_cast<int>(panels_.size()) &&
          panelWindows_[static_cast<size_t>(view.panel)] == nullptr &&
          !panels_[static_cast<size_t>(view.panel)]->layout().tabHidden)
        return view;
      return baseView();
    case MainView::Kind::Score:
#if MP_HAS_SCORE
      if (score_ != nullptr && scoreWindow_ == nullptr) return view;
#endif
      return baseView();
  }
  return baseView();
}

MasterpieceEditor::MainView MasterpieceEditor::viewForTab(int tab) const {
  const int pages = static_cast<int>(pageTabPages_.size());
  if (tab >= 0 && tab < pages) return {MainView::Kind::Console, -1};
  if (tab >= pages && tab - pages < static_cast<int>(panelTabs_.size()))
    return {MainView::Kind::Panel, panelTabs_[static_cast<size_t>(tab - pages)]};
#if MP_HAS_SCORE
  if (scoreTab_ >= 0 && tab == scoreTab_) return {MainView::Kind::Score, -1};
#endif
  return baseView();
}

int MasterpieceEditor::tabForView(const MainView& view) const {
  const int pages = static_cast<int>(pageTabPages_.size());
  switch (view.kind) {
    case MainView::Kind::Console: {
      // A hidden page has no tab: none is current.
      const auto at = std::find(pageTabPages_.begin(), pageTabPages_.end(), console_.currentPage());
      return at == pageTabPages_.end() ? -1 : static_cast<int>(at - pageTabPages_.begin());
    }
    case MainView::Kind::Panel:
      for (size_t i = 0; i < panelTabs_.size(); ++i)
        if (panelTabs_[i] == view.panel) return pages + static_cast<int>(i);
      return -1;
    case MainView::Kind::Score:
#if MP_HAS_SCORE
      return scoreTab_;
#else
      return -1;
#endif
    case MainView::Kind::StopList:
      return -1;
  }
  return -1;
}

void MasterpieceEditor::setView(MainView view) {
  view = showable(view);
  if (view.kind == MainView::Kind::StopList && console_.hasArtwork()) {
    // Over a tab: that tab stays the strip's current one, to go back to.
    if (view_.kind != MainView::Kind::StopList) underList_ = view_;
    underList_ = showable(underList_);
    pageTabs_.setCurrentTabIndex(tabForView(underList_), false);
  } else {
    pageTabs_.setCurrentTabIndex(tabForView(view), false);
  }
  view_ = view;
  resized();
}

void MasterpieceEditor::showPage(int page) {
  if (page < 0 || page >= console_.pageCount()) return;
  console_.setPage(page);
  const MainView console{MainView::Kind::Console, -1};
  if (stopListOver()) {
    underList_ = console;
    pageTabs_.setCurrentTabIndex(tabForView(console), false);
    resized();
    return;
  }
  setView(console);
}

void MasterpieceEditor::addPanelItems(juce::PopupMenu& menu) {
  // The ticks read the view, as the layout does.
  const bool onPanel = view_.kind == MainView::Kind::Panel;
  [[maybe_unused]] const bool onScore = view_.kind == MainView::Kind::Score;
  const bool onConsole = view_.kind == MainView::Kind::Console;
  const bool onList = view_.kind == MainView::Kind::StopList;
  // Before any organ is loaded there are no stops to list or to put on a panel.
  const bool organ = proc_.loadedOrganFile() != juce::File();
  // The organ's own pages first, each by its name (#634); an organ that
  // draws no console has the stop list in their place.
  if (console_.hasArtwork() && console_.pageCount() > 0) {
    for (int i = 0; i < console_.pageCount() && i < 100; ++i)
      menu.addItem(1400 + i, console_.pageName(i), true, onConsole && console_.currentPage() == i);
  } else {
    menu.addItem(1002, TRANS("Stop list"), organ, organ && onList);
  }
  // Pages in windows of their own, for a second screen: the same as a
  // right-click on a page's tab, here where it can be found.
  if (pagesCanFloat() && console_.hasArtwork() && console_.pageCount() > 0) {
    juce::PopupMenu pages;
    for (int i = 0; i < console_.pageCount(); ++i)
      pages.addItem(300 + i, console_.pageName(i), true, pageWindowFor(i) != nullptr);
    menu.addSubMenu(TRANS("Open page in new window"), pages);
  }
  // Then what the program draws: the plain list of stops, for a player who
  // cannot see the console (the key that opens it is named in the manual),
  // the player's panels and the score.
  menu.addSeparator();
  if (console_.hasArtwork()) menu.addItem(15, TRANS("Stop list"), true, onList);
  for (size_t i = 0; i < panels_.size(); ++i)
    menu.addItem(1300 + static_cast<int>(i), panels_[i]->title(), true,
                 onPanel && view_.panel == static_cast<int>(i));
  // The first panel is the whole organ, every stop by division: what the
  // stop list showed, as big buttons to arrange and name.
  menu.addItem(1001, panels_.empty() ? TRANS("Panel of the whole organ") : TRANS("New panel"),
               organ && static_cast<int>(panels_.size()) < kMaxPanels);
  if (!panels_.empty()) {
    juce::PopupMenu edit;
    for (size_t i = 0; i < panels_.size(); ++i)
      edit.addItem(1200 + static_cast<int>(i), TRANS("Rename %1...").replace("%1", panels_[i]->title()));
    for (size_t i = 0; i < panels_.size(); ++i)
      edit.addItem(1100 + static_cast<int>(i), TRANS("Delete %1").replace("%1", panels_[i]->title()));
    menu.addSubMenu(TRANS("Rename or delete a panel"), edit);
  }
#if MP_HAS_SCORE
  menu.addItem(16, TRANS("Score"), true, onScore || scoreWindow_ != nullptr);
#endif
}

void MasterpieceEditor::panelItemChosen(int r) {
  if (r == 1001) {
    if (!settingsHeld(proc_)) addPanel();
  } else if (r == 1002) {
    // The plain list of an organ that draws no console, from a panel or the
    // score.
    setView(baseView());
  } else if (r >= 1400) {
    // One of the organ's pages: back to the console, on that page, from the
    // stop list too.
    if (r - 1400 < console_.pageCount()) {
      // A hidden page chosen here gets its tab back (#1293).
      if (proc_.tabHidden(console_.pageName(r - 1400))) {
        proc_.setTabHidden(console_.pageName(r - 1400), false);
        console_.setPage(r - 1400);
        rebuildPageTabs();
      }
      console_.setPage(r - 1400);
    }
    setView({MainView::Kind::Console, -1});
  } else if (r >= 1300) showPanel(r - 1300);
  else if (r >= 1200) panels_[static_cast<size_t>(r - 1200)]->askForTitle();
  else if (r >= 1100) deletePanel(r - 1100);
}

void MasterpieceEditor::toggleKeyboard() {
  showingKeyboard_ = !showingKeyboard_;
  resized();
}

void MasterpieceEditor::toggleStopList() {
  if (!console_.hasArtwork()) {
    // The list is the window's base view, back from a panel or the score:
    // the keyboard focus goes to the first stop, and the screen reader reads
    // it.
    if (view_.kind != MainView::Kind::StopList) setView(baseView());
    jamb_.focusFirstStop();
    return;
  }
  // Over the tab that was showing, and back to it.
  setView(view_.kind == MainView::Kind::StopList ? underList_ : MainView{MainView::Kind::StopList, -1});
  if (view_.kind == MainView::Kind::StopList) jamb_.focusFirstStop();
}

void MasterpieceEditor::chooseViewItemForTest(int id) {
  // As the View menu's callback does.
  if (id >= 1000) panelItemChosen(id);
  if (id == 15) toggleStopList();
#if MP_HAS_SCORE
  if (id == 16) showScore();
#endif
  if (id == 31) arrangeTopBar(topBarEditor_ == nullptr);
}

juce::String MasterpieceEditor::drawnForTest() const {
  for (size_t i = 0; i < panels_.size(); ++i)
    if (panelWindows_[i] == nullptr && panels_[i]->isVisible()) return "panel " + juce::String(static_cast<int>(i));
#if MP_HAS_SCORE
  if (score_ != nullptr && scoreWindow_ == nullptr && score_->isVisible()) return "score";
#endif
  if (jambView_.isVisible()) return "stop list";
  if (consoleView_.isVisible()) return "console " + juce::String(console_.currentPage());
  return "nothing";
}

void MasterpieceEditor::toggleProgramCouplers() {
  // The organ's own setting, the one on Organ settings > Loading, saved for
  // this organ before it is loaded again with it.
  proc_.setProgramCouplers(!proc_.programCouplers());
  proc_.saveSettings();
  reloadOrgan();
}

void MasterpieceEditor::toggleBassCouplers() {
  proc_.setBassCouplers(!proc_.bassCouplers());
  proc_.saveSettings();
  reloadOrgan();
}

void MasterpieceEditor::toggleSwell() {
  showingSwell_ = !showingSwell_;
  proc_.setShowExpressionPedals(showingSwell_);
  resized();
}

MasterpieceEditor::MenuChoice MasterpieceEditor::fileMenu() {
  // Organs and settings files: what is opened and saved.
  juce::PopupMenu menu;
  menu.addItem(1, TRANS("Open organ..."));
  // The same organ as another definition: a perspective, or full and light.
  const juce::File loaded = proc_.loadedOrganFile();
  const auto versions = MasterpieceProcessor::organVersions(loaded);
  if (versions.size() > 1) {
    juce::PopupMenu other;
    for (int i = 0; i < versions.size(); ++i)
      other.addItem(100 + i, MasterpieceProcessor::organTitle(versions[i]), versions[i] != loaded,
                    versions[i] == loaded);
    menu.addSubMenu(TRANS("Other versions of this organ"), other);
  }
#if MP_HAS_SCORE
  // A score straight from the start (#1012): the score panel, and its file.
  menu.addItem(40, TRANS("Open score..."));
#endif
  // A phone or a tablet has no folder to save a file to that this can reach.
  if (!kMobile) {
    // An organ's packages put in the organs folder, and taken out (#1024).
    menu.addSeparator();
    menu.addItem(30, TRANS("Install organ package..."));
    menu.addItem(31, TRANS("Uninstall organ..."));
    menu.addSeparator();
    menu.addItem(20, TRANS("Import settings..."));
    menu.addItem(21, TRANS("Export settings..."));
    menu.addItem(22, TRANS("Export organ settings..."), !loaded.getFullPathName().isEmpty());
  }
  // The application's own way out (#591), the same path as the window's close
  // button. A plug-in's host owns quitting; on a Mac it is in the app menu.
#if !JUCE_MAC
  if (!kMobile && juce::JUCEApplicationBase::isStandaloneApp()) {
    menu.addSeparator();
#if JUCE_WINDOWS
    menu.addItem(6, TRANS("Exit"));
#else
    menu.addItem(6, TRANS("Quit"));
#endif
  }
#endif
  return {menu,
                     [safe = juce::Component::SafePointer<MasterpieceEditor>(this), versions](int c) {
                       if (safe == nullptr || c == 0) return;
                       if (c == 1) safe->showOpenMenu();
#if MP_HAS_SCORE
                       if (c == 40) {
                         safe->showScore();
                         if (safe->score_ != nullptr) safe->score_->openScoreDialog();
                       }
#endif
                       if ((c == 20 || c == 31) && settingsHeld(safe->proc_)) return;
                       if (c == 20) safe->importSettings();
                       if (c == 21) safe->exportSettings(true);
                       if (c == 22) safe->exportSettings(false);
                       if (c == 30 || c == 31) {
                         auto open = [safe](const juce::File& f) {
                           if (safe != nullptr) safe->loadOrgan(f);
                         };
                         if (c == 30) InstallPanel::showInstall(safe->proc_, open);
                         else InstallPanel::showUninstall(safe->proc_, open);
                       }
                       if (c == 6)
                         if (auto* app = juce::JUCEApplicationBase::getInstance())
                           app->systemRequestedQuit();
                       if (c >= 100 && c - 100 < versions.size()) safe->loadOrgan(versions[c - 100]);
                     }};
}

// One entry for a section with one page, a submenu for the others, as the
// window has them. Entry `first` + i opens the i-th page returned.
static juce::StringArray addSections(juce::PopupMenu& menu,
                                     const std::vector<std::pair<juce::String, juce::StringArray>>& sections,
                                     int first, bool enabled) {
  juce::StringArray pages;
  for (const auto& [section, names] : sections) {
    if (names.isEmpty()) {
      menu.addItem(first + pages.size(), section + "...", enabled);
      pages.add(section);
      continue;
    }
    juce::PopupMenu sub;
    for (const auto& name : names) {
      sub.addItem(first + pages.size(), name + "...", enabled);
      pages.add(name);
    }
    menu.addSubMenu(section, sub, enabled);
  }
  return pages;
}

MasterpieceEditor::MenuChoice MasterpieceEditor::organMenu() {
  // The organ that is loaded: its settings, its tuning, its combinations.
  // With its drive away the organ still plays from memory.
  const bool loaded = proc_.loadedOrganFile() != juce::File();
  juce::PopupMenu menu;
  // Every tab of Organ settings, each opening it there (#844); no entry for
  // the window as such, as in the Settings menu (#1271).
  const juce::StringArray organTabs =
      addSections(menu, OrganSettingsWindow::sections(juce::JUCEApplicationBase::isStandaloneApp()), 40, loaded);
  menu.addSeparator();
  menu.addItem(2, TRANS("Temperament and tuning..."), loaded);
  menu.addItem(3, TRANS("Combinations"), loaded && combinations_ != nullptr,
               combinations_ != nullptr && combinations_->isVisible());
  // The program couplers (#468) live on Organ settings > Loading and in the
  // Couplers window (#842).
  menu.addSeparator();
  menu.addItem(5, TRANS("Reload organ"), loaded);
  menu.addItem(12, TRANS("Save starting stops"), loaded);
  menu.addItem(6, TRANS("Copy settings from another organ..."), loaded && !kMobile);
  menu.addItem(13, TRANS("Clear organ settings..."), loaded);
  // The console's tabs mapped one after another (#866).
  menu.addItem(9, TRANS("Learn MIDI in turn..."), loaded);
  menu.addItem(11, TRANS("Console profile..."));
  menu.addItem(10, TRANS("Map from console profile..."), loaded && activeConsoleProfile().existsAsFile());
  // A licence confirmed for this organ can be taken back here.
  if (proc_.organModel().hasLicensedSamples) {
    menu.addSeparator();
    menu.addItem(7, TRANS("Licence accepted"), true, proc_.licenceConfirmed());
  }
  menu.addSeparator();
  menu.addItem(8, TRANS("All notes off"));
  return {menu,
                     [safe = juce::Component::SafePointer<MasterpieceEditor>(this), organTabs](int c) {
                       if (safe == nullptr || c == 0) return;
                       // The entries that change the organ's setup.
                       if ((c == 6 || (c >= 9 && c <= 13)) && settingsHeld(safe->proc_)) return;
                       if (c == 1 && safe->onOrganSettings) safe->onOrganSettings();
                       if (c >= 40 && c - 40 < organTabs.size() && safe->onOrganSettingsTab)
                         safe->onOrganSettingsTab(organTabs[c - 40]);
                       if (c == 12)
                         safe->top_.setStatus(safe->proc_.saveCurrentState() ? TRANS("Starting stops saved")
                                                                             : TRANS("Could not save"));
                       if (c == 2) safe->tuningButton_.triggerClick();
                       if (c == 3) safe->toggleCombinations();
                       if (c == 5) safe->reloadOrgan();
                       if (c == 6) safe->copySettingsFrom();
                       if (c == 13) safe->clearOrganSettings();
                       if (c == 9) safe->showLearnInTurn();
                       if (c == 10) safe->showProfileMatches();
                       if (c == 11) safe->showConsoleProfile();
                       if (c == 8) safe->proc_.releaseAllKeys();
                       if (c == 7) {
                         if (safe->proc_.licenceConfirmed()) {
                           safe->proc_.setLicenceConfirmed(false);
                           safe->proc_.saveSettingsIfDirty();
                           safe->reloadOrgan();
                         } else {
                           safe->askForLicence();
                         }
                       }
                     }};
}

void MasterpieceEditor::fitWindowToPage() {
  const auto art = console_.artworkBounds();
  auto* top = getTopLevelComponent();
  if (art.getWidth() <= 0 || art.getHeight() <= 0 || consoleArea_.isEmpty() || top == nullptr) return;
  // Everything the window shows besides the page: its bars and strips, the
  // frame the system draws around it, and the window's own edges.
  const auto frame = top->getPeer() != nullptr ? top->getPeer()->getFrameSize() : juce::BorderSize<int>();
  const int besideW = top->getWidth() - consoleArea_.getWidth() + frame.getLeftAndRight();
  const int besideH = top->getHeight() - consoleArea_.getHeight() + frame.getTopAndBottom();
  // The page at 100%, or at the largest size that fits the screen it is on.
  const auto* screen = juce::Desktop::getInstance().getDisplays().getDisplayForRect(top->getScreenBounds());
  const auto usable = screen != nullptr ? screen->userArea : top->getScreenBounds();
  const float scale = juce::jmin(
      1.0f, static_cast<float>(usable.getWidth() - besideW) / static_cast<float>(art.getWidth()),
      static_cast<float>(usable.getHeight() - besideH) / static_cast<float>(art.getHeight()));
  const int w = juce::roundToInt(static_cast<float>(art.getWidth()) * scale);
  const int h = juce::roundToInt(static_cast<float>(art.getHeight()) * scale);
  // The window is sized and placed, in the middle of its screen; the
  // editor follows it.
  const int outerW = besideW + w, outerH = besideH + h;
  top->setBounds(usable.getCentreX() - outerW / 2 + frame.getLeft(),
                 usable.getCentreY() - outerH / 2 + frame.getTop(),
                 outerW - frame.getLeftAndRight(), outerH - frame.getTopAndBottom());
}

MasterpieceEditor::MenuChoice MasterpieceEditor::viewMenu() {
  // What the window shows, and the windows beside it.
  juce::PopupMenu menu;
  addPanelItems(menu);
  menu.addSeparator();
  if (expression_.shoeCount() > 0) menu.addItem(11, TRANS("Expression pedals"), true, showingSwell_);
  menu.addItem(12, TRANS("Keyboard"), true, showingKeyboard_);
  menu.addItem(13, TRANS("Highlight played keys"), true, proc_.showPlayedKeys());
  // Sizes for a touch screen or for reading from the bench (#1271, #1221).
  {
    const juce::String sizes[] = {TRANS("Normal"), TRANS("Large"), TRANS("Larger")};
    juce::PopupMenu stopList, pistons;
    for (int s = 0; s <= MasterpieceProcessor::kMaxViewSize; ++s) {
      stopList.addItem(24 + s, sizes[s], true, proc_.stopListSize() == s);
      pistons.addItem(28 + s, sizes[s], true, proc_.pistonSize() == s);
    }
    menu.addSubMenu(TRANS("Stop list size"), stopList);
    menu.addSubMenu(TRANS("Piston size"), pistons);
  }
  menu.addItem(27, TRANS("Large frame number"), true, proc_.bigFrameNumber());
  menu.addItem(19, TRANS("Player bar"), true, proc_.showPlayerBar());
  menu.addItem(31, TRANS("Arrange top bar..."), !fullScreen_, topBarEditor_ != nullptr);
  // Each item its own number: the handler below runs every branch that
  // matches, so a shared number does two things at once. 15 is the stop list.
  menu.addItem(17, TRANS("Scale small pages to fit"), true, proc_.smallPagesFill());
  // The window in front, when it is a detached page or panel (#1431).
  auto* front = frontDetachedWindow();
  auto* frontPage = dynamic_cast<PageWindow*>(front);
  const bool frontFull = front != nullptr ? front->isFullScreen() : fullScreen_;
  menu.addItem(18, TRANS("Fit window to page"), front != nullptr ? frontPage != nullptr && !frontFull : !fullScreen_);
  menu.addItem(21, TRANS("Remember window positions"), true, proc_.rememberWindowPlaces());
  // The window in front again: a jamb on a touch screen beside a main window
  // worked with a mouse.
  auto* frontPanel = frontPanelView();
  if (!touchInput())
    menu.addItem(22, TRANS("Touch screen"), true,
                 frontPage != nullptr    ? frontPage->touch()
                 : frontPanel != nullptr ? frontPanel->layout().touch
                                         : proc_.touchScreen());
  if (onFullScreen) {
    juce::PopupMenu::Item full(TRANS("Full screen"));
    full.setID(20).setTicked(frontFull);
    full.shortcutKeyDescription = "F11";
    menu.addItem(std::move(full));
  }
  // The console's layouts. The window picks one for its shape on its own;
  // this is for choosing by hand.
  if (console_.hasArtwork() && console_.layoutCount() > 1) {
    juce::PopupMenu layouts;
    for (int i = 0; i < console_.layoutCount() && i < 100; ++i)
      layouts.addItem(200 + i, layoutNames_[i], true, console_.layout() == i);
    menu.addSubMenu(TRANS("Console layout"), layouts);
  }
  // The tool windows beside the console are in the Window menu.
  return {menu,
                     [safe = juce::Component::SafePointer<MasterpieceEditor>(this)](int c) {
                       if (safe == nullptr || c == 0) return;
                       if (c >= 1000) safe->panelItemChosen(c);
                       if (c == 15) safe->toggleStopList();
                       if (c == 11) safe->toggleSwell();
                       if (c == 12) safe->toggleKeyboard();
#if MP_HAS_SCORE
                       if (c == 16) safe->showScore();
#endif
                       if (c == 13) {
                         safe->proc_.setShowPlayedKeys(!safe->proc_.showPlayedKeys());
                         safe->console_.repaint();
                       }
                       if (c == 17) {
                         safe->proc_.setSmallPagesFill(!safe->proc_.smallPagesFill());
                         safe->resized();
                       }
                       if (c == 18) {
                         if (auto* w = safe->frontDetachedWindow()) {
                           if (auto* page = dynamic_cast<PageWindow*>(w)) page->fitWindowToPage();
                         } else {
                           safe->fitWindowToPage();
                         }
                       }
                       if (c >= 24 && c <= 26) {
                         safe->proc_.setStopListSize(c - 24);
                         safe->resized();
                       }
                       if (c >= 28 && c <= 30) {
                         safe->proc_.setPistonSize(c - 28);
                         if (safe->combinations_ != nullptr) safe->combinations_->panel().relayout();
                       }
                       if (c == 19) {
                         safe->proc_.setShowPlayerBar(!safe->proc_.showPlayerBar());
                         safe->resized();
                       }
                       if (c == 31) safe->arrangeTopBar(safe->topBarEditor_ == nullptr);
                       if (c == 27) {
                         safe->proc_.setBigFrameNumber(!safe->proc_.bigFrameNumber());
                         safe->stepFrame_.repaint();
                       }
                       if (c == 20) {
                         if (auto* w = safe->frontDetachedWindow())
                           w->setFullScreen(!w->isFullScreen());
                         else
                           safe->setFullScreen(!safe->fullScreen_);
                       }
                       if (c == 22) {
                         if (auto* page = dynamic_cast<PageWindow*>(safe->frontDetachedWindow())) {
                           page->setTouch(!page->touch());
                         } else if (auto* panel = safe->frontPanelView()) {
                           panel->setTouch(!panel->layout().touch);
                         } else {
                           safe->proc_.setTouchScreen(!safe->proc_.touchScreen());
                           safe->console_.setTouchInput(safe->proc_.touchScreen() || touchInput());
                           setMainTouch(safe->proc_.touchScreen());
                         }
                       }
                       if (c == 21) {
                         safe->proc_.setRememberWindowPlaces(!safe->proc_.rememberWindowPlaces());
                         setRememberWindowPlaces(safe->proc_.rememberWindowPlaces());
                       }
                       if (c >= 200 && c < 300) safe->chooseLayout(c - 200);
                       if (c >= 300 && c < 1000 && c - 300 < safe->console_.pageCount()) {
                         if (auto* w = safe->pageWindowFor(c - 300)) safe->closePageWindow(w);
                         else safe->openPageWindow(c - 300);
                       }
                     }};
}

MasterpieceEditor::MenuChoice MasterpieceEditor::windowMenu() {
  // The tool windows beside the console, each ticked while it is open: they
  // were the last items of the View menu, which now holds only what the main
  // window shows. Each opens or closes as it did there.
  juce::PopupMenu menu;
  menu.addItem(19, TRANS("Couplers"), true, couplersWindow_ != nullptr && couplersWindow_->isVisible());
  menu.addItem(5, TRANS("Recorder"), true, recorderWindow_ != nullptr && recorderWindow_->isVisible());
  menu.addItem(23, TRANS("Metronome"), true, metronomeWindow_ != nullptr && metronomeWindow_->isVisible());
  menu.addItem(22, TRANS("Tuner"), true, tunerWindow_ != nullptr && tunerWindow_->isVisible());
  menu.addItem(14, TRANS("Split keyboard"), true, splitWindow_ != nullptr && splitWindow_->isVisible());
  menu.addItem(24, TRANS("Statistics"), true, statisticsWindow_ != nullptr && statisticsWindow_->isVisible());
  menu.addItem(28, TRANS("MIDI monitor"), true, midiMonitorWindow_ != nullptr && midiMonitorWindow_->isVisible());
  menu.addItem(25, TRANS("Performance check"), true, perfCheckWindow_ != nullptr && perfCheckWindow_->isVisible());
  menu.addItem(26, TRANS("Virtual displays"), true,
               virtualDisplaysWindow_ != nullptr && virtualDisplaysWindow_->isVisible());
  menu.addItem(27, TRANS("Controllers"), true, controllersWindow_ != nullptr && controllersWindow_->isVisible());
  return {menu,
                     [safe = juce::Component::SafePointer<MasterpieceEditor>(this)](int c) {
                       if (safe == nullptr || c == 0) return;
                       if (c == 19) safe->toggleCouplers();
                       if (c == 5) safe->toggleRecorder();
                       if (c == 23)
                         safe->showMetronome(safe->metronomeWindow_ == nullptr ||
                                             !safe->metronomeWindow_->isVisible());
                       if (c == 22) safe->toggleTuner();
                       if (c == 24) safe->toggleStatistics();
                       if (c == 28) safe->toggleMidiMonitor();
                       if (c == 14) safe->toggleSplitKeyboard();
                       if (c == 25) safe->togglePerfCheck();
                       if (c == 26) safe->toggleVirtualDisplays();
                       if (c == 27) safe->toggleControllers();
                     }};
}

void MasterpieceEditor::chooseLayout(int index) {
  if (index < 0 || index >= console_.layoutCount()) return;
  console_.setLayout(index);
  resized();
}

MasterpieceEditor::MenuChoice MasterpieceEditor::settingsMenu() {
  // The program and the player's console: the sections of the settings window
  // with their pages. A plug-in's host owns the devices, and its window has no
  // pages for them. The metronome is a window of its own, in the Window menu
  // (#1180), and Preferences is part of General.
  juce::PopupMenu menu;
  const juce::StringArray tabs =
      addSections(menu, SettingsWindow::sections(juce::JUCEApplicationBase::isStandaloneApp()), 40, true);
  return {menu,
                     [safe = juce::Component::SafePointer<MasterpieceEditor>(this), tabs](int c) {
                       if (safe == nullptr || c < 40 || c - 40 >= tabs.size()) return;
                       if (safe->onSettingsTab) safe->onSettingsTab(tabs[c - 40]);
                       else if (safe->onSettings) safe->onSettings();
                     }};
}

MasterpieceEditor::MenuChoice MasterpieceEditor::helpMenu() {
  juce::PopupMenu menu;
  menu.addItem(1, TRANS("Documentation"));
  menu.addItem(2, TRANS("Release notes"));
  menu.addSeparator();
  menu.addItem(3, TRANS("Check for updates..."));
  menu.addItem(4, TRANS("Diagnostics..."), juce::JUCEApplicationBase::isStandaloneApp());
  menu.addSeparator();
  menu.addItem(5, TRANS("About Masterpiece"));
  return {menu,
                     [safe = juce::Component::SafePointer<MasterpieceEditor>(this)](int c) {
                       if (safe == nullptr || c == 0) return;
                       if (c == 1) juce::URL(kDocumentationUrl).launchInDefaultBrowser();
                       if (c == 2) juce::URL(kReleaseNotesUrl).launchInDefaultBrowser();
                       if (c == 3) safe->checkForUpdatesNow();
                       if (c == 4 && safe->onSettingsTab) safe->onSettingsTab(TRANS("Diagnostics"));
                       if (c == 5) safe->showAbout();
                     }};
}

// The entries of each menu that stand under a last entry More below a display
// mode, by the numbers their handlers know; a submenu by its first entry's.
// What is done once for an organ or for a console is there, what a player does
// every day stays in the menu itself.
static const std::map<int, DisplayMode>& menuLevels(size_t index) {
  constexpr auto standard = DisplayMode::Standard, advanced = DisplayMode::Advanced;
  static const std::map<int, DisplayMode> levels[] = {
      // File: settings files.
      {{20, standard}, {21, standard}, {22, standard}},
      // Organ: another organ's settings, this one's cleared, MIDI in turn, the
      // console's profile.
      {{6, advanced}, {13, advanced}, {9, standard}, {11, advanced}, {10, advanced}},
      // View: a panel's name, the keys' light, sizes, the top bar, the window.
      {{1200, standard}, {13, standard}, {24, standard}, {28, standard}, {27, advanced}, {31, advanced},
       {17, advanced}, {18, standard}, {21, advanced}},
      // Settings: every page, as in its window.
      {},
      // Window: statistics, MIDI monitor, virtual displays, controllers.
      {{24, advanced}, {28, standard}, {26, advanced}, {27, advanced}},
      // Help.
      {}};
  return levels[std::min(index, std::size(levels) - 1)];
}

int MasterpieceEditor::foldMenu(juce::PopupMenu& menu, size_t index, DisplayMode mode) {
  const auto& levels = menuLevels(index);
  juce::PopupMenu kept, more;
  int folded = 0;
  for (juce::PopupMenu::MenuItemIterator it(menu); it.next();) {
    const auto& item = it.getItem();
    if (item.isSeparator) {
      kept.addSeparator();
      continue;
    }
    int id = item.itemID;
    if (item.subMenu != nullptr)
      if (juce::PopupMenu::MenuItemIterator first(*item.subMenu); first.next()) id = first.getItem().itemID;
    const auto level = levels.find(id);
    const bool under = level != levels.end() && level->second > mode;
    (under ? more : kept).addItem(item);
    folded += under ? 1 : 0;
  }
  // For one or two entries More would save next to nothing.
  if (folded < 3) return 0;
  kept.addSeparator();
  kept.addSubMenu(TRANS("More"), more);
  menu = kept;
  return folded;
}

MasterpieceEditor::MenuChoice MasterpieceEditor::topMenu(size_t index) {
  auto choice = index == 0   ? fileMenu()
                : index == 1 ? organMenu()
                : index == 2 ? viewMenu()
                : index == 3 ? settingsMenu()
                : index == 4 ? windowMenu()
                             : helpMenu();
  foldMenu(choice.menu, index, proc_.displayMode());
  if (!macMenuBar_) fitMenu(choice.menu, roomBelowMenus(), getLookAndFeel());
  return choice;
}

int MasterpieceEditor::roomBelowMenus() const {
  const auto menus = menuBar_ != nullptr ? menuBar_->getScreenBounds() : fileMenu_.getScreenBounds();
  const auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForRect(menus);
  if (display == nullptr) return 0;
  const float scale = std::max(0.1f, juce::Component::getApproximateScaleFactorForComponent(this));
  return static_cast<int>(static_cast<float>(display->userArea.getBottom() - menus.getBottom()) / scale);
}

int MasterpieceEditor::fitMenu(juce::PopupMenu& menu, int room, juce::LookAndFeel& look) {
  const juce::PopupMenu::Options options;
  // The frame, and the few points the menu keeps from the screen's edge.
  room -= 2 * look.getPopupMenuBorderSizeWithOptions(options) + 8;
  if (room <= 0) return 1;
  std::vector<int> heights;
  int total = 0, tallest = 0;
  for (juce::PopupMenu::MenuItemIterator it(menu); it.next();) {
    const auto& item = it.getItem();
    int w = 0, h = 0;
    look.getIdealPopupMenuItemSizeWithOptions(item.text, item.isSeparator, 0, w, h, options);
    heights.push_back(h);
    total += h;
    tallest = std::max(tallest, h);
  }
  if (total <= room || tallest >= room) return 1;
  // Columns of about the same height, each at most one item over its share.
  int columns = 2;
  while (total / columns + tallest > room) ++columns;
  const int share = total / columns;
  int column = 0, made = 1;
  size_t i = 0;
  for (juce::PopupMenu::MenuItemIterator it(menu); it.next(); ++i) {
    column += heights[i];
    if (column < share || i + 1 == heights.size()) continue;
    it.getItem().shouldBreakAfter = true;
    column = 0;
    ++made;
  }
  return made;
}

void MasterpieceEditor::showTopMenu(size_t index) {
  juce::Component* const buttons[] = {&fileMenu_, &organMenu_, &viewMenu_, &settingsButton_, &windowMenu_, &helpMenu_};
  auto choice = topMenu(index);
  showMenu(choice.menu, juce::PopupMenu::Options().withTargetComponent(buttons[std::min(index, kMenuCount - 1)]),
           std::move(choice.act));
}

// The timer writes the live line four times a second: an answer to the player
// takes its place for eight seconds.
void MasterpieceEditor::showAnswer(const juce::String& text) {
  answerText_ = text;
  answerUntil_ = juce::Time::getMillisecondCounter() + 8000;
  top_.setStatus(text);
}

void MasterpieceEditor::checkForUpdatesNow() {
  showAnswer(TRANS("Checking for updates..."));
  checkForUpdateNow(proc_, [safe = juce::Component::SafePointer<MasterpieceEditor>(this)](
                               const juce::String& latest) {
    if (safe != nullptr) safe->showUpdateAnswer(latest);
  });
}

// The player asked, so a dialog answers: full screen has no status line.
void MasterpieceEditor::showUpdateAnswer(const juce::String& latest) {
  showAnswer({});
  const bool newer = latest.isNotEmpty() && isNewerVersion(latest, programVersion());
  auto options = juce::MessageBoxOptions()
                     .withIconType(juce::MessageBoxIconType::NoIcon)
                     .withTitle(TRANS("Check for updates..."))
                     .withMessage(updateAnswer(latest))
                     .withAssociatedComponent(this);
  if (newer) options = options.withButton(juce::MessageBoxButtonOptions(TRANS("Download"), 1).withPreferredAction());
  options = options.withButton(
      juce::MessageBoxButtonOptions(TRANS("Close"), 0).withRole(juce::MessageBoxButtonRole::cancel));
  juce::AlertWindow::showAsync(options, [](int button) {
    if (button == 1) juce::URL(kDownloadPageUrl).launchInDefaultBrowser();
  });
}

juce::String MasterpieceEditor::updateAnswer(const juce::String& latest) {
  if (latest.isEmpty()) return TRANS("No answer from the update server. Check the network and try again.");
  if (isNewerVersion(latest, programVersion())) return TRANS("Masterpiece %1 is out").replace("%1", latest);
  return TRANS("Masterpiece %1 is the latest version.").replace("%1", programVersion());
}

void MasterpieceEditor::showAbout() {
  juce::AlertWindow::showMessageBoxAsync(
      juce::MessageBoxIconType::NoIcon, TRANS("About Masterpiece"),
      "Masterpiece " + buildLabel() + "\n" + TRANS("Pipe organ sample player") +
          "\n\nmasterpieceorgan.com\n" + TRANS("Licence: GNU General Public License, version 3") + "\n\n" +
          TRANS("Headphone corrections: AutoEq, github.com/jaakkopasanen/AutoEq, "
                "Copyright (c) 2018-2022 Jaakko Pasanen, MIT licence"),
      TRANS("Close"), this);
}

void MasterpieceEditor::showConsolePage(int oneBased) {
  const int index = oneBased - 1;
  showPage(index);
}

void MasterpieceEditor::changeListenerCallback(juce::ChangeBroadcaster* src) {
  if (src == &pageTabs_) {
    // A tab pressed. The program moves the strip itself without a change
    // message (setView), so this is the player's choice.
    const int tab = pageTabs_.getCurrentTabIndex();
    // Kept for this organ: the next load opens here (#1271).
    proc_.setLastTab(pageTabs_.getCurrentTabName());
    const MainView chosen = viewForTab(tab);
    if (chosen.kind == MainView::Kind::Console) {
      showPage(pageTabPages_[static_cast<size_t>(tab)]);
      return;
    }
    if (stopListOver()) {
      underList_ = chosen;
      return;
    }
    if (!(chosen == view_)) setView(chosen);
  }
}

void MasterpieceEditor::timerCallback() {
  if (std::exchange(joinsLoad_, false) && loading_ && loadWindow_ == nullptr) {
    const auto name = juce::String::fromUTF8(proc_.loadingName().c_str());
    top_.setStatus(TRANS("Loading %1...").replace("%1", name));
    showLoadingDialog(name);
  }
  // The model is the loader's until the load ends: nothing reads it here.
  if (loading_) return;
  // The console's display, set up on the Display tab: only lines whose text
  // changed go out, so a steady display costs nothing.
  proc_.pumpLcdPanels();
  // The console follows the engine by itself, and repaints what changed. The
  // stop list follows the console, pistons and MIDI the same way (#56): it
  // used to show only what was clicked in it.
  jamb_.refresh();

  // The on-screen keyboard plays the chosen manual, whose channel the player
  // can move in Settings while the organ is loaded.
  if (manual_.getSelectedId() > 0) keyboard_.play(static_cast<Id>(manual_.getSelectedId()));

  // A MIDI learn that took (#1508): what was learned and the message that
  // came, brief, over the console and on the status line.
  if (proc_.learnedCount() != shownLearned_) {
    shownLearned_ = proc_.learnedCount();
    const auto& b = proc_.lastLearned();
    const juce::String text = MidiEventDialog::targetName(proc_, b.targetKind, b.targetId) +
                              juce::String::fromUTF8(" \xe2\x86\x90 ") + MidiEventDialog::describeIncoming(b);
    learnToast_.show(text, getLocalBounds());
    top_.setStatus(TRANS("Learned: %1").replace("%1", text));
  }

  // A learn onto a message that already works controls of other kinds
  // (#1654): Keep both, Move here or Cancel.
  if (const auto* conflict = proc_.learnConflict(); conflict != nullptr && !askingKeepBoth_) {
    askingKeepBoth_ = true;
    juce::Component::SafePointer<MasterpieceEditor> self(this);
    MidiEventDialog::askKeepBoth(proc_, conflict->learned, conflict->others,
                                 [self](MasterpieceProcessor::LearnChoice choice) {
                                   if (self == nullptr) return;
                                   self->askingKeepBoth_ = false;
                                   self->proc_.resolveLearnConflict(choice);
                                 });
  }

  // A voicing step pressed on the console, for the rank chosen on the
  // Voicing tab.
  if (const auto step = proc_.takeVoicingStep(); step != MidiTargetKind::None) proc_.applyVoicingStep(step);

  // A console piston pressed on a physical manual. Collected here because a
  // component may only be touched from the message thread.
  switch (proc_.takeConsoleAction()) {
    case MidiTargetKind::ConsoleNextPage:
      if (console_.pageCount() > 1) showPage((console_.currentPage() + 1) % console_.pageCount());
      break;
    case MidiTargetKind::ConsolePrevPage:
      if (console_.pageCount() > 1)
        showPage((console_.currentPage() + console_.pageCount() - 1) % console_.pageCount());
      break;
    case MidiTargetKind::ConsoleNextLayout:
      if (console_.layoutCount() > 1) chooseLayout((console_.layout() + 1) % console_.layoutCount());
      break;
    case MidiTargetKind::ConsoleToggleStopList:
      // The console's own stop-list piston: the first panel and back.
      togglePanel();
      break;
    case MidiTargetKind::ConsoleToggleKeyboard:
      toggleKeyboard();
      break;
    case MidiTargetKind::ConsoleToggleCombinations:
      toggleCombinations();
      break;
    case MidiTargetKind::TransposeUp:
      proc_.setTranspose(proc_.transpose() + 1);
      break;
    case MidiTargetKind::TransposeDown:
      proc_.setTranspose(proc_.transpose() - 1);
      break;
    case MidiTargetKind::TemperamentNext:
      proc_.stepTemperament(1);
      break;
    case MidiTargetKind::TemperamentPrev:
      proc_.stepTemperament(-1);
      break;
    default:
      break;
  }

  // A recorder button on the console, carried out here.
  if (const int asked = proc_.takeRecorderRequest(); asked != 0) {
    const auto saved = proc_.pressRecorderButton(asked == 1, MasterpieceProcessor::recordingsFolder());
    if (saved != juce::File())
      top_.setStatus(TRANS("The take was saved as %1").replace("%1", saved.getFileName()));
  }
  // The archive's take, written once it has ended.
  proc_.serviceArchive();

  // A voicing EQ preset asked for from MIDI, set here where its filters are
  // worked out, and named in the status line.
  if (const int asked = proc_.takeVoicingEqPresetRequest(); asked != 0) {
    const int id = asked > 0 ? (proc_.recallVoicingEqPreset(asked) ? asked : 0)
                             : proc_.stepVoicingEqPreset(asked == -1 ? 1 : -1);
    if (const auto* p = proc_.voicingEqPresets().find(id))
      top_.setStatus(TRANS("Voicing EQ: %1").replace("%1", voicingEqPresetName(*p)));
  }

  // A piston captured on the audio thread only raised a flag; the writing
  // happens here, where a file write is allowed. Combinations are the
  // player's own work and losing them to a crash would be unforgivable, so
  // this saves as soon as it sees one rather than at shutdown.
  proc_.saveCombinationsIfDirty();
  // The same for the per-organ settings and anything just learned: raised on
  // whichever thread changed it, written here, where a file write is allowed.
  proc_.saveSettingsIfDirty();
  proc_.splitKeyboard().service();
  // A temperament, a quit or a power-off a MIDI button asked for.
  proc_.serviceMidiRequests();
  proc_.saveMidiMapIfDirty();
  proc_.saveMasterGainIfDirty();
  proc_.saveGlobalIfDirty();
  proc_.saveRememberedStateIfSettled();

  // The sequencer's frame, out of the frames holding anything. With Set on
  // the next step is always open: stepping on is how a sequence grows.
  const auto& seq = proc_.playerCombinations();
  const int last = seq.lastUsedFrame();
  const bool capturing = proc_.captureMode();
  // As levels of generals (#1246): the level and the general of it.
  const bool levels = proc_.simpleMode() || proc_.stepperLevels();
  // The level and the general as two large numbers in their own colours,
  // to read from the bench; the label's text says it in words.
  const auto [levelPart, placePart] = proc_.combinationParts();
  const bool place = levels && !levelPart.empty();
  juce::String levelNumber, placeNumber;
  if (place) {
    levelNumber = juce::String(levelPart.substr(1));
    // A level just chosen has a dash until a general is pressed (#1655).
    placeNumber = placePart.front() == 'G' ? juce::String(placePart.substr(1)) : juce::String("-");
  } else if (levels) {
    // Before the first general: the level and a dash (#1640).
    levelNumber = juce::String(juce::jmax(1, seq.generalLevel()));
    placeNumber = "-";
  } else {
    // The sequencer: the frame alone, dashes before the first (#1640).
    placeNumber = seq.frame() == 0
                      ? juce::String("---")
                      : juce::String::formatted("%03d", PlayerCombinations::shownNumber(seq.frame()));
  }
  if (!stepFrame_.large || stepFrame_.levelNumber != levelNumber || stepFrame_.placeNumber != placeNumber) {
    stepFrame_.large = true;
    stepFrame_.levelNumber = levelNumber;
    stepFrame_.placeNumber = placeNumber;
    stepFrame_.repaint();
  }
  if (place)
    stepFrame_.setText((placeNumber == "-" ? TRANS("Level %1") : TRANS("Level %1, general %2"))
                           .replace("%1", levelNumber)
                           .replace("%2", placeNumber),
                       juce::dontSendNotification);
  else
    // No frame chosen yet: a dash, never frame 0's shown number (-01).
    stepFrame_.setText(last == 0 && seq.frame() == 0
                           ? TRANS("No frames")
                           : TRANS("Frame %1 / %2")
                                 .replace("%1", seq.frame() == 0
                                                    ? juce::String("-")
                                                    : juce::String::formatted(
                                                          "%03d", PlayerCombinations::shownNumber(seq.frame())))
                                 .replace("%2", juce::String::formatted(
                                                    "%03d", PlayerCombinations::shownNumber(
                                                                juce::jmax(last, seq.frame())))),
                       juce::dontSendNotification);
  // View > Large frame number: the number alone, the whole line in the tip.
  {
    const bool big = proc_.bigFrameNumber();
    if (stepFrame_.big != big) {
      if (big) frameTip_ = stepFrame_.getTooltip();
      else stepFrame_.setTooltip(frameTip_);
      stepFrame_.big = big;
      stepFrame_.repaint();
    }
    if (big) {
      const juce::String whole = stepFrame_.getText();
      if (stepFrame_.getTooltip() != whole) stepFrame_.setTooltip(whole);
      if (!place)
        stepFrame_.setText(seq.frame() == 0
                                   ? juce::String("-")
                                   : juce::String::formatted("%03d", PlayerCombinations::shownNumber(seq.frame())),
                         juce::dontSendNotification);
    }
  }
  stepPrev_.setEnabled(seq.frame() > 1);
  // Every frame is there (#1245): the next one too, set or not.
  stepNext_.setEnabled(seq.frame() < PlayerCombinations::kMaxFrames);
  setter_.setToggleState(capturing, juce::dontSendNotification);
  if (playerBar_.isVisible()) playerBar_.showFrame(stepFrame_);
  // The bar as the settings hold it: another window or a settings file put
  // back may have changed it.
  if (topBarSeen_ != proc_.topBar() || lockSeen_ != proc_.settingsLock().on()) resized();
  topBarExtras_.refresh(fullScreen_);
  {
    const auto where = proc_.storeTargetName();
    const juce::String tip =
        capturing ? TRANS("Set is on from the console or the combinations window: "
                          "pistons store. Press to let it go.")
        : where.empty() ? TRANS("Set: choose a piston or a step, draw the stops, "
                                "then press Set to store them there")
                        : TRANS("Set: store what is drawn into %1").replace("%1", juce::String(where));
    if (setter_.getTooltip() != tip) setter_.setTooltip(tip);
  }
  {
    const auto tuning = TuningPanel::summary(proc_);
    if (tuningButton_.getButtonText() != tuning) tuningButton_.setButtonText(tuning);
    // The player bar shows the crescendo's step while it is on.
    tuningButton_.setStepText(proc_.showPlayerBar() ? juce::String()
                                                    : crescendoStepText(proc_.crescendoStepShown()));
    // The small figure says nothing by itself (D#1754): the tip names it.
    const juce::String tip = tuningTooltip(tuningButton_.stepText());
    if (tuningButton_.getTooltip() != tip) tuningButton_.setTooltip(tip);
  }

  // Above the console while this program is in front, and not above anyone
  // else's windows when it is not. Not on Linux, where each change remakes
  // the window: there it is settled when the window opens (showFloating).
  if (kLiveOnTop && combinations_ != nullptr && combinations_->isVisible()) {
    const bool front = combinations_->onTopNow();
    if (combinations_->isAlwaysOnTop() != front) combinations_->setAlwaysOnTop(front);
  }
  // Every other floating window, and the score kept on top (#1427).
  followFront(floatsNow(), combinations_.get());

  // The swell strip follows a pedal moved over MIDI.
  if (expression_.isVisible()) expression_.refresh();

  // Voice count is the honest health readout: it says whether drawing a stop
  // and pressing a key actually produced sound.
  const auto& stats = proc_.voiceStats();
  juce::String live = status_;
  if (live.isNotEmpty()) live += "  |  ";
  live += TRANS("voices %1").replace("%1", juce::String(stats.activeVoices));
  if (const int highest = proc_.highestVoices(); highest > 0)
    live += ", " + TRANS("highest %1").replace("%1", juce::String(highest));
  // Lowered while the computer falls behind (#1388), with what it held in time.
  if (const int cap = proc_.autoVoiceCap(); cap > 0)
    live += ", " + TRANS("limit %1, %2 held in time")
                       .replace("%1", juce::String(cap))
                       .replace("%2", juce::String(proc_.voicesHeldInTime()));
  // The organ plays while the rest of its samples come in: first in the line,
  // beside the button that ends it.
  const auto coming = proc_.samplesFilling();
  if (const bool filling = coming.samples > 0 && !loading_; filling != cancelFill_.isVisible()) {
    cancelFill_.setVisible(filling);
    resized();
  }
  if (coming.samples > 0)
    live = TRANS("reduced performance while loading: %1%").replace(
               "%1", juce::String(100 - juce::roundToInt(100.0 * static_cast<double>(coming.bytes) /
                                                        static_cast<double>(std::max<int64_t>(1, coming.bytesTotal))))) +
           "  |  " + live;
  else if (const auto disk = proc_.samplesLeftOnDisk(); disk.samples > 0)
    live += "  |  " + TRANS("%1 % in memory, the rest on disk")
                          .replace("%1", juce::String(100 - juce::roundToInt(100.0 * static_cast<double>(disk.bytes) /
                                                                             static_cast<double>(std::max<int64_t>(1, disk.bytesTotal)))));
  else if (proc_.samplesOutOfMemory())
    live += "  |  " + TRANS("memory full; some pipes stay silent");
  else if (proc_.samplesFillFailed())
    live += "  |  " + TRANS("some samples could not be read; load the organ again");
  // The organ plays while its samples are saved for next time (#120).
  // How far along, and how long is left once a few seconds give a rate to
  // go by: on a large organ this is minutes, and a bare "saving..." for that
  // long reads as stuck.
  if (proc_.cacheWriting()) {
    const double f = proc_.cacheWriteFraction();
    const double now = juce::Time::getMillisecondCounterHiRes();
    if (cacheSaveStartMs_ <= 0.0 && f >= 0.0) {
      cacheSaveStartMs_ = now;
      cacheSaveStartFraction_ = f;
    }
    live += "  |  " + (proc_.migratesCache() ? TRANS("migrating the sample cache") : TRANS("creating the sample cache"));
    if (f >= 0.0) {
      live += ": " + juce::String(juce::roundToInt(f * 100.0)) + "%";
      const double elapsed = (now - cacheSaveStartMs_) / 1000.0;
      const double moved = f - cacheSaveStartFraction_;
      if (elapsed > 3.0 && moved > 0.01) {
        const int left = juce::roundToInt(elapsed / moved * (1.0 - f));
        live += ", " + (left >= 90 ? TRANS("about %1 min left").replace("%1", juce::String((left + 30) / 60))
                                   : TRANS("about %1 s left").replace("%1", juce::String(juce::jmax(1, left))));
      }
    } else {
      live += "...";
    }
  } else {
    cacheSaveStartMs_ = 0.0;
    // A cache that could not be written is said, until the next load (#519).
    switch (proc_.cacheWriteFailure()) {
      case SampleLibrary::CacheFailure::DiskFull:
        live += "  |  " + TRANS("sample cache not saved: the disk is full");
        break;
      case SampleLibrary::CacheFailure::Failed:
        live += "  |  " + TRANS("sample cache not saved");
        break;
      case SampleLibrary::CacheFailure::None:
        break;
    }
  }
  if (stats.startsDropped > 0)
    live += ", " + TRANS("dropped %1").replace("%1", juce::String(stats.startsDropped));
  if (stats.samplesMissing > 0)
    live += ", " + TRANS("no audio %1").replace("%1", juce::String(stats.samplesMissing));

  // Audio that did not keep time: each late block is a glitch the player
  // heard, and the log says how late, so a report can say why (#120).
  const auto load = proc_.takeAudioLoad();
  worstBlockSinceLog_ = juce::jmax(worstBlockSinceLog_, load.worstPercent);
  if (load.late > 0) live += ", " + TRANS("late blocks %1").replace("%1", juce::String(load.late));
  // A streamed release the disk did not deliver in time goes quiet partway.
  // Said here, with what to do about it: the Loading tab's count is out of
  // sight, and whether a machine can stream is only known by playing (#120).
  if (proc_.streamReleases())
    if (const auto under = proc_.streamUnderruns(); under > 0)
      live += ", " + TRANS("streamed releases fell behind %1x: turn off \"Releases from disk\" in Sample loading")
                         .replace("%1", juce::String(under));
  const auto now = juce::Time::getMillisecondCounter();
  // A device's note that reached no manual, for eight seconds after the last
  // one: a console nobody has set up is silent, and this says why.
  {
    const auto unplayed = proc_.lastUnplayedNote();
    if (unplayed.count != unplayedSeen_) {
      unplayedSeen_ = unplayed.count;
      unplayedText_ = proc_.unplayedNoteText(unplayed);
      unplayedUntil_ = now + 8000;
    }
    if (unplayedText_.isNotEmpty() && now < unplayedUntil_) live += "  |  " + unplayedText_;
  }
  // Why a quit or power-off button did nothing (#1368), for eight seconds.
  if (auto notice = proc_.takePowerNotice(); notice.isNotEmpty()) {
    powerText_ = notice;
    powerUntil_ = now + 8000;
  }
  if (powerText_.isNotEmpty() && now < powerUntil_) live += "  |  " + powerText_;
  // The switch is on and the system said no: the log says so once, with its
  // answer, since the line written at the start only knew how it would ask.
  if (proc_.realtimeThreads() && !realtimeRefusalLogged_)
    if (const auto refusal = MasterpieceProcessor::realtimeRefusal(); refusal.isNotEmpty()) {
      juce::Logger::writeToLog("real-time render threads: refused (" + refusal +
                               "); the render threads run at normal priority");
      realtimeRefusalLogged_ = true;
    }
  if (load.late > lateBlocksLogged_ && now - lateLoggedAt_ > 5000) {
    juce::Logger::writeToLog("audio: " + juce::String(load.late - lateBlocksLogged_) +
                             " late block(s) of " + juce::String(load.blocks) +
                             "; the slowest took " + juce::String(worstBlockSinceLog_, 0) +
                             "% of its time" +
                             (proc_.realtimeThreads()
                                  ? "; " + juce::String(MasterpieceProcessor::realtimeWorkers()) +
                                        " render thread(s) real-time, " +
                                        juce::String(MasterpieceProcessor::workgroupWorkers()) +
                                        " in the audio workgroup"
                                  : juce::String()));
    lateBlocksLogged_ = load.late;
    lateLoggedAt_ = now;
    worstBlockSinceLog_ = 0.0;
  }
  top_.setStatus(answerText_.isNotEmpty() && now < answerUntil_ ? answerText_ : live);
}

} // namespace mp::ui

// Processor -> editor hook (kept here to keep mp_audio UI-free).
namespace mp {
juce::AudioProcessorEditor* MasterpieceProcessor::createEditor() {
  // The plugins' editor. The application builds its own and gives it the
  // device manager; here the host owns the devices, so General settings has
  // no Audio or MIDI tab and Organ settings no MIDI tab.
  auto* ed = new ui::MasterpieceEditor(*this);
  auto launch = [this](std::unique_ptr<juce::Component> panel, const juce::String& title) {
    juce::DialogWindow::LaunchOptions opts;
    opts.content.setOwned(panel.release());
    opts.dialogTitle = title;
    opts.dialogBackgroundColour = juce::Colour(0xff15171c);
    opts.escapeKeyTriggersCloseButton = true;
    opts.useNativeTitleBar = true;
    opts.resizable = true;
    ui::launchDialog(opts, true, this);
  };
  // A host can close the editor while a settings window stays open.
  const juce::Component::SafePointer<ui::MasterpieceEditor> safe(ed);
  // A project's organ, restored while this window is open, loads through it.
  editorLoader = [safe](const juce::File& organ) {
    auto* e = safe.getComponent();
    if (e == nullptr) return false;
    e->loadFromAfar(organ);
    return true;
  };
  openWindow = [safe]() -> juce::AudioProcessorEditor* { return safe.getComponent(); };
  closeWindows = [this] { ui::closeWindowsOf(this); };
  const auto again = [safe](std::function<void(const juce::String&)> ui::MasterpieceEditor::* open, juce::String tab) {
    return [safe, open, tab] {
      if (auto* e = safe.getComponent()) (e->*open)(tab);
    };
  };
  ed->onSettingsTab = [this, safe, launch, again](const juce::String& tab) {
    if (ui::settingsHeld(*this, again(&ui::MasterpieceEditor::onSettingsTab, tab))) return;
    auto panel = std::make_unique<ui::SettingsWindow>(*this, nullptr);
    if (tab.isNotEmpty()) panel->showTab(tab);
    panel->onReload = [safe] {
      if (auto* e = safe.getComponent()) e->reloadOrgan();
    };
    panel->onReopen = [safe] {
      if (auto* e = safe.getComponent()) e->onSettingsTab(TRANS("Sample loading"));
    };
    launch(std::move(panel), TRANS("Settings"));
  };
  ed->onSettings = [ed] { ed->onSettingsTab({}); };
  ed->onOrganSettingsTab = [this, safe, launch, again](const juce::String& tab) {
    if (ui::settingsHeld(*this, again(&ui::MasterpieceEditor::onOrganSettingsTab, tab))) return;
    auto panel = std::make_unique<ui::OrganSettingsWindow>(*this, [safe] {
      if (auto* e = safe.getComponent()) e->reloadOrgan();
    });
    if (tab.isNotEmpty()) panel->showTab(tab);
    launch(std::move(panel), TRANS("Organ settings"));
  };
  ed->onOrganSettings = [ed] { ed->onOrganSettingsTab({}); };
  // A host makes the window anew each time it opens: with the organ's tabs
  // and panels, on the tab last shown (#1865).
  ed->showOpenOrgan();
  return ed;
}
} // namespace mp
