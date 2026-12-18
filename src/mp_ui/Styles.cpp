#include "Styles.h"

#include "CalloutGrip.h"
#include "Mobile.h"

#include <memory>

namespace mp::ui {

namespace {

// A finger is about 9 mm across; at a tablet's density that is near 48
// logical pixels, the size both platforms recommend for a touch target.
constexpr int kTouchRow = 48;

enum class Fill { Standard, Flat, Outline, Lit, Bevel, Glossy, Inset, Relief, Bar, Ivory, Ebony, Brass, Amber, Contrast };

struct ButtonSpec {
  const char* key;
  Fill fill;
  float radius;      // corners; below zero, a pill
  bool roundPistons; // generals and divisionals as round pistons
  juce::uint32 base, text;
};

const ButtonSpec kButtons[] = {
    {"standard", Fill::Standard, 4.0f, false, 0, 0},
    {"flat", Fill::Flat, 3.0f, false, 0xff2a2e35, 0xffd6dae2},
    {"outline", Fill::Outline, 4.0f, false, 0xff5a616d, 0xffd6dae2},
    {"lit", Fill::Lit, 4.0f, false, 0xff3a3f48, 0xffe6e9ef},
    {"bevel", Fill::Bevel, 3.0f, false, 0xff474c56, 0xffeef0f4},
    {"glossy", Fill::Glossy, 5.0f, false, 0xff34506e, 0xfff2f5fa},
    {"pill", Fill::Lit, -1.0f, false, 0xff3a3f48, 0xffe6e9ef},
    {"inset", Fill::Inset, 4.0f, false, 0xff22252b, 0xffc9ced8},
    {"relief", Fill::Relief, 8.0f, false, 0xff1d2026, 0xffc9ced8},
    {"bar", Fill::Bar, 3.0f, false, 0xff2a2e35, 0xffd6dae2},
    {"round", Fill::Lit, 4.0f, true, 0xff3a3f48, 0xffe6e9ef},
    {"ivory", Fill::Ivory, 4.0f, true, 0xffe9e2cf, 0xff1b1b1b},
    {"ebony", Fill::Ebony, 4.0f, true, 0xff141414, 0xffe8e0c8},
    {"brass", Fill::Brass, 4.0f, true, 0xff2b2b2b, 0xfff0e2b6},
    {"amber", Fill::Amber, 2.0f, false, 0xff0b0c0e, 0xffffb347},
    {"square", Fill::Flat, 0.0f, false, 0xff4a505b, 0xfff4f6f9},
    {"contrast", Fill::Contrast, 3.0f, false, 0xff000000, 0xffffffff},
};

const ButtonSpec* buttonSpec = &kButtons[0];

const ButtonSpec& findButtons(const juce::String& key) {
  for (const auto& b : kButtons)
    if (key == b.key) return b;
  return kButtons[0];
}

// The look: one of JUCE's, with the finger's sizes, the list that a click
// outside closes (#1247), round radio marks, and the button style.
template <class Base>
class StyleLook final : public Base {
public:
  template <class... A>
  explicit StyleLook(A&&... a) : Base(std::forward<A>(a)...) {}

