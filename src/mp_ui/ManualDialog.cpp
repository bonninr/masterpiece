#include "ManualDialog.h"
#include "LockUi.h"
#include "MidiEventDialog.h"
#include "Mobile.h"
#include "ScrollHost.h"
#include "Styles.h"
#include "TextRoom.h"

#include <utility>

namespace mp::ui {
namespace {

constexpr int kRow = 26;

juce::String noteName(int n) {
  static const char* kNames[] = {"C",  "C#", "D",  "D#", "E",  "F",
                                 "F#", "G",  "G#", "A",  "A#", "B"};
  if (n < 0 || n > 127) return "-";
  return juce::String(kNames[n % 12]) + juce::String(n / 12 - 1) + " (" +
         juce::String(n) + ")";
}

void styleLabel(juce::Label& l, const juce::String& text) {
  l.setText(text, juce::dontSendNotification);
  l.setColour(juce::Label::textColourId, juce::Colour(0xffb9c2d0));
}

void styleSlider(juce::Slider& s, double lo, double hi, double step) {
  s.setSliderStyle(juce::Slider::LinearHorizontal);
  s.setTextBoxStyle(juce::Slider::TextBoxRight, false, 90, 20);
  s.setRange(lo, hi, step);
}

// One row per binding, described the way a player would describe it.
class BindingList : public juce::ListBoxModel {
public:
  BindingList(MasterpieceProcessor& p, Id kb) : proc_(p), keyboardId_(kb) {}

  int getNumRows() override { return static_cast<int>(rows().size()); }

  void paintListBoxItem(int row, juce::Graphics& g, int w, int h,
                        bool selected) override {
    const auto& list = rows();
    if (row < 0 || row >= static_cast<int>(list.size())) return;
    if (selected) g.fillAll(tone(juce::Colour(0xff2f3a4d)));
    g.setColour(tone(juce::Colour(0xffdfe6f0)));
    g.setFont(13.0f);

    g.drawText(ManualDialog::describeKeys(proc_, list[static_cast<size_t>(row)]), 6, 0, w - 12, h,
               juce::Justification::centredLeft, true);
  }

  void selectedRowsChanged(int) override {
    if (onSelect) onSelect();
  }

  // Only the bindings for this manual, and their indices in the full list.
  std::vector<MidiMap::KeyboardBinding> rows() const {
    std::vector<MidiMap::KeyboardBinding> out;
    for (const auto& b : proc_.midiMap().keyboardBindings())
      if (b.keyboardId == keyboardId_) out.push_back(b);
    return out;
  }

