#include "MidiEventDialog.h"

#include "ObjectLabels.h"
#include "Mobile.h"
#include "../mp_audio/MidiPorts.h"
#include "Scopes.h"
#include "SettingsPages.h"
#include "Styles.h"

#include <optional>

namespace mp::ui {
namespace {

constexpr int kRow = 28;
constexpr int kGap = 6;
const juce::Colour kBg{0xff1b1e24};
const juce::Colour kText{0xffdfe6f0};
const juce::Colour kDim{0xff8b93a3};

juce::String noteName(int n) {
  static const char* kNames[] = {"C",  "C#", "D",  "D#", "E",  "F",
                                 "F#", "G",  "G#", "A",  "A#", "B"};
  if (n < 0 || n > 127) return "-";
  return juce::String(kNames[n % 12]) + juce::String(n / 12 - 1) + " (" + juce::String(n) + ")";
}

// A target worked by a press, as a switch is: the organ's own switches, and
// the program's buttons -- the player's pistons, the cancels, the setter, the
// stepper. Everything but a shoe and a manual.
bool pressable(MidiTargetKind k) {
  return k != MidiTargetKind::ContinuousControl && k != MidiTargetKind::Keyboard &&
         k != MidiTargetKind::None;
}

juce::String objectName(const MasterpieceProcessor& p, MidiTargetKind kind, Id id) {
  const auto& m = p.organModel();
  if (kind == MidiTargetKind::Switch) return MidiEventDialog::switchName(m, id);
  if (kind == MidiTargetKind::ContinuousControl) {
    const auto it = m.continuousControls.find(id);
    if (it != m.continuousControls.end() && !it->second.name.empty())
      return juce::String(mp::readableName(it->second.name));
    return TRANS("Control %1").replace("%1", juce::String(static_cast<int>(id)));
  }
  if (kind == MidiTargetKind::Keyboard) return juce::String(p.keyboardName(id));
  if (kind == MidiTargetKind::RouteKeyboard) return juce::String(p.keyboardName(routedKeyboard(id)));
  // A button of the program by its own name: "Learned:" gave it the name of
  // the manual with the same number (#1910).
  return programButtonName(p, kind, id);
}

// The parameters, received (#921), sit past the controller's own forms.
constexpr int kRpnItem = 7;
constexpr int kNrpnItem = 8;
void fillEvents(juce::ComboBox& box, bool sysEx = true) {
  box.addItem(TRANS("Note"), 1);
  box.addItem(TRANS("Controller"), 2);
  box.addItem(TRANS("Program change"), 3);
  if (sysEx) box.addItem(TRANS("System exclusive"), 4);
}
int eventItem(MidiSourceKind k) {
  return k == MidiSourceKind::ControlChange   ? 2
         : k == MidiSourceKind::ProgramChange ? 3
         : k == MidiSourceKind::SysEx         ? 4
         : k == MidiSourceKind::Rpn           ? kRpnItem
         : k == MidiSourceKind::Nrpn          ? kNrpnItem
                                              : 1;
}
// A switch's controller at one value (#923): the controller, with the row's
// exact-values flag.
constexpr int kExactControllerItem = 5;
// A switch carried by one bit of a controller (#924).
constexpr int kBitControllerItem = 6;
MidiSourceKind eventKind(int item) {
  return item == 2 || item == kExactControllerItem || item == kBitControllerItem
             ? MidiSourceKind::ControlChange
                   : item == 3 ? MidiSourceKind::ProgramChange
                   : item == 4 ? MidiSourceKind::SysEx
                   : item == kRpnItem  ? MidiSourceKind::Rpn
                   : item == kNrpnItem ? MidiSourceKind::Nrpn
                               : MidiSourceKind::Note;
}
bool isParameter(MidiSourceKind k) { return k == MidiSourceKind::Rpn || k == MidiSourceKind::Nrpn; }

// 128 numbers, named the way the event names them: a note by its pitch, a
// program counted from 1 as every console's manual does.
// "Any note" sits under its own id, past the 128 numbers.
constexpr int kAnyNoteItem = 1000;

void fillNumbers(juce::ComboBox& box, MidiSourceKind kind, int selected, bool offerAnyNote = false) {
  box.clear(juce::dontSendNotification);
  // A parameter's number, 0 to 16383, is typed or taken by Listen (#921);
  // a program too, with its bank: "21 bank 1024" (#1395).
  box.setEditableText(isParameter(kind) || kind == MidiSourceKind::ProgramChange);
  if (isParameter(kind)) {
    const int n = juce::jlimit(0, 16383, selected);
    box.addItem(juce::String(n), n + 1);
    box.setSelectedId(n + 1, juce::dontSendNotification);
    return;
  }
  // A control set by a note's velocity can take it from every note (#199).
  if (kind == MidiSourceKind::Note && offerAnyNote) {
    box.addItem(TRANS("Any note"), kAnyNoteItem);
    if (selected == kAnyNote || selected == kAnyNoteItem - 1) {
      for (int n = 0; n < 128; ++n) box.addItem(noteName(n), n + 1);
      box.setSelectedId(kAnyNoteItem, juce::dontSendNotification);
      return;
    }
  }
  // And from a range of programs, one program a step (#925).
  if (kind == MidiSourceKind::ProgramChange && offerAnyNote) {
    box.addItem(TRANS("Range of programs"), kAnyNoteItem);
    if (selected == kProgramRange || selected == kAnyNoteItem - 1) {
      for (int n = 0; n < 128; ++n) box.addItem(juce::String(n + 1), n + 1);
      box.setSelectedId(kAnyNoteItem, juce::dontSendNotification);
      return;
    }
  }
  // A system exclusive message is identified by its bytes, taken by Listen.
  if (kind == MidiSourceKind::SysEx) {
    box.addItem(TRANS("Learned message"), 1);
    box.setSelectedId(1, juce::dontSendNotification);
    return;
  }
  for (int n = 0; n < 128; ++n)
    box.addItem(kind == MidiSourceKind::Note            ? noteName(n)
                : kind == MidiSourceKind::ProgramChange ? juce::String(n + 1)
                                                        : juce::String(n),
                n + 1);
  // A program in a bank (#1012), kept as it was learned or brought over.
  if (kind == MidiSourceKind::ProgramChange && selected > 127) {
    box.addItem(juce::String(programText(selected)), selected + 1);
    box.setSelectedId(selected + 1, juce::dontSendNotification);
    return;
  }
  box.setSelectedId(juce::jlimit(0, 127, selected) + 1, juce::dontSendNotification);
}

// The number a box holds: its item, or for a program, the text typed into
// it, with its bank (#1395); text that names no program keeps `previous`
// (#1428).
int numberIn(const juce::ComboBox& box, MidiSourceKind kind, int previous) {
  return MidiEventDialog::numberFrom(kind, box.getSelectedId(), box.getText(), previous);
}

// A program box whose text names no program is outlined red and says what
// it takes (#1428); a good one is plain again.
void markProgramText(juce::ComboBox& box, MidiSourceKind kind) {
  bool valid = true;
  MidiEventDialog::numberFrom(kind, box.getSelectedId(), box.getText(), 0, &valid);
  if (valid) {
    box.removeColour(juce::ComboBox::outlineColourId);
    box.setTooltip({});
  } else {
    box.setColour(juce::ComboBox::outlineColourId, juce::Colours::red);
    box.setTooltip(TRANS("A program from 1 to 128, or a program and bank: \"21 bank 1024\", the bank from 0 to 16383"));
  }
}

void fillChannels(juce::ComboBox& box, bool any) {
  if (any) box.addItem(TRANS("Any"), 1);
  for (int c = 1; c <= 16; ++c) box.addItem(juce::String(c), c + 1);
}

void styleValue(juce::Slider& s, int lo, int hi) {
  s.setSliderStyle(juce::Slider::IncDecButtons);
  s.setTextBoxStyle(juce::Slider::TextBoxLeft, false, 40, kRow - 4);
  s.setIncDecButtonsMode(juce::Slider::incDecButtonsDraggable_Vertical);
  s.setRange(lo, hi, 1);
}

void styleNote(juce::Label& l, const juce::String& text) {
  l.setText(text, juce::dontSendNotification);
  l.setColour(juce::Label::textColourId, kDim);
  l.setJustificationType(juce::Justification::topLeft);
  l.setFont(juce::FontOptions(12.0f));
}

// Lay a row's children left to right at the given widths.
void layoutRow(juce::Rectangle<int> r, const std::vector<std::pair<juce::Component*, int>>& cells) {
  for (const auto& [c, width] : cells) {
    auto cell = r.removeFromLeft(width);
    r.removeFromLeft(kGap);
    if (c != nullptr) c->setBounds(cell);
  }
}

// ------------------------------------------------------------------ Receive

class ReceiveRow : public juce::Component {
public:
  std::function<void()> onChange, onListen, onDelete;

