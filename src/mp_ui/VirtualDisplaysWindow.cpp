// SPDX-License-Identifier: GPL-3.0-only
#include "VirtualDisplaysWindow.h"

#include <algorithm>

#include "Mobile.h"
#include "Styles.h"
#include "TextRoom.h"

namespace mp::ui {

namespace {

const juce::Colour kBackground(0xff15171c);
const juce::Colour kDim(0xff8a93a3);
const juce::Colour kText(0xffe6e8ec);
const juce::Colour kGlass(0xff0b0d10);
const juce::Colour kBezel(0xff2a2f3a);

constexpr int kPad = 14;
constexpr int kTop = 44;
constexpr int kPanelW = 300;
constexpr int kPanelH = 96;
constexpr int kColumns = 2;
constexpr float kNameSize = 13.0f;

// The word above each panel; the panel's number stands after it.
int nameWidth() { return juce::jmax(68, textWidth(juce::Font(juce::FontOptions(kNameSize)), TRANS("Display"))); }

}  // namespace

juce::Colour VirtualDisplaysPanel::textColour(int colour) {
  switch (colour) {
    case 0: return juce::Colour(0xff30343c);
    case 2: return juce::Colour(0xffff5a4e);
    case 3: return juce::Colour(0xff5ee07a);
    case 4: return juce::Colour(0xffffd84a);
    case 5: return juce::Colour(0xff5aa8ff);
    case 6: return juce::Colour(0xffe070e0);
    case 7: return juce::Colour(0xff5ee0e0);
    default: return juce::Colour(0xfff2f2f2);
  }
}

std::pair<juce::String, juce::String> VirtualDisplaysPanel::lines(const std::string& text) {
  std::string all = text;
  all.resize(32, ' ');
  for (char& c : all)
    if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7E) c = ' ';
  return {juce::String(all.substr(0, 16)), juce::String(all.substr(16, 16))};
}

VirtualDisplaysPanel::VirtualDisplaysPanel(MasterpieceProcessor& p) : proc_(p) {
  setOpaque(true);
  add_.setButtonText(TRANS("Add panel"));
  add_.onClick = [this] { addPanel(); };
  addAndMakeVisible(add_);
  hint_.setText(TRANS("Each panel shows the LCD message for its display number."), juce::dontSendNotification);
  hint_.setColour(juce::Label::textColourId, kDim);
  addAndMakeVisible(hint_);
  ids_ = proc_.virtualPanels();
  if (ids_.empty()) ids_.push_back(juce::jmax(0, proc_.lcdSetup().displayNumber));
  rebuild();
  startTimerHz(10);
}

VirtualDisplaysPanel::~VirtualDisplaysPanel() { follow(false); }

void VirtualDisplaysPanel::follow(bool on) {
  if (on == on_) return;
  on_ = on;
  proc_.setVirtualDisplays(on);
}

void VirtualDisplaysPanel::timerCallback() {
  follow(isShowing());
  // Another organ brings its own panels, once it has loaded.
  if (!proc_.organLoading())
    if (const auto& kept = proc_.virtualPanels(); !kept.empty() && kept != ids_) {
      ids_ = kept;
      rebuild();
    }
  if (!on_) return;
  bool changed = false;
  for (auto& line : proc_.takeDisplayLines()) changed = showLine(std::move(line)) || changed;
  if (changed) repaint();
}

bool VirtualDisplaysPanel::showLine(MasterpieceProcessor::DisplayLine line) {
  auto& slot = shown_[line.id];
  const bool changed = slot.text != line.text || slot.colour != line.colour;
  slot = std::move(line);
  return changed;
}

juce::Rectangle<int> VirtualDisplaysPanel::panelBounds(size_t index) const {
  const int col = static_cast<int>(index) % kColumns;
  const int row = static_cast<int>(index) / kColumns;
  return {kPad + col * (kPanelW + kPad), kTop + row * (kPanelH + kPad), kPanelW, kPanelH};
}