  std::function<void()> onSelect;  // another row is the selected one

private:
  MasterpieceProcessor& proc_;
  Id keyboardId_;
};

// A piston's row, the same in the Controls tab and in Organ settings.
juce::String pistonText(const MidiBinding& b, const juce::String& manual, int channel) {
  return MidiEventDialog::describeBinding(b) + "  " +
         TRANS("brings the %1 to the keyboard on channel %2")
             .replace("%1", manual)
             .replace("%2", juce::String(channel));
}

} // namespace

juce::String ManualDialog::describeKeys(const MasterpieceProcessor& p, const MidiMap::KeyboardBinding& b) {
  juce::String text;
  text << (b.deviceId == 0 ? juce::String(TRANS("Any device"))
                           : juce::String(p.midiDevices().displayName(b.deviceId)));
  text << "  "
       << TRANS("ch %1").replace("%1", b.channel == 0 ? juce::String(TRANS("any"))
                                                      : juce::String(b.channel));
  text << "  "
       << TRANS("keys %1 to %2")
              .replace("%1", noteName(b.lowKey))
              .replace("%2", noteName(b.highKey));
  if (b.transpose != 0)
    text << "  "
         << TRANS("transposed %1")
                .replace("%1", juce::String(b.transpose > 0 ? "+" : "") + juce::String(b.transpose));
  if (b.ignoreVelocity) text << "  " << TRANS("no velocity");
  if (b.shortOctave) text << "  " << TRANS("short octave");
  if (b.debounceMs > 0)
    text << "  " << TRANS("debounce %1 ms").replace("%1", juce::String(b.debounceMs));
  return text;
}

juce::StringArray ManualDialog::describeManual(const MasterpieceProcessor& p, Id keyboardId) {
  juce::StringArray lines;
  for (const auto& b : p.midiMap().keyboardBindings())
    if (b.keyboardId == keyboardId) lines.add(describeKeys(p, b));
  // No row of the player's: in a plugin the host's MIDI plays it on the
  // organ's own channel; in the program no MIDI device does (#942).
  if (lines.isEmpty())
    lines.add(p.inPlugin()
                  ? TRANS("Default (channel %1)").replace("%1", juce::String(p.channelForKeyboard(keyboardId)))
                  : TRANS("No MIDI device plays it"));
  return lines;
}

namespace {
constexpr int kAbsentDeviceItem = 1000;
}

void ManualDialog::fillDeviceBox(juce::ComboBox& box, const MasterpieceProcessor& p, const std::string& selected) {
  box.clear(juce::dontSendNotification);
  box.addItem(TRANS("Any device"), 1);
  const auto& names = p.midiDevices().names();
  int chosen = 1;
  for (size_t i = 0; i < names.size(); ++i) {
    const int id = static_cast<int>(i) + 2;
    box.addItem(juce::String(p.midiDevices().displayName(static_cast<int>(i) + 1)), id);
    if (names[i] == selected) chosen = id;
  }
  box.getProperties().remove("absent");
  if (!selected.empty() && chosen == 1) {
    box.addItem(TRANS("%1 (not connected)").replace("%1", juce::String(selected)), kAbsentDeviceItem);
    box.getProperties().set("absent", juce::String(selected));
    chosen = kAbsentDeviceItem;
  }
  box.setSelectedId(chosen, juce::dontSendNotification);
}

std::string ManualDialog::deviceInBox(const juce::ComboBox& box, const MasterpieceProcessor& p) {
  const int id = box.getSelectedId();
  if (id == kAbsentDeviceItem) return box.getProperties()["absent"].toString().toStdString();
  const auto& names = p.midiDevices().names();
  const int i = id - 2;
  return i >= 0 && i < static_cast<int>(names.size()) ? names[static_cast<size_t>(i)] : std::string();
}

juce::StringArray ManualDialog::describePistons(const MasterpieceProcessor& p, Id keyboardId) {
  juce::StringArray lines;
  const juce::String manual(p.keyboardName(keyboardId));
  for (int ch = 1; ch <= 16; ++ch)
    for (const MidiBinding* b : p.midiMap().bindingsFor(MidiTargetKind::RouteKeyboard,
                                                        routeKeyboardTarget(keyboardId, ch)))
      lines.add(pistonText(*b, manual, ch));
  return lines;
}

ManualDialog::ManualDialog(MasterpieceProcessor& p, Id keyboardId)
    : proc_(p), keyboardId_(keyboardId) {
  addAndMakeVisible(title_);
  styleLabel(title_, TRANS("What plays %1").replace("%1", juce::String(proc_.keyboardName(keyboardId))));
  title_.setFont(juce::FontOptions(16.0f));

  model_ = std::make_unique<BindingList>(proc_, keyboardId_);
  addAndMakeVisible(list_);
  list_.setModel(model_.get());
  setStyledColour(list_, juce::ListBox::backgroundColourId, juce::Colour(0xff141820));
  list_.setRowHeight(22);
  addChildComponent(empty_);
  empty_.setInterceptsMouseClicks(false, false);
  empty_.setColour(juce::Label::textColourId, juce::Colour(0xff8b93a3));
  empty_.setJustificationType(juce::Justification::topLeft);

  addAndMakeVisible(add_);
  add_.onClick = [this] { addBinding(); };
  addAndMakeVisible(remove_);
  remove_.onClick = [this] {
    // Rebuild the whole manual's list without the selected row: the bindings
    // live in one flat vector and there is no stable handle into it.
    auto* bl = static_cast<BindingList*>(model_.get());
    const auto mine = bl->rows();
    const int row = selected();
    if (row < 0 || row >= static_cast<int>(mine.size())) return;
    proc_.keepRouting();
    proc_.editMidiMap([&](MidiMap& map) {
      map.removeKeyboardBindingsFor(keyboardId_);
      for (int i = 0; i < static_cast<int>(mine.size()); ++i)
        if (i != row) map.addKeyboardBinding(mine[static_cast<size_t>(i)]);
    });
    proc_.saveMidiMap();
    rebuildList();
  };

  addAndMakeVisible(learn_);
  addChildComponent(learnHint_);
  learnHint_.setAlwaysOnTop(true);
  learnHint_.setColour(juce::BubbleComponent::backgroundColourId, juce::Colour(0xfff3efe2));
  learnHint_.setColour(juce::BubbleComponent::outlineColourId, juce::Colour(0xff6b6f78));
  learn_.setTooltip(TRANS("Press the lowest key you want, then the highest"));
  learn_.onClick = [this] {
    // Learning a manual is two presses: the ends of the range. Anything in
    // between follows, and the transpose is worked out from where the organ's
    // own compass starts.
    // The selected row is the one filled. Pressed again while its learn
    // waits, the button ends it.
    if (proc_.keyboardLearning() == keyboardId_)
      proc_.cancelKeyboardLearn();
    else
      proc_.beginKeyboardLearn(keyboardId_, selected());
    timerCallback();
  };

  addAndMakeVisible(deviceLabel_);
  styleLabel(deviceLabel_, TRANS("Console"));
  addAndMakeVisible(device_);
  fillDevices();
  device_.onChange = [this] { applyEdits(); };

  addAndMakeVisible(channelLabel_);
  styleLabel(channelLabel_, TRANS("Channel"));
  addAndMakeVisible(channel_);
  channel_.addItem(TRANS("Any channel"), 1);
  for (int c = 1; c <= 16; ++c) channel_.addItem(juce::String(c), c + 1);
  channel_.onChange = [this] { applyEdits(); };

  addAndMakeVisible(rangeLabel_);
  styleLabel(rangeLabel_, TRANS("Keys"));
  for (auto* sl : {&lowKey_, &highKey_}) {
    addAndMakeVisible(*sl);
    styleSlider(*sl, 0, 127, 1);
    sl->textFromValueFunction = [](double v) { return noteName(static_cast<int>(v)); };
    sl->onValueChange = [this] { applyEdits(); };
  }

  addAndMakeVisible(transposeLabel_);
  styleLabel(transposeLabel_, TRANS("Transpose"));
  addAndMakeVisible(transpose_);
  styleSlider(transpose_, -48, 48, 1);
  transpose_.setTextValueSuffix(" " + TRANS("semitones"));
  transpose_.onValueChange = [this] { applyEdits(); };

  addAndMakeVisible(velocityLabel_);
  styleLabel(velocityLabel_, TRANS("Velocity"));
  for (auto* sl : {&lowVel_, &highVel_}) {
    addAndMakeVisible(*sl);
    styleSlider(*sl, 0, 127, 1);
    sl->onValueChange = [this] { applyEdits(); };
  }

  addAndMakeVisible(ignoreVel_);
  ignoreVel_.onClick = [this] { applyEdits(); };
  addAndMakeVisible(shortOctave_);
  shortOctave_.onClick = [this] { applyEdits(); };

  addAndMakeVisible(debounceLabel_);
  styleLabel(debounceLabel_, TRANS("Debounce"));
  addAndMakeVisible(debounce_);
  styleSlider(debounce_, 0, 200, 1);
  debounce_.setTextValueSuffix(" ms");
  debounce_.onValueChange = [this] { applyEdits(); };

  addAndMakeVisible(note_);
  note_.setColour(juce::Label::textColourId, juce::Colour(0xff8b93a3));
  note_.setJustificationType(juce::Justification::topLeft);
  note_.setText(
      TRANS("A manual can have several of these. One keyboard split across two "
            "manuals is two entries, and so is a manual played from two consoles.\n\n"
            "An inverted velocity range (low above high) reverses the sense, which "
            "is how a normally-closed key contact is read."),
      juce::dontSendNotification);
  note_.setFont(juce::FontOptions(12.0f));

  // The controls show the row chosen at once: a change made before the next
  // tick wrote the values of the row before into it.
  static_cast<BindingList*>(model_.get())->onSelect = [this] { timerCallback(); };
  list_.updateContent();
  if (model_->getNumRows() > 0) list_.selectRow(0);
  // The row's values and the learn's prompt as the window opens, a learn
  // already waiting included, rather than a quarter of a second later.
  timerCallback();
  startTimerHz(4);
}

ManualDialog::~ManualDialog() {
  stopTimer();
  // The learn is this window's: closed while it waits, it ends. Left waiting,
  // the next two keys played anywhere became this manual's key range.
  if (proc_.keyboardLearning() == keyboardId_) proc_.cancelKeyboardLearn();
}

int ManualDialog::selected() const { return list_.getSelectedRow(); }

// The devices known now. One plugged in while the window is open joins the
// box: without it there, the next change took the device off its row, and
// nothing played that row again.
void ManualDialog::fillDevices() {
  const auto& names = proc_.midiDevices().names();
  if (device_.getNumItems() == static_cast<int>(names.size()) + 1) return;
  device_.clear(juce::dontSendNotification);
  device_.addItem(TRANS("Any device"), 1);
  for (size_t i = 0; i < names.size(); ++i)
    device_.addItem(juce::String(proc_.midiDevices().displayName(static_cast<int>(i) + 1)), static_cast<int>(i) + 2);
}

void ManualDialog::rebuildList() {
  const int row = selected();
  list_.updateContent();
  list_.selectRow(juce::jlimit(0, juce::jmax(0, model_->getNumRows() - 1), row));
  timerCallback();
}

void ManualDialog::addBinding() {
  MidiMap::KeyboardBinding b;
  b.keyboardId = keyboardId_;
  // A sensible starting point: this manual's own compass, if the organ says
  // what it is, and the whole of MIDI if it does not.
  const auto& kbs = proc_.organModel().keyboards;
  const auto it = kbs.find(keyboardId_);
  if (it != kbs.end() && it->second.numKeys > 0) {
    b.lowKey = it->second.firstMidiNote;
    b.highKey = it->second.firstMidiNote + it->second.numKeys - 1;
  }
  b.channel = proc_.midiMap().channelForAddedKeyboard(it != kbs.end() ? it->second.assignmentCode : 0);
  proc_.keepRouting();
  proc_.editMidiMap([&](MidiMap& map) { map.addKeyboardBinding(b); });
  proc_.saveMidiMap();
  list_.updateContent();
  list_.selectRow(model_->getNumRows() - 1);
  timerCallback();
}

void ManualDialog::applyEdits() {
  if (loading_) return;
  auto* bl = static_cast<BindingList*>(model_.get());
  auto mine = bl->rows();
  const int row = selected();
  if (row < 0 || row >= static_cast<int>(mine.size())) return;

  MidiMap::KeyboardBinding& b = mine[static_cast<size_t>(row)];
  if (device_.getSelectedId() > 0) b.deviceId = device_.getSelectedId() - 1;
  if (channel_.getSelectedId() > 0) b.channel = channel_.getSelectedId() - 1;
  b.lowKey = static_cast<int>(lowKey_.getValue());
  b.highKey = static_cast<int>(highKey_.getValue());
  b.transpose = static_cast<int>(transpose_.getValue());
  b.lowVelocity = static_cast<int>(lowVel_.getValue());
  b.highVelocity = static_cast<int>(highVel_.getValue());
  b.ignoreVelocity = ignoreVel_.getToggleState();
  b.shortOctave = shortOctave_.getToggleState();
  b.debounceMs = static_cast<int>(debounce_.getValue());

  proc_.keepRouting();
  proc_.editMidiMap([&](MidiMap& map) {
    map.removeKeyboardBindingsFor(keyboardId_);
    for (const auto& x : mine) map.addKeyboardBinding(x);
  });
  proc_.saveMidiMap();
  list_.repaint();
}

void ManualDialog::timerCallback() {
  // A learn ends on the MIDI side: the list shows its row as soon as it has.
  const bool learning = proc_.keyboardLearning() == keyboardId_;
  // Noted first: the row selected below comes back here.
  const bool ended = std::exchange(learning_, learning) && !learning;
  if (ended) {
    const int row = selected();
    list_.updateContent();
    list_.selectRow(row >= 0 && row < model_->getNumRows() ? row : model_->getNumRows() - 1);
    list_.repaint();
  }
  // The balloon says what the two presses are for as long as the learn waits.
  if (learning && !learnHint_.isVisible()) {
    juce::AttributedString text;
    text.setJustification(juce::Justification::centredLeft);
    text.append(TRANS("Press the first and the last key of the keyboard. The same key pressed twice takes "
                      "the whole keyboard."),
                juce::FontOptions(14.0f), juce::Colour(0xff1b1d22));
    learnHint_.showAt(&learn_, text, 0, false, false);
  } else if (!learning && learnHint_.isVisible()) {
    learnHint_.setVisible(false);
  }

  auto* bl = static_cast<BindingList*>(model_.get());
  const auto mine = bl->rows();
  const int row = selected();
  const bool has = row >= 0 && row < static_cast<int>(mine.size());
  empty_.setVisible(mine.empty());
  if (mine.empty()) {
    const auto text = describeManual(proc_, keyboardId_)[0];
    if (empty_.getText() != text) empty_.setText(text, juce::dontSendNotification);
  }

  const std::initializer_list<juce::Component*> editable{
      &device_,   &channel_,   &lowKey_,      &highKey_,    &transpose_,
      &lowVel_,   &highVel_,   &ignoreVel_,   &shortOctave_, &debounce_,
      &remove_};
  for (juce::Component* c : editable) c->setEnabled(has);

  // Before the early return: a learn started with no row selected -- the
  // usual case, since learning is how a first row gets made -- still has to
  // say which key it wants next. It used to stay on "lowest" after the first
  // press, so players pressed the lowest key twice and got a one-key range.
  const juce::String prompt =
      proc_.keyboardLearning() != keyboardId_ ? TRANS("Learn from a key")
      : proc_.keyboardLearnHasLowKey()        ? TRANS("Now press the highest key...")
                                              : TRANS("Press the lowest key...");
  if (learn_.getButtonText() != prompt) learn_.setButtonText(prompt);
  if (!has) return;

  // Filling the controls must not read straight back as an edit.
  const juce::ScopedValueSetter<bool> guard(loading_, true);
  const auto& b = mine[static_cast<size_t>(row)];
  fillDevices();
  device_.setSelectedId(b.deviceId + 1, juce::dontSendNotification);
  channel_.setSelectedId(b.channel + 1, juce::dontSendNotification);
  lowKey_.setValue(b.lowKey, juce::dontSendNotification);
  highKey_.setValue(b.highKey, juce::dontSendNotification);
  transpose_.setValue(b.transpose, juce::dontSendNotification);
  lowVel_.setValue(b.lowVelocity, juce::dontSendNotification);
  highVel_.setValue(b.highVelocity, juce::dontSendNotification);
  ignoreVel_.setToggleState(b.ignoreVelocity, juce::dontSendNotification);
  shortOctave_.setToggleState(b.shortOctave, juce::dontSendNotification);
  debounce_.setValue(b.debounceMs, juce::dontSendNotification);
}

void ManualDialog::paint(juce::Graphics& g) { g.fillAll(tone(juce::Colour(0xff1b1e24))); }

void ManualDialog::resized() {
  auto r = getLocalBounds().reduced(12);
  title_.setBounds(r.removeFromTop(24));
  r.removeFromTop(6);

  auto listArea = r.removeFromTop(110);
  list_.setBounds(listArea);
  empty_.setBounds(listArea.reduced(2));
  r.removeFromTop(6);
  auto buttons = r.removeFromTop(kRow);
  add_.setBounds(buttons.removeFromLeft(80));
  buttons.removeFromLeft(6);
  remove_.setBounds(buttons.removeFromLeft(90));
  buttons.removeFromLeft(6);
  learn_.setBounds(buttons.removeFromLeft(180));
  r.removeFromTop(10);

  const int names = columnFor({&deviceLabel_, &channelLabel_, &rangeLabel_, &transposeLabel_, &velocityLabel_, &debounceLabel_},
                              90, 160);
  const auto field = [&](juce::Label& l, juce::Component& c) {
    auto row = r.removeFromTop(kRow);
    l.setBounds(row.removeFromLeft(names));
    c.setBounds(row);
    r.removeFromTop(4);
  };
  field(deviceLabel_, device_);
  field(channelLabel_, channel_);

  auto keysRow = r.removeFromTop(kRow);
  rangeLabel_.setBounds(keysRow.removeFromLeft(names));
  lowKey_.setBounds(keysRow.removeFromLeft(keysRow.getWidth() / 2));
  highKey_.setBounds(keysRow);
  r.removeFromTop(4);

  field(transposeLabel_, transpose_);

  auto velRow = r.removeFromTop(kRow);
  velocityLabel_.setBounds(velRow.removeFromLeft(names));
  lowVel_.setBounds(velRow.removeFromLeft(velRow.getWidth() / 2));
  highVel_.setBounds(velRow);
  r.removeFromTop(4);

  field(debounceLabel_, debounce_);
  ignoreVel_.setBounds(r.removeFromTop(kRow));
  shortOctave_.setBounds(r.removeFromTop(kRow));
  r.removeFromTop(8);
  note_.setBounds(r);
  // The balloon points at Learn wherever the layout puts it: a window that
  // opens during a learn shows it before it has its size.
  if (learnHint_.isVisible()) learnHint_.setPosition(&learn_);
}

namespace {

// The pistons that bring this manual to one of the player's keyboards (#106).
// Set up from the manual, the way GrandOrgue sets up everything about one:
// say which keyboard by playing a key on it, then press the piston. No
// channel numbers to look up.
class ManualPistonsPanel : public juce::Component, private juce::Timer {
public:
  ManualPistonsPanel(MasterpieceProcessor& p, Id keyboardId)
      : proc_(p), keyboardId_(keyboardId),
        manual_(juce::String(p.keyboardName(keyboardId))) {
    addAndMakeVisible(title_);
    title_.setText(TRANS("Controls that bring the %1 to one of your keyboards").replace("%1", manual_),
                   juce::dontSendNotification);
    title_.setFont(juce::FontOptions(16.0f));
    title_.setColour(juce::Label::textColourId, juce::Colour(0xffdfe6f0));

    addAndMakeVisible(list_);
    addAndMakeVisible(empty_);
    empty_.setColour(juce::Label::textColourId, juce::Colour(0xffdfe6f0));
    empty_.setJustificationType(juce::Justification::topLeft);
    empty_.setText(TRANS("No controls yet."), juce::dontSendNotification);

    addAndMakeVisible(add_);
    add_.onClick = [this] { start(); };
    addAndMakeVisible(cancel_);
    cancel_.onClick = [this] { stop(); };
    addAndMakeVisible(remove_);
    remove_.onClick = [this] { removeAll(); };
    // A spare drawstop or tab sends one message going on and another going
    // off, and the player means each of them as a press (#90, Johannus).
    addAndMakeVisible(tab_);
    tab_.setColour(juce::ToggleButton::textColourId, juce::Colour(0xffdfe6f0));

    addAndMakeVisible(prompt_);
    prompt_.setColour(juce::Label::textColourId, juce::Colours::orange);
    prompt_.setFont(juce::FontOptions(15.0f));

    addAndMakeVisible(note_);
    note_.setColour(juce::Label::textColourId, juce::Colour(0xff8b93a3));
    note_.setJustificationType(juce::Justification::topLeft);
    note_.setFont(juce::FontOptions(12.0f));
    // "Control", not "piston": any button, drawstop or tab of the console
    // will do (#1271).
    note_.setText(TRANS("A control here (a piston, a button, a drawstop or a tab) makes a keyboard play the %1, "
                        "so a console with fewer "
                        "keyboards than the organ has manuals can reach all of them. Pressing "
                        "it lets go of any notes held on that keyboard first. Add one for each "
                        "keyboard that should be able to play this manual.\n\nThe same control "
                        "added on several manuals steps the keyboard through them, one press at "
                        "a time. Settings, MIDI can make General Cancel put every keyboard back "
                        "where it started. Saved with this organ.")
                      .replace("%1", manual_),
                  juce::dontSendNotification);
    refresh();
    startTimerHz(10);
  }
  ~ManualPistonsPanel() override { stop(); }

