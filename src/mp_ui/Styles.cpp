#include "Styles.h"

#include "CalloutGrip.h"
#include "Mobile.h"

#include <algorithm>
#include <memory>

namespace mp::ui {

namespace {

// A finger is about 9 mm across; at a tablet's density that is near 48
// logical pixels, the size both platforms recommend for a touch target.
constexpr int kTouchRow = 48;

// The buttons' shapes, each with colours of its own.
enum class Shape { Standard, Flat, Outline, Lit, Bevel, Glossy, Inset, Relief, Bar, Soft };

struct ShapeSpec {
  const char* key;
  Shape shape;
  float radius;  // corners; below zero, a pill
  juce::uint32 base, text;
};

const ShapeSpec kShapes[] = {
    {"standard", Shape::Standard, 4.0f, 0xff3a3f48, 0xffe6e9ef},
    {"flat", Shape::Flat, 3.0f, 0xff2a2e35, 0xffd6dae2},
    {"outline", Shape::Outline, 4.0f, 0xff5a616d, 0xffd6dae2},
    {"lit", Shape::Lit, 4.0f, 0xff3a3f48, 0xffe6e9ef},
    {"bevel", Shape::Bevel, 3.0f, 0xff474c56, 0xffeef0f4},
    {"glossy", Shape::Glossy, 5.0f, 0xff34506e, 0xfff2f5fa},
    {"pill", Shape::Lit, -1.0f, 0xff3a3f48, 0xffe6e9ef},
    {"inset", Shape::Inset, 4.0f, 0xff22252b, 0xffc9ced8},
    {"relief", Shape::Relief, 8.0f, 0xff1d2026, 0xffc9ced8},
    {"bar", Shape::Bar, 3.0f, 0xff2a2e35, 0xffd6dae2},
    {"soft", Shape::Soft, 4.0f, 0xff3a3f48, 0xffe6e9ef},
    {"square", Shape::Flat, 0.0f, 0xff4a505b, 0xfff4f6f9},
};

// The buttons' colours: a face, its text and a rim, or the shape's own.
enum class Rim { Shape, Plain, Gold, Text, Contrast };

struct PaletteSpec {
  const char* key;
  juce::uint32 face, text;  // zero: the shape's
  juce::uint32 onText;      // a lit button's text, when it has no colour of its own; zero: as the text
  Rim rim;
  juce::uint32 rimColour;
  float rimWidth;
  bool bold;
  // Stops and couplers drawn as drawstops: a dark face paints the stops that
  // are in with it, and `stopOn`, when given, the ones drawn.
  bool stopFaces;
  juce::uint32 stopOn;
};

// The drawstop colours of the stop list and the couplers window.
constexpr juce::uint32 kStopIn = 0xff2a2f3a, kStopDrawn = 0xffeee3c6;

const PaletteSpec kPalettes[] = {
    {"standard", 0, 0, 0, Rim::Shape, 0, 0.0f, false, false, 0},
    {"blue", 0xff34506e, 0xfff2f5fa, 0, Rim::Shape, 0, 0.0f, false, true, 0},
    {"silver", 0xffc4c8ce, 0xff1b1e24, 0, Rim::Plain, 0xff6c7179, 1.0f, false, false, 0},
    {"ivory", 0xffe9e2cf, 0xff1b1b1b, 0xff7a1010, Rim::Plain, 0xff8a8270, 1.0f, false, false, 0},
    {"ebony", 0xff141414, 0xffe8e0c8, 0, Rim::Plain, 0xff000000, 1.0f, false, true, 0},
    {"brass", 0xff2b2b2b, 0xfff0e2b6, 0, Rim::Gold, 0, 2.0f, false, true, 0},
    {"gold", 0xff0c0b09, 0xffe8c36a, 0, Rim::Gold, 0, 1.5f, false, true, 0xffe8c36a},
    {"amber", 0xff0b0c0e, 0xffffb347, 0, Rim::Text, 0, 1.0f, true, true, 0xffffb347},
    {"contrast", 0xff000000, 0xffffffff, 0xff000000, Rim::Contrast, 0, 2.0f, true, false, 0},
};

// The window colours and the looks for lists, boxes and sliders, by key.
const char* const kColourKeys[] = {"standard", "midnight", "grey", "light", "contrast", "gold", "classic"};
const char* const kControlKeys[] = {"modern", "v3", "v2", "v1"};

const ShapeSpec* shapeSpec = &kShapes[0];
const PaletteSpec* paletteSpec = &kPalettes[0];
bool roundPistons = false;

template <class T, size_t N>
const T& findSpec(const T (&specs)[N], const juce::String& key) {
  for (const auto& spec : specs)
    if (key == spec.key) return spec;
  return specs[0];
}

template <size_t N>
juce::String knownKey(const char* const (&keys)[N], const juce::String& key) {
  for (const auto* k : keys)
    if (key == k) return key;
  return keys[0];
}

// The standard buttons: JUCE draws them, round pistons aside.
bool standardButtons(bool piston) {
  return shapeSpec->shape == Shape::Standard && paletteSpec == &kPalettes[0] && !(roundPistons && piston);
}

// The look: one of JUCE's, with the finger's sizes, the list that a click
// outside closes (#1247), round radio marks, and the button style.
template <class Base>
class StyleLook final : public ToneLook<Base> {
public:
  template <class... A>
  explicit StyleLook(A&&... a) : ToneLook<Base>(std::forward<A>(a)...) {}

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
    if (!drawStyledButton(g, b, bg, over, down, false)) ToneLook<Base>::drawButtonBackground(g, b, bg, over, down);
  }
  void drawButtonText(juce::Graphics& g, juce::TextButton& b, bool over, bool down) override {
    if (!drawStyledButtonText(g, b, false)) ToneLook<Base>::drawButtonText(g, b, over, down);
  }
};

std::unique_ptr<juce::LookAndFeel> current;

// How tone() moves colours: off under the standard style.
struct Toning {
  bool on = false;
  bool light = false;     // a light window: accents darker
  bool contrast = false;  // greys black or white
  bool narrow = false;    // little room between window and text: mid greys nearer the text
  juce::Colour back, text, away;
} toning;

// The standard window colour's brightness, where a grey starts to move
// towards the text.
const float kStandardBack = juce::Colour(0xff15171c).getPerceivedBrightness();
// Below this spread between the channels a colour is a grey.
constexpr int kGreySpread = 40;
// The grey style's thumbs, bars and scroll bars.
constexpr juce::uint32 kGreyFill = 0xffc4c4c4;

// The JUCE property a colour set on a component lives in, and ours with the
// standard colour behind a moved one.
juce::Identifier colourProperty(int id) { return "jcclr_" + juce::String::toHexString(id); }
juce::Identifier standardProperty(int id) { return "mpstd_" + juce::String::toHexString(id); }

// The looks of window parts of their own, given the style's colours again
// when it changes. Never freed: looks that live as long as the program go
// after it.
std::vector<FollowingLook*>& followingLooks() {
  static auto* looks = new std::vector<FollowingLook*>();
  return *looks;
}

// JUCE's colour scheme for a look of its own: the style's own scheme, or the
// standard dark one moved by tone() for a look without a scheme.
juce::LookAndFeel_V4::ColourScheme followingScheme() {
  using V4 = juce::LookAndFeel_V4;
  if (auto* v4 = dynamic_cast<V4*>(current.get()); v4 != nullptr && toning.on) return v4->getCurrentColourScheme();
  auto scheme = V4::getDarkColourScheme();
  if (!toning.on) return scheme;
  for (int i = 0; i < V4::ColourScheme::numColours; ++i) {
    const auto id = static_cast<V4::ColourScheme::UIColour>(i);
    scheme.setUIColour(id, tone(scheme.getUIColour(id)));
  }
  return scheme;
}

// Moves the colours set with setStyledColour() and addStyledTab() to the
// style, in `c` and everything in it.
void restyleTree(juce::Component& c) {
  auto& props = c.getProperties();
  juce::Array<std::pair<int, juce::Colour>> moves;
  for (int i = 0; i < props.size(); ++i) {
    const auto name = props.getName(i).toString();
    if (name.startsWith("mpstd_"))
      moves.add({name.substring(6).getHexValue32(),
                 juce::Colour(static_cast<juce::uint32>(static_cast<int>(props.getValueAt(i))))});
  }
  for (const auto& [id, standard] : moves) {
    c.setColour(id, tone(standard));
    if (id == juce::TextEditor::textColourId)
      if (auto* editor = dynamic_cast<juce::TextEditor*>(&c)) editor->applyColourToAllText(tone(standard));
  }
  if (auto* tabs = dynamic_cast<juce::TabbedComponent*>(&c))
    for (int i = 0; i < tabs->getNumTabs(); ++i)
      if (const auto* v = props.getVarPointer("mptab_" + juce::String(i)))
        tabs->setTabBackgroundColour(i, tone(juce::Colour(static_cast<juce::uint32>(static_cast<int>(*v)))));
  if (auto* bar = dynamic_cast<juce::TabbedButtonBar*>(&c))
    for (int i = 0; i < bar->getNumTabs(); ++i)
      if (const auto* v = props.getVarPointer("mptab_" + juce::String(i)))
        bar->setTabBackgroundColour(i, tone(juce::Colour(static_cast<juce::uint32>(static_cast<int>(*v)))));
  for (auto* child : c.getChildren()) restyleTree(*child);
}

// The window colours: JUCE's schemes, and ours.
juce::LookAndFeel_V4::ColourScheme colourScheme(const juce::String& colours) {
  using V4 = juce::LookAndFeel_V4;
  if (colours == "midnight") return V4::getMidnightColourScheme();
  if (colours == "grey") {
    // Grey throughout: light grey where JUCE's grey scheme fills green.
    auto scheme = V4::getGreyColourScheme();
    scheme.setUIColour(V4::ColourScheme::defaultFill, juce::Colour(kGreyFill));
    return scheme;
  }
  if (colours == "light") return V4::getLightColourScheme();
  if (colours == "contrast")
    // Black, white text and rims, a yellow highlight.
    return V4::ColourScheme(0xff000000, 0xff000000, 0xff000000, 0xffffffff, 0xffffffff, 0xff000000, 0xff000000,
                            0xffffff00, 0xffffffff);
  if (colours == "gold")
    // Black, with gold text, fills and selection.
    return V4::ColourScheme(0xff0c0b09, 0xff17150f, 0xff100f0b, 0xff6e5a2a, 0xffe8c36a, 0xffc9a040, 0xff0c0b09,
                            0xffe8c36a, 0xffe8c36a);
  if (colours == "classic")
    // JUCE's older looks' grey window, white boxes and black text.
    return V4::ColourScheme(0xff777777, 0xffffffff, 0xffeeeeee, 0xff4a4a4a, 0xff000000, 0xff8a8ad0, 0xffffffff,
                            0xff6a6ab0, 0xff000000);
  return V4::getDarkColourScheme();
}

std::unique_ptr<StyleLook<juce::LookAndFeel_V4>> modernLook(const juce::String& colours) {
  auto look = std::make_unique<StyleLook<juce::LookAndFeel_V4>>(colourScheme(colours));
  if (colours == "contrast") {
    look->setColour(juce::Slider::rotarySliderOutlineColourId, juce::Colour(0xff9a9a9a));
    look->setColour(juce::Slider::backgroundColourId, juce::Colour(0xff9a9a9a));
    look->setColour(juce::Slider::thumbColourId, juce::Colours::white);
    look->setColour(juce::Slider::trackColourId, juce::Colour(0xffffff00));
  } else {
    // A slider's value is drawn in its track colour, which JUCE's dark scheme
    // makes a near-black that vanishes into the track (#486). The thumb's
    // colour, dimmed, shows how far each slider is set.
    look->setColour(juce::Slider::trackColourId,
                    juce::Colour(colours == "grey" ? kGreyFill : 0xff42a2c8).withAlpha(0.55f));
  }
  return look;
}

// The colours of JUCE's newer look that its older looks draw with as well:
// copied onto an older look for window colours other than its own.
const int kSharedColourIds[] = {
    juce::ResizableWindow::backgroundColourId, juce::DocumentWindow::textColourId,
    juce::TextButton::buttonColourId, juce::TextButton::buttonOnColourId, juce::TextButton::textColourOffId,
    juce::TextButton::textColourOnId, juce::ToggleButton::textColourId, juce::ToggleButton::tickColourId,
    juce::ToggleButton::tickDisabledColourId, juce::TextEditor::backgroundColourId, juce::TextEditor::textColourId,
    juce::TextEditor::highlightColourId, juce::TextEditor::highlightedTextColourId,
    juce::TextEditor::outlineColourId, juce::TextEditor::focusedOutlineColourId, juce::TextEditor::shadowColourId,
    juce::CaretComponent::caretColourId, juce::Label::backgroundColourId, juce::Label::textColourId,
    juce::Label::outlineColourId, juce::Label::textWhenEditingColourId, juce::ScrollBar::backgroundColourId,
    juce::ScrollBar::thumbColourId, juce::ScrollBar::trackColourId, juce::TreeView::backgroundColourId,
    juce::TreeView::linesColourId, juce::TreeView::selectedItemBackgroundColourId,
    juce::PopupMenu::backgroundColourId, juce::PopupMenu::textColourId, juce::PopupMenu::headerTextColourId,
    juce::PopupMenu::highlightedTextColourId, juce::PopupMenu::highlightedBackgroundColourId,
    juce::ComboBox::buttonColourId, juce::ComboBox::outlineColourId, juce::ComboBox::textColourId,
    juce::ComboBox::backgroundColourId, juce::ComboBox::arrowColourId, juce::ComboBox::focusedOutlineColourId,
    juce::PropertyComponent::backgroundColourId, juce::PropertyComponent::labelTextColourId,
    juce::ListBox::backgroundColourId, juce::ListBox::outlineColourId, juce::ListBox::textColourId,
    juce::Slider::backgroundColourId, juce::Slider::thumbColourId, juce::Slider::trackColourId,
    juce::Slider::rotarySliderFillColourId, juce::Slider::rotarySliderOutlineColourId,
    juce::Slider::textBoxTextColourId, juce::Slider::textBoxBackgroundColourId,
    juce::Slider::textBoxHighlightColourId, juce::Slider::textBoxOutlineColourId,
    juce::AlertWindow::backgroundColourId, juce::AlertWindow::textColourId, juce::AlertWindow::outlineColourId,
    juce::ProgressBar::backgroundColourId, juce::ProgressBar::foregroundColourId,
    juce::TooltipWindow::backgroundColourId, juce::TooltipWindow::textColourId,
    juce::TooltipWindow::outlineColourId, juce::TabbedComponent::backgroundColourId,
    juce::TabbedComponent::outlineColourId, juce::TabbedButtonBar::tabOutlineColourId,
    juce::TabbedButtonBar::frontOutlineColourId, juce::GroupComponent::outlineColourId,
    juce::GroupComponent::textColourId, juce::HyperlinkButton::textColourId,
    juce::DirectoryContentsDisplayComponent::highlightColourId,
    juce::DirectoryContentsDisplayComponent::textColourId,
    juce::DirectoryContentsDisplayComponent::highlightedTextColourId,
    juce::BubbleComponent::backgroundColourId, juce::BubbleComponent::outlineColourId};

std::unique_ptr<juce::LookAndFeel> makeLook(const juce::String& colours, const juce::String& controls) {
  std::unique_ptr<juce::LookAndFeel> look;
  if (controls == "v3") look = std::make_unique<StyleLook<juce::LookAndFeel_V3>>();
  else if (controls == "v2") look = std::make_unique<StyleLook<juce::LookAndFeel_V2>>();
  else if (controls == "v1") look = std::make_unique<StyleLook<juce::LookAndFeel_V1>>();
  else return modernLook(colours);
  // The classic colours are the older looks' own.
  if (colours != "classic") {
    const auto modern = modernLook(colours);
    for (const int id : kSharedColourIds) look->setColour(id, modern->findColour(id));
  }
  return look;
}

}  // namespace

