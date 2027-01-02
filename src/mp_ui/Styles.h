// Styles (#1751): the look every window draws with, chosen in Settings >
// General and in the first-start setup.
//
// A style has parts (StyleParts.h): the window colours, one of JUCE's looks
// for lists, boxes and sliders, the buttons' shape and colours, and round
// pistons. A preset names a whole style; the player can change any part and
// keep the result as a preset of their own. Every style comes with the
// finger's sizes on a phone or a tablet, and with the list that a click
// outside closes without doing anything else (#1247).
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

#include "StyleParts.h"

#include <array>
#include <initializer_list>
#include <vector>

namespace mp::ui {

struct StyleName {
  const char* key;  // in the settings file
  juce::String name;
};

// The choices of each part, the standard one first.
std::vector<StyleName> windowColourChoices();
std::vector<StyleName> controlChoices();
std::vector<StyleName> buttonShapeChoices();
std::vector<StyleName> buttonColourChoices();

// The built-in styles, the standard one first.
struct StylePreset {
  const char* key;
  juce::String name;
  StyleParts parts;
};
std::vector<StylePreset> stylePresets();

// Makes the style the look of every window, with `font` as the text font
// (empty for the default), and redraws every open window. Unknown keys mean
// the standard part.
void applyStyle(const StyleParts& parts, const juce::String& font);
// The same by a window style and a button style (StyleParts::fromStyles()).
void applyStyle(const juce::String& window, const juce::String& buttons, const juce::String& font);
// The background of the program's own panels: the dark one under the
// standard style, the style's window colour under the others.
juce::Colour windowBackground();
// Text on that background: Bright for titles, Soft for text, Dim for
// notes. White, light grey and grey under the standard style.
enum class TextShade { Bright, Soft, Dim };
juce::Colour windowText(TextShade shade);
// Gives JUCE its own look back; before shutdown.
void releaseStyle();

// The style's colour for a colour of the standard style, for the program's
// own drawing. The standard style keeps every colour. The others move a grey
// from its place between the standard window colour and white to the same
// place between the style's window colour and its text colour, and a grey
// darker than the window further from the text; an accent keeps its hue,
// darker on a light window. High contrast makes text white, the rest black
// or nearly, and an accent bright.
juce::Colour tone(juce::Colour standard);
// Whether the style moves colours: every style but the standard one.
bool styleTones();
// A colour of `c` in the style: one set on `c` moved by tone(), or the look's.
juce::Colour styledColour(const juce::Component& c, int colourId);
// Sets a colour on `c` that a look does not draw with, such as a list's
// background or an editor's text: moved by tone(), and moved again when the
// style changes.
void setStyledColour(juce::Component& c, int colourId, juce::Colour standard);
// Adds a tab whose colour follows the style, as setStyledColour().
void addStyledTab(juce::TabbedComponent& tabs, const juce::String& name, juce::Colour standard,
                  juce::Component* content, bool deleteWhenRemoved);
// The same for a bar of tabs alone, at its end.
void addStyledTab(juce::TabbedButtonBar& bar, const juce::String& name, juce::Colour standard);

// While alive, the colours set on `c` under these ids read as tone() moves
// them, for a look to draw with. Written straight into the component's
// properties, so nothing repaints.
class ScopedTone {
public:
  ScopedTone(juce::Component& c, std::initializer_list<int> ids) : ScopedTone(c, ids.begin(), ids.size()) {}
  ScopedTone(juce::Component& c, const int* ids, size_t count);
  ~ScopedTone();
  ScopedTone(const ScopedTone&) = delete;
  ScopedTone& operator=(const ScopedTone&) = delete;

private:
  struct Saved {
    juce::Identifier name;
    juce::var value;
    int id = 0;
  };
  juce::Component& c_;
  std::array<Saved, 6> saved_;
  size_t count_ = 0;
};

// A look that draws the colours set on a component in the style: labels,
// buttons, toggles, editors, sliders, scroll bars, boxes, bars and windows.
// High contrast's progress bar: black with a white rim, filled yellow, its
// text white, black over the fill. False under the other styles.
bool drawContrastProgressBar(juce::Graphics& g, int w, int h, double progress, const juce::String& text);

template <class Base>
class ToneLook : public Base {
public:
  template <class... A>
  explicit ToneLook(A&&... a) : Base(std::forward<A>(a)...) {}