  // Every scroll bar as wide as the Outputs lists' ones, easy to grab and drag
  // (#1521); wider still where the system draws them wider.
  int getDefaultScrollbarWidth() override {
    return juce::jmax(CalloutGrip::kScrollBar, Base::getDefaultScrollbarWidth());
  }
  juce::PopupMenu::Options getOptionsForComboBoxPopupMenu(juce::ComboBox& box, juce::Label& label) override {
    return closingClickStays(Base::getOptionsForComboBoxPopupMenu(box, label));
  }
  void getIdealPopupMenuItemSize(const juce::String& text, bool isSeparator, int standardMenuItemHeight,
                                 int& idealWidth, int& idealHeight) override {
    Base::getIdealPopupMenuItemSize(text, isSeparator, standardMenuItemHeight, idealWidth, idealHeight);
    if (kMobile && !isSeparator) {
      idealHeight = juce::jmax(idealHeight, kTouchRow);
      idealWidth += 32;
    }
  }
  juce::Font getPopupMenuFont() override {
    return kMobile ? Base::getPopupMenuFont().withHeight(20.0f) : Base::getPopupMenuFont();
  }
  // A toggle in a radio group (one choice of several, as the display mode)
  // draws a round mark with a dot; a plain toggle keeps the square tick box.
  void drawTickBox(juce::Graphics& g, juce::Component& component, float x, float y, float w, float h, bool ticked,
                   bool isEnabled, bool highlighted, bool down) override {
    auto* toggle = dynamic_cast<juce::Button*>(&component);
    if (toggle == nullptr || toggle->getRadioGroupId() == 0) {
      Base::drawTickBox(g, component, x, y, w, h, ticked, isEnabled, highlighted, down);
      return;
    }
    const juce::Rectangle<float> ring(x, y, w, h);
    g.setColour(component.findColour(juce::ToggleButton::tickDisabledColourId));
    g.drawEllipse(ring.reduced(0.5f), 1.0f);
    if (ticked) {
      g.setColour(component.findColour(juce::ToggleButton::tickColourId));
      g.fillEllipse(ring.reduced(w * 0.28f));
    }
  }
  void drawButtonBackground(juce::Graphics& g, juce::Button& b, const juce::Colour& bg, bool over,
                            bool down) override {
    if (!drawStyledButton(g, b, bg, over, down, false)) Base::drawButtonBackground(g, b, bg, over, down);
  }
  void drawButtonText(juce::Graphics& g, juce::TextButton& b, bool over, bool down) override {
    if (!drawStyledButtonText(g, b, false)) Base::drawButtonText(g, b, over, down);
  }
};

std::unique_ptr<juce::LookAndFeel> current;
bool standardWindow = true;

std::unique_ptr<juce::LookAndFeel> makeLook(const juce::String& window) {
  using V4 = juce::LookAndFeel_V4;
  if (window == "v3") return std::make_unique<StyleLook<juce::LookAndFeel_V3>>();
  if (window == "v2") return std::make_unique<StyleLook<juce::LookAndFeel_V2>>();
  if (window == "v1") return std::make_unique<StyleLook<juce::LookAndFeel_V1>>();
  auto scheme = V4::getDarkColourScheme();
  if (window == "midnight") scheme = V4::getMidnightColourScheme();
  else if (window == "grey") scheme = V4::getGreyColourScheme();
  else if (window == "light") scheme = V4::getLightColourScheme();
  else if (window == "contrast")
    // Black, white text and rims, a yellow highlight.
    scheme = V4::ColourScheme(0xff000000, 0xff000000, 0xff000000, 0xffffffff, 0xffffffff, 0xff000000, 0xff000000,
                              0xffffff00, 0xffffffff);
  auto look = std::make_unique<StyleLook<V4>>(scheme);
  if (window == "contrast") {
    look->setColour(juce::Slider::rotarySliderOutlineColourId, juce::Colour(0xff9a9a9a));
    look->setColour(juce::Slider::backgroundColourId, juce::Colour(0xff9a9a9a));
    look->setColour(juce::Slider::thumbColourId, juce::Colours::white);
    look->setColour(juce::Slider::trackColourId, juce::Colour(0xffffff00));
  } else {
    // A slider's value is drawn in its track colour, which JUCE's dark scheme
    // makes a near-black that vanishes into the track (#486). The thumb's
    // blue, dimmed, shows how far each slider is set.
    look->setColour(juce::Slider::trackColourId, juce::Colour(0xff42a2c8).withAlpha(0.55f));
  }
  return look;
}

}  // namespace

std::vector<StyleName> windowStyles() {
  return {{"standard", TRANS("Standard")}, {"midnight", TRANS("Midnight")}, {"grey", TRANS("Grey")},
          {"light", TRANS("Light")},       {"contrast", TRANS("High contrast")}, {"v3", "V3"},
          {"v2", "V2"},                    {"v1", "V1"}};
}

std::vector<StyleName> buttonStyles() {
  // Each name written out, so the language files can list it; in kButtons'
  // order.
  const juce::String names[] = {TRANS("Standard"), TRANS("Flat"),    TRANS("Outline"),       TRANS("Lit"),
                                TRANS("Bevel"),    TRANS("Glossy"),  TRANS("Pill"),          TRANS("Inset"),
                                TRANS("Relief"),   TRANS("Lit bar"), TRANS("Round pistons"), TRANS("Ivory"),
                                TRANS("Ebony"),    TRANS("Brass"),   TRANS("Amber"),         TRANS("Square"),
                                TRANS("High contrast")};
  static_assert(std::size(names) == std::size(kButtons), "a name for every button style");
  std::vector<StyleName> out;
  for (size_t i = 0; i < std::size(kButtons); ++i) out.push_back({kButtons[i].key, names[i]});
  return out;
}

void applyStyle(const juce::String& window, const juce::String& buttons, const juce::String& font) {
  buttonSpec = &findButtons(buttons);
  standardWindow = window.isEmpty() || window == "standard" || window == "v3" || window == "v2" || window == "v1";
  auto look = makeLook(window);
  if (font.isNotEmpty()) look->setDefaultSansSerifTypefaceName(font);
  juce::LookAndFeel::setDefaultLookAndFeel(look.get());
  // The old look goes once nothing draws with it.
  current = std::move(look);
  auto& desktop = juce::Desktop::getInstance();
  for (int i = 0; i < desktop.getNumComponents(); ++i)
    if (auto* c = desktop.getComponent(i)) {
      c->sendLookAndFeelChange();
      c->repaint();
    }
}

juce::Colour windowBackground() {
  if (standardWindow) return juce::Colour(0xff15171c);
  return juce::LookAndFeel::getDefaultLookAndFeel().findColour(juce::ResizableWindow::backgroundColourId);
}

juce::Colour windowText(TextShade shade) {
  if (standardWindow)
    return shade == kBright ? juce::Colours::white : shade == kSoft ? juce::Colours::lightgrey : juce::Colours::grey;
  const auto text = juce::LookAndFeel::getDefaultLookAndFeel().findColour(juce::Label::textColourId);
  return shade == kBright ? text : text.withAlpha(shade == kSoft ? 0.85f : 0.65f);
}

void releaseStyle() {
  if (current == nullptr) return;
  juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
  current.reset();
}

bool drawStyledButton(juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool down,
                      bool piston) {
  const auto& spec = *buttonSpec;
  if (spec.fill == Fill::Standard) return false;
  auto r = b.getLocalBounds().toFloat().reduced(1.5f);
  const bool round = spec.roundPistons && piston;
  if (round) {
    const float d = juce::jmin(r.getWidth(), r.getHeight());
    r = r.withSizeKeepingCentre(d, d);
  }
  const float rad = round || spec.radius < 0.0f ? r.getHeight() * 0.5f : spec.radius;
  juce::Path shape;
  shape.addRoundedRectangle(r, rad);
  auto base = juce::Colour(spec.base);
  // A button with a colour of its own (a red record, a lit stop) keeps it.
  const int own = b.getToggleState() ? juce::TextButton::buttonOnColourId : juce::TextButton::buttonColourId;
  const bool coloured = b.isColourSpecified(own) && spec.fill != Fill::Contrast;
  if (coloured) base = b.findColour(own);
  else if (b.getToggleState() && spec.fill != Fill::Contrast) base = base.brighter(0.35f);
  if (over) base = base.brighter(0.15f);
  if (down) base = base.darker(0.25f);
  if (!b.isEnabled()) base = base.withMultipliedAlpha(0.5f);
  const auto vertical = [&](juce::Colour top, juce::Colour bottom) {
    g.setGradientFill(juce::ColourGradient(top, 0.0f, r.getY(), bottom, 0.0f, r.getBottom(), false));
    g.fillPath(shape);
  };
  const auto rim = [&](juce::Colour c, float width) {
    g.setColour(c);
    g.strokePath(shape, juce::PathStrokeType(width));
  };
  switch (spec.fill) {
    case Fill::Flat:
      g.setColour(base);
      g.fillPath(shape);
      break;
    case Fill::Outline:
      if (over || b.getToggleState()) {
        g.setColour(base.withAlpha(0.3f));
        g.fillPath(shape);
      }
      rim(base.brighter(0.3f), 1.2f);
      break;
    case Fill::Lit:
      vertical(base.brighter(0.2f), base.darker(0.25f));
      rim(juce::Colour(0xff0a0b0d), 1.0f);
      g.setColour(juce::Colours::white.withAlpha(down ? 0.03f : 0.10f));
      g.drawLine(r.getX() + rad * 0.6f + 2.0f, r.getY() + 1.5f, r.getRight() - rad * 0.6f - 2.0f, r.getY() + 1.5f, 1.0f);
      break;
    case Fill::Bevel: {
      vertical(base.brighter(0.35f), base.darker(0.45f));
      rim(juce::Colour(0xff050506), 1.4f);
      juce::Path inner;
      inner.addRoundedRectangle(r.reduced(1.5f), rad);
      g.setColour(juce::Colours::white.withAlpha(down ? 0.0f : 0.22f));
      g.strokePath(inner, juce::PathStrokeType(1.0f));
      break;
    }
    case Fill::Glossy: {
      vertical(base.brighter(0.1f), base.darker(0.3f));
      juce::Path top;
      top.addRoundedRectangle(r.reduced(1.5f).withHeight(r.getHeight() * 0.48f), juce::jmax(0.0f, rad - 1.5f));
      g.setColour(juce::Colours::white.withAlpha(down ? 0.05f : 0.18f));
      g.fillPath(top);
      rim(base.darker(0.6f), 1.0f);
      break;
    }
    case Fill::Inset:
      vertical(base.darker(0.4f), base.brighter(0.1f));
      rim(juce::Colour(0xff060708), 1.0f);
      g.setColour(juce::Colours::white.withAlpha(0.07f));
      g.drawLine(r.getX() + rad, r.getBottom() - 0.5f, r.getRight() - rad, r.getBottom() - 0.5f, 1.0f);
      break;
    case Fill::Relief:
      if (!down) {
        juce::DropShadow(juce::Colours::black.withAlpha(0.7f), 6, {3, 3}).drawForPath(g, shape);
        juce::DropShadow(juce::Colours::white.withAlpha(0.06f), 6, {-3, -3}).drawForPath(g, shape);
      }
      g.setColour(base);
      g.fillPath(shape);
      break;
    case Fill::Bar:
      g.setColour(base);
      g.fillPath(shape);
      g.setColour(down || b.getToggleState() ? juce::Colour(0xff7ee07e) : juce::Colour(0xff3d6b8f));
      g.fillRoundedRectangle(r.removeFromBottom(3.0f).reduced(rad + 2.0f, 0.0f), 1.5f);
      break;
    case Fill::Ivory:
      vertical(base.brighter(0.08f), base.darker(0.18f));
      rim(juce::Colour(0xff8a8270), 1.0f);
      break;
    case Fill::Ebony:
      vertical(base.brighter(0.35f), base.darker(0.2f));
      rim(juce::Colours::black, 1.0f);
      break;
    case Fill::Brass:
      vertical(base.brighter(0.25f), base.darker(0.3f));
      g.setGradientFill(juce::ColourGradient(juce::Colour(0xfff3d27a), 0.0f, r.getY(), juce::Colour(0xff8a6420), 0.0f,
                                             r.getBottom(), false));
      g.strokePath(shape, juce::PathStrokeType(2.0f));
      break;
    case Fill::Amber:
      g.setColour(base);
      g.fillPath(shape);
      rim(juce::Colour(spec.text).withAlpha(over || b.getToggleState() ? 0.9f : 0.45f), 1.0f);
      break;
    case Fill::Contrast:
      g.setColour(down || b.getToggleState() ? juce::Colour(0xffffff00) : juce::Colours::black);
      g.fillPath(shape);
      rim(over ? juce::Colour(0xffffff00) : juce::Colours::white, 2.0f);
      break;
    case Fill::Standard:
      break;
  }
  return true;
}

bool drawStyledButtonText(juce::Graphics& g, juce::TextButton& b, bool) {
  const auto& spec = *buttonSpec;
  if (spec.fill == Fill::Standard) return false;
  auto font = b.getLookAndFeel().getTextButtonFont(b, b.getHeight());
  if (spec.fill == Fill::Amber || spec.fill == Fill::Contrast) font = font.boldened();
  g.setFont(font);
  auto text = juce::Colour(spec.text);
  const int own = b.getToggleState() ? juce::TextButton::textColourOnId : juce::TextButton::textColourOffId;
  if (b.isColourSpecified(own) && spec.fill != Fill::Contrast) text = b.findColour(own);
  if (spec.fill == Fill::Contrast && (b.getToggleState() || b.isDown())) text = juce::Colours::black;
  else if (b.getToggleState() && b.isColourSpecified(juce::TextButton::buttonOnColourId) &&
           spec.fill != Fill::Contrast)
    text = juce::Colours::white;  // on the button's own colour
  else if (b.getToggleState() && spec.fill == Fill::Ivory)
    text = juce::Colour(0xff7a1010);
  g.setColour(b.isEnabled() ? text : text.withMultipliedAlpha(0.5f));
  g.drawFittedText(b.getButtonText(), b.getLocalBounds().reduced(3, 1), juce::Justification::centred, 2);
  return true;
}

}  // namespace mp::ui
