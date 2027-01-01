// A column of named fields. Each reads its value again after a change, so the
// form follows the console, the undo and the other fields.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace mp::editor {

class Form final : public juce::Component {
public:
  using Text = juce::String;
  struct Number {
    Text name;
    int low = 0, high = 0;
    std::function<std::optional<int>()> get;
    std::function<void(int)> set;
    Text tip;
    // Written in another way than in digits, a note by its name; both or none.
    std::function<Text(int)> say;
    std::function<std::optional<int>(const Text&)> read;
  };
  struct Toggle {
    Text name;
    std::function<bool()> get;
    std::function<void(bool)> set;
    Text tip;
  };
  struct Button {
    Text name;
    std::function<void()> press;
    std::function<bool()> enabled;  // unset: always
    Text tip;
    std::function<bool()> on = {};  // lit while it is
  };
  using Choices = std::vector<std::pair<int, Text>>;  // numbers from 1; 0 is a heading
  // A small picture to press.
  struct Thumb {
    Text name;
    std::function<juce::Image()> image;  // asked for once it is seen
    std::function<bool()> chosen;
    std::function<void()> press;
  };

  void clear();
  // What is marked, in large letters, and what kind of thing it is.
  void title(std::function<Text()> name, const Text& kind);
  void heading(const Text& text);
  void note(const Text& text);
  // The name of what the fields below are about, and a button at its end.
  void named(std::function<Text()> name, std::function<void()> press, const Text& button);
  void text(const Text& name, std::function<Text()> get, std::function<void(const Text&)> set, int lines = 1);
  // Up to two in a row.
  void numbers(std::vector<Number> row);
  // One, with a button at its end.
  void number(Number n, Button b);
  void choice(const Text& name, std::function<Choices()> list, std::function<int()> get, std::function<void(int)> set, const Text& tip = {});
  void toggles(const Text& name, std::vector<Toggle> row);
  // `done`: once the slider is let go, or its number typed.
  void slider(const Text& name, double low, double high, double step, double neutral, const Text& unit, std::function<double()> get,
              std::function<void(double)> set, std::function<void()> done = {}, const Text& tip = {});
  void colour(const Text& name, std::function<juce::Colour()> get, std::function<void(juce::Colour)> set);
  void buttons(std::vector<Button> row);
  // The picture there is now; a press is to choose another.
  void picture(const Text& name, std::function<juce::Image()> image, std::function<void()> press, const Text& tip = {});
  // Side by side, in as many lines as they take.
  void thumbs(std::vector<Thumb> all);
  // A component of the caller's, over the whole width; `read` after a change.
  void add(std::unique_ptr<juce::Component> own, int height, std::function<void()> read = {});

  void refresh();
  int heightFor(int width);
  void resized() override;
  void paint(juce::Graphics& g) override;
  // The first field to type in, all of it marked.
  void focusFirst();
  // By the name of its row, for the tests.
  juce::Component* field(const Text& name) const;

private:
  struct Row {
    std::unique_ptr<juce::Label> name;
    std::vector<std::unique_ptr<juce::Component>> parts;
    std::vector<std::unique_ptr<juce::Label>> names;  // of the parts
    int height = 26, above = 6;
    bool rule = false, wraps = false, buttons = false, thumbs = false, end = false;
  };
  Row& row(const Text& name);
  void addNumber(Row& r, Number n);
  void addButton(Row& r, Button b);
  juce::Label& label(std::unique_ptr<juce::Label>& at, const Text& text, float size, float alpha);
  int lay(int width, bool place);

  std::vector<Row> rows_;
  std::vector<std::function<void()>> readers_;
  bool reading_ = false;
};

}  // namespace mp::editor