  void drawLabel(juce::Graphics& g, juce::Label& l) override {
    // A slider's or a combo box's label has its owner's colours, copied by
    // JUCE: moved only where the owner's own were set.
    int ids[3];
    size_t count = 0;
    const auto add = [&](int id, const juce::Component* owner, int ownerId) {
      if (owner == nullptr || owner->isColourSpecified(ownerId)) ids[count++] = id;
    };
    if (auto* s = dynamic_cast<juce::Slider*>(l.getParentComponent())) {
      add(juce::Label::backgroundColourId, s, juce::Slider::textBoxBackgroundColourId);
      add(juce::Label::textColourId, s, juce::Slider::textBoxTextColourId);
      add(juce::Label::outlineColourId, s, juce::Slider::textBoxOutlineColourId);
    } else if (auto* box = dynamic_cast<juce::ComboBox*>(l.getParentComponent())) {
      add(juce::Label::textColourId, box, juce::ComboBox::textColourId);
    } else {
      add(juce::Label::backgroundColourId, nullptr, 0);
      add(juce::Label::textColourId, nullptr, 0);
      add(juce::Label::outlineColourId, nullptr, 0);
    }
    const ScopedTone t(l, ids, count);
    Base::drawLabel(g, l);
  }
  void drawButtonBackground(juce::Graphics& g, juce::Button& b, const juce::Colour& bg, bool over,
                            bool down) override {
    Base::drawButtonBackground(g, b, buttonColour(b, bg), over, down);
  }
  void drawButtonText(juce::Graphics& g, juce::TextButton& b, bool over, bool down) override {
    const ScopedTone t(b, {juce::TextButton::textColourOffId, juce::TextButton::textColourOnId});
    Base::drawButtonText(g, b, over, down);
  }
  void drawToggleButton(juce::Graphics& g, juce::ToggleButton& b, bool over, bool down) override {
    const ScopedTone t(b, {juce::ToggleButton::textColourId, juce::ToggleButton::tickColourId,
                           juce::ToggleButton::tickDisabledColourId});
    Base::drawToggleButton(g, b, over, down);
  }
  void fillTextEditorBackground(juce::Graphics& g, int w, int h, juce::TextEditor& e) override {
    const ScopedTone t(e, {juce::TextEditor::backgroundColourId});
    Base::fillTextEditorBackground(g, w, h, e);
  }
  void drawTextEditorOutline(juce::Graphics& g, int w, int h, juce::TextEditor& e) override {
    const ScopedTone t(e, {juce::TextEditor::outlineColourId, juce::TextEditor::focusedOutlineColourId});
    Base::drawTextEditorOutline(g, w, h, e);
  }
  // Asked for each slider as it is laid out. On a page that scrolls, JUCE moves
  // the page with a finger: a fader stood still under it.
  juce::Slider::SliderLayout getSliderLayout(juce::Slider& s) override {
    s.setViewportIgnoreDragFlag(true);
    return Base::getSliderLayout(s);
  }
  void drawLinearSlider(juce::Graphics& g, int x, int y, int w, int h, float pos, float minPos, float maxPos,
                        juce::Slider::SliderStyle style, juce::Slider& s) override {
    const ScopedTone t(s, {juce::Slider::backgroundColourId, juce::Slider::thumbColourId,
                           juce::Slider::trackColourId});
    Base::drawLinearSlider(g, x, y, w, h, pos, minPos, maxPos, style, s);
  }
  void drawRotarySlider(juce::Graphics& g, int x, int y, int w, int h, float pos, float start, float end,
                        juce::Slider& s) override {
    const ScopedTone t(s, {juce::Slider::rotarySliderFillColourId, juce::Slider::rotarySliderOutlineColourId,
                           juce::Slider::thumbColourId});
    Base::drawRotarySlider(g, x, y, w, h, pos, start, end, s);
  }
  void drawScrollbar(juce::Graphics& g, juce::ScrollBar& bar, int x, int y, int w, int h, bool vertical,
                     int thumbStart, int thumbSize, bool over, bool down) override {
    const ScopedTone t(bar, {juce::ScrollBar::backgroundColourId, juce::ScrollBar::thumbColourId,
                             juce::ScrollBar::trackColourId});
    Base::drawScrollbar(g, bar, x, y, w, h, vertical, thumbStart, thumbSize, over, down);
  }
  void drawProgressBar(juce::Graphics& g, juce::ProgressBar& bar, int w, int h, double progress,
                       const juce::String& text) override {
    if (drawContrastProgressBar(g, w, h, progress, text)) return;
    const ScopedTone t(bar, {juce::ProgressBar::backgroundColourId, juce::ProgressBar::foregroundColourId});
    if (!styleTones() || text.isEmpty()) {
      Base::drawProgressBar(g, bar, w, h, progress, text);
      return;
    }
    // JUCE picks a text colour away from both bar colours, a pale one on the
    // older looks' light bars: black or white on the bar.
    Base::drawProgressBar(g, bar, w, h, progress, {});
    const bool light = bar.findColour(juce::ProgressBar::backgroundColourId).getPerceivedBrightness() > 0.5f;
    g.setColour(light ? juce::Colour(0xff1b1e24) : juce::Colours::white);
    g.setFont(juce::FontOptions(static_cast<float>(h) * 0.6f));
    g.drawText(text, 0, 0, w, h, juce::Justification::centred, false);
  }
  void drawComboBox(juce::Graphics& g, int w, int h, bool down, int buttonX, int buttonY, int buttonW,
                    int buttonH, juce::ComboBox& box) override {
    const ScopedTone t(box, {juce::ComboBox::backgroundColourId, juce::ComboBox::outlineColourId,
                             juce::ComboBox::arrowColourId, juce::ComboBox::textColourId});
    Base::drawComboBox(g, w, h, down, buttonX, buttonY, buttonW, buttonH, box);
  }
  void fillResizableWindowBackground(juce::Graphics& g, int w, int h, const juce::BorderSize<int>& border,
                                     juce::ResizableWindow& window) override {
    const ScopedTone t(window, {juce::ResizableWindow::backgroundColourId});
    Base::fillResizableWindowBackground(g, w, h, border, window);
  }

protected:
  // A button's own colour moved; the look's as it is.
  static juce::Colour buttonColour(juce::Button& b, const juce::Colour& bg) {
    const int id = b.getToggleState() ? juce::TextButton::buttonOnColourId : juce::TextButton::buttonColourId;
    return b.isColourSpecified(id) ? tone(bg) : bg;
  }
};

// The look of a window part of its own, such as the menu bar or the
// pistons: JUCE's, with the style's colours. restyle() sets the look's own
// colours again after a style change, through tone().
class FollowingLook : public ToneLook<juce::LookAndFeel_V4> {
public:
  FollowingLook();
  ~FollowingLook() override;
  virtual void restyle() {}
};

// Whether the style draws the buttons, its shape or colours not the standard
// ones. With `alwaysRound` below, a button is a circle in any style, or a pill
// when it is wide.
bool buttonsStyled();
// For looks of their own that draw buttons, such as the pistons': draws `b`
// in the button style and returns true, or returns false for the standard
// buttons, which the caller draws itself. `piston` makes it round with round
// pistons.
bool drawStyledButton(juce::Graphics& g, juce::Button& b, const juce::Colour& bg, bool over, bool down,
                      bool piston, bool alwaysRound = false);
bool drawStyledButtonText(juce::Graphics& g, juce::TextButton& b, bool piston);
// The face of a chosen choice: the button colours' drawn-stop colour, where
// they have one (gold, amber), else a clear blue.
juce::Colour chosenColour();

}  // namespace mp::ui
