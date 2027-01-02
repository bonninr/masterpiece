#include "TopBarItems.h"
#include "LockUi.h"

#include "BarReadouts.h"
#include "HeldButton.h"
#include "Mobile.h"

#include <algorithm>
#include <set>
#include <utility>

namespace mp::ui {

namespace {

struct Known {
  const char* key;
  juce::String (*name)();  // in the player's language
  int width, mobileWidth;
};

// The volume's width is what its fader and meter need at the least.
const Known kKnown[] = {
    {"volume", [] { return TRANS("Volume and meter"); }, 144, 144},
    {"set", [] { return TRANS("Set"); }, 56, 64},
    {"frame", [] { return TRANS("Frame and steps"); }, 156, 184},
    {"tuning", [] { return TRANS("Tuning"); }, 110, 110},
    {"save", [] { return TRANS("Save"); }, 38, 46},
    {"panic", [] { return TRANS("Panic"); }, 38, 46},
    {"cancel", [] { return TRANS("General cancel"); }, 48, 56},
    {"record", [] { return TRANS("Record"); }, 44, 52},
    {"showscope", [] { return TRANS("Show scope"); }, 84, 92},
    {"setscope", [] { return TRANS("Set scope"); }, 76, 84},
    {"metronome", [] { return TRANS("Metronome"); }, 84, 92},
    {"midi", [] { return TRANS("MIDI light"); }, 66, 74},
    {"voices", [] { return TRANS("Voices"); }, 62, 70},
    {"processor", [] { return TRANS("Processor"); }, 70, 78},
    {"memory", [] { return TRANS("Memory"); }, 70, 78},
    {"fullscreen", [] { return TRANS("Full screen"); }, 84, 92},
    {"minimise", [] { return TRANS("Minimise"); }, 84, 92},
    {"quit", [] { return TRANS("Quit"); }, 60, 68},
    {"poweroff", [] { return TRANS("Power off"); }, 84, 92},
    {"lock", [] { return TRANS("Lock"); }, 38, 46},
    {kTopBarSpace, [] { return TRANS("Space"); }, 12, 12},
};
constexpr size_t kStandardCount = 6;

const Known* known(const std::string& key) {
  for (const auto& k : kKnown)
    if (key == k.key) return &k;
  return nullptr;
}

const juce::Colour kLine{0xff4a90d9};

} // namespace

const std::vector<std::string>& topBarCatalogue() {
  static const std::vector<std::string> all = [] {
    std::vector<std::string> out;
    for (const auto& k : kKnown) out.push_back(k.key);
    return out;
  }();
  return all;
}

std::vector<std::string> standardTopBar() {
  const auto& all = topBarCatalogue();
  return {all.begin(), all.begin() + kStandardCount};
}

juce::String topBarItemName(const std::string& key) {
  const auto* k = known(key);
  return k != nullptr ? k->name() : juce::String(key);
}

int topBarItemWidth(const std::string& key, bool mobile) {
  const auto* k = known(key);
  return k == nullptr ? 0 : mobile ? k->mobileWidth : k->width;
}

std::string writeTopBar(const std::vector<std::string>& keys) {
  if (keys == standardTopBar()) return {};
  if (keys.empty()) return "none";
  std::string out;
  for (const auto& k : keys) out += (out.empty() ? "" : ",") + k;
  return out;
}

std::vector<std::string> readTopBar(const std::string& text) {
  if (text.empty()) return standardTopBar();
  std::vector<std::string> out;
  std::set<std::string> seen;
  for (const auto& part : juce::StringArray::fromTokens(juce::String(text), ",", "")) {
    const auto key = part.trim().toStdString();
    if (known(key) == nullptr) continue;
    if (key == kTopBarSpace || seen.insert(key).second) out.push_back(key);
  }
  // Nothing known in a text that is not "none": a bar of a later version.
  if (out.empty() && text != "none") return standardTopBar();
  return out;
}

std::vector<std::string> placeInTopBar(std::vector<std::string> keys, const std::string& key, int from, int to) {
  const int n = static_cast<int>(keys.size());
  to = juce::jlimit(0, n, to);
  if (from >= 0 && from < n) {
    keys.erase(keys.begin() + from);
    if (to > from) --to;
  } else if (key != kTopBarSpace && std::find(keys.begin(), keys.end(), key) != keys.end()) {
    return keys;
  }
  keys.insert(keys.begin() + to, key);
  return keys;
}

int topBarPlaceAt(const std::vector<juce::Rectangle<int>>& places, juce::Point<int> at) {
  int after = -1;
  for (size_t i = 0; i < places.size(); ++i) {
    const auto& p = places[i];
    if (at.y < p.getY() || at.y >= p.getBottom()) continue;
    if (at.x < p.getCentreX()) return static_cast<int>(i);
    after = static_cast<int>(i) + 1;
  }
  return after >= 0 ? after : static_cast<int>(places.size());
}

// ---------------------------------------------------------------- MIDI light

MidiLight::MidiLight(MasterpieceProcessor& p) : proc_(p) {
  in_.seen = p.midiInCount();
  out_.seen = p.midiOutCount();
  setTooltip(TRANS("The left light shows each MIDI message that arrives, the right one each message sent"));
  startTimerHz(30);
}

void MidiLight::look() {
  const bool in = in_.look(proc_.midiInCount()), out = out_.look(proc_.midiOutCount());
  if (in || out) repaint();
}

void MidiLight::paint(juce::Graphics& g) {
  auto r = getLocalBounds().toFloat().reduced(4.0f, 0.0f);
  const auto lamp = [&g](juce::Rectangle<float> at, bool on, juce::Colour colour) {
    const auto dot = at.withSizeKeepingCentre(9.0f, 9.0f);
    g.setColour(on ? colour : juce::Colour(0xff343a44));
    g.fillEllipse(dot);
    g.setColour(juce::Colours::black.withAlpha(0.4f));
    g.drawEllipse(dot, 1.0f);
  };
  lamp(r.removeFromLeft(10.0f), lit(), juce::Colour(0xff6fe06f));
  lamp(r.removeFromRight(10.0f), outLit(), juce::Colour(0xffffb03a));
  g.setColour(juce::Colour(0xffb9c2d0));
  g.setFont(juce::Font(juce::FontOptions(12.0f)));
  g.drawText("MIDI", r, juce::Justification::centred, false);
}

// ---------------------------------------------------------------- the extras

std::unique_ptr<juce::Component> TopBarExtras::make(const std::string& key) {
  if (key == "midi") return std::make_unique<MidiLight>(proc_);
  if (key == "voices" || key == "processor" || key == "memory") {
    using Kind = BarReadout::Kind;
    auto r = std::make_unique<BarReadout>(proc_, key == "voices"      ? Kind::Voices
                                                 : key == "processor" ? Kind::Processor
                                                                      : Kind::Memory);
    r->onOpen = [this] {
      if (onStatistics) onStatistics();
    };
    return r;
  }
  if (key == "lock") {
    auto b = std::make_unique<PadlockButton>(proc_);
    b->onClosed = [this] {
      proc_.setCaptureMode(false);
      closeModelessDialogs(false, &proc_);
      if (onLocked) onLocked();
      if (onStatus) onStatus(TRANS("Settings locked"));
    };
    return b;
  }
  if (key == "record") {
    auto b = std::make_unique<RecordButton>(TRANS("Record"));
    b->setTooltip(TRANS("Record a take of what is played; press again to stop. A take not yet saved is "
                        "saved in the recordings folder first"));
    b->onClick = [this] {
      const auto saved = proc_.pressRecorderButton(true, MasterpieceProcessor::recordingsFolder());
      if (saved != juce::File() && onStatus)
        onStatus(TRANS("The take was saved as %1").replace("%1", saved.getFileName()));
    };
    b->onRightClick = [this, raw = b.get()] { showBarMidiMenu(proc_, *raw, MidiTargetKind::RecorderRecord, 0); };
    return b;
  }
  if (key == "quit" || key == "poweroff") {
    const bool off = key == "poweroff";
    auto b = std::make_unique<HeldButton>(topBarItemName(key), MasterpieceProcessor::kPowerHoldSeconds);
    b->setTooltip(off ? TRANS("Held for three seconds, it saves everything and shuts the computer down")
                      : TRANS("Held for three seconds, it saves everything and quits Masterpiece"));
    b->onTooShort = [this] {
      if (onStatus) onStatus(TRANS("Hold the quit or power-off button three seconds"));
    };
    b->onHeld = [this, off] {
      // The permission the MIDI button and the web console need too.
      if (off && !proc_.remoteSettings().allowPowerOff) {
        if (onStatus)
          onStatus(TRANS("Shutting the computer down is not allowed: turn it on in Settings, Remote control"));
        return;
      }
      if (proc_.onPowerRequest) proc_.onPowerRequest(off);
    };
    return b;
  }
  auto b = std::make_unique<PistonButton>(key == "cancel" ? TRANS("GC") : topBarItemName(key));
  auto* raw = b.get();
  if (key == "cancel") {
    b->setTooltip(TRANS("General cancel: push in every stop, coupler and tremulant"));
    b->onClick = [this] { proc_.pressGeneralCancel(); };
    b->onRightClick = [this, raw] { showBarMidiMenu(proc_, *raw, MidiTargetKind::PlayerGeneralCancel, 0); };
  } else if (key == "showscope") {
    b->setTooltip(TRANS("While on, a scoped piston draws its scope on the organ and puts every other "
                        "control off. Turned off, the registration comes back"));
    b->onClick = [this] { proc_.setShowScope(!proc_.showScope()); };
    b->onRightClick = [this, raw] { showBarMidiMenu(proc_, *raw, MidiTargetKind::ScopeShow, 0); };
  } else if (key == "setscope") {
    b->setTooltip(TRANS("Then press a scoped piston: it takes the controls drawn now as its scope"));
    b->onClick = [this] { proc_.setScopeArmed(!proc_.scopeArmed()); };
    b->onRightClick = [this, raw] { showBarMidiMenu(proc_, *raw, MidiTargetKind::ScopeSet, 0); };
  } else if (key == "metronome") {
    b->setTooltip(TRANS("Starts and stops the metronome. A right-click opens its window"));
    b->onClick = [this] {
      proc_.metronome().setEnabled(!proc_.metronome().enabled());
      proc_.rememberMetronome();
    };
    b->onRightClick = [this] {
      if (onMetronomeWindow) onMetronomeWindow();
    };
  } else if (key == "minimise") {
    b->setTooltip(TRANS("Masterpiece goes to the taskbar and keeps playing"));
    b->onClick = [this] {
      if (onMinimise) onMinimise();
    };
  } else if (key == "fullscreen") {
    b->setTooltip(TRANS("The console alone on the whole screen, and back (F11)"));
    b->onClick = [this] {
      if (onFullScreenPressed) onFullScreenPressed();
    };
  } else {
    return nullptr;
  }
  return b;
}

void TopBarExtras::show(const std::vector<std::string>& keys) {
  for (auto& [key, part] : parts_)
    if (std::find(keys.begin(), keys.end(), key) == keys.end()) part->setVisible(false);
  for (const auto& key : keys) {
    auto& part = parts_[key];
    if (part == nullptr) {
      part = make(key);
      if (part == nullptr) {
        parts_.erase(key);
        continue;
      }
      owner_.addAndMakeVisible(*part);
    }
    part->setVisible(true);
  }
}

juce::Component* TopBarExtras::find(const std::string& key) const {
  const auto it = parts_.find(key);
  return it != parts_.end() && it->second->isVisible() ? it->second.get() : nullptr;
}

int TopBarExtras::width(const std::string& key, bool mobile) const {
  const int usual = topBarItemWidth(key, mobile);
  const auto it = parts_.find(key);
  auto* b = it != parts_.end() ? dynamic_cast<juce::TextButton*>(it->second.get()) : nullptr;
  if (b == nullptr || key == "cancel" || key == "record") return usual;
  // As wide as its name in this language, within reason.
  const auto font = b->getLookAndFeel().getTextButtonFont(*b, 32);
  const float text = juce::GlyphArrangement::getStringWidth(font, topBarItemName(key));
  return juce::jlimit(usual, 150, juce::roundToInt(text) + 24);
}

void TopBarExtras::refresh(bool fullScreen) {
  const auto look = [this](const char* key, bool lit, bool capture) {
    if (auto* b = dynamic_cast<juce::TextButton*>(find(key))) paintBarButton(*b, true, lit, capture);
  };
  look("cancel", false, false);
  look("showscope", proc_.showScope(), false);
  look("setscope", proc_.scopeArmed(), true);
  look("metronome", proc_.metronome().enabled(), false);
  look("fullscreen", fullScreen, false);
  look("minimise", false, false);
  look("quit", false, false);
  look("poweroff", false, false);
  if (auto* b = dynamic_cast<PadlockButton*>(find("lock"))) b->look();
  if (auto* b = dynamic_cast<RecordButton*>(find("record"))) showRecording(*b, proc_.recorder().isRecording());
}

// ---------------------------------------------------------------- arranging

namespace {
constexpr int kChipHeight = 30, kChipGap = 6, kEdge = 10, kHintHeight = 24, kButtonsWidth = 200;
}

TopBarEditor::TopBarEditor() : standard_(TRANS("Standard bar")), done_(TRANS("Done")) {
  addAndMakeVisible(standard_);
  addAndMakeVisible(done_);
  standard_.setTooltip(TRANS("The bar as the program comes"));
  standard_.onClick = [this] {
    if (onChange) onChange(standardTopBar());
  };
  done_.onClick = [this] {
    if (onDone) onDone();
  };
}

void TopBarEditor::setBar(std::vector<std::string> keys, std::vector<juce::Rectangle<int>> places, int barHeight,
                          std::vector<std::string> offered) {
  keys_ = std::move(keys);
  places_ = std::move(places);
  barHeight_ = barHeight;
  offered_ = std::move(offered);
  held_.clear();
  resized();
  repaint();
}

std::vector<TopBarEditor::Chip> TopBarEditor::chipsFor(int width) const {
  std::vector<Chip> out;
  const juce::Font font(juce::FontOptions(14.0f));
  const int right = std::max(kEdge + 80, width - kEdge - kButtonsWidth);
  int x = kEdge, y = barHeight_ + kHintHeight + 4;
  for (const auto& key : offered_) {
    if (key != kTopBarSpace && std::find(keys_.begin(), keys_.end(), key) != keys_.end()) continue;
    const int w = juce::roundToInt(juce::GlyphArrangement::getStringWidth(font, topBarItemName(key))) + 24;
    if (x > kEdge && x + w > right) {
      x = kEdge;
      y += kChipHeight + kChipGap;
    }
    out.push_back({key, {x, y, w, kChipHeight}});
    x += w + kChipGap;
  }
  return out;
}

int TopBarEditor::heightFor(int width) const {
  const auto chips = chipsFor(width);
  const int bottom = chips.empty() ? barHeight_ + kHintHeight + 4 + kChipHeight : chips.back().at.getBottom();
  return bottom + kEdge;
}

juce::Rectangle<int> TopBarEditor::chipBounds(const std::string& key) const {
  for (const auto& c : chipsFor(getWidth()))
    if (c.key == key) return c.at;
  return {};
}

void TopBarEditor::resized() {
  auto r = getLocalBounds().withTrimmedTop(barHeight_ + kHintHeight + 4).removeFromTop(kChipHeight);
  r.removeFromRight(kEdge);
  done_.setBounds(r.removeFromRight(76));
  r.removeFromRight(kChipGap);
  standard_.setBounds(r.removeFromRight(kButtonsWidth - 76 - kChipGap * 2));
}

void TopBarEditor::paint(juce::Graphics& g) {
  auto below = getLocalBounds().withTrimmedTop(barHeight_);
  g.setColour(juce::Colour(0xf51c2028));
  g.fillRect(below);
  g.setColour(kLine);
  g.fillRect(below.removeFromTop(1));
  g.fillRect(getLocalBounds().removeFromBottom(1));
  g.setColour(juce::Colour(0xffb9c2d0));
  const juce::Font font(juce::FontOptions(14.0f));
  g.setFont(font);
  g.drawText(TRANS("Drag a control to its place, off the bar to remove it, or onto the bar from here"),
             below.removeFromTop(kHintHeight + 3).reduced(kEdge, 0), juce::Justification::centredLeft, true);

  const auto box = [&g](juce::Rectangle<int> at, float alpha) {
    const auto r = at.toFloat().reduced(1.5f);
    g.setColour(kLine.withAlpha(alpha));
    g.fillRoundedRectangle(r, 4.0f);
    g.setColour(kLine);
    g.drawRoundedRectangle(r, 4.0f, 1.0f);
  };
  for (size_t i = 0; i < places_.size(); ++i)
    box(places_[i], !held_.empty() && static_cast<int>(i) == from_ ? 0.45f : 0.14f);
  for (const auto& c : chipsFor(getWidth())) {
    box(c.at, !held_.empty() && from_ < 0 && c.key == held_ ? 0.45f : 0.14f);
    g.setColour(juce::Colour(0xffe6e9ef));
    g.drawText(topBarItemName(c.key), c.at, juce::Justification::centred, false);
  }
  if (held_.empty() || !moved_) return;

  // Where it would go: a line between two controls. Off the bar, none.
  if (pointer_.y < barHeight_) {
    const int to = topBarPlaceAt(places_, pointer_);
    int x = kEdge, y = 0, h = barHeight_;
    if (!places_.empty()) {
      const bool last = to > 0 && (to >= static_cast<int>(places_.size()) ||
                                   !places_[static_cast<size_t>(to)].withX(0).withWidth(1).contains(0, pointer_.y));
      const auto& p = places_[static_cast<size_t>(last ? to - 1 : to)];
      x = last ? p.getRight() : p.getX();
      y = p.getY();
      h = p.getHeight();
    }
    g.setColour(juce::Colour(0xfff2c94c));
    g.fillRect(x - 1, y, 3, h);
  }
  const auto name = topBarItemName(held_);
  const int w = juce::roundToInt(juce::GlyphArrangement::getStringWidth(font, name)) + 24;
  const auto ghost = juce::Rectangle<int>(w, kChipHeight).withCentre(pointer_).constrainedWithin(getLocalBounds());
  g.setColour(juce::Colour(0xe6263040));
  g.fillRoundedRectangle(ghost.toFloat(), 4.0f);
  g.setColour(juce::Colour(0xfff2c94c));
  g.drawRoundedRectangle(ghost.toFloat().reduced(0.5f), 4.0f, 1.0f);
  g.setColour(juce::Colours::white);
  g.drawText(name, ghost, juce::Justification::centred, false);
}

void TopBarEditor::grab(juce::Point<int> at) {
  held_.clear();
  from_ = -1;
  moved_ = false;
  pressed_ = pointer_ = at;
  for (size_t i = 0; i < places_.size() && i < keys_.size(); ++i)
    if (places_[i].contains(at)) {
      held_ = keys_[i];
      from_ = static_cast<int>(i);
    }
  if (held_.empty())
    for (const auto& c : chipsFor(getWidth()))
      if (c.at.contains(at)) held_ = c.key;
  repaint();
}

void TopBarEditor::drag(juce::Point<int> at) {
  if (held_.empty()) return;
  pointer_ = at;
  // A press that trembles is still a press.
  moved_ = moved_ || at.getDistanceFrom(pressed_) >= 6;
  repaint();
}

void TopBarEditor::drop(juce::Point<int> at) {
  if (held_.empty()) return;
  drag(at);
  const auto key = std::exchange(held_, std::string());
  auto keys = keys_;
  if (!moved_) {
    // A press on a control below adds it at the end of the bar.
    if (from_ < 0) keys = placeInTopBar(keys, key, -1, static_cast<int>(keys.size()));
  } else if (at.y < barHeight_) {
    keys = placeInTopBar(keys, key, from_, topBarPlaceAt(places_, at));
  } else if (from_ >= 0) {
    keys.erase(keys.begin() + from_);
  }
  repaint();
  if (keys != keys_ && onChange) onChange(keys);
}

void TopBarEditor::mouseDown(const juce::MouseEvent& e) { grab(e.getPosition()); }
void TopBarEditor::mouseDrag(const juce::MouseEvent& e) { drag(e.getPosition()); }
void TopBarEditor::mouseUp(const juce::MouseEvent& e) { drop(e.getPosition()); }

} // namespace mp::ui
