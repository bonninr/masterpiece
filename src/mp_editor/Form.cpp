#include "Form.h"

#include "../mp_ui/Styles.h"
#include "../mp_ui/TextRoom.h"

#include <algorithm>

namespace mp::editor {

namespace {

constexpr int kSide = 12;

// A field that says its value once: on Return, or when the player goes on to
// something else. Up and down step a number.
class Field final : public juce::TextEditor {
public:
  std::function<void(const juce::String&)> set;
  std::function<void(int)> step;
  Field() {
    setSelectAllWhenFocused(true);
    onReturnKey = [this] {
      commit();
      if (!isMultiLine()) selectAll();
    };
    onFocusLost = [this] { commit(); };
    onEscapeKey = [this] {
      setText(had_, false);
      giveAwayKeyboardFocus();
    };
  }
  void show(const juce::String& text) {
    if (hasKeyboardFocus(true) && getText() != had_) return;  // being typed in
    had_ = text;
    if (getText() != text) setText(text, false);
  }
  void commit() {
    const auto now = getText();
    if (now == had_) return;
    had_ = now;
    if (set) set(now);
  }
  bool keyPressed(const juce::KeyPress& k) override {
    const bool up = k.isKeyCode(juce::KeyPress::upKey), down = k.isKeyCode(juce::KeyPress::downKey);
    if (step && (up || down)) {
      commit();
      step((up ? 1 : -1) * (k.getModifiers().isShiftDown() ? 10 : 1));
      return true;
    }
    return juce::TextEditor::keyPressed(k);
  }

private:
  juce::String had_;
};

// A colour by eye: how pure and how bright on the square, which one on the
// bar beside it, or its number below.
class ColourBox final : public juce::Component {
public:
  ColourBox(juce::Colour now, std::function<void(juce::Colour)> set) : set_(std::move(set)) {
    number_.setInputRestrictions(7, "#0123456789abcdefABCDEF");
    number_.setJustification(juce::Justification::centred);
    number_.setFont(juce::FontOptions(15.0f));
    number_.set = [this](const juce::String& t) {
      const auto digits = t.removeCharacters("#");
      if (digits.length() == 6) say(juce::Colour(0xff000000u | static_cast<juce::uint32>(digits.getHexValue32())));
      else number_.show(written());
    };
    addAndMakeVisible(number_);
    take(now);
    setSize(226, 222);
  }
  void paint(juce::Graphics& g) override {
    const auto s = square().toFloat(), b = bar().toFloat();
    g.setGradientFill({juce::Colours::white, s.getX(), 0.0f, juce::Colour(hue_, 1.0f, 1.0f, 1.0f), s.getRight(), 0.0f, false});
    g.fillRect(s);
    g.setGradientFill({juce::Colours::transparentBlack, 0.0f, s.getY(), juce::Colours::black, 0.0f, s.getBottom(), false});
    g.fillRect(s);
    juce::ColourGradient hues(juce::Colours::red, 0.0f, b.getY(), juce::Colours::red, 0.0f, b.getBottom(), false);
    for (int i = 1; i < 6; ++i) hues.addColour(i / 6.0, juce::Colour(static_cast<float>(i) / 6.0f, 1.0f, 1.0f, 1.0f));
    g.setGradientFill(hues);
    g.fillRect(b);
    const juce::Point<float> at(s.getX() + pure_ * s.getWidth(), s.getBottom() - bright_ * s.getHeight());
    const auto ring = juce::Rectangle<float>(12.0f, 12.0f).withCentre(at);
    g.setColour(juce::Colours::black);
    g.drawEllipse(ring, 3.0f);
    g.setColour(juce::Colours::white);
    g.drawEllipse(ring, 1.5f);
    const auto line = juce::Rectangle<float>(b.getWidth() + 6.0f, 6.0f).withCentre({b.getCentreX(), b.getY() + hue_ * b.getHeight()});
    g.setColour(juce::Colours::black);
    g.drawRoundedRectangle(line, 2.0f, 3.0f);
    g.setColour(juce::Colours::white);
    g.drawRoundedRectangle(line, 2.0f, 1.5f);
  }
  void resized() override { number_.setBounds(getLocalBounds().reduced(8).removeFromBottom(26)); }
  void mouseDown(const juce::MouseEvent& e) override {
    onBar_ = e.x > square().getRight() + 6;
    mouseDrag(e);
  }
  void mouseDrag(const juce::MouseEvent& e) override {
    const auto part = [](int at, int from, int size) { return juce::jlimit(0.0f, 1.0f, static_cast<float>(at - from) / static_cast<float>(size)); };
    if (onBar_) hue_ = std::min(0.999f, part(e.y, bar().getY(), bar().getHeight()));
    else pure_ = part(e.x, square().getX(), square().getWidth()), bright_ = 1.0f - part(e.y, square().getY(), square().getHeight());
    now_ = juce::Colour(hue_, pure_, bright_, 1.0f);
    number_.show(written());
    repaint();
    set_(now_);
  }

private:
  juce::Rectangle<int> square() const { return {8, 8, 172, 172}; }
  juce::Rectangle<int> bar() const { return {194, 8, 20, 172}; }
  juce::String written() const { return "#" + juce::String::toHexString(static_cast<int>(now_.getARGB() & 0xffffffu)).paddedLeft('0', 6).toUpperCase(); }
  void take(juce::Colour c) {
    now_ = c;
    c.getHSB(hue_, pure_, bright_);
    number_.show(written());
    repaint();
  }
  void say(juce::Colour c) {
    take(c);
    set_(c);
  }
  std::function<void(juce::Colour)> set_;
  Field number_;
  juce::Colour now_;
  float hue_ = 0.0f, pure_ = 0.0f, bright_ = 0.0f;
  bool onBar_ = false;
};

class Thumbnail final : public juce::Button {
public:
  explicit Thumbnail(Form::Thumb t) : juce::Button(t.name), thumb_(std::move(t)) {
    setTitle(thumb_.name);
    setTooltip(thumb_.name);
    onClick = thumb_.press;
  }
  // The picture is another one now.
  void forget() {
    image_ = small_ = juce::Image();
    asked_ = false;
    repaint();
  }
  void paintButton(juce::Graphics& g, bool over, bool) override {
    if (!std::exchange(asked_, true) && thumb_.image) image_ = thumb_.image();
    const auto r = getLocalBounds().toFloat().reduced(1.0f);
    const auto text = findColour(juce::Label::textColourId);
    const bool chosen = thumb_.chosen && thumb_.chosen();
    g.setColour(text.withAlpha(over ? 0.16f : 0.07f));
    g.fillRoundedRectangle(r, 4.0f);
    if (image_.isValid()) {
      const auto room = r.reduced(4.0f);
      const float times = std::min({1.0f, room.getWidth() / static_cast<float>(image_.getWidth()), room.getHeight() / static_cast<float>(image_.getHeight())});
      const int w = std::max(1, juce::roundToInt(static_cast<float>(image_.getWidth()) * times)), h = std::max(1, juce::roundToInt(static_cast<float>(image_.getHeight()) * times));
      if (times < 1.0f && (small_.getWidth() != w || small_.getHeight() != h)) small_ = image_.rescaled(w, h, juce::Graphics::highResamplingQuality);
      const auto& shown = times < 1.0f ? small_ : image_;
      g.setOpacity(1.0f);
      g.drawImageAt(shown, juce::roundToInt(r.getCentreX()) - w / 2, juce::roundToInt(r.getCentreY()) - h / 2);
    } else {
      g.setColour(text.withAlpha(0.5f));
      g.setFont(juce::FontOptions(12.0f));
      g.drawFittedText(thumb_.name, r.reduced(4.0f).toNearestInt(), juce::Justification::centred, 3);
    }
    g.setColour(chosen ? juce::Colour(0xff39a7ff) : text.withAlpha(over ? 0.7f : 0.25f));
    g.drawRoundedRectangle(r, 4.0f, chosen ? 2.0f : 1.0f);
  }

private:
  Form::Thumb thumb_;
  juce::Image image_, small_;
  bool asked_ = false;
};

class Swatch final : public juce::Button {
public:
  Swatch(std::function<juce::Colour()> get, std::function<void(juce::Colour)> set) : juce::Button({}), get_(std::move(get)), set_(std::move(set)) {
    onClick = [this] {
      // The box may stay open while another thing is marked.
      juce::Component::SafePointer<Swatch> self(this);
      juce::CallOutBox::launchAsynchronously(std::make_unique<ColourBox>(get_(), [self](juce::Colour c) {
                                               if (self == nullptr) return;
                                               self->set_(c);
                                               self->repaint();
                                             }),
                                             getScreenBounds(), nullptr);
    };
  }
  void paintButton(juce::Graphics& g, bool over, bool) override {
    const auto r = getLocalBounds().toFloat().reduced(1.0f);
    g.setColour(get_());
    g.fillRoundedRectangle(r, 3.0f);
    g.setColour(findColour(juce::Label::textColourId).withAlpha(over ? 0.9f : 0.45f));
    g.drawRoundedRectangle(r, 3.0f, 1.0f);
  }

private:
  std::function<juce::Colour()> get_;
  std::function<void(juce::Colour)> set_;
};

}  // namespace

void Form::clear() {
  // A field that still holds the focus says its value to the thing it was
  // for before it goes.
  if (auto* focused = juce::Component::getCurrentlyFocusedComponent(); focused != nullptr && isParentOf(focused)) focused->giveAwayKeyboardFocus();
  rows_.clear();
  readers_.clear();
}

juce::Label& Form::label(std::unique_ptr<juce::Label>& at, const Text& text, float size, float alpha) {
  at = std::make_unique<juce::Label>(juce::String(), text);
  at->setFont(juce::FontOptions(size));
  at->setAlpha(alpha);
  at->setBorderSize({0, 0, 0, 0});
  at->setMinimumHorizontalScale(0.75f);
  at->setInterceptsMouseClicks(false, false);
  addAndMakeVisible(*at);
  return *at;
}

Form::Row& Form::row(const Text& name) {
  rows_.emplace_back();
  if (name.isNotEmpty()) label(rows_.back().name, name, 14.0f, 0.75f);
  return rows_.back();
}

void Form::title(std::function<Text()> name, const Text& kind) {
  auto& r = row({});
  std::unique_ptr<juce::Label> large;
  auto& l = label(large, {}, 18.0f, 1.0f);
  l.setMinimumHorizontalScale(0.6f);
  r.parts.push_back(std::move(large));
  r.height = 24;
  readers_.push_back([&l, name = std::move(name)] { l.setText(name(), juce::dontSendNotification); });
  auto& second = row({});
  std::unique_ptr<juce::Label> small;
  label(small, kind, 13.0f, 0.6f);
  second.parts.push_back(std::move(small));
  second.height = 18;
  second.above = 0;
}

void Form::heading(const Text& text) {
  auto& r = row({});
  std::unique_ptr<juce::Label> l;
  label(l, text, 14.0f, 0.95f).setFont(juce::FontOptions(14.0f, juce::Font::bold));
  r.parts.push_back(std::move(l));
  r.height = 20;
  r.above = 18;
  r.rule = true;
}

void Form::named(std::function<Text()> name, std::function<void()> press, const Text& button) {
  auto& r = row({});
  r.above = 10;
  std::unique_ptr<juce::Label> l;
  auto& shown = label(l, {}, 15.0f, 1.0f);
  r.parts.push_back(std::move(l));
  readers_.push_back([&shown, name = std::move(name)] { shown.setText(name(), juce::dontSendNotification); });
  if (!press) return;
  addButton(r, {button, std::move(press), {}, {}});
  r.end = true;
}

void Form::note(const Text& text) {
  auto& r = row({});
  std::unique_ptr<juce::Label> l;
  label(l, text, 13.0f, 0.65f).setJustificationType(juce::Justification::topLeft);
  r.parts.push_back(std::move(l));
  r.wraps = true;
}

void Form::text(const Text& name, std::function<Text()> get, std::function<void(const Text&)> set, int lines) {
  auto& r = row(name);
  auto f = std::make_unique<Field>();
  auto* field = f.get();
  field->setTitle(name);
  field->setFont(juce::FontOptions(15.0f));
  if (lines > 1) {
    field->setMultiLine(true);
    field->setReturnKeyStartsNewLine(true);
    field->setSelectAllWhenFocused(false);
    r.height = 20 + 18 * lines;
  }
  field->set = [this, set = std::move(set)](const juce::String& t) {
    if (!reading_) set(t);
  };
  readers_.push_back([field, get = std::move(get)] { field->show(get()); });
  addAndMakeVisible(*field);
  r.parts.push_back(std::move(f));
}

void Form::addNumber(Row& r, Number n) {
  auto f = std::make_unique<Field>();
  auto* field = f.get();
  field->setTitle(n.name);
  field->setTooltip(n.tip);
  field->setFont(juce::FontOptions(15.0f));
  if (!n.say) field->setInputRestrictions(7, "-0123456789");
  field->setJustification(juce::Justification::topRight);
  const auto put = [this, set = std::move(n.set), low = n.low, high = n.high](int v) {
    if (!reading_) set(std::clamp(v, low, high));
  };
  field->set = [this, put, read = std::move(n.read)](const juce::String& t) {
    const auto v = read ? read(t) : t.containsAnyOf("0123456789") ? std::optional<int>(t.getIntValue()) : std::nullopt;
    if (v) put(*v);
    refresh();
  };
  field->step = [this, put, get = n.get](int by) {
    if (const auto now = get()) put(*now + by);
    refresh();
  };
  readers_.push_back([field, get = std::move(n.get), say = std::move(n.say)] {
    const auto v = get();
    field->show(!v ? juce::String() : say ? say(*v) : juce::String(*v));
  });
  addAndMakeVisible(*field);
  r.parts.push_back(std::move(f));
}

void Form::numbers(std::vector<Number> fields) {
  auto& r = row({});
  for (auto& n : fields) {
    r.names.emplace_back();
    label(r.names.back(), n.name, 14.0f, 0.75f);
    addNumber(r, std::move(n));
  }
}

void Form::number(Number n, Button b) {
  auto& r = row(n.name);
  addNumber(r, std::move(n));
  addButton(r, std::move(b));
  r.end = true;
}

void Form::choice(const Text& name, std::function<Choices()> list, std::function<int()> get, std::function<void(int)> set, const Text& tip) {
  auto& r = row(name);
  auto c = std::make_unique<juce::ComboBox>();
  auto* box = c.get();
  box->setTitle(name);
  box->setTooltip(tip);
  box->onChange = [this, box, set = std::move(set)] {
    if (!reading_ && box->getSelectedId() > 0) set(box->getSelectedId());
  };
  readers_.push_back([box, list = std::move(list), get = std::move(get), had = Choices()]() mutable {
    auto now = list();
    if (now != had) {
      box->clear(juce::dontSendNotification);
      for (const auto& [id, text] : now)
        if (id == 0) box->addSectionHeading(text);
        else box->addItem(text.isNotEmpty() ? text : juce::String(id), id);
      had = std::move(now);
    }
    box->setSelectedId(get(), juce::dontSendNotification);
  });
  addAndMakeVisible(*box);
  r.parts.push_back(std::move(c));
}

void Form::toggles(const Text& name, std::vector<Toggle> all) {
  auto& r = row(name);
  for (auto& t : all) {
    auto b = std::make_unique<juce::ToggleButton>(t.name);
    auto* button = b.get();
    button->setTooltip(t.tip);
    button->onClick = [this, button, set = std::move(t.set)] {
      if (!reading_) set(button->getToggleState());
    };
    readers_.push_back([button, get = std::move(t.get)] { button->setToggleState(get(), juce::dontSendNotification); });
    addAndMakeVisible(*button);
    r.parts.push_back(std::move(b));
  }
}

void Form::slider(const Text& name, double low, double high, double step, double neutral, const Text& unit, std::function<double()> get,
                  std::function<void(double)> set, std::function<void()> done, const Text& tip) {
  auto& r = row(name);
  auto s = std::make_unique<juce::Slider>(juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight);
  auto* slider = s.get();
  slider->setTitle(name);
  slider->setTooltip(tip);
  slider->setTextBoxStyle(juce::Slider::TextBoxRight, false, 66, 22);
  slider->setRange(low, high, step);
  if (low > 0.0 && neutral == 1.0) slider->setSkewFactorFromMidPoint(1.0);
  slider->setDoubleClickReturnValue(true, neutral);
  slider->textFromValueFunction = [unit, step](double v) { return juce::String(v, step < 0.1 ? 2 : step < 1.0 ? 1 : 0) + unit; };
  slider->valueFromTextFunction = [](const juce::String& t) { return t.retainCharacters("-0123456789.").getDoubleValue(); };
  slider->onValueChange = [this, slider, set = std::move(set), done] {
    if (reading_) return;
    set(slider->getValue());
    if (done && !slider->isMouseButtonDown()) done();
  };
  if (done) slider->onDragEnd = done;
  readers_.push_back([slider, get = std::move(get)] {
    slider->setValue(get(), juce::dontSendNotification);
    slider->updateText();
  });
  addAndMakeVisible(*slider);
  r.parts.push_back(std::move(s));
}

void Form::colour(const Text& name, std::function<juce::Colour()> get, std::function<void(juce::Colour)> set) {
  auto& r = row(name);
  auto s = std::make_unique<Swatch>(std::move(get), std::move(set));
  s->setTitle(name);
  readers_.push_back([swatch = s.get()] { swatch->repaint(); });
  addAndMakeVisible(*s);
  r.parts.push_back(std::move(s));
}

void Form::addButton(Row& r, Button b) {
  auto t = std::make_unique<juce::TextButton>(b.name);
  t->setTooltip(b.tip);
  t->onClick = std::move(b.press);
  if (b.enabled) readers_.push_back([button = t.get(), enabled = std::move(b.enabled)] { button->setEnabled(enabled()); });
  if (b.on)
    readers_.push_back([button = t.get(), on = std::move(b.on)] {
      button->setColour(juce::TextButton::buttonOnColourId, mp::ui::chosenColour());
      button->setToggleState(on(), juce::dontSendNotification);
    });
  addAndMakeVisible(*t);
  r.parts.push_back(std::move(t));
}

void Form::buttons(std::vector<Button> all) {
  auto& r = row({});
  r.buttons = true;
  for (auto& b : all) addButton(r, std::move(b));
}

void Form::picture(const Text& name, std::function<juce::Image()> image, std::function<void()> press, const Text& tip) {
  auto& r = row(name);
  r.height = 72;
  auto t = std::make_unique<Thumbnail>(Thumb{name, std::move(image), {}, std::move(press)});
  t->setTooltip(tip);
  readers_.push_back([thumb = t.get()] { thumb->forget(); });
  addAndMakeVisible(*t);
  r.parts.push_back(std::move(t));
}

void Form::thumbs(std::vector<Thumb> all) {
  auto& r = row({});
  r.height = 68;
  r.thumbs = true;
  for (auto& one : all) {
    auto t = std::make_unique<Thumbnail>(std::move(one));
    readers_.push_back([thumb = t.get()] { thumb->repaint(); });
    addAndMakeVisible(*t);
    r.parts.push_back(std::move(t));
  }
}

void Form::add(std::unique_ptr<juce::Component> own, int height, std::function<void()> read) {
  auto& r = row({});
  r.height = height;
  if (read) readers_.push_back(std::move(read));
  addAndMakeVisible(*own);
  r.parts.push_back(std::move(own));
}

void Form::refresh() {
  const juce::ScopedValueSetter<bool> set(reading_, true);
  for (const auto& read : readers_) read();
}

int Form::lay(int width, bool place) {
  int column = 0;
  for (const auto& r : rows_)
    if (r.name != nullptr) column = std::max(column, mp::ui::roomFor(*r.name, 64));
  column = std::min(column, width * 2 / 5);
  int y = 4;
  const int left = kSide, wide = std::max(40, width - 2 * kSide);
  for (auto& r : rows_) {
    y += r.above;
    int height = r.height;
    if (r.wraps) height = mp::ui::linesHeight(static_cast<juce::Label&>(*r.parts[0]), wide);
    juce::Rectangle<int> area(left, y, wide, height);
    if (r.buttons || r.thumbs) {
      const int gap = 6, count = static_cast<int>(r.parts.size());
      if (count == 0) continue;
      int across = count;
      if (r.thumbs) {
        across = std::max(1, (wide + gap) / (height + gap));
      } else {
        // As many in a line as show their text whole, and in every line as
        // many as in the others.
        std::vector<int> widths;
        for (const auto& p : r.parts) widths.push_back(mp::ui::roomFor(static_cast<juce::TextButton&>(*p), 60, height) + 8);
        const auto fits = [&](int n) {
          for (int i = 0; i < count; i += n) {
            int used = -gap;
            for (int k = i; k < std::min(count, i + n); ++k) used += gap + widths[static_cast<size_t>(k)];
            if (used > wide) return false;
          }
          return true;
        };
        for (int lines = 1; across > 1 && !fits(across); ++lines) across = (count + lines) / (lines + 1);
      }
      for (int i = 0; place && i < count; ++i) {
        const int line = i / across, column = i % across;
        if (r.thumbs) {
          r.parts[static_cast<size_t>(i)]->setBounds(left + column * (height + gap), y + line * (height + gap), height, height);
          continue;
        }
        // Wide enough for its text, and the rest shared out.
        const int first = line * across, in = std::min(across, count - first);
        int used = -gap, x = left;
        std::vector<int> widths;
        for (int k = first; k < first + in; ++k) {
          widths.push_back(mp::ui::roomFor(static_cast<juce::TextButton&>(*r.parts[static_cast<size_t>(k)]), 60, height) + 8);
          used += gap + widths.back();
        }
        const int spare = count == 1 ? 0 : std::max(0, wide - used) / in;
        for (int k = 0; k < column; ++k) x += widths[static_cast<size_t>(k)] + spare + gap;
        r.parts[static_cast<size_t>(i)]->setBounds(x, y + line * (height + gap), std::min(wide, widths[static_cast<size_t>(column)] + spare), height);
      }
      const int lines = (count + across - 1) / across;
      y += lines * height + (lines - 1) * gap;
      continue;
    }
    if (place) {
      if (r.name != nullptr) r.name->setBounds(area.removeFromLeft(column).withHeight(std::min(26, height)));
      if (r.name != nullptr) area.removeFromLeft(8);
      const int count = static_cast<int>(r.parts.size());
      if (r.end) r.parts.back()->setBounds(area.removeFromRight(mp::ui::roomFor(static_cast<juce::TextButton&>(*r.parts.back()), 40, height) + 4).reduced(0, 1));
      if (r.end) r.parts.front()->setBounds(area.withTrimmedRight(6));
      for (int i = 0; !r.end && i < count; ++i) {
        const auto k = static_cast<size_t>(i);
        auto cell = juce::Rectangle<int>(area.getX() + i * (area.getWidth() + 10) / count, area.getY(), (area.getWidth() + 10) / count - 10, height);
        if (k < r.names.size()) {
          cell = juce::Rectangle<int>(left + i * (wide + 10) / count, y, (wide + 10) / count - 10, height);
          r.names[k]->setBounds(cell.removeFromLeft(std::min(cell.getWidth() / 2, mp::ui::roomFor(*r.names[k], 20) + 6)));
        }
        r.parts[k]->setBounds(cell);
      }
    }
    y += height;
  }
  return y + 12;
}

int Form::heightFor(int width) { return lay(width, false); }

void Form::resized() { lay(getWidth(), true); }

void Form::paint(juce::Graphics& g) {
  g.setColour(findColour(juce::Label::textColourId).withAlpha(0.15f));
  for (const auto& r : rows_)
    if (r.rule && !r.parts.empty()) g.fillRect(kSide, r.parts[0]->getY() - 9, getWidth() - 2 * kSide, 1);
}

void Form::focusFirst() {
  for (const auto& r : rows_)
    for (const auto& p : r.parts)
      if (auto* f = dynamic_cast<Field*>(p.get())) {
        if (f->isShowing()) f->grabKeyboardFocus();
        f->selectAll();
        return;
      }
}

juce::Component* Form::field(const Text& name) const {
  for (const auto& r : rows_)
    for (const auto& p : r.parts)
      if (p->getTitle() == name || p->getName() == name || (dynamic_cast<juce::Button*>(p.get()) != nullptr && static_cast<juce::Button&>(*p).getButtonText() == name))
        return p.get();
  return nullptr;
}

}  // namespace mp::editor