  ReceiveRow(MasterpieceProcessor& p, MidiTargetKind kind, const MidiBinding& b)
      : kind_(kind), binding_(b) {
    // The form's field names (#1651), at the left of each field.
    const auto cols = columns(kind);
    for (const auto& [text, width] : cols) {
      auto l = std::make_unique<juce::Label>();
      l->setText(text, juce::dontSendNotification);
      l->setColour(juce::Label::textColourId, kDim);
      l->setFont(juce::FontOptions(13.0f));
      addAndMakeVisible(*l);
      names_.push_back(std::move(l));
    }
    device_.addItem(TRANS("Any console"), 1);
    const auto& names = p.midiMap().devices().names();
    for (size_t i = 0; i < names.size(); ++i)
      device_.addItem(juce::String(p.midiMap().devices().displayName(static_cast<int>(i) + 1)),
                      static_cast<int>(i) + 2);
    device_.setSelectedId(b.source.deviceId + 1, juce::dontSendNotification);
    if (device_.getSelectedId() == 0) device_.setSelectedId(1, juce::dontSendNotification);

    fillChannels(channel_, true);
    channel_.setSelectedId(b.source.channel + 1, juce::dontSendNotification);
    fillEvents(event_);
    if (kind_ == MidiTargetKind::Switch) {
      event_.addItem(TRANS("Controller, one value"), kExactControllerItem);
      event_.addItem(TRANS("Controller, one bit"), kBitControllerItem);
    } else if (MidiMap::isValuePiston(kind_)) {
      // One controller, a value per piston, as a notation program sends a
      // registration change (#1214).
      event_.addItem(TRANS("Controller, one value"), kExactControllerItem);
    }
    event_.addItem(TRANS("RPN"), kRpnItem);
    event_.addItem(TRANS("NRPN"), kNrpnItem);
    const bool set = b.source.kind != MidiSourceKind::None;
    const bool cc = b.source.kind == MidiSourceKind::ControlChange;
    if (set)
      event_.setSelectedId(cc && b.bit >= 0          ? kBitControllerItem
                           : cc && b.exactValues ? kExactControllerItem
                                                 : eventItem(b.source.kind),
                           juce::dontSendNotification);
    fillNumbers(number_, set ? b.source.kind : MidiSourceKind::Note, b.source.number,
                kind_ == MidiTargetKind::ContinuousControl);
    if (!set) {
      event_.setTextWhenNothingSelected(TRANS("Listen..."));
      event_.setSelectedId(0, juce::dontSendNotification);
      number_.setSelectedId(0, juce::dontSendNotification);
    }

    for (auto* c : {&device_, &channel_, &event_, &number_}) {
      addAndMakeVisible(*c);
      c->onChange = [this] { changed(); };
    }
    number_.onChange = [this] {
      markProgramText(number_, eventKind(event_.getSelectedId()));
      changed();
    };
    event_.onChange = [this] {
      fillNumbers(number_, eventKind(event_.getSelectedId()), number_.getSelectedId() - 1,
                  kind_ == MidiTargetKind::ContinuousControl);
      if (pressable(kind_)) {
        fillActions(read().trigger);
        showValues();
      }
      changed();
    };

    if (pressable(kind)) {
      fillActions(b.trigger);
      addAndMakeVisible(action_);
      action_.onChange = [this] { changed(); };
      // The values a button sends for off and for on (#922): a console that
      // sends 1 and 2, or 127 for off and 0 for on, as GrandOrgue's on/off
      // events take them. A press counts from half-way between the two.
      styleValue(low_, 0, 127);
      styleValue(high_, 0, 127);
      low_.setValue(b.lowValue, juce::dontSendNotification);
      high_.setValue(b.highValue, juce::dontSendNotification);
      low_.setTooltip(TRANS("The value your console sends for off"));
      high_.setTooltip(TRANS("The value your console sends for on"));
      for (juce::Slider* v : {&low_, &high_}) {
        addAndMakeVisible(*v);
        v->onValueChange = [this] { changed(); };
      }
      showValues();
      // Contact chatter (#926): a second press within this time is dropped.
      styleValue(debounce_, 0, 500);
      debounce_.setValue(b.debounceMs, juce::dontSendNotification);
      debounce_.setTooltip(TRANS("Milliseconds after a press in which a second press is ignored: for a "
                                 "contact that bounces. 0 is off."));
      addAndMakeVisible(debounce_);
      debounce_.onValueChange = [this] { changed(); };
    } else {
      // A shoe's travel, closed to open: a console's pedal rarely sends the
      // whole 0..127 (#90 sent 55..127, so the box only half closed).
      styleValue(low_, 0, 127);
      styleValue(high_, 0, 127);
      low_.setValue(b.lowValue, juce::dontSendNotification);
      high_.setValue(b.highValue, juce::dontSendNotification);
      invert_.setToggleState(b.invert, juce::dontSendNotification);
      for (juce::Component* c : {static_cast<juce::Component*>(&low_),
                                 static_cast<juce::Component*>(&high_),
                                 static_cast<juce::Component*>(&invert_)})
        addAndMakeVisible(*c);
      low_.onValueChange = [this] { changed(); };
      high_.onValueChange = [this] { changed(); };
      invert_.onClick = [this] { changed(); };
      showProgramRange();
    }
    addAndMakeVisible(listen_);
    listen_.onClick = [this] { if (onListen) onListen(); };
    addAndMakeVisible(delete_);
    delete_.setTooltip(TRANS("Remove this event"));
    delete_.onClick = [this] { if (onDelete) onDelete(); };
  }

  static std::vector<std::pair<juce::String, int>> columns(MidiTargetKind kind) {
    if (pressable(kind))
      return {{TRANS("Device"), 120}, {TRANS("Channel"), 64}, {TRANS("Event"), 150}, {TRANS("Number"), 130},
              {TRANS("What it does"), 140}, {TRANS("Off at"), 84}, {TRANS("On at"), 84},
              {TRANS("Debounce ms"), 84}, {"", 84}, {"", 28}};
    return {{TRANS("Device"), 150}, {TRANS("Channel"), 64}, {TRANS("Event"), 116}, {TRANS("Number"), 150},
            {TRANS("Closed at"), 90}, {TRANS("Open at"), 90}, {"", 60}, {"", 84}, {"", 28}};
  }

  // One field to a line, its name at the left (#1651): the event reads in
  // full, at a size a console's owner reads from the bench.
  static constexpr int kFormLine = 34;
  static int formHeight(MidiTargetKind kind) { return static_cast<int>(columns(kind).size() - 2) * kFormLine; }

  void resized() override {
    std::vector<std::pair<juce::Component*, int>> fields{{&device_, 260}, {&channel_, 120}, {&event_, 260},
                                                         {&number_, 260}};
    if (pressable(kind_)) {
      fields.push_back({&action_, 260});
      fields.push_back({&low_, 120});
      fields.push_back({&high_, 120});
      fields.push_back({&debounce_, 120});
    } else {
      fields.push_back({&low_, 120});
      fields.push_back({&high_, 120});
      fields.push_back({&invert_, 160});
    }
    auto r = getLocalBounds();
    for (size_t i = 0; i < fields.size(); ++i) {
      auto line = r.removeFromTop(kFormLine).reduced(0, 4);
      if (i < names_.size()) names_[i]->setBounds(line.removeFromLeft(150));
      fields[i].first->setBounds(line.removeFromLeft(fields[i].second));
      // Listen beside the event it fills.
      if (i == 2) {
        line.removeFromLeft(kGap * 2);
        listen_.setBounds(line.removeFromLeft(130));
      }
    }
    for (size_t i = fields.size(); i < names_.size(); ++i) names_[i]->setBounds({});
    delete_.setBounds({});
  }

  void setListening(bool on) {
    listen_.setButtonText(on ? TRANS("Listening...") : TRANS("Listen"));
    listen_.setColour(juce::TextButton::buttonColourId,
                      on ? juce::Colours::darkorange : juce::Colour(0xff2a2f38));
  }

  MidiBinding read() const {
    MidiBinding b = binding_;
    b.source.deviceId = juce::jmax(0, device_.getSelectedId() - 1);
    b.source.channel = juce::jmax(0, channel_.getSelectedId() - 1);
    if (event_.getSelectedId() > 0) {
      b.source.kind = eventKind(event_.getSelectedId());
      b.exactValues = event_.getSelectedId() == kExactControllerItem;
      b.bit = event_.getSelectedId() == kBitControllerItem ? juce::jlimit(0, 6, static_cast<int>(high_.getValue()))
                                                           : -1;
      b.source.number = b.source.kind == MidiSourceKind::SysEx ? binding_.source.number
                        : isParameter(b.source.kind) ? juce::jlimit(0, 16383, number_.getText().getIntValue())
                        : number_.getSelectedId() == kAnyNoteItem    ? kAnyNote
                                                                      : numberIn(number_, b.source.kind,
                                                                                 binding_.source.number);
    }
    if (pressable(kind_)) {
      const int a = action_.getSelectedId();
      b.trigger = a == 2   ? MidiTrigger::Momentary
                  : a == 3 ? MidiTrigger::EngageOnly
                  : a == 4 ? MidiTrigger::DisengageOnly
                  : a == 5 ? MidiTrigger::ToggleBoth
                           : MidiTrigger::Toggle;
      // On a bitfield row, On at holds the bit, and the values stay as they were.
      if (b.bit < 0) {
        b.lowValue = static_cast<int>(low_.getValue());
        b.highValue = static_cast<int>(high_.getValue());
      }
      b.debounceMs = static_cast<int>(debounce_.getValue());
    } else {
      b.lowValue = static_cast<int>(low_.getValue());
      b.highValue = static_cast<int>(high_.getValue());
      b.invert = invert_.getToggleState();
    }
    return b;
  }

private:
  void changed() {
    binding_ = read();
    if (!pressable(kind_)) showProgramRange();
    if (onChange) onChange();
  }

  // A program change or a system exclusive message carries no value to
  // read on or off from.
  // A bitfield row has a bit in place of its values: On at is the bit, 0 to
  // 6, and the switch follows it, so there is nothing to choose for what the
  // message does.
  void showValues() {
    const int e = event_.getSelectedId();
    const bool bit = e == kBitControllerItem;
    const bool values = e == 0 || eventKind(e) == MidiSourceKind::Note ||
                        eventKind(e) == MidiSourceKind::ControlChange || eventKind(e) == MidiSourceKind::Rpn ||
                        eventKind(e) == MidiSourceKind::Nrpn;
    low_.setEnabled(values && !bit);
    high_.setEnabled(values);
    action_.setEnabled(!bit);
    if (bit != showingBit_) {
      showingBit_ = bit;
      high_.setRange(0, bit ? 6 : 127, 1);
      high_.setValue(bit ? juce::jmax(0, binding_.bit) : binding_.highValue, juce::dontSendNotification);
      high_.setTooltip(bit ? TRANS("The bit of the controller that carries this switch, 0 for the lowest")
                           : TRANS("The value your console sends for on"));
    }
  }
  // A range of programs is counted from 1, as the Number box counts them,
  // and its two ends are the first and the last program.
  void showProgramRange() {
    const bool programs = event_.getSelectedId() > 0 &&
                          eventKind(event_.getSelectedId()) == MidiSourceKind::ProgramChange &&
                          number_.getSelectedId() == kAnyNoteItem;
    if (programs == showingPrograms_) return;
    showingPrograms_ = programs;
    for (auto* s : {&low_, &high_}) {
      s->textFromValueFunction = [programs](double v) { return juce::String(static_cast<int>(v) + (programs ? 1 : 0)); };
      s->valueFromTextFunction = [programs](const juce::String& t) { return t.getDoubleValue() - (programs ? 1 : 0); };
      s->updateText();
    }
    low_.setTooltip(programs ? TRANS("The program that closes it") : juce::String());
    high_.setTooltip(programs ? TRANS("The program that opens it fully") : juce::String());
  }
  bool showingPrograms_ = false;
  bool showingBit_ = false;

  // The ways this row's message can work its target. A switch held by a
  // message with no release would stay drawn, so it toggles.
  void fillActions(MidiTrigger t) {
    const auto source = event_.getSelectedId() > 0 ? eventKind(event_.getSelectedId())
                                                   : MidiSourceKind::None;
    action_.clear(juce::dontSendNotification);
    if (kind_ == MidiTargetKind::Switch) {
      action_.addItem(TRANS("Toggle"), 1);
      action_.addItem(TRANS("On/Off toggle"), 5);
      if (MidiEventDialog::heldOffered(kind_, source)) action_.addItem(TRANS("While held"), 2);
      action_.addItem(TRANS("Draw only"), 3);
      action_.addItem(TRANS("Cancel only"), 4);
    } else {
      // A piston fires when pressed; the setter may also be worked by a
      // button that toggles it, as its Learn menu offers.
      action_.addItem(TRANS("Fires when pressed"), 2);
      if (kind_ == MidiTargetKind::Setter) action_.addItem(TRANS("Toggle"), 1);
      action_.setTooltip(TRANS("On/Off toggle: the press and the release each toggle it."));
    }
    const int want = t == MidiTrigger::Momentary       ? 2
                     : t == MidiTrigger::EngageOnly    ? 3
                     : t == MidiTrigger::DisengageOnly ? 4
                     : t == MidiTrigger::ToggleBoth    ? 5
                                                       : 1;
    action_.setSelectedId(action_.indexOfItemId(want) >= 0 ? want : action_.getItemId(0),
                          juce::dontSendNotification);
  }