std::vector<StyleName> windowColourChoices() {
  // Each name written out, so the language files can list it; in
  // kColourKeys' order.
  const juce::String names[] = {TRANS("Standard"), TRANS("Midnight"),       TRANS("Grey"),        TRANS("Light"),
                                TRANS("High contrast"), TRANS("Black and gold"), TRANS("Classic grey")};
  static_assert(std::size(names) == std::size(kColourKeys), "a name for every window colour");
  std::vector<StyleName> out;
  for (size_t i = 0; i < std::size(kColourKeys); ++i) out.push_back({kColourKeys[i], names[i]});
  return out;
}

std::vector<StyleName> controlChoices() {
  const juce::String names[] = {TRANS("Flat"), "V3", "V2", "V1"};
  static_assert(std::size(names) == std::size(kControlKeys), "a name for every look of the controls");
  std::vector<StyleName> out;
  for (size_t i = 0; i < std::size(kControlKeys); ++i) out.push_back({kControlKeys[i], names[i]});
  return out;
}

std::vector<StyleName> buttonShapeChoices() {
  const juce::String names[] = {TRANS("Standard"), TRANS("Flat"),   TRANS("Outline"), TRANS("Lit"),
                                TRANS("Bevel"),    TRANS("Glossy"), TRANS("Pill"),    TRANS("Inset"),
                                TRANS("Relief"),   TRANS("Lit bar"), TRANS("Soft"),   TRANS("Square")};
  static_assert(std::size(names) == std::size(kShapes), "a name for every button shape");
  std::vector<StyleName> out;
  for (size_t i = 0; i < std::size(kShapes); ++i) out.push_back({kShapes[i].key, names[i]});
  return out;
}

