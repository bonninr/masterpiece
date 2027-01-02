#include "LockUi.h"

#include "Mobile.h"
#include "Styles.h"

#include <utility>

namespace mp::ui {

namespace {
constexpr int kLine = kMobile ? 40 : 28;

// One small window with one field. `answer` returns false to ask again.
void askCode(const juce::String& title, const juce::String& text, const juce::String& button, bool hidden,
             std::function<bool(const juce::String&)> answer, std::function<void()> after = {}) {
  auto* w = new juce::AlertWindow(title, text, juce::MessageBoxIconType::NoIcon);
  w->addTextEditor("code", {}, TRANS("Code"), hidden);
  w->addButton(button, 1, juce::KeyPress(juce::KeyPress::returnKey));
  w->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
  if (auto* field = w->getTextEditor("code")) field->grabKeyboardFocus();
  w->enterModalState(true, juce::ModalCallbackFunction::create([=](int chosen) {
                       const auto code = w->getTextEditorContents("code");
                       if (chosen == 1 && !answer(code)) return;
                       if (after) after();
                     }),
                     true);
}

void askToOpen(MasterpieceProcessor& proc, std::function<void()> then, bool wrongBefore = false) {
  // A host can take the plug-in away with the question open.
  const auto there = [alive = proc.aliveToken()] {
    const auto token = alive.lock();
    return token != nullptr && token->load();
  };
  askCode(TRANS("Settings locked"),
          wrongBefore ? TRANS("That code is not right. Try again.") : TRANS("Type the code to change them."),
          TRANS("Unlock"), true, [&proc, then, there](const juce::String& code) {
            if (!there()) return true;
            if (!proc.settingsLock().open(code)) {
              juce::MessageManager::callAsync([&proc, then, there] {
                if (there()) askToOpen(proc, then, true);
              });
              return false;
            }
            if (then) juce::MessageManager::callAsync(then);
            return true;
          });
}
}  // namespace

bool settingsHeld(MasterpieceProcessor& proc, std::function<void()> then) {
  if (!proc.settingsLock().closed()) return false;
  askToOpen(proc, std::move(then));
  return true;
}

bool combinationsHeld(MasterpieceProcessor& proc, std::function<void()> then) {
  if (!proc.settingsLock().combinationsClosed()) return false;
  askToOpen(proc, std::move(then));
  return true;
}

// ------------------------------------------------------------------ padlock

PadlockButton::PadlockButton(MasterpieceProcessor& p) : juce::Button(TRANS("Lock")), proc_(p) {
  onClick = [this] {
    if (settingsHeld(proc_)) return;
    proc_.settingsLock().close();
    look();
    if (onClosed) onClosed();
  };
  look();
}

void PadlockButton::look() {
  const int now = proc_.settingsLock().changes();
  if (now == std::exchange(seen_, now)) return;
  const bool closed = proc_.settingsLock().closed();
  setTitle(closed ? TRANS("Settings locked") : TRANS("Settings unlocked"));
  setTooltip(closed ? TRANS("The settings are locked. Press and type the code to change them")
                    : TRANS("The settings are open. Press to lock them"));
  repaint();
}

void PadlockButton::paintButton(juce::Graphics& g, bool over, bool down) {
  const bool closed = proc_.settingsLock().closed();
  g.setColour(tone(juce::Colour(over || down || hasKeyboardFocus(false) ? 0xff3a414e : 0xff2a2f39)));
  g.fillRoundedRectangle(getLocalBounds().toFloat().reduced(0.5f), 4.0f);
  const float s = std::min(getWidth(), getHeight()) * 0.56f;
  const auto at = getLocalBounds().toFloat().withSizeKeepingCentre(s, s);
  const auto body = at.withTrimmedTop(s * 0.44f).reduced(s * 0.08f, 0.0f);
  g.setColour(closed ? juce::Colour(0xffe8b04a) : tone(juce::Colour(0xffb9c2d0)));
  g.fillRoundedRectangle(body, s * 0.1f);
  // The shackle: over the body when closed, swung to its side when open.
  const float r = s * 0.24f, x = at.getCentreX() + (closed ? 0.0f : s * 0.3f), top = at.getY() + s * 0.06f + r;
  juce::Path shackle;
  shackle.startNewSubPath(x - r, body.getY());
  shackle.lineTo(x - r, top);
  shackle.addCentredArc(x, top, r, r, 0.0f, -juce::MathConstants<float>::halfPi, juce::MathConstants<float>::halfPi);
  if (closed) shackle.lineTo(x + r, body.getY());
  g.strokePath(shackle, juce::PathStrokeType(s * 0.12f));
}

// ------------------------------------------------------------------ settings

LockPanel::LockPanel(MasterpieceProcessor& p) : proc_(p) {
  heading_.setText(TRANS("Lock"), juce::dontSendNotification);
  heading_.setFont(juce::Font(juce::FontOptions(16.0f, juce::Font::bold)));
  note_.setText(TRANS("For an organ with many players. A code keeps these settings, the organ's own and the MIDI "
                      "setup as they are. Playing stays free."),
                juce::dontSendNotification);
  note_.setJustificationType(juce::Justification::topLeft);
  note_.setMinimumHorizontalScale(0.8f);
  lock_.setButtonText(TRANS("Lock settings"));
  combinations_.setButtonText(TRANS("Lock combinations"));
  change_.setButtonText(TRANS("Change code"));
  for (auto* c : std::initializer_list<juce::Component*>{&heading_, &note_, &lock_, &combinations_, &change_})
    addAndMakeVisible(*c);
  lock_.onClick = [this] {
    if (lock_.getToggleState()) askNewCode();
    else proc_.settingsLock().remove();
    refresh();
  };
  combinations_.onClick = [this] {
    proc_.settingsLock().coverCombinations(combinations_.getToggleState());
    refresh();
  };
  change_.onClick = [this] { askNewCode(); };
  refresh();
}

void LockPanel::askNewCode() {
  // The code shows as it is typed: it is asked once.
  juce::Component::SafePointer<LockPanel> self(this);
  askCode(TRANS("Lock settings"),
          TRANS("Choose a code of %1 characters or more. The padlock in the top bar closes the lock, and so does "
                "the end of the program.")
              .replace("%1", juce::String(SettingsLock::kLeastCode)),
          TRANS("Save"), false,
          [self](const juce::String& code) {
            if (self == nullptr) return true;
            if (self->proc_.settingsLock().set(code)) return true;
            juce::MessageManager::callAsync([self] {
              if (self != nullptr) self->askNewCode();
            });
            return false;
          },
          [self] {
            if (self != nullptr) self->refresh();
          });
}

void LockPanel::refresh() {
  const bool on = proc_.settingsLock().on();
  lock_.setToggleState(on, juce::dontSendNotification);
  combinations_.setToggleState(proc_.settingsLock().coversCombinations(), juce::dontSendNotification);
  combinations_.setEnabled(on);
  change_.setEnabled(on);
}

int LockPanel::contentHeight() { return 12 + 26 + 40 + 2 * kLine + 12; }

void LockPanel::resized() {
  auto r = getLocalBounds().reduced(12, 0).withTrimmedTop(12);
  heading_.setBounds(r.removeFromTop(26));
  note_.setBounds(r.removeFromTop(40));
  auto row = r.removeFromTop(kLine);
  lock_.setBounds(row.removeFromLeft(std::min(260, row.getWidth() / 2)));
  change_.setBounds(row.removeFromLeft(150).reduced(0, 2));
  combinations_.setBounds(r.removeFromTop(kLine));
}

}  // namespace mp::ui