  MidiTargetKind kind_;
  MidiBinding binding_;
  juce::ComboBox device_, channel_, event_, number_, action_;
  juce::Slider low_, high_, debounce_;
  juce::ToggleButton invert_{TRANS("Invert")};
  juce::TextButton listen_{TRANS("Listen")}, delete_{"X"};
  std::vector<std::unique_ptr<juce::Label>> names_;
};

// Every message that works one object, a row each.
class ReceivePanel : public juce::Component, private juce::Timer {
public:
  ReceivePanel(MasterpieceProcessor& p, MidiTargetKind kind, Id id)
      : proc_(p), kind_(kind), id_(id) {
    for (const MidiBinding* b : p.midiMap().bindingsFor(kind, id)) rows_.push_back(*b);
    // The events, one at a time (#1651): Event 1, Event 2 and so on, each
    // named by its message, New and Delete beside them.
    addAndMakeVisible(chooserName_);
    chooserName_.setText(TRANS("Event"), juce::dontSendNotification);
    chooserName_.setColour(juce::Label::textColourId, kDim);
    addAndMakeVisible(chooser_);
    chooser_.onChange = [this] {
      const int i = chooser_.getSelectedId() - 1;
      if (i < 0 || i == selected_) return;
      stopListening();
      selected_ = i;
      rebuild();
    };
    addAndMakeVisible(add_);
    add_.onClick = [this] { addRow(); };
    addAndMakeVisible(remove_);
    remove_.setTooltip(TRANS("Remove this event"));
    remove_.onClick = [this] { removeSelected(); };
    // A tab moved on and then off fills its rows from both messages (#927).
    if (kind == MidiTargetKind::Switch) {
      addAndMakeVisible(pair_);
      pair_.setTooltip(TRANS("Move the tab on, then off: the rows are filled from the two messages"));
      pair_.onClick = [this] { listenPair(); };
    }
    addAndMakeVisible(empty_);
    styleNote(empty_, TRANS("Nothing works this yet. Press New event, then press the button, pull the "
                            "drawstop or move the pedal on your console."));
    addChildComponent(moved_);
    moved_.setColour(juce::Label::textColourId, juce::Colours::orange);
    moved_.setFont(juce::FontOptions(12.0f, juce::Font::bold));
    addAndMakeVisible(note_);
    styleNote(note_,
              kind == MidiTargetKind::Switch
                  ? TRANS("Add an event for every message that works this. A rocker tab or a console "
                          "with separate draw and cancel buttons is two events: one that draws it and "
                          "one that cancels it. Listen fills the event from the next message your "
                          "console sends. One message can work several controls; a message another "
                          "control uses asks first. Saved with this organ.")
              : pressable(kind)
                  ? TRANS("Add an event for every message that works this. Listen fills the event "
                          "from the next message your console sends. One message can work several "
                          "controls; a message another control uses asks first. Saved with this organ.")
                  : TRANS("Add an event for every pedal or knob that moves this. Closed at and Open "
                          "at are the values your pedal sends at its two ends, when it does not "
                          "travel the whole 0 to 127; Invert turns a pedal wired backwards around. "
                          "One pedal can move several shoes. Saved with this organ."));
    rebuild();
    startTimerHz(20);
  }
  ~ReceivePanel() override {
    if (listening_ >= 0 || pairListening_) proc_.cancelMidiListen(listen_);
  }

  void paint(juce::Graphics& g) override { g.fillAll(tone(kBg)); }

  void resized() override {
    auto r = getLocalBounds().reduced(12);
    auto top = r.removeFromTop(kRow + 4);
    chooserName_.setBounds(top.removeFromLeft(150));
    chooser_.setBounds(top.removeFromLeft(360).reduced(0, 2));
    top.removeFromLeft(kGap * 2);
    add_.setBounds(top.removeFromLeft(110).reduced(0, 2));
    top.removeFromLeft(kGap);
    remove_.setBounds(top.removeFromLeft(90).reduced(0, 2));
    top.removeFromLeft(kGap * 2);
    pair_.setBounds(top.removeFromLeft(180).reduced(0, 2));
    r.removeFromTop(10);
    note_.setBounds(r.removeFromBottom(64));
    if (moved_.isVisible()) moved_.setBounds(r.removeFromBottom(20));
    r.removeFromBottom(6);
    empty_.setBounds(r.withHeight(48));
    for (auto& v : rowViews_) v->setBounds(r.withHeight(ReceiveRow::formHeight(kind_)));
  }

private:
  // "Event 2: Note C4, ch 3".
  juce::String eventName(size_t i) const {
    const auto& b = rows_[i];
    const juce::String head = TRANS("Event %1").replace("%1", juce::String(static_cast<int>(i) + 1));
    return b.source.kind == MidiSourceKind::None ? head + ": " + TRANS("Listen...")
                                                 : head + ": " + MidiEventDialog::describeBinding(b);
  }

  void fillChooser() {
    chooser_.clear(juce::dontSendNotification);
    for (size_t i = 0; i < rows_.size(); ++i) chooser_.addItem(eventName(i), static_cast<int>(i) + 1);
    chooser_.setTextWhenNothingSelected(TRANS("No event yet"));
    chooser_.setSelectedId(rows_.empty() ? 0 : selected_ + 1, juce::dontSendNotification);
    chooser_.setEnabled(!rows_.empty());
    remove_.setEnabled(!rows_.empty());
  }

  // The chosen event's form; the others wait in the chooser.
  void rebuild() {
    rowViews_.clear();
    if (selected_ >= static_cast<int>(rows_.size())) selected_ = static_cast<int>(rows_.size()) - 1;
    if (selected_ < 0 && !rows_.empty()) selected_ = 0;
    if (selected_ >= 0) {
      const auto i = static_cast<size_t>(selected_);
      auto row = std::make_unique<ReceiveRow>(proc_, kind_, rows_[i]);
      ReceiveRow* raw = row.get();
      row->onChange = [this, i, raw] {
        rows_[i] = raw->read();
        commit();
        // The chooser names the event by its message, as it changes.
        chooser_.changeItemText(static_cast<int>(i) + 1, eventName(i));
      };
      row->onListen = [this, i] { listen(static_cast<int>(i)); };
      row->setListening(selected_ == listening_);
      addAndMakeVisible(*row);
      rowViews_.push_back(std::move(row));
    }
    fillChooser();
    empty_.setVisible(rows_.empty());
    resized();
  }

  void removeSelected() {
    if (selected_ < 0 || selected_ >= static_cast<int>(rows_.size())) return;
    stopListening();
    rows_.erase(rows_.begin() + selected_);
    commit();
    // The form's own button is gone with it: rebuilt after this click.
    juce::MessageManager::callAsync([safe = juce::Component::SafePointer(this)] {
      if (safe != nullptr) safe->rebuild();
    });
  }

  void addRow() {
    MidiBinding b;
    if (kind_ == MidiTargetKind::Switch) {
      const auto sw = proc_.organModel().switches.find(id_);
      const bool latching = sw == proc_.organModel().switches.end() || sw->second.latching;
      b.trigger = latching ? MidiTrigger::Toggle : MidiTrigger::Momentary;
    } else if (pressable(kind_)) {
      b.trigger = MidiTrigger::Momentary;
    }
    if (pairListening_) stopListening();
    rows_.push_back(b);
    listening_ = static_cast<int>(rows_.size()) - 1;
    selected_ = listening_;
    listen_ = proc_.beginMidiListen();
    rebuild();
  }

  void listenPair() {
    if (pairListening_) {
      stopListening();
      return;
    }
    stopListening();
    listen_ = proc_.beginMidiListenPair();
    pairListening_ = true;
    showPairStep(0);
  }

  void showPairStep(int step) {
    pairShown_ = step;
    pair_.setButtonText(!pairListening_ ? TRANS("Learn on and off")
                        : step == 0     ? TRANS("Move it on...")
                                        : TRANS("Now move it off..."));
    pair_.setColour(juce::TextButton::buttonColourId,
                    pairListening_ ? juce::Colours::darkorange : juce::Colour(0xff2a2f38));
  }

  void listen(int row) {
    if (listening_ == row) {
      stopListening();
      return;
    }
    if (pairListening_) stopListening();
    listen_ = proc_.beginMidiListen();
    listening_ = row;
    for (auto& v : rowViews_) v->setListening(selected_ == listening_);
  }

  void stopListening() {
    if (pairListening_) {
      proc_.cancelMidiListen(listen_);
      pairListening_ = false;
      showPairStep(0);
    }
    if (listening_ < 0) return;
    proc_.cancelMidiListen(listen_);
    listening_ = -1;
    for (auto& v : rowViews_) v->setListening(false);
  }

  void timerCallback() override {
    if (pairListening_) {
      MidiSource on, off;
      int onValue = 0, offValue = 0;
      if (proc_.takeHeardMidiPair(on, onValue, off, offValue, listen_)) {
        pairListening_ = false;
        showPairStep(0);
        MidiBinding base;
        const auto sw = proc_.organModel().switches.find(id_);
        base.latching = sw == proc_.organModel().switches.end() || sw->second.latching;
        selected_ = static_cast<int>(rows_.size());
        for (const MidiBinding& b : MidiMap::bindingsForOnOff(base, on, onValue, off, offValue))
          rows_.push_back(b);
        commit();
        rebuild();
      } else if (!proc_.midiListening(listen_)) {
        stopListening();
      } else if (const int step = proc_.midiListenPairStep(); step != pairShown_) {
        showPairStep(step);
      }
      return;
    }
    if (listening_ < 0) return;
    MidiSource heard;
    int value = 0;
    if (proc_.takeHeardMidi(heard, value, listen_)) {
      if (listening_ < static_cast<int>(rows_.size())) {
        auto& row = rows_[static_cast<size_t>(listening_)];
        row.source = heard;
        // A controller at one value takes the value it was pressed at.
        if (row.exactValues && heard.kind == MidiSourceKind::ControlChange) row.highValue = value;
        if (row.trigger == MidiTrigger::Momentary && !MidiEventDialog::heldOffered(kind_, heard.kind))
          row.trigger = MidiTrigger::Toggle;
      }
      listening_ = -1;
      commit();
      rebuild();
    } else if (!proc_.midiListening(listen_)) {
      stopListening();
    }
  }

  // A message another control of another kind uses asks first (#1654): Keep
  // both works both, Move here takes it, and the line under the buttons names
  // what lost it (#1012); Cancel puts the rows back.
  void commit() {
    if (asking_) return;
    const auto others = proc_.bindingConflicts(kind_, id_, rows_);
    if (others.empty()) {
      apply();
      return;
    }
    MidiBinding learned;
    learned.targetKind = kind_;
    learned.targetId = id_;
    for (const auto& r : rows_)
      if (std::any_of(others.begin(), others.end(), [&](const MidiBinding& o) { return o.source == r.source; })) {
        learned.source = r.source;
        break;
      }
    asking_ = true;
    juce::Component::SafePointer<juce::Component> self(this);
    MidiEventDialog::askKeepBoth(proc_, learned, others, [this, self, others](MasterpieceProcessor::LearnChoice c) {
      if (self == nullptr) return;
      asking_ = false;
      using Choice = MasterpieceProcessor::LearnChoice;
      if (c == Choice::Cancel) {
        rows_.clear();
        for (const auto* b : proc_.midiMap().bindingsFor(kind_, id_)) rows_.push_back(*b);
      } else {
        if (c == Choice::KeepBoth)
          for (auto& r : rows_)
            if (std::any_of(others.begin(), others.end(), [&](const MidiBinding& o) { return o.source == r.source; }))
              r.alongside = true;
        apply();
      }
      rebuild();
    });
  }

  void apply() {
    const auto displaced = proc_.setObjectBindings(kind_, id_, rows_);
    if (displaced.empty()) return;
    juce::StringArray names;
    for (const auto& b : displaced) {
      const auto name = MidiEventDialog::targetName(proc_, b.targetKind, b.targetId);
      names.addIfNotAlreadyThere(name.isNotEmpty() ? name : TRANS("another control"));
    }
    moved_.setText(TRANS("Moved here from %1, which no longer answers it.")
                       .replace("%1", names.joinIntoString(", ")),
                   juce::dontSendNotification);
    moved_.setVisible(true);
    resized();
  }