  void paint(juce::Graphics& g) override { g.fillAll(tone(juce::Colour(0xff1b1e24))); }

  void resized() override {
    auto r = getLocalBounds().reduced(12);
    title_.setBounds(r.removeFromTop(24));
    r.removeFromTop(8);
    auto buttons = r.removeFromTop(kRow + 4);
    add_.setBounds(buttons.removeFromLeft(150));
    buttons.removeFromLeft(8);
    cancel_.setBounds(buttons.removeFromLeft(90));
    remove_.setBounds(buttons.removeFromRight(160));
    r.removeFromTop(6);
    tab_.setBounds(r.removeFromTop(kRow));
    r.removeFromTop(4);
    prompt_.setBounds(r.removeFromTop(kRow));
    r.removeFromTop(8);
    note_.setBounds(r.removeFromBottom(110));
    list_.setBounds(r);
    empty_.setBounds(r.removeFromTop(kRow));
    layoutRows();
  }

private:
  enum class Step { Idle, Keyboard, Piston };

  void start() {
    proc_.beginKeyPick();
    step_ = Step::Keyboard;
    refresh();
  }

  // Whether the piston's own learn still waits: a learn begun elsewhere
  // ends it.
  bool pistonLearnWaits() const {
    const auto& map = std::as_const(proc_).midiMap();
    return proc_.midiCapture() == MidiCapture::MapLearn &&
           map.learningKind() == MidiTargetKind::RouteKeyboard &&
           map.learningTarget() == routeKeyboardTarget(keyboardId_, channel_);
  }