std::vector<StyleName> buttonColourChoices() {
  const juce::String names[] = {TRANS("Standard"), TRANS("Blue"),  TRANS("Silver"),        TRANS("Ivory"),
                                TRANS("Ebony"),    TRANS("Brass"), TRANS("Gold on black"), TRANS("Amber"),
                                TRANS("High contrast")};
  static_assert(std::size(names) == std::size(kPalettes), "a name for every button colour");
  std::vector<StyleName> out;
  for (size_t i = 0; i < std::size(kPalettes); ++i) out.push_back({kPalettes[i].key, names[i]});
  return out;
}

std::vector<StylePreset> stylePresets() {
  const auto parts = [](const char* colours, const char* controls, const char* buttons, const char* buttonColours,
                        bool round) {
    StyleParts p;
    p.colours = colours;
    p.controls = controls;
    p.buttons = buttons;
    p.buttonColours = buttonColours;
    p.roundPistons = round;
    return p;
  };
  return {{"standard", TRANS("Standard"), {}},
          {"midnight", TRANS("Midnight"), parts("midnight", "modern", "soft", "ivory", true)},
          {"grey", TRANS("Grey"), parts("grey", "modern", "flat", "standard", false)},
          {"light", TRANS("Light"), parts("light", "modern", "soft", "brass", true)},
          {"contrast", TRANS("High contrast"), parts("contrast", "modern", "flat", "contrast", false)},
          {"gold", TRANS("Black and gold"), parts("gold", "modern", "bevel", "gold", true)},
          {"v3", "V3", parts("classic", "v3", "bevel", "standard", false)},
          {"v2", "V2", parts("classic", "v2", "glossy", "standard", false)},
          {"v1", "V1", parts("classic", "v1", "relief", "standard", false)}};
}