  MasterpieceProcessor& proc_;
  MidiTargetKind kind_;
  Id id_;
  std::vector<MidiBinding> rows_;
  bool asking_ = false;
  std::vector<std::unique_ptr<ReceiveRow>> rowViews_;
  int listening_ = -1;
  int selected_ = 0;
  bool pairListening_ = false;
  int listen_ = 0;  // this window's own listening, of the two
  int pairShown_ = 0;
  juce::Label chooserName_;
  juce::ComboBox chooser_;
  juce::TextButton remove_{TRANS("Delete")};
  juce::TextButton add_{TRANS("New event")};
  juce::TextButton pair_{TRANS("Learn on and off")};
  juce::Label empty_, note_, moved_;
};

// --------------------------------------------------------------------- Send

// GrandOrgue's Send tab: one event at a time in a form whose fields follow
// the event chosen, the events listed beside it. The form shows the bytes the
// event puts out, and two buttons send them, so a lamp's colour is checked
// before it is played.

// The kinds of event a send offers, as one list.
enum SendEvent {
  kSendNote = 1,
  kSendNoteOff,
  kSendController,
  kSendProgram,
  kSendRpn,
  kSendNrpn,
  kSendHex,
  kSendLcd,
  kSendText,
};

int sendEventOf(const MidiSend& s) {
  switch (s.kind) {
    case MidiSourceKind::Note: return s.noteOff ? kSendNoteOff : kSendNote;
    case MidiSourceKind::ProgramChange: return kSendProgram;
    case MidiSourceKind::SysEx:
      return s.display == MidiDisplay::Lcd    ? kSendLcd
             : s.display == MidiDisplay::Text ? kSendText
                                              : kSendHex;
    case MidiSourceKind::ControlChange:
      return s.parameter == MidiParameter::Registered      ? kSendRpn
             : s.parameter == MidiParameter::NonRegistered ? kSendNrpn
                                                           : kSendController;
    case MidiSourceKind::Rpn:
    case MidiSourceKind::Nrpn:
    case MidiSourceKind::None: break;
  }
  return kSendNote;
}

void applySendEvent(int event, MidiSend& s) {
  s.noteOff = event == kSendNoteOff;
  s.parameter = event == kSendRpn    ? MidiParameter::Registered
                : event == kSendNrpn ? MidiParameter::NonRegistered
                                     : MidiParameter::None;
  const auto display = event == kSendLcd    ? MidiDisplay::Lcd
                       : event == kSendText ? MidiDisplay::Text
                                            : MidiDisplay::None;
  // A display starts on its first id, showing the object's name.
  if (display != s.display) s.number = s.low = s.high = 0;
  s.display = display;
  s.kind = event == kSendNote || event == kSendNoteOff      ? MidiSourceKind::Note
           : event == kSendProgram                          ? MidiSourceKind::ProgramChange
           : event == kSendHex || display != MidiDisplay::None ? MidiSourceKind::SysEx
                                                            : MidiSourceKind::ControlChange;
}

juce::String describeSend(MidiTargetKind kind, const MidiSend& s) {
  if (kind == MidiTargetKind::Keyboard) {
    juce::String t = TRANS("Notes, ch %1").replace("%1", juce::String(s.channel));
    if (s.number != 0) t << ", " << (s.number > 0 ? "+" : "") << juce::String(s.number);
    return t;
  }
  juce::String what;
  switch (sendEventOf(s)) {
    case kSendHex: return TRANS("Hex messages");
    case kSendLcd:
    case kSendText: {
      juce::String t = (s.display == MidiDisplay::Lcd ? TRANS("Display %1") : TRANS("Text display %1"))
                           .replace("%1", juce::String(s.number));
      return t + ", " + (showsFrame(kind) ? TRANS("the frame number")
                         : s.showsValue()   ? TRANS("its value")
                                            : TRANS("its name"));
    }
    case kSendProgram: what = TRANS("Program %1").replace("%1", juce::String(programText(s.number))); break;
    case kSendRpn: what = TRANS("RPN %1").replace("%1", juce::String(s.number)); break;
    case kSendNrpn: what = TRANS("NRPN %1").replace("%1", juce::String(s.number)); break;
    case kSendController: what = TRANS("CC %1").replace("%1", juce::String(s.number)); break;
    default: what = TRANS("Note %1").replace("%1", noteName(s.number)); break;
  }
  return what + ", " + TRANS("ch %1").replace("%1", juce::String(s.channel));
}

class SendForm : public juce::Component {
public:
  std::function<void()> onChange;
  // The bytes a state puts out, sent at once by the test buttons, with the
  // output they go to.
  std::function<void(const std::vector<uint8_t>&, const std::string&)> onTest;

  // `outputs` are the labels of the MIDI outputs the system has; `receivedOutput`
  // the one of the device the Receive tab listens to, or empty.
  SendForm(MidiTargetKind kind, std::optional<MidiSource> received, std::string name,
           juce::StringArray outputs, juce::String receivedOutput)
      : kind_(kind), onOff_(MidiMap::sendsOnOff(kind)), received_(received), name_(std::move(name)),
        outputs_(std::move(outputs)), receivedOutput_(std::move(receivedOutput)) {
    device_.onChange = [this] { changed(); };
    device_.setTooltip(TRANS("The MIDI output this event goes to: one console, or every MIDI output"));
    if (showsFrame(kind_)) {
      // A sequencer button has only the frame number to show (#1369).
      event_.addItem(TRANS("Display, 32 characters"), kSendLcd);
      event_.addItem(TRANS("Display, 16 characters"), kSendText);
    } else if (kind_ != MidiTargetKind::Keyboard) {
      event_.addItem(TRANS("Note"), kSendNote);
      if (onOff_) event_.addItem(TRANS("Note Off"), kSendNoteOff);
      event_.addItem(TRANS("Controller"), kSendController);
      event_.addItem(TRANS("Program change"), kSendProgram);
      event_.addItem(TRANS("RPN (registered parameter)"), kSendRpn);
      event_.addItem(TRANS("NRPN (non-registered parameter)"), kSendNrpn);
      // A hex send is a whole message for each state, so only a target with
      // two states offers it.
      if (onOff_) event_.addItem(TRANS("Hex or SysEx"), kSendHex);
      // A console's text displays, in the GrandOrgue messages: a stop's or a
      // control's name, or a control's value.
      if (kind_ == MidiTargetKind::Switch || kind_ == MidiTargetKind::ContinuousControl) {
        event_.addItem(TRANS("Display, 32 characters"), kSendLcd);
        event_.addItem(TRANS("Display, 16 characters"), kSendText);
        event_.setTooltip(TRANS("Note: the release goes as a Note On at velocity 0. Note Off: the release goes as a Note Off (8n). Hex or SysEx: any other message, typed in hex."));
      }
      event_.onChange = [this] {
        applySendEvent(event_.getSelectedId(), send_);
        fillNumbers(number_, send_.kind, send_.number);
        show();
        changed();
      };
    }
    fillChannels(channel_, false);
    channel_.onChange = [this] { changed(); };
    number_.onChange = [this] {
      markProgramText(number_, send_.kind);
      changed();
    };
    offProgram_.addItem(TRANS("none"), 1);
    for (int n = 0; n < 128; ++n) offProgram_.addItem(juce::String(n + 1), n + 2);
    // A program in a bank, as "When on" takes it: "21 bank 1024" (#1511).
    offProgram_.setEditableText(true);
    offProgram_.onChange = [this] {
      if (offProgram_.getSelectedId() == 0 && !offProgram_.getText().trim().equalsIgnoreCase(TRANS("none")))
        markProgramText(offProgram_, MidiSourceKind::ProgramChange);
      else
        markProgramText(offProgram_, MidiSourceKind::Note);
      changed();
    };
    shows_.addItem(TRANS("Name"), 1);
    shows_.addItem(TRANS("Value (%)"), 2);
    shows_.onChange = [this] { changed(); };

    styleValue(parameter_, 0, 16383);
    parameter_.setTextBoxStyle(juce::Slider::TextBoxLeft, false, 56, kRow - 4);
    styleValue(transpose_, -48, 48);
    styleValue(high_, 0, 127);
    styleValue(low_, onOff_ ? -1 : 0, 127);
    low_.textFromValueFunction = [this](double v) {
      if (kind_ == MidiTargetKind::Keyboard && v <= 0) return TRANS("as played");
      return v < 0 ? TRANS("none") : juce::String(static_cast<int>(v));
    };
    low_.valueFromTextFunction = [](const juce::String& t) {
      const auto s = t.trim();
      return s.equalsIgnoreCase("none") || s.equalsIgnoreCase(TRANS("none")) ? -1.0
             : s.equalsIgnoreCase(TRANS("as played"))                       ? 0.0
                                                                            : s.getDoubleValue();
    };
    for (auto* s : {&parameter_, &transpose_, &high_, &low_}) s->onValueChange = [this] { changed(); };

    for (auto* e : {&hexOn_, &hexOff_}) {
      e->setTooltip(TRANS("MIDI messages in hex, one or several separated by commas: a system "
                          "exclusive message F0 to F7, or any other, for example F0 7D 01 F7, "
                          "B0 14 7F. Sent again after each load, so a controller's mode "
                          "message reaches it every time."));
      e->onReturnKey = e->onFocusLost = [this, e] { hexEdited(*e); };
    }
    hexOn_.setTextToShowWhenEmpty(TRANS("hex messages"), juce::Colours::grey);
    hexOff_.setTextToShowWhenEmpty(TRANS("none"), juce::Colours::grey);

    for (auto* l : {&deviceLabel_, &eventLabel_, &channelLabel_, &numberLabel_, &highLabel_, &lowLabel_, &bytesLabel_}) {
      l->setColour(juce::Label::textColourId, kDim);
      l->setJustificationType(juce::Justification::centredRight);
      addChildComponent(*l);
    }
    deviceLabel_.setText(TRANS("Device"), juce::dontSendNotification);
    eventLabel_.setText(TRANS("Event"), juce::dontSendNotification);
    channelLabel_.setText(TRANS("Channel"), juce::dontSendNotification);
    bytesLabel_.setText(TRANS("Sends"), juce::dontSendNotification);
    bytes_.setColour(juce::Label::textColourId, kText);
    bytes_.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 13.0f,
                                     juce::Font::plain));
    bytes_.setJustificationType(juce::Justification::topLeft);

    for (juce::Component* c : std::initializer_list<juce::Component*>{
             &device_, &event_, &channel_, &number_, &parameter_, &transpose_, &offProgram_, &shows_, &high_, &low_,
             &hexOn_, &hexOff_, &bytes_, &copy_, &testOn_, &testOff_})
      addChildComponent(*c);

    copy_.setTooltip(TRANS("The event, channel and number this object answers to on the Receive "
                           "tab: a lamp most often answers on the message that works it."));
    copy_.onClick = [this] {
      if (!received_) return;
      MidiSend s = send_;
      if (kind_ != MidiTargetKind::Keyboard) {
        s.kind = received_->kind;
        s.noteOff = false;
        s.parameter = MidiParameter::None;
        s.number = received_->number;
      }
      if (received_->channel > 0) s.channel = received_->channel;
      if (receivedOutput_.isNotEmpty()) s.device = receivedOutput_.toStdString();
      load(s);
      changed();
    };
    testOn_.onClick = [this] { test(true); };
    testOff_.onClick = [this] { test(false); };
    testOn_.setTooltip(TRANS("Sends it now, to check the lamp or the fader"));
    testOff_.setTooltip(TRANS("Sends it now, to check the lamp or the fader"));
    const bool keys = kind_ == MidiTargetKind::Keyboard;
    testOn_.setButtonText(keys                 ? TRANS("Send middle C")
                          : showsFrame(kind_) ? TRANS("Send frame 001")
                          : onOff_            ? TRANS("Send on")
                                              : TRANS("Send open"));
    testOff_.setButtonText(keys ? TRANS("Release it") : onOff_ ? TRANS("Send off") : TRANS("Send closed"));
  }