  void stop() {
    if (step_ == Step::Keyboard) proc_.cancelKeyPick();
    if (step_ == Step::Piston && pistonLearnWaits()) proc_.cancelLearn();
    step_ = Step::Idle;
    refresh();
  }

  void removeAll() {
    proc_.editMidiMap([this](MidiMap& map) {
      for (int ch = 1; ch <= 16; ++ch)
        map.unbindTarget(MidiTargetKind::RouteKeyboard, routeKeyboardTarget(keyboardId_, ch));
    });
    proc_.saveMidiMap();
    refresh();
  }

  void timerCallback() override {
    if (step_ == Step::Keyboard && !proc_.keyPicking()) {
      channel_ = proc_.pickedChannel();
      if (channel_ <= 0) {
        step_ = Step::Idle;
      } else {
        proc_.beginLearnAs(MidiTargetKind::RouteKeyboard,
                           routeKeyboardTarget(keyboardId_, channel_),
                           tab_.getToggleState() ? MidiTrigger::Toggle
                                                 : MidiTrigger::Momentary);
        step_ = Step::Piston;
      }
      refresh();
    } else if (step_ == Step::Piston && !pistonLearnWaits()) {
      proc_.saveMidiMap();
      step_ = Step::Idle;
      refresh();
    }
  }