void applyStyle(const juce::String& window, const juce::String& buttons, const juce::String& font) {
  applyStyle(StyleParts::fromStyles(window, buttons), font);
}

void applyStyle(const StyleParts& parts, const juce::String& font) {
  shapeSpec = &findSpec(kShapes, parts.buttons);
  paletteSpec = &findSpec(kPalettes, parts.buttonColours);
  roundPistons = parts.roundPistons;
  const auto colours = knownKey(kColourKeys, parts.colours);
  auto look = makeLook(colours, knownKey(kControlKeys, parts.controls));
  toning = {};
  if (colours != "standard") {
    toning.on = true;
    toning.back = look->findColour(juce::ResizableWindow::backgroundColourId);
    toning.text = toning.back.overlaidWith(look->findColour(juce::Label::textColourId));
    toning.light = toning.back.getPerceivedBrightness() > 0.5f;
    toning.away = toning.text.getPerceivedBrightness() > 0.5f ? juce::Colours::black : juce::Colours::white;
    toning.contrast = colours == "contrast";
    toning.narrow = std::abs(toning.back.getPerceivedBrightness() - toning.text.getPerceivedBrightness()) < 0.55f;
  }
  if (font.isNotEmpty()) look->setDefaultSansSerifTypefaceName(font);
  juce::LookAndFeel::setDefaultLookAndFeel(look.get());
  // The old look goes once nothing draws with it.
  current = std::move(look);
  for (auto* following : followingLooks()) {
    following->setColourScheme(followingScheme());
    following->restyle();
  }
  auto& desktop = juce::Desktop::getInstance();
  for (int i = 0; i < desktop.getNumComponents(); ++i)
    if (auto* c = desktop.getComponent(i)) {
      restyleTree(*c);
      c->sendLookAndFeelChange();
      c->repaint();
    }
}