  void load(const MidiSend& s) {
    send_ = s;
    fillDevices();
    if (kind_ != MidiTargetKind::Keyboard) event_.setSelectedId(sendEventOf(s), juce::dontSendNotification);
    channel_.setSelectedId(juce::jlimit(1, 16, s.channel) + 1, juce::dontSendNotification);
    fillNumbers(number_, s.kind, s.number);
    parameter_.setValue(juce::jlimit(0, 16383, s.number), juce::dontSendNotification);
    transpose_.setValue(s.number, juce::dontSendNotification);
    // A program in a bank (#1012) is offered as it is.
    if (s.offProgram > 127 && offProgram_.indexOfItemId(s.offProgram + 2) < 0)
      offProgram_.addItem(juce::String(programText(s.offProgram)), s.offProgram + 2);
    offProgram_.setSelectedId(s.offProgram < 0 ? 1 : s.offProgram + 2, juce::dontSendNotification);
    shows_.setSelectedId(s.showsValue() ? 2 : 1, juce::dontSendNotification);
    high_.setValue(s.high, juce::dontSendNotification);
    low_.setValue(s.low, juce::dontSendNotification);
    low_.updateText();
    hexOn_.setText(juce::String(midiText(s.sysExOn)), juce::dontSendNotification);
    hexOff_.setText(juce::String(midiText(s.sysExOff)), juce::dontSendNotification);
    for (auto* e : {&hexOn_, &hexOff_}) e->removeColour(juce::TextEditor::outlineColourId);
    show();
  }

  MidiSend read() const { return send_; }

  void resized() override {
    auto r = getLocalBounds();
    auto line = [&r]() {
      auto l = r.removeFromTop(kRow);
      r.removeFromTop(kGap);
      return l;
    };
    auto put = [](juce::Rectangle<int> l, juce::Label& label, juce::Component& c, int width) {
      label.setBounds(l.removeFromLeft(110));
      l.removeFromLeft(kGap);
      c.setBounds(width > 0 ? l.removeFromLeft(width) : l);
      return l;
    };
    put(line(), deviceLabel_, device_, 0);
    if (kind_ != MidiTargetKind::Keyboard) put(line(), eventLabel_, event_, 0);
    if (hex()) {
      put(line(), highLabel_, hexOn_, 0);
      put(line(), lowLabel_, hexOff_, 0);
    } else {
      put(line(), channelLabel_, channel_, 80);
      juce::Component& number = kind_ == MidiTargetKind::Keyboard ? static_cast<juce::Component&>(transpose_)
                                : parameterSend() || display()   ? static_cast<juce::Component&>(parameter_)
                                                                 : static_cast<juce::Component&>(number_);
      if (numberLabel_.isVisible()) put(line(), numberLabel_, number, 140);
      auto values = line();
      if (highLabel_.isVisible()) {
        juce::Component& high = programPair() ? static_cast<juce::Component&>(number_)
                                : display()   ? static_cast<juce::Component&>(shows_)
                                              : static_cast<juce::Component&>(high_);
        values = put(values, highLabel_, high, display() ? 200 : 110);
      }
      if (lowLabel_.isVisible()) {
        values.removeFromLeft(kGap);
        lowLabel_.setBounds(values.removeFromLeft(80));
        values.removeFromLeft(kGap);
        (programPair() ? static_cast<juce::Component&>(offProgram_) : low_).setBounds(values.removeFromLeft(110));
      }
    }
    auto b = r.removeFromTop(44);
    bytesLabel_.setBounds(b.removeFromLeft(110).removeFromTop(kRow));
    b.removeFromLeft(kGap);
    bytes_.setBounds(b);
    r.removeFromTop(kGap);
    auto buttons = r.removeFromTop(kRow).withTrimmedLeft(110 + kGap);
    copy_.setBounds(buttons.removeFromLeft(200));
    buttons.removeFromLeft(kGap * 2);
    testOn_.setBounds(buttons.removeFromLeft(120));
    buttons.removeFromLeft(kGap);
    testOff_.setBounds(buttons.removeFromLeft(120));
  }

private:
  bool hex() const { return send_.kind == MidiSourceKind::SysEx && !display(); }
  bool display() const { return send_.display != MidiDisplay::None; }
  bool parameterSend() const {
    return send_.kind == MidiSourceKind::ControlChange && send_.parameter != MidiParameter::None;
  }
  // A program change on an on/off target sends one program when on and
  // another when off: its two values are programs.
  bool programPair() const { return onOff_ && send_.kind == MidiSourceKind::ProgramChange; }
  // "When off": none (-1), a program, or one typed with its bank; text that
  // names none keeps `previous`.
  int offProgramIn(int previous) const {
    const int id = offProgram_.getSelectedId();
    if (id > 0) return id - 2;
    if (offProgram_.getText().trim().equalsIgnoreCase(TRANS("none"))) return -1;
    return MidiEventDialog::numberFrom(MidiSourceKind::ProgramChange, 0, offProgram_.getText(), previous);
  }

  // Every output, then each the system has, and the one this event names
  // when it is not plugged in.
  void fillDevices() {
    device_.clear(juce::dontSendNotification);
    deviceItems_ = outputs_;
    const juce::String named = juce::String::fromUTF8(send_.device.c_str());
    device_.addItem(TRANS("Every MIDI output"), 1);
    for (int i = 0; i < deviceItems_.size(); ++i) device_.addItem(deviceItems_[i], i + 2);
    if (named.isNotEmpty() && !deviceItems_.contains(named)) {
      deviceItems_.add(named);
      device_.addItem(TRANS("%1 (not connected)").replace("%1", named), deviceItems_.size() + 1);
    }
    device_.setSelectedId(named.isEmpty() ? 1 : deviceItems_.indexOf(named) + 2, juce::dontSendNotification);
  }

  void show() {
    const bool keys = kind_ == MidiTargetKind::Keyboard, h = hex();
    deviceLabel_.setVisible(true);
    device_.setVisible(true);
    const bool program = send_.kind == MidiSourceKind::ProgramChange;
    eventLabel_.setVisible(!keys);
    event_.setVisible(!keys);
    hexOn_.setVisible(h);
    hexOff_.setVisible(h);
    const bool d = display(), lcd = send_.display == MidiDisplay::Lcd;
    channelLabel_.setVisible(!h && !d);
    channel_.setVisible(!h && !d);
    // The number: a note, controller or parameter; a manual's transpose; a
    // display's id. A control sending programs sends them across its range,
    // with no number.
    const bool number = !h && !programPair() && !(program && !onOff_);
    numberLabel_.setVisible(number);
    number_.setVisible(!h && !d && !keys && !parameterSend() && (number || programPair()));
    parameter_.setRange(0, d && !lcd ? 127 : 16383, 1);
    parameter_.setVisible(!h && (parameterSend() || d));
    transpose_.setVisible(keys);
    numberLabel_.setText(keys                                      ? TRANS("Transpose")
                         : d                                       ? TRANS("Display")
                         : parameterSend()                         ? TRANS("Parameter")
                         : send_.kind == MidiSourceKind::ControlChange ? TRANS("Controller")
                                                                   : TRANS("Note"),
                         juce::dontSendNotification);
    // The values: on and off; closed and open; a manual's velocity; what a
    // display shows, and in what colour. Only a control has a value to show.
    highLabel_.setVisible(!keys && (!d || kind_ == MidiTargetKind::ContinuousControl));
    high_.setVisible(!h && !d && !keys && !programPair());
    shows_.setVisible(d && kind_ == MidiTargetKind::ContinuousControl);
    lowLabel_.setVisible(!d || lcd);
    low_.setRange(onOff_ && !d ? -1 : 0, 127, 1);
    low_.setVisible(!h && !programPair() && (!d || lcd));
    offProgram_.setVisible(programPair());
    highLabel_.setText(d               ? TRANS("Shows")
                       : programPair() ? TRANS("Program when on")
                       : onOff_        ? TRANS("When on")
                                       : TRANS("Open"),
                       juce::dontSendNotification);
    lowLabel_.setText(keys     ? TRANS("Velocity")
                      : d      ? TRANS("Colour")
                      : onOff_ ? TRANS("When off")
                               : TRANS("Closed"),
                      juce::dontSendNotification);
    bytesLabel_.setVisible(true);
    bytes_.setVisible(true);
    copy_.setVisible(true);
    copy_.setButtonText(TRANS("Copy received"));
    copy_.setEnabled(received_.has_value() && !h && !d);
    testOn_.setVisible(true);
    testOff_.setVisible(!showsFrame(kind_));  // a frame has no closed state
    showBytes();
    resized();
  }

  // The bytes a state sends, for the form and the test buttons.
  std::vector<uint8_t> bytesFor(bool on) const {
    if (kind_ == MidiTargetKind::Keyboard) {
      RawMidi raw;
      if (!MidiMap::keyMessage(send_, 60, 100, on, raw)) return {};
      return {raw.bytes, raw.bytes + raw.size};
    }
    const int value = onOff_ ? (on ? 1 : 0) : (on ? 127 : 0);
    // A sequencer button's display shows the frame number: frame 1 stands in.
    if (display() && showsFrame(kind_)) return MidiMap::displayBytes(send_, "001");
    if (display()) return MidiMap::displayBytes(send_, MidiMap::displayText(send_, name_, value));
    return MidiMap::sendBytes(send_, value);
  }

  void showBytes() {
    // A display's message shows its text as text: in hex it runs past the form.
    const size_t head = send_.display == MidiDisplay::Lcd ? 6 : 4;
    auto text = [this, head](const std::vector<uint8_t>& b) {
      if (b.empty()) return TRANS("nothing");
      if (!display() || b.size() <= head + 1) return juce::String(midiText(b));
      const std::string chars(b.begin() + static_cast<long>(head), b.end() - 1);
      const std::vector<uint8_t> prefix(b.begin(), b.begin() + static_cast<long>(head));
      return juce::String(midiText(prefix)) + " \"" +
             juce::String(chars).trimEnd() + "\" F7";
    };
    const bool keys = kind_ == MidiTargetKind::Keyboard;
    if (showsFrame(kind_)) {
      bytes_.setText(TRANS("Frame 001: %1").replace("%1", text(bytesFor(true))), juce::dontSendNotification);
      return;
    }
    juce::String on = keys ? TRANS("Middle C: %1") : onOff_ ? TRANS("When on: %1") : TRANS("Open: %1");
    juce::String off = keys ? TRANS("Its release: %1") : onOff_ ? TRANS("When off: %1") : TRANS("Closed: %1");
    bytes_.setText(on.replace("%1", text(bytesFor(true))) + "\n" + off.replace("%1", text(bytesFor(false))),
                   juce::dontSendNotification);
  }

  void test(bool on) {
    if (onTest) onTest(bytesFor(on), send_.device);
  }