  // A row per piston, each with its own X, as the MIDI window has (#565).
  void refresh() {
    rows_.clear();
    for (int ch = 1; ch <= 16; ++ch) {
      const Id target = routeKeyboardTarget(keyboardId_, ch);
      for (const MidiBinding* b : proc_.midiMap().bindingsFor(MidiTargetKind::RouteKeyboard, target)) {
        auto row = std::make_unique<PistonRow>();
        row->text.setText(pistonText(*b, manual_, ch), juce::dontSendNotification);
        row->remove.setTooltip(TRANS("Remove this control"));
        row->remove.onClick = [this, source = b->source, target] {
          proc_.editMidiMap([&](MidiMap& map) { map.unbindOne(source, MidiTargetKind::RouteKeyboard, target); });
          proc_.saveMidiMap();
          // The button is in the row being removed.
          juce::MessageManager::callAsync([safe = juce::Component::SafePointer(this)] {
            if (safe != nullptr) safe->refresh();
          });
        };
        list_.addAndMakeVisible(*row);
        rows_.push_back(std::move(row));
      }
    }
    const int count = static_cast<int>(rows_.size());
    empty_.setVisible(count == 0);
    layoutRows();
    remove_.setEnabled(count > 0 && step_ == Step::Idle);
    add_.setEnabled(step_ == Step::Idle);
    cancel_.setVisible(step_ != Step::Idle);
    prompt_.setText(step_ == Step::Keyboard
                        ? TRANS("Play any key on the keyboard that should play the %1...").replace("%1", manual_)
                    : step_ == Step::Piston
                        ? TRANS("Now press the control (keyboard on channel %1)...").replace("%1", juce::String(channel_))
                        : juce::String(),
                    juce::dontSendNotification);
  }