juce::Colour windowBackground() { return tone(juce::Colour(0xff15171c)); }

juce::Colour windowText(TextShade shade) {
  if (shade == TextShade::Bright) return tone(juce::Colours::white);
  return tone(shade == TextShade::Soft ? juce::Colours::lightgrey : juce::Colours::grey);
}

bool styleTones() { return toning.on; }

juce::Colour tone(juce::Colour c) {
  if (!toning.on) return c;
  const int hi = std::max({c.getRed(), c.getGreen(), c.getBlue()});
  const int lo = std::min({c.getRed(), c.getGreen(), c.getBlue()});
  if (hi - lo >= kGreySpread) {
    if (toning.light) return c.withMultipliedBrightness(0.72f);
    if (toning.contrast) return c.withBrightness(juce::jmax(c.getBrightness(), 0.8f));
    return c;
  }
  const float y = c.withAlpha(1.0f).getPerceivedBrightness();
  juce::Colour out;
  // High contrast: text white, the rest black or nearly, a selection or a
  // button's face a dark grey.
  if (toning.contrast)
    out = y >= 0.3f ? juce::Colours::white
                    : juce::Colours::black.interpolatedWith(
                          juce::Colours::white, 0.35f * juce::jmax(0.0f, y - kStandardBack) / (0.3f - kStandardBack));
  else if (y >= kStandardBack) {
    float t = (y - kStandardBack) / (1.0f - kStandardBack);
    // A dim text keeps its distance from a mid-grey window; boxes near it stay.
    if (toning.narrow) t += t * t * (1.0f - t);
    out = toning.back.interpolatedWith(toning.text, t);
  }
  else out = toning.back.interpolatedWith(toning.away, 0.6f * (kStandardBack - y) / kStandardBack);
  return out.withAlpha(c.getAlpha());
}

juce::Colour styledColour(const juce::Component& c, int colourId) {
  const auto colour = c.findColour(colourId);
  return c.isColourSpecified(colourId) ? tone(colour) : colour;
}