  // A message that does not read is outlined in red and left out.
  void hexEdited(juce::TextEditor& e) {
    std::vector<uint8_t> bytes;
    if (parseMidiText(e.getText().toStdString(), bytes)) {
      e.removeColour(juce::TextEditor::outlineColourId);
      e.setText(juce::String(midiText(bytes)), juce::dontSendNotification);
    } else {
      e.setColour(juce::TextEditor::outlineColourId, juce::Colours::red);
    }
    e.repaint();
    changed();
  }

  void changed() {
    MidiSend s = send_;
    const int device = device_.getSelectedId() - 2;
    s.device = device >= 0 && device < deviceItems_.size() ? deviceItems_[device].toStdString() : std::string();
    s.channel = juce::jmax(1, channel_.getSelectedId() - 1);
    if (kind_ == MidiTargetKind::Keyboard) {
      s.kind = MidiSourceKind::Note;
      s.number = static_cast<int>(transpose_.getValue());
      s.low = juce::jmax(0, static_cast<int>(low_.getValue()));
    } else {
      s.number = parameterSend() || display() ? static_cast<int>(parameter_.getValue())
                                              : numberIn(number_, s.kind, send_.number);
      s.low = static_cast<int>(low_.getValue());
      s.high = display() ? (kind_ == MidiTargetKind::ContinuousControl && shows_.getSelectedId() == 2 ? 1 : 0)
                         : static_cast<int>(high_.getValue());
      if (programPair()) s.offProgram = offProgramIn(send_.offProgram);
      if (hex()) {
        // A message that does not read keeps the one before.
        std::vector<uint8_t> bytes;
        if (parseMidiText(hexOn_.getText().toStdString(), bytes)) s.sysExOn = bytes;
        if (parseMidiText(hexOff_.getText().toStdString(), bytes)) s.sysExOff = bytes;
      }
    }
    send_ = s;
    showBytes();
    if (onChange) onChange();
  }

  MidiTargetKind kind_;
  bool onOff_;
  std::optional<MidiSource> received_;
  std::string name_;  // what a display of the object's name shows
  juce::StringArray outputs_, deviceItems_;  // deviceItems_: the Device box's, from its id 2
  juce::String receivedOutput_;
  MidiSend send_;
  juce::Label deviceLabel_, eventLabel_, channelLabel_, numberLabel_, highLabel_, lowLabel_, bytesLabel_, bytes_;
  juce::ComboBox device_, event_, channel_, number_, offProgram_, shows_;
  juce::Slider parameter_, transpose_, high_, low_;
  juce::TextEditor hexOn_, hexOff_;
  juce::TextButton copy_, testOn_, testOff_;
};

// What the console is sent when this object changes: its events listed on
// the left, the one chosen in the form.
class SendPanel : public juce::Component, private juce::ListBoxModel, private juce::Timer {
public:
  SendPanel(MasterpieceProcessor& p, MidiTargetKind kind, Id id)
      : proc_(p), kind_(kind), id_(id), receivedOutput_(receivedOutput(p, kind, id)),
        form_(kind, received(p, kind, id), p.displayNameOf(kind, id),
              midiPortLabels(juce::MidiOutput::getAvailableDevices()), receivedOutput_) {
    rows_ = p.midiMap().sendsFor(kind, id);
    list_.setModel(this);
    list_.setRowHeight(kRow);
    setStyledColour(list_, juce::ListBox::backgroundColourId, kBg.brighter(0.06f));
    addAndMakeVisible(list_);
    addAndMakeVisible(form_);
    form_.onChange = [this] {
      if (selected_ < 0 || selected_ >= static_cast<int>(rows_.size())) return;
      rows_[static_cast<size_t>(selected_)] = form_.read();
      commit();
      list_.repaintRow(selected_);
      showOutput();
    };
    form_.onTest = [this](const std::vector<uint8_t>& bytes, const std::string& device) {
      proc_.sendMidiNow(bytes, device);
    };
    for (auto* b : {&add_, &duplicate_, &delete_}) addAndMakeVisible(*b);
    add_.onClick = [this] {
      MidiSend s;
      if (kind_ == MidiTargetKind::ContinuousControl) s.kind = MidiSourceKind::ControlChange;
      if (showsFrame(kind_)) applySendEvent(kSendLcd, s);
      // A lamp most often answers on the message that works the stop.
      if (const auto* b = proc_.midiMap().bindingFor(kind_, id_)) {
        if (kind_ != MidiTargetKind::Keyboard && !showsFrame(kind_) && b->source.kind != MidiSourceKind::SysEx) {
          s.kind = b->source.kind;
          s.number = b->source.number;
          // A console that toggles on one program change expects it back both ways.
          if (s.kind == MidiSourceKind::ProgramChange && b->trigger == MidiTrigger::Toggle)
            s.offProgram = s.number;
        }
        if (b->source.channel > 0) s.channel = b->source.channel;
        // To the console it listens to, alone (#1001).
        s.device = receivedOutput_.toStdString();
      }
      add(s);
    };
    duplicate_.onClick = [this] {
      if (selected_ >= 0) add(rows_[static_cast<size_t>(selected_)]);
    };
    delete_.onClick = [this] {
      if (selected_ < 0) return;
      rows_.erase(rows_.begin() + selected_);
      commit();
      select(juce::jmin(selected_, static_cast<int>(rows_.size()) - 1));
    };
    duplicate_.setTooltip(TRANS("A copy of this event, to send the same to a second lamp or device"));
    addAndMakeVisible(empty_);
    styleNote(empty_, TRANS("Nothing is sent yet. New event adds one."));
    addAndMakeVisible(output_);
    output_.setColour(juce::Label::textColourId, kText);
    addAndMakeVisible(note_);
    styleNote(note_,
              MidiMap::sendsOnOff(kind)
                  ? TRANS("Sent whenever this comes on or goes off, however it moved: by your "
                          "console, a piston, the crescendo or a click. For the lamp in a drawstop "
                          "or an LED by a piston. When off \"none\" sends nothing when it goes off. "
                          "Saved with this organ.")
              : showsFrame(kind)
                  ? TRANS("Sent whenever the sequencer moves to another frame: the frame number, "
                          "for a display on your console. Saved with this organ.")
              : kind == MidiTargetKind::Keyboard
                  ? TRANS("Every key played on this manual is sent as a note on the channel, moved "
                          "by Transpose: to play a sound module or a second program from it. Saved "
                          "with this organ.")
                  : TRANS("Sent whenever this moves, across Closed to Open: for a motorised fader, "
                          "or a display that shows the swell box. Saved with this organ."));
    select(rows_.empty() ? -1 : 0);
    showOutput();
    startTimerHz(2);
  }

  ~SendPanel() override { list_.setModel(nullptr); }

  void paint(juce::Graphics& g) override { g.fillAll(tone(kBg)); }

  void resized() override {
    auto r = getLocalBounds().reduced(12);
    output_.setBounds(r.removeFromTop(22));
    r.removeFromTop(8);
    note_.setBounds(r.removeFromBottom(52));
    r.removeFromBottom(6);
    auto left = r.removeFromLeft(260);
    r.removeFromLeft(12);
    auto buttons = left.removeFromBottom(kRow);
    left.removeFromBottom(kGap);
    const int w = (buttons.getWidth() - 2 * kGap) / 3;
    add_.setBounds(buttons.removeFromLeft(w));
    buttons.removeFromLeft(kGap);
    duplicate_.setBounds(buttons.removeFromLeft(w));
    buttons.removeFromLeft(kGap);
    delete_.setBounds(buttons);
    list_.setBounds(left);
    form_.setBounds(r);
    empty_.setBounds(r.removeFromTop(40));
  }

private:
  static std::optional<MidiSource> received(MasterpieceProcessor& p, MidiTargetKind kind, Id id) {
    const auto* b = p.midiMap().bindingFor(kind, id);
    if (b == nullptr || b->source.kind == MidiSourceKind::SysEx || b->source.kind == MidiSourceKind::None)
      return std::nullopt;
    return b->source;
  }
  // The output of the device the Receive tab listens to, or empty.
  static juce::String receivedOutput(MasterpieceProcessor& p, MidiTargetKind kind, Id id) {
    const auto* b = p.midiMap().bindingFor(kind, id);
    return b == nullptr ? juce::String() : p.outputLabelForInput(b->source.deviceId);
  }

  int getNumRows() override { return static_cast<int>(rows_.size()); }

  void paintListBoxItem(int row, juce::Graphics& g, int w, int h, bool selected) override {
    if (row < 0 || row >= static_cast<int>(rows_.size())) return;
    if (selected) g.fillAll(tone(juce::Colour(0xff2f4f7a)));
    g.setColour(tone(kText));
    g.setFont(juce::FontOptions(13.0f));
    g.drawText(juce::String(row + 1) + ".  " + describeSend(kind_, rows_[static_cast<size_t>(row)]),
               8, 0, w - 12, h, juce::Justification::centredLeft, true);
  }

  void selectedRowsChanged(int row) override {
    if (row != selected_) select(row);
  }

  void timerCallback() override { showOutput(); }

  void showOutput() {
    const auto open = proc_.openMidiOutputLabels();
    const bool any = selected_ >= 0 && selected_ < static_cast<int>(rows_.size());
    const juce::String device =
        any ? juce::String::fromUTF8(rows_[static_cast<size_t>(selected_)].device.c_str()) : juce::String();
    // The event's own output, or every one open.
    const bool ready = device.isEmpty() ? !open.isEmpty() : proc_.midiOutputOpen(device.toStdString());
    output_.setText(ready ? TRANS("Sent to %1").replace("%1", device.isEmpty() ? open.joinIntoString(", ") : device)
                    : device.isEmpty()
                        ? TRANS("No MIDI output is chosen: choose one in Settings, MIDI.")
                        : TRANS("To send to %1, choose it in Settings, MIDI, MIDI output.").replace("%1", device),
                    juce::dontSendNotification);
    output_.setColour(juce::Label::textColourId, ready ? kText : juce::Colours::orange);
  }

  void add(const MidiSend& s) {
    // Kept, and sent from its first change: an unset row goes nowhere.
    rows_.push_back(s);
    commit(true);
    select(static_cast<int>(rows_.size()) - 1);
  }

  void select(int row) {
    selected_ = row;
    list_.updateContent();
    const bool any = row >= 0 && row < static_cast<int>(rows_.size());
    if (any) {
      list_.selectRow(row, false, true);
      form_.load(rows_[static_cast<size_t>(row)]);
    } else {
      list_.deselectAllRows();
    }
    form_.setVisible(any);
    empty_.setVisible(rows_.empty());
    duplicate_.setEnabled(any);
    delete_.setEnabled(any);
    list_.repaint();
  }

  void commit(bool quietNew = false) { proc_.setObjectSends(kind_, id_, rows_, quietNew); }

  MasterpieceProcessor& proc_;
  MidiTargetKind kind_;
  Id id_;
  std::vector<MidiSend> rows_;
  int selected_ = -1;
  juce::ListBox list_;
  juce::String receivedOutput_;  // before form_, which is given it
  SendForm form_;
  juce::TextButton add_{TRANS("New event")}, duplicate_{TRANS("Duplicate")}, delete_{TRANS("Delete")};
  juce::Label empty_, output_, note_;
};

// ----------------------------------------------------------------- Shortcut

// A button that, once clicked, takes the next key pressed.
class KeyButton : public juce::TextButton {
public:
  std::function<void(const juce::String&)> onKey;