  struct PistonRow : juce::Component {
    PistonRow() {
      addAndMakeVisible(text);
      text.setColour(juce::Label::textColourId, juce::Colour(0xffdfe6f0));
      addAndMakeVisible(remove);
    }
    void resized() override {
      auto r = getLocalBounds().reduced(0, 2);
      remove.setBounds(r.removeFromRight(28));
      text.setBounds(r);
    }
    juce::Label text;
    juce::TextButton remove{"X"};
  };

  void layoutRows() {
    for (size_t i = 0; i < rows_.size(); ++i)
      rows_[i]->setBounds(0, static_cast<int>(i) * kRow, list_.getWidth(), kRow);
  }

  MasterpieceProcessor& proc_;
  Id keyboardId_;
  juce::String manual_;
  Step step_ = Step::Idle;
  int channel_ = 0;
  juce::Component list_;
  std::vector<std::unique_ptr<PistonRow>> rows_;
  juce::Label title_, empty_, prompt_, note_;
  juce::TextButton add_{TRANS("Add a control...")}, cancel_{TRANS("Cancel")}, remove_{TRANS("Remove all controls")};
  juce::ToggleButton tab_{TRANS("It is a drawstop or tab: going on and going off both count")};
};

// GrandOrgue's shape: one window per manual, a tab per kind of thing.
class ManualWindowContent : public juce::Component {
public:
  ManualWindowContent(MasterpieceProcessor& p, Id keyboardId, ManualDialog::Tab first)
      : tabs_(juce::TabbedButtonBar::TabsAtTop) {
    addAndMakeVisible(tabs_);
    const auto bg = juce::Colour(0xff1b1e24);
    // Its rows and the note under them take 500.
    addStyledTab(tabs_, TRANS("Keys"), bg, new ScrollHost(std::make_unique<ManualDialog>(p, keyboardId), 0, 500), true);
    addStyledTab(tabs_, TRANS("Controls"), bg, new ManualPistonsPanel(p, keyboardId), true);
    addStyledTab(tabs_, TRANS("Send"), bg,
                 MidiEventDialog::makeSendPanel(p, MidiTargetKind::Keyboard, keyboardId).release(),
                 true);
    tabs_.setCurrentTabIndex(static_cast<int>(first));
  }
  void resized() override { tabs_.setBounds(getLocalBounds()); }

private:
  juce::TabbedComponent tabs_;
};

} // namespace

void ManualDialog::show(MasterpieceProcessor& p, Id keyboardId, Tab tab) {
  if (settingsHeld(p)) return;
  keyboardId = p.midiKeyboardFor(keyboardId);  // the manual its picture stands for
  auto content = std::make_unique<ManualWindowContent>(p, keyboardId, tab);
  content->setSize(600, 600);
  juce::DialogWindow::LaunchOptions o;
  o.content.setOwned(content.release());
  o.dialogTitle = juce::String(p.keyboardName(keyboardId)) + " - MIDI";
  o.dialogBackgroundColour = juce::Colour(0xff1b1e24);
  o.escapeKeyTriggersCloseButton = true;
  o.useNativeTitleBar = true;
  o.resizable = true;
  launchDialog(o, true, &p);
}

} // namespace mp::ui