void setStyledColour(juce::Component& c, int colourId, juce::Colour standard) {
  c.getProperties().set(standardProperty(colourId), static_cast<int>(standard.getARGB()));
  c.setColour(colourId, tone(standard));
}

void addStyledTab(juce::TabbedComponent& tabs, const juce::String& name, juce::Colour standard,
                  juce::Component* content, bool deleteWhenRemoved) {
  tabs.getProperties().set("mptab_" + juce::String(tabs.getNumTabs()), static_cast<int>(standard.getARGB()));
  tabs.addTab(name, tone(standard), content, deleteWhenRemoved);
}

void addStyledTab(juce::TabbedButtonBar& bar, const juce::String& name, juce::Colour standard) {
  bar.getProperties().set("mptab_" + juce::String(bar.getNumTabs()), static_cast<int>(standard.getARGB()));
  bar.addTab(name, tone(standard), bar.getNumTabs());
}

namespace {
// The colours moved now: a look's drawing that calls another's moves each once.
std::vector<std::pair<const juce::Component*, int>>& movedNow() {
  static std::vector<std::pair<const juce::Component*, int>> moved;
  return moved;
}
}  // namespace

ScopedTone::ScopedTone(juce::Component& c, const int* ids, size_t count) : c_(c) {
  if (!toning.on) return;
  auto& props = c.getProperties();
  auto& moved = movedNow();
  for (size_t i = 0; i < count; ++i) {
    const int id = ids[i];
    if (count_ == saved_.size()) break;
    const auto name = colourProperty(id);
    const auto* v = props.getVarPointer(name);
    // A colour set with setStyledColour() is moved already, as is the look's
    // own that JUCE copies onto a part (a list's text onto its tick boxes, a
    // combo box's onto its label).
    if (v == nullptr || props.contains(standardProperty(id))) continue;
    const juce::Colour colour(static_cast<juce::uint32>(static_cast<int>(*v)));
    if (colour == c.getLookAndFeel().findColour(id)) continue;
    if (std::find(moved.begin(), moved.end(), std::make_pair(static_cast<const juce::Component*>(&c), id)) !=
        moved.end())
      continue;
    saved_[count_++] = {name, *v, id};
    moved.push_back({&c, id});
    props.set(name, static_cast<int>(tone(colour).getARGB()));
  }
}

ScopedTone::~ScopedTone() {
  auto& moved = movedNow();
  for (size_t i = 0; i < count_; ++i) {
    c_.getProperties().set(saved_[i].name, saved_[i].value);
    const auto at = std::find(moved.begin(), moved.end(),
                              std::make_pair(static_cast<const juce::Component*>(&c_), saved_[i].id));
    if (at != moved.end()) moved.erase(at);
  }
}

bool drawContrastProgressBar(juce::Graphics& g, int w, int h, double progress, const juce::String& text) {
  if (!toning.contrast) return false;
  const auto r = juce::Rectangle<float>(0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h)).reduced(1.0f);
  const float radius = r.getHeight() * 0.5f;
  const bool known = progress >= 0.0 && progress <= 1.0;
  const auto filled = r.withWidth(r.getWidth() * static_cast<float>(known ? progress : 0.0)).toNearestInt();
  g.setColour(juce::Colours::black);
  g.fillRoundedRectangle(r, radius);
  {
    const juce::Graphics::ScopedSaveState keep(g);
    g.reduceClipRegion(filled);
    g.setColour(juce::Colour(0xffffff00));
    g.fillRoundedRectangle(r, radius);
  }
  g.setColour(juce::Colours::white);
  g.drawRoundedRectangle(r, radius, 1.5f);
  if (text.isEmpty()) return true;
  g.setFont(juce::FontOptions(static_cast<float>(h) * 0.6f));
  {
    const juce::Graphics::ScopedSaveState keep(g);
    g.excludeClipRegion(filled);
    g.drawText(text, 0, 0, w, h, juce::Justification::centred, false);
  }
  const juce::Graphics::ScopedSaveState keep(g);
  g.reduceClipRegion(filled);
  g.setColour(juce::Colours::black);
  g.drawText(text, 0, 0, w, h, juce::Justification::centred, false);
  return true;
}

FollowingLook::FollowingLook() {
  followingLooks().push_back(this);
  if (toning.on) setColourScheme(followingScheme());
}

FollowingLook::~FollowingLook() {
  auto& looks = followingLooks();
  looks.erase(std::remove(looks.begin(), looks.end(), this), looks.end());
}

void releaseStyle() {
  if (current == nullptr) return;
  juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
  current.reset();
  // Back to the standard colours, for windows made after.
  toning = {};
  for (auto* following : followingLooks()) {
    following->setColourScheme(followingScheme());
    following->restyle();
  }
}