  KeyButton() {
    setWantsKeyboardFocus(true);
    onClick = [this] {
      capturing_ = true;
      show();
      grabKeyboardFocus();
    };
  }
  void setKey(const juce::String& key) {
    key_ = key;
    show();
  }
  bool keyPressed(const juce::KeyPress& k) override {
    if (!capturing_) return juce::TextButton::keyPressed(k);
    capturing_ = false;
    if (k != juce::KeyPress(juce::KeyPress::escapeKey)) {
      key_ = k.getTextDescription();
      if (onKey) onKey(key_);
    }
    show();
    return true;
  }
  void focusLost(FocusChangeType) override {
    capturing_ = false;
    show();
  }

private:
  void show() {
    setButtonText(capturing_ ? TRANS("Press a key...") : key_.isEmpty() ? TRANS("None") : key_);
    setColour(juce::TextButton::buttonColourId,
              capturing_ ? juce::Colours::darkorange : juce::Colour(0xff2a2f38));
  }
  juce::String key_;
  bool capturing_ = false;
};

class ShortcutPanel : public juce::Component {
public:
  ShortcutPanel(MasterpieceProcessor& p, MidiTargetKind kind, Id id)
      : proc_(p), kind_(kind), id_(id) {
    const auto existing = p.midiMap().shortcutsFor(kind, id);
    for (const auto& k : existing) {
      if (k.step >= 0 && up_.isEmpty()) {
        up_ = juce::String(k.key);
        if (k.step > 0) step_.setValue(k.step, juce::dontSendNotification);
      } else if (k.step < 0 && down_.isEmpty()) {
        down_ = juce::String(k.key);
        step_.setValue(-k.step, juce::dontSendNotification);
      }
    }
    const bool control = kind == MidiTargetKind::ContinuousControl;
    addAndMakeVisible(upLabel_);
    upLabel_.setText(control ? TRANS("Opens it") : TRANS("Draws or cancels it"), juce::dontSendNotification);
    upLabel_.setColour(juce::Label::textColourId, kText);
    addAndMakeVisible(upKey_);
    upKey_.setKey(up_);
    upKey_.onKey = [this](const juce::String& k) { up_ = k; commit(); };
    addAndMakeVisible(clearUp_);
    clearUp_.onClick = [this] { up_.clear(); upKey_.setKey({}); commit(); };
    if (control) {
      addAndMakeVisible(downLabel_);
      downLabel_.setText(TRANS("Closes it"), juce::dontSendNotification);
      downLabel_.setColour(juce::Label::textColourId, kText);
      addAndMakeVisible(downKey_);
      downKey_.setKey(down_);
      downKey_.onKey = [this](const juce::String& k) { down_ = k; commit(); };
      addAndMakeVisible(clearDown_);
      clearDown_.onClick = [this] { down_.clear(); downKey_.setKey({}); commit(); };
      addAndMakeVisible(stepLabel_);
      stepLabel_.setText(TRANS("Each press moves it by"), juce::dontSendNotification);
      stepLabel_.setColour(juce::Label::textColourId, kText);
      styleValue(step_, 1, 64);
      if (step_.getValue() < 1) step_.setValue(8, juce::dontSendNotification);
      addAndMakeVisible(step_);
      step_.onValueChange = [this] { commit(); };
    }
    addAndMakeVisible(note_);
    styleNote(note_, TRANS("Click the button, then press the key, with Ctrl, Alt or Shift if you "
                           "like. Escape leaves it as it was. The key works while the console window "
                           "is in front. One key can work several things at once. Saved with this "
                           "organ."));
  }

  void paint(juce::Graphics& g) override { g.fillAll(tone(kBg)); }

  void resized() override {
    auto r = getLocalBounds().reduced(12);
    auto line = [&r](juce::Label& l, juce::Component& a, juce::Component& b) {
      auto row = r.removeFromTop(kRow + 2);
      r.removeFromTop(8);
      layoutRow(row, {{&l, 170}, {&a, 180}, {&b, 80}});
    };
    line(upLabel_, upKey_, clearUp_);
    if (kind_ == MidiTargetKind::ContinuousControl) {
      line(downLabel_, downKey_, clearDown_);
      auto row = r.removeFromTop(kRow + 2);
      r.removeFromTop(8);
      layoutRow(row, {{&stepLabel_, 170}, {&step_, 110}});
    }
    r.removeFromTop(8);
    note_.setBounds(r.removeFromTop(64));
  }

private:
  void commit() {
    std::vector<KeyShortcut> rows;
    const int step = static_cast<int>(step_.getValue());
    if (up_.isNotEmpty()) {
      KeyShortcut k;
      k.key = up_.toStdString();
      k.step = kind_ == MidiTargetKind::ContinuousControl ? step : 0;
      rows.push_back(k);
    }
    if (down_.isNotEmpty() && kind_ == MidiTargetKind::ContinuousControl) {
      KeyShortcut k;
      k.key = down_.toStdString();
      k.step = -step;
      rows.push_back(k);
    }
    proc_.setObjectShortcuts(kind_, id_, rows);
  }

  MasterpieceProcessor& proc_;
  MidiTargetKind kind_;
  Id id_;
  juce::String up_, down_;
  juce::Label upLabel_, downLabel_, stepLabel_, note_;
  KeyButton upKey_, downKey_;
  juce::TextButton clearUp_{TRANS("Clear")}, clearDown_{TRANS("Clear")};
  juce::Slider step_;
};

// GrandOrgue's shape: one window per object, a tab per direction.
class MidiEventContent : public juce::Component {
public:
  MidiEventContent(MasterpieceProcessor& p, MidiTargetKind kind, Id id)
      : tabs_(body_.tabs),
        scoped_(body_, MidiMap::isConsoleTarget(kind) ? SettingScope::AllOrgans : SettingScope::ThisOrgan,
                kind == MidiTargetKind::PlayerDivisional || kind == MidiTargetKind::PlayerDivisionalCancel
                    ? TRANS("Saved for the organ loaded; an organ with no mapping of its own here uses it too")
                    : juce::String()) {
    addAndMakeVisible(scoped_);
    addStyledTab(tabs_, TRANS("Receive"), kBg, new ReceivePanel(p, kind, id), true);
    // Everything with a state a console can show: a stop, a control, a manual,
    // and the program's buttons that light -- the generals, the divisionals,
    // the setter, the recorder. A page turn has nothing to show.
    if (MidiMap::hasSendState(kind))
      addStyledTab(tabs_, TRANS("Send"), kBg, new SendPanel(p, kind, id), true);
    // No key of the computer's keyboard quits the program or turns the computer
    // off.
    if (kind != MidiTargetKind::QuitProgram && kind != MidiTargetKind::PowerOffComputer)
      addStyledTab(tabs_, TRANS("Shortcut"), kBg, new ShortcutPanel(p, kind, id), true);
    // The control's own window has no other place for it (#1832).
    if (kind == MidiTargetKind::Switch && p.canKeepOn(id)) {
      auto& keep = body_.keepOn;
      keep.setToggleState(p.keptOn(id), juce::dontSendNotification);
      keep.setColour(juce::ToggleButton::textColourId, kText);
      keep.setTooltip(TRANS("Drawn at every load. Pistons, cancels and the crescendo leave it alone; "
                            "a click, a key or a MIDI message still moves it."));
      keep.onClick = [&p, &keep, id] { p.setKeptOn(id, keep.getToggleState()); };
      body_.addAndMakeVisible(keep);
    }
  }
  void resized() override { scoped_.setBounds(getLocalBounds()); }

private:
  // The tabs, and under them the one setting a switch has beside its MIDI.
  struct Body : juce::Component {
    juce::TabbedComponent tabs{juce::TabbedButtonBar::TabsAtTop};
    juce::ToggleButton keepOn{TRANS("Keep on")};
    Body() { addAndMakeVisible(tabs); }
    void resized() override {
      auto r = getLocalBounds();
      if (keepOn.getParentComponent() == this)
        keepOn.setBounds(r.removeFromBottom(kRow + kGap).reduced(12, 0).withHeight(kRow));
      tabs.setBounds(r);
    }
  };
  Body body_;
  juce::TabbedComponent& tabs_;
  // Whether the mapping works on every organ or on this one (D#1214).
  ScopedTab scoped_;
};

} // namespace

juce::String MidiEventDialog::switchName(const OrganModel& m, Id id) {
  // The set's own words for the switch win, and the wiring answers only for a
  // switch named by a number: mp::switchLabel holds the rule, and its test
  // holds the two consoles that wrote it (#591).
  const auto name = mp::switchLabel(m, id);
  if (!name.empty()) return juce::String(name);
  return TRANS("Switch %1").replace("%1", juce::String(static_cast<int>(id)));
}

bool MidiEventDialog::heldOffered(MidiTargetKind kind, MidiSourceKind source) {
  return kind == MidiTargetKind::Switch && source != MidiSourceKind::ProgramChange &&
         source != MidiSourceKind::SysEx;
}

juce::String MidiEventDialog::describeBinding(const MidiBinding& b) {
  juce::String what = b.source.kind == MidiSourceKind::Note            ? TRANS("Note %1")
                      : b.source.kind == MidiSourceKind::ProgramChange ? TRANS("Program %1")
                      : b.source.kind == MidiSourceKind::SysEx         ? TRANS("SysEx #%1")
                      : b.source.kind == MidiSourceKind::Rpn           ? TRANS("RPN %1")
                      : b.source.kind == MidiSourceKind::Nrpn          ? TRANS("NRPN %1")
                                                                       : TRANS("CC %1");
  // A program received is named by its number as sent, with its bank when
  // it has one (#1012).
  const bool banked = b.source.kind == MidiSourceKind::ProgramChange && b.source.number > 127;
  what = what.replace("%1", banked ? juce::String(programPart(b.source.number)) + " bank " +
                                         juce::String(programBank(b.source.number))
                                   : juce::String(b.source.number));
  if (b.source.kind == MidiSourceKind::ProgramChange && b.source.number == kProgramRange)
    what = TRANS("Programs %1 to %2")
               .replace("%1", juce::String(std::min(b.lowValue, b.highValue) + 1))
               .replace("%2", juce::String(std::max(b.lowValue, b.highValue) + 1));
  if (b.source.channel > 0) what << " " << TRANS("ch %1").replace("%1", juce::String(b.source.channel));
  return what;
}

juce::String MidiEventDialog::describeIncoming(const MidiBinding& b) {
  if (b.source.kind != MidiSourceKind::Note || b.source.number < 0 || b.source.number > 127)
    return describeBinding(b);
  juce::String what = TRANS("Note %1").replace("%1", noteName(b.source.number));
  if (b.source.channel > 0) what << " " << TRANS("ch %1").replace("%1", juce::String(b.source.channel));
  return what;
}

std::pair<juce::String, juce::String> MidiEventDialog::keepBothText(const MasterpieceProcessor& p,
                                                                   const MidiBinding& learned,
                                                                   const std::vector<MidiBinding>& others) {
  juce::StringArray names;
  for (const auto& b : others) {
    const auto name = targetName(p, b.targetKind, b.targetId);
    names.addIfNotAlreadyThere(name.isNotEmpty() ? name : TRANS("another control"));
  }
  const auto control = targetName(p, learned.targetKind, learned.targetId);
  juce::String message = TRANS("%1 already works these controls:").replace("%1", describeIncoming(learned));
  for (const auto& n : names) message << "\n  - " << n;
  message << "\n\n" << TRANS("Keep both: one press works all of them. Move here: only %1 answers it.")
                           .replace("%1", control.isNotEmpty() ? control : TRANS("this control"));
  return {TRANS("Learn %1").replace("%1", control), message};
}