void VirtualDisplaysPanel::rebuild() {
  for (auto& n : numbers_) removeChildComponent(n.get());
  for (auto& r : removes_) removeChildComponent(r.get());
  numbers_.clear();
  removes_.clear();
  for (size_t i = 0; i < ids_.size(); ++i) {
    auto number = std::make_unique<juce::Label>();
    number->setText(juce::String(ids_[i]), juce::dontSendNotification);
    number->setEditable(true);
    number->setJustificationType(juce::Justification::centredLeft);
    number->setColour(juce::Label::textColourId, kText);
    number->setTooltip(TRANS("Display number"));
    number->onTextChange = [this, i, n = number.get()] { renumber(i, n->getText().getIntValue()); };
    addAndMakeVisible(*number);
    numbers_.push_back(std::move(number));
    auto remove = std::make_unique<juce::TextButton>(juce::String::fromUTF8("\xc3\x97"));
    remove->setTooltip(TRANS("Remove this panel"));
    remove->onClick = [this, i] { removePanel(i); };
    addAndMakeVisible(*remove);
    removes_.push_back(std::move(remove));
  }
  const int rows = juce::jmax(1, (static_cast<int>(ids_.size()) + kColumns - 1) / kColumns);
  setSize(kPad + kColumns * (kPanelW + kPad), kTop + rows * (kPanelH + kPad) + 26);
  resized();
  repaint();
}

void VirtualDisplaysPanel::addPanel() {
  int next = ids_.empty() ? juce::jmax(0, proc_.lcdSetup().displayNumber) : *std::max_element(ids_.begin(), ids_.end()) + 1;
  ids_.push_back(juce::jmin(16383, next));
  proc_.setVirtualPanels(ids_);
  rebuild();
}

void VirtualDisplaysPanel::removePanel(size_t index) {
  if (index >= ids_.size()) return;
  ids_.erase(ids_.begin() + static_cast<long>(index));
  proc_.setVirtualPanels(ids_);
  juce::MessageManager::callAsync([safe = juce::Component::SafePointer<VirtualDisplaysPanel>(this)] {
    if (safe != nullptr) safe->rebuild();
  });
}

void VirtualDisplaysPanel::renumber(size_t index, int id) {
  if (index >= ids_.size()) return;
  ids_[index] = juce::jlimit(0, 16383, id);
  proc_.setVirtualPanels(ids_);
  if (index < numbers_.size()) numbers_[index]->setText(juce::String(ids_[index]), juce::dontSendNotification);
  repaint();
}

void VirtualDisplaysPanel::resized() {
  const int add = roomFor(add_, 110, 24);
  add_.setBounds(kPad, 10, add, 24);
  hint_.setBounds(kPad + add + 10, 10, getWidth() - kPad * 2 - add - 10, 24);
  const int name = nameWidth();
  for (size_t i = 0; i < numbers_.size(); ++i) {
    const auto r = panelBounds(i);
    numbers_[i]->setBounds(r.getX() + name + 2, r.getY(), 80, 20);
    removes_[i]->setBounds(r.getRight() - 22, r.getY(), 22, 20);
  }
}

void VirtualDisplaysPanel::paint(juce::Graphics& g) {
  g.fillAll(tone(kBackground));
  const juce::Font mono(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 22.0f, juce::Font::plain));
  const int name = nameWidth();
  for (size_t i = 0; i < ids_.size(); ++i) {
    auto r = panelBounds(i);
    g.setColour(tone(kDim));
    g.setFont(juce::FontOptions(kNameSize));
    g.drawText(TRANS("Display"), r.removeFromTop(20).withWidth(name), juce::Justification::centredLeft);
    const auto bezel = r.toFloat();
    g.setColour(kBezel);
    g.fillRoundedRectangle(bezel, 6.0f);
    const auto glass = bezel.reduced(6.0f);
    g.setColour(kGlass);
    g.fillRoundedRectangle(glass, 3.0f);
    const auto it = shown_.find(ids_[i]);
    if (it == shown_.end()) {
      g.setColour(kDim.withAlpha(0.6f));
      g.setFont(juce::FontOptions(13.0f));
      g.drawText(TRANS("No message yet"), glass.toNearestInt(), juce::Justification::centred);
      continue;
    }
    const auto [top, bottom] = lines(it->second.text);
    g.setColour(textColour(it->second.colour));
    g.setFont(mono);
    auto text = glass.reduced(10.0f, 6.0f).toNearestInt();
    const int half = text.getHeight() / 2;
    g.drawText(top, text.removeFromTop(half), juce::Justification::centredLeft, false);
    g.drawText(bottom, text, juce::Justification::centredLeft, false);
  }
}

VirtualDisplaysWindow::VirtualDisplaysWindow(MasterpieceProcessor& p)
    : juce::DocumentWindow(TRANS("Virtual displays"), kBackground, juce::DocumentWindow::closeButton) {
  setUsingNativeTitleBar(true);
  setContentOwned(new VirtualDisplaysPanel(p), true);
  setResizable(false, false);
  fitToScreen(*this);
}

void VirtualDisplaysWindow::closeButtonPressed() { showFloating(*this, false, false); }

}  // namespace mp::ui