bool drawStyledButton(juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool down,
                      bool piston, bool alwaysRound) {
  if (standardButtons(piston)) return false;
  const auto& shape = *shapeSpec;
  const auto& palette = *paletteSpec;
  auto r = b.getLocalBounds().toFloat().reduced(1.5f);
  const bool round = alwaysRound || (roundPistons && piston);
  // Room for the relief's shadow around a circle.
  if (alwaysRound && shape.shape == Shape::Relief) r = r.reduced(2.5f);
  if (round && !(alwaysRound && r.getWidth() > r.getHeight() * 1.25f)) {
    const float d = juce::jmin(r.getWidth(), r.getHeight());
    r = r.withSizeKeepingCentre(d, d);
  }
  const float rad = round || shape.radius < 0.0f ? r.getHeight() * 0.5f : shape.radius;
  juce::Path path;
  path.addRoundedRectangle(r, rad);
  const bool contrast = palette.rim == Rim::Contrast;
  const bool on = b.getToggleState();
  auto base = juce::Colour(palette.face != 0 ? palette.face : shape.base);
  // A button with a colour of its own (a red record, a lit stop) keeps it.
  const int own = on ? juce::TextButton::buttonOnColourId : juce::TextButton::buttonColourId;
  if (contrast) {
    base = down || on ? juce::Colour(0xffffff00) : juce::Colours::black;
  } else {
    if (b.isColourSpecified(own)) {
      const auto mine = b.findColour(own);
      if (palette.stopFaces && !on && mine.getARGB() == kStopIn) base = juce::Colour(palette.face);
      else if (palette.stopOn != 0 && on && mine.getARGB() == kStopDrawn) base = juce::Colour(palette.stopOn);
      else base = mine;
    } else if (on) base = base.brighter(0.35f);
    if (over) base = base.brighter(0.15f);
    if (down) base = base.darker(0.25f);
  }
  if (!b.isEnabled()) base = base.withMultipliedAlpha(0.5f);
  const auto fill = [&] {
    g.setColour(base);
    g.fillPath(path);
  };
  const auto vertical = [&](juce::Colour top, juce::Colour bottom) {
    g.setGradientFill(juce::ColourGradient(top, 0.0f, r.getY(), bottom, 0.0f, r.getBottom(), false));
    g.fillPath(path);
  };
  // The rim of the colours, or the shape's own; none at zero width.
  const auto edge = [&](juce::Colour shapeColour, float shapeWidth) {
    switch (palette.rim) {
      case Rim::Shape:
        if (shapeWidth <= 0.0f) return;
        g.setColour(shapeColour);
        g.strokePath(path, juce::PathStrokeType(shapeWidth));
        return;
      case Rim::Plain:
        g.setColour(juce::Colour(palette.rimColour));
        break;
      case Rim::Gold:
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xfff3d27a), 0.0f, r.getY(), juce::Colour(0xff8a6420),
                                               0.0f, r.getBottom(), false));
        break;
      case Rim::Text:
        g.setColour(juce::Colour(palette.text).withAlpha(over || on ? 0.9f : 0.45f));
        break;
      case Rim::Contrast:
        g.setColour(over ? juce::Colour(0xffffff00) : juce::Colours::white);
        break;
    }
    g.strokePath(path, juce::PathStrokeType(palette.rimWidth));
  };
  switch (shape.shape) {
    case Shape::Standard:
      fill();
      edge(base.brighter(0.3f), 1.0f);
      break;
    case Shape::Flat:
      fill();
      edge({}, 0.0f);
      break;
    case Shape::Outline:
      if (over || on) {
        g.setColour(base.withAlpha(0.3f));
        g.fillPath(path);
      }
      edge(base.brighter(0.3f), 1.2f);
      break;
    case Shape::Lit:
      vertical(base.brighter(0.2f), base.darker(0.25f));
      edge(juce::Colour(0xff0a0b0d), 1.0f);
      g.setColour(juce::Colours::white.withAlpha(down ? 0.03f : 0.10f));
      g.drawLine(r.getX() + rad * 0.6f + 2.0f, r.getY() + 1.5f, r.getRight() - rad * 0.6f - 2.0f, r.getY() + 1.5f, 1.0f);
      break;
    case Shape::Bevel: {
      vertical(base.brighter(0.35f), base.darker(0.45f));
      edge(juce::Colour(0xff050506), 1.4f);
      juce::Path inner;
      inner.addRoundedRectangle(r.reduced(1.5f), rad);
      g.setColour(juce::Colours::white.withAlpha(down ? 0.0f : 0.22f));
      g.strokePath(inner, juce::PathStrokeType(1.0f));
      break;
    }
    case Shape::Glossy: {
      vertical(base.brighter(0.1f), base.darker(0.3f));
      juce::Path top;
      top.addRoundedRectangle(r.reduced(1.5f).withHeight(r.getHeight() * 0.48f), juce::jmax(0.0f, rad - 1.5f));
      g.setColour(juce::Colours::white.withAlpha(down ? 0.05f : 0.18f));
      g.fillPath(top);
      edge(base.darker(0.6f), 1.0f);
      break;
    }
    case Shape::Inset:
      vertical(base.darker(0.4f), base.brighter(0.1f));
      edge(juce::Colour(0xff060708), 1.0f);
      g.setColour(juce::Colours::white.withAlpha(0.07f));
      g.drawLine(r.getX() + rad, r.getBottom() - 0.5f, r.getRight() - rad, r.getBottom() - 0.5f, 1.0f);
      break;
    case Shape::Relief:
      if (!down) {
        juce::DropShadow(juce::Colours::black.withAlpha(0.7f), 6, {3, 3}).drawForPath(g, path);
        juce::DropShadow(juce::Colours::white.withAlpha(0.16f), 6, {-2, -2}).drawForPath(g, path);
      }
      // Lit from above, and hollow while it is pressed.
      if (down) vertical(base.darker(0.35f), base.brighter(0.05f));
      else vertical(base.brighter(0.22f), base.darker(0.2f));
      edge(juce::Colours::white.withAlpha(down ? 0.04f : 0.10f), 1.0f);
      break;
    case Shape::Bar:
      fill();
      edge({}, 0.0f);
      g.setColour(down || on ? juce::Colour(0xff7ee07e) : juce::Colour(0xff3d6b8f));
      g.fillRoundedRectangle(r.removeFromBottom(3.0f).reduced(rad + 2.0f, 0.0f), 1.5f);
      break;
    case Shape::Soft:
      vertical(base.brighter(0.15f), base.darker(0.22f));
      edge(juce::Colour(0xff0a0b0d), 1.0f);
      break;
  }
  return true;
}