void MidiEventDialog::askKeepBoth(const MasterpieceProcessor& p, const MidiBinding& learned,
                                  const std::vector<MidiBinding>& others,
                                  std::function<void(MasterpieceProcessor::LearnChoice)> done) {
  using Choice = MasterpieceProcessor::LearnChoice;
  const auto [title, message] = keepBothText(p, learned, others);
  juce::AlertWindow::showAsync(
      juce::MessageBoxOptions()
          .withIconType(juce::MessageBoxIconType::QuestionIcon)
          .withTitle(title)
          .withMessage(message)
          .withButton(juce::MessageBoxButtonOptions(TRANS("Keep both"), 1).withPreferredAction())
          .withButton(juce::MessageBoxButtonOptions(TRANS("Move here"), 2))
          .withButton(juce::MessageBoxButtonOptions(TRANS("Cancel"), 0).withRole(juce::MessageBoxButtonRole::cancel)),
      [done = std::move(done)](int result) {
        if (done) done(result == 1 ? Choice::KeepBoth : result == 2 ? Choice::MoveHere : Choice::Cancel);
      });
}

juce::StringArray MidiEventDialog::sendAndKeyLines(const MidiMap& map, MidiTargetKind kind, Id id) {
  juce::StringArray out;
  for (const MidiSend& s : map.sendsFor(kind, id)) {
    juce::String what = s.kind == MidiSourceKind::SysEx           ? TRANS("SysEx")
                        : s.kind == MidiSourceKind::Note          ? TRANS("Note %1")
                        : s.kind == MidiSourceKind::ProgramChange ? TRANS("Program %1")
                                                                  : TRANS("CC %1");
    what = what.replace("%1", s.kind == MidiSourceKind::ProgramChange ? juce::String(programText(s.number))
                                                                      : juce::String(s.number));
    if (s.kind != MidiSourceKind::SysEx) what << " " << TRANS("ch %1").replace("%1", juce::String(s.channel));
    out.add(TRANS("Sends %1").replace("%1", what));
  }
  for (const KeyShortcut& k : map.shortcutsFor(kind, id))
    out.add(TRANS("Key %1").replace("%1", juce::String::fromUTF8(k.key.c_str())));
  return out;
}

bool MidiEventDialog::addMappings(juce::PopupMenu& menu, const MidiMap& map, MidiTargetKind kind, Id id) {
  juce::StringArray lines;
  for (const MidiBinding* b : map.bindingsFor(kind, id)) lines.add(describeBinding(*b));
  lines.addArray(sendAndKeyLines(map, kind, id));
  if (lines.isEmpty()) menu.addSectionHeader(TRANS("Not mapped"));
  for (const auto& line : lines) menu.addSectionHeader(line);
  return !lines.isEmpty();
}

juce::String MidiEventDialog::targetName(const MasterpieceProcessor& p, MidiTargetKind kind, Id id) {
  return objectName(p, kind, id);
}

void MidiEventDialog::show(MasterpieceProcessor& p, MidiTargetKind kind, Id id,
                           const juce::String& name) {
  auto content = std::make_unique<MidiEventContent>(p, kind, id);
  // Wide enough for a switch's or a piston's row with its off and on values
  // and its debounce time, and for a shoe's range of programs.
  content->setSize(MidiMap::hasSendState(kind) || pressable(kind) ? 1040 : 960, 500 + ScopedTab::kBar);
  juce::DialogWindow::LaunchOptions o;
  o.content.setOwned(content.release());
  o.dialogTitle = (name.isNotEmpty() ? name : objectName(p, kind, id)) + " - MIDI";
  o.dialogBackgroundColour = kBg;
  o.escapeKeyTriggersCloseButton = true;
  o.useNativeTitleBar = true;
  o.resizable = true;
  launchDialog(o, true, &p);
}

namespace {

// The one-step learn (#1245): what the MIDI window's "Learn on and off" does,
// on its own, with the lamp's send made from what was heard.
class LearnOnOffContent final : public juce::Component, private juce::Timer {
public:
  LearnOnOffContent(MasterpieceProcessor& p, Id switchId) : proc_(p), id_(switchId) {
    addAndMakeVisible(step_);
    step_.setFont(juce::Font(juce::FontOptions(16.0f, juce::Font::bold)));
    step_.setColour(juce::Label::textColourId, juce::Colours::white);
    step_.setJustificationType(juce::Justification::centred);
    addAndMakeVisible(note_);
    note_.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
    note_.setJustificationType(juce::Justification::centredTop);
    addAndMakeVisible(alsoSend_);
    alsoSend_.setButtonText(TRANS("Light lamp"));
    alsoSend_.setTooltip(TRANS("Sends the console what it sent for this tab, so its lamp or magnet follows the stop. "
                               "Kept for the next stops learned."));
    alsoSend_.setToggleState(proc_.learnAlsoSends(), juce::dontSendNotification);
    alsoSend_.onClick = [this] { proc_.setLearnAlsoSends(alsoSend_.getToggleState()); };
    // A lit tab that springs back (#1640): each press flips the stop, and the
    // lamp shows where it is.
    addAndMakeVisible(button_);
    button_.setButtonText(TRANS("Push button"));
    button_.setTooltip(TRANS("For a momentary button or a tab that springs back. One press draws the stop and the next "
                             "press cancels it. Kept for the next stops learned."));
    button_.setToggleState(learnAsButton(), juce::dontSendNotification);
    button_.onClick = [this] {
      learnAsButton() = button_.getToggleState();
      note_.setText(noteText(), juce::dontSendNotification);
    };
    addAndMakeVisible(again_);
    again_.onClick = [this] { start(); };
    addAndMakeVisible(close_);
    close_.onClick = [this] {
      juce::Component::SafePointer<juce::DialogWindow> dw(findParentComponentOfClass<juce::DialogWindow>());
      juce::MessageManager::callAsync([dw] {
        if (dw != nullptr) dw->closeButtonPressed();
      });
    };
    setSize(460, 240);
    start();
  }
  ~LearnOnOffContent() override {
    if (listening_) proc_.cancelMidiListen(listen_);
  }

  void resized() override {
    auto r = getLocalBounds().reduced(14);
    step_.setBounds(r.removeFromTop(30));
    note_.setBounds(r.removeFromTop(64));
    alsoSend_.setBounds(r.removeFromTop(28));
    button_.setBounds(r.removeFromTop(28));
    auto buttons = r.removeFromBottom(30);
    close_.setBounds(buttons.removeFromRight(110));
    buttons.removeFromRight(8);
    again_.setBounds(buttons.removeFromRight(130));
  }

private:
  void start() {
    listen_ = proc_.beginMidiListenPair();
    listening_ = true;
    shown_ = -1;
    again_.setButtonText(TRANS("Learn again"));
    again_.setEnabled(false);
    note_.setText(noteText(), juce::dontSendNotification);
    startTimerHz(20);
  }

  // The choice is the player's console's, the same for every tab: kept while
  // the program runs.
  static bool& learnAsButton() {
    static bool asButton = false;
    return asButton;
  }

  juce::String noteText() const {
    return button_.getToggleState()
               ? TRANS("Press the button on the console and let it go. Each press then switches this stop, in place "
                       "of the messages it had.")
               : TRANS("Move the stop on the console: on first, then off. The messages it sends are learned for "
                       "this stop, in place of the ones it had.");
  }

  void timerCallback() override {
    MidiSource on, off;
    int onValue = 0, offValue = 0;
    if (proc_.takeHeardMidiPair(on, onValue, off, offValue, listen_)) {
      listening_ = false;
      stopTimer();
      MidiBinding base;
      const auto sw = proc_.organModel().switches.find(id_);
      base.latching = sw == proc_.organModel().switches.end() || sw->second.latching;
      // A button: the press alone, and the lamp lit by the press's message
      // at its value and dark at 0.
      const bool asButton = button_.getToggleState();
      if (asButton) {
        off = on;
        offValue = 0;
      }
      const auto rows = asButton ? MidiMap::bindingsForButton(base, on)
                                 : MidiMap::bindingsForOnOff(base, on, onValue, off, offValue);
      proc_.setObjectBindings(MidiTargetKind::Switch, id_, rows);
      juce::StringArray what;
      for (const auto& b : rows) what.add(MidiEventDialog::describeBinding(b));
      juce::String text = TRANS("Learned: %1").replace("%1", what.joinIntoString(", "));
      if (alsoSend_.getToggleState()) {
        // The send made from the pair replaces an earlier one made this way
        // for the same messages; other sends stay.
        const MidiSend made = MidiMap::sendForOnOff(MidiTargetKind::Switch, id_, on, onValue, off, offValue);
        auto sends = proc_.midiMap().sendsFor(MidiTargetKind::Switch, id_);
        sends.erase(std::remove_if(sends.begin(), sends.end(),
                                   [&](const MidiSend& s) {
                                     return s.kind == made.kind && s.channel == made.channel &&
                                            s.number == made.number && s.sysExOn == made.sysExOn;
                                   }),
                    sends.end());
        sends.push_back(made);
        proc_.setObjectSends(MidiTargetKind::Switch, id_, sends);
        text << "\n" << TRANS("The console is sent the same, to light its lamp.");
      }
      step_.setText(TRANS("Done"), juce::dontSendNotification);
      note_.setText(text, juce::dontSendNotification);
      again_.setEnabled(true);
      return;
    }
    if (!proc_.midiListening(listen_)) {
      listening_ = false;
      stopTimer();
      again_.setEnabled(true);
      return;
    }
    if (const int step = proc_.midiListenPairStep(); step != shown_) {
      shown_ = step;
      if (button_.getToggleState())
        step_.setText(step == 0 ? TRANS("Press it...") : TRANS("Now let it go..."), juce::dontSendNotification);
      else
        step_.setText(step == 0 ? TRANS("Move it on...") : TRANS("Now move it off..."), juce::dontSendNotification);
    }
  }

  MasterpieceProcessor& proc_;
  Id id_;
  bool listening_ = false;
  int listen_ = 0;
  int shown_ = -1;
  juce::Label step_, note_;
  juce::ToggleButton alsoSend_, button_;
  juce::TextButton again_, close_{TRANS("Close")};
};

}  // namespace

void MidiEventDialog::showLearnOnOff(MasterpieceProcessor& p, Id switchId) {
  juce::DialogWindow::LaunchOptions o;
  o.content.setOwned(new LearnOnOffContent(p, switchId));
  o.dialogTitle = objectName(p, MidiTargetKind::Switch, switchId) + " - " + TRANS("Learn on and off");
  o.dialogBackgroundColour = kBg;
  o.escapeKeyTriggersCloseButton = true;
  o.useNativeTitleBar = true;
  o.resizable = false;
  launchDialog(o, true, &p);
}

std::unique_ptr<juce::Component> MidiEventDialog::makeContent(MasterpieceProcessor& p, MidiTargetKind kind,
                                                              Id id) {
  return std::make_unique<MidiEventContent>(p, kind, id);
}

std::unique_ptr<juce::Component> MidiEventDialog::makeSendPanel(MasterpieceProcessor& p,
                                                                MidiTargetKind kind, Id id) {
  return std::make_unique<SendPanel>(p, kind, id);
}

int MidiEventDialog::numberFrom(MidiSourceKind kind, int selectedId, const juce::String& text, int previous,
                                bool* valid) {
  if (valid != nullptr) *valid = true;
  if (kind == MidiSourceKind::ProgramChange && selectedId == 0) {
    const int typed = parseProgramText(text.toStdString());
    if (typed >= 0) return typed;
    if (valid != nullptr) *valid = false;
    return previous;
  }
  return juce::jmax(0, selectedId - 1);
}

} // namespace mp::ui
