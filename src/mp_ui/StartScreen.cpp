#include "StartScreen.h"

#include "Mobile.h"
#include "Styles.h"

#include <algorithm>

namespace mp::ui {

namespace {
const juce::Colour kVeil(0xd8101216), kCard(0xff1b1e25), kRowBg(0xff262a33), kRowHover(0xff313743),
    kText(0xffe6e8ec), kDim(0xff9aa1ae), kAccent(0xff2f6fb5);
constexpr int kButtonH = kMobile ? 48 : 40;
constexpr int kRowH = kMobile ? 44 : 34;
constexpr int kPad = 24;
constexpr int kHead = 104;  // the reason, the name and the line below it
constexpr size_t kMostRecent = 5;
}  // namespace

// One recent organ: a touch loads it.
class StartScreen::Recent : public juce::Button {
public:
  Recent(const juce::String& name, juce::File file) : juce::Button(name), file_(std::move(file)) {
    setMouseCursor(juce::MouseCursor::PointingHandCursor);
    setTooltip(file_.getFullPathName());
  }
  const juce::File& file() const { return file_; }
  void paintButton(juce::Graphics& g, bool over, bool down) override {
    g.setColour(tone(over || down || hasKeyboardFocus(false) ? kRowHover : kRowBg));
    g.fillRoundedRectangle(getLocalBounds().toFloat().reduced(0.0f, 2.0f), 5.0f);
    g.setColour(tone(kText));
    g.setFont(juce::Font(juce::FontOptions(15.0f)));
    g.drawText(getButtonText(), getLocalBounds().reduced(12, 0), juce::Justification::centredLeft, true);
  }

private:
  juce::File file_;
};

StartScreen::StartScreen(MasterpieceProcessor& p) : proc_(p) {
  again_.setButtonText(TRANS("Load again"));
  settings_.setButtonText(TRANS("Organ settings"));
  open_.setButtonText(TRANS("Open another organ"));
  console_.setButtonText(TRANS("Show console"));
  settings_.setTooltip(TRANS("Choose what to load before the organ loads"));
  console_.setTooltip(TRANS("The console of this organ, without sound"));
  again_.setColour(juce::TextButton::buttonColourId, kAccent);
  for (auto* b : {&again_, &settings_, &open_, &console_}) {
    addAndMakeVisible(*b);
    b->setMouseCursor(juce::MouseCursor::PointingHandCursor);
  }
  again_.onClick = [this] {
    const auto organ = organ_;
    if (onLoad) onLoad(organ);
  };
  settings_.onClick = [this] {
    const auto organ = organ_;
    if (onSettings) onSettings(organ);
  };
  open_.onClick = [this] {
    if (onOpen) onOpen();
  };
  console_.onClick = [this] { hide(); };
  setFocusContainerType(FocusContainerType::keyboardFocusContainer);
  setVisible(false);
}

StartScreen::~StartScreen() = default;

std::vector<juce::File> StartScreen::recentOrgans() const {
  std::vector<juce::File> out;
  const auto& bank = proc_.favourites().organs;
  const auto add = [&](const juce::File& f) {
    if (out.size() < kMostRecent && f != organ_ && f.exists() && std::find(out.begin(), out.end(), f) == out.end())
      out.push_back(f);
  };
  for (const int slot : bank.ordered(FavouriteSort::LastUsed)) {
    const auto path = juce::String::fromUTF8(bank.at(slot).target.c_str());
    if (juce::File::isAbsolutePath(path)) add(juce::File(path));
  }
  for (const auto& f : proc_.installedOrgans()) add(f);
  return out;
}

void StartScreen::show(const juce::File& organ, Reason reason) {
  organ_ = organ;
  reason_ = reason;
  const auto nameOf = [this](const juce::File& f) {
    const auto& bank = proc_.favourites().organs;
    const int slot = bank.slotOf(f.getFullPathName().toStdString());
    const auto given = slot != 0 ? juce::String::fromUTF8(bank.at(slot).name.c_str()) : juce::String();
    return given.isNotEmpty() ? given : MasterpieceProcessor::organTitle(f);
  };
  name_ = nameOf(organ);
  recent_.clear();
  for (const auto& f : recentOrgans()) {
    auto row = std::make_unique<Recent>(nameOf(f), f);
    row->onClick = [this, f] {
      const auto file = f;  // the rows go when the load starts
      if (onLoad) onLoad(file);
    };
    addAndMakeVisible(*row);
    recent_.push_back(std::move(row));
  }
  setTitle((reason == Reason::Memory ? TRANS("Not enough memory") : TRANS("Load cancelled")) + ". " + name_);
  setVisible(true);
  toFront(false);
  resized();
  repaint();
  if (again_.isShowing()) again_.grabKeyboardFocus();
}

int StartScreen::rowsThatFit() const {
  const int used = 2 * kPad + kHead + 3 * (kButtonH + 8) + 34;
  return std::clamp((getHeight() - 16 - used) / kRowH, 0, static_cast<int>(recent_.size()));
}

juce::Rectangle<int> StartScreen::card() const {
  const int rows = rowsThatFit();
  const int h = 2 * kPad + kHead + 3 * (kButtonH + 8) - 8 + (rows > 0 ? 34 + rows * kRowH : 0);
  return getLocalBounds().withSizeKeepingCentre(std::min(getWidth() - 16, 460), std::min(getHeight(), h));
}

void StartScreen::paint(juce::Graphics& g) {
  g.fillAll(tone(kVeil));
  const auto c = card();
  g.setColour(tone(kCard));
  g.fillRoundedRectangle(c.toFloat(), 10.0f);
  auto text = c.reduced(kPad).withHeight(kHead - 14);
  g.setColour(tone(kDim));
  g.setFont(juce::Font(juce::FontOptions(14.0f)));
  g.drawText(reason_ == Reason::Memory ? TRANS("Not enough memory") : TRANS("Load cancelled"),
             text.removeFromTop(20), juce::Justification::centredLeft);
  g.drawText(TRANS("This organ has no sound yet."), text.removeFromBottom(20), juce::Justification::centredLeft);
  g.setColour(tone(kText));
  g.setFont(juce::Font(juce::FontOptions(22.0f, juce::Font::bold)));
  g.drawFittedText(name_, text, juce::Justification::centredLeft, 2, 0.8f);
  if (rowsThatFit() > 0) {
    g.setColour(tone(kDim));
    g.setFont(juce::Font(juce::FontOptions(14.0f)));
    g.drawText(TRANS("Recent organs"), c.getX() + kPad, recentTop_, c.getWidth() - 2 * kPad, 26,
               juce::Justification::centredLeft);
  }
}

void StartScreen::resized() {
  auto r = card().reduced(kPad);
  r.removeFromTop(kHead);
  again_.setBounds(r.removeFromTop(kButtonH));
  r.removeFromTop(8);
  auto pair = r.removeFromTop(kButtonH);
  settings_.setBounds(pair.removeFromLeft((pair.getWidth() - 8) / 2));
  pair.removeFromLeft(8);
  console_.setBounds(pair);
  r.removeFromTop(8);
  open_.setBounds(r.removeFromTop(kButtonH));
  recentTop_ = r.getY() + 6;
  r.removeFromTop(34);
  const int rows = rowsThatFit();
  for (size_t i = 0; i < recent_.size(); ++i) {
    recent_[i]->setVisible(static_cast<int>(i) < rows);
    recent_[i]->setBounds(r.removeFromTop(kRowH));
  }
}

}  // namespace mp::ui