bool buttonsStyled() { return !standardButtons(false); }

juce::Colour chosenColour() { return juce::Colour(paletteSpec->stopOn != 0 ? paletteSpec->stopOn : 0xff2f6f8fu); }

bool drawStyledButtonText(juce::Graphics& g, juce::TextButton& b, bool piston) {
  if (standardButtons(piston)) return false;
  const auto& palette = *paletteSpec;
  const bool contrast = palette.rim == Rim::Contrast;
  const bool on = b.getToggleState();
  auto font = b.getLookAndFeel().getTextButtonFont(b, b.getHeight());
  if (palette.bold) font = font.boldened();
  g.setFont(font);
  auto text = juce::Colour(palette.text != 0 ? palette.text : shapeSpec->text);
  const int own = on ? juce::TextButton::textColourOnId : juce::TextButton::textColourOffId;
  const bool ownText = b.isColourSpecified(own) && !contrast;
  if (ownText) text = b.findColour(own);
  // A drawstop in the palette's colours reads in the palette's lettering.
  const auto face = b.findColour(on ? juce::TextButton::buttonOnColourId : juce::TextButton::buttonColourId);
  if (ownText && palette.stopFaces && !on && face.getARGB() == kStopIn) text = juce::Colour(palette.text);
  if (ownText && palette.stopOn != 0 && on && face.getARGB() == kStopDrawn)
    text = juce::Colour(palette.stopOn).getPerceivedBrightness() > 0.6f ? juce::Colour(0xff1b1e24)
                                                                        : juce::Colours::white;
  if (contrast && (on || b.isDown())) text = juce::Colour(palette.onText);
  else if (on && b.isColourSpecified(juce::TextButton::buttonOnColourId) && !ownText && !contrast)
    // On the button's own colour: dark on a light one, a drawn stop's cream.
    text = b.findColour(juce::TextButton::buttonOnColourId).getPerceivedBrightness() > 0.6f ? juce::Colour(0xff1b1e24)
                                                                                           : juce::Colours::white;
  else if (on && palette.onText != 0 && !ownText && !contrast)
    text = juce::Colour(palette.onText);
  // An outlined button shows its own colour faintly: the text takes it.
  if (shapeSpec->shape == Shape::Outline && on && !contrast && b.isColourSpecified(juce::TextButton::buttonOnColourId))
    text = b.findColour(juce::TextButton::buttonOnColourId).withMultipliedBrightness(1.15f);
  g.setColour(b.isEnabled() ? text : text.withMultipliedAlpha(0.5f));
  g.drawFittedText(b.getButtonText(), b.getLocalBounds().reduced(3, 1), juce::Justification::centred, 2);
  return true;
}

}  // namespace mp::ui
