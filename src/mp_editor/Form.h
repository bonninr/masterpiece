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
  };
  using Choices = std::vector<std::pair<int, Text>>;  // numbers from 1

  void clear();
  // What is marked, in large letters, and what kind of thing it is.
  void title(std::function<Text()> name, const Text& kind);
  void heading(const Text& text);
  void note(const Text& text);
  void text(const Text& name, std::function<Text()> get, std::function<void(const Text&)> set, int lines = 1);
  // Up to two in a row.
  void numbers(std::vector<Number> row);
  void choice(const Text& name, std::function<Choices()> list, std::function<int()> get, std::function<void(int)> set, const Text& tip = {});
  void toggles(const Text& name, std::vector<Toggle> row);
  // `done`: once the slider is let go, or its number typed.
  void slider(const Text& name, double low, double high, double step, double neutral, const Text& unit, std::function<double()> get,
              std::function<void(double)> set, std::function<void()> done = {}, const Text& tip = {});
  void colour(const Text& name, std::function<juce::Colour()> get, std::function<void(juce::Colour)> set);
  void buttons(std::vector<Button> row);
  // A component of the caller's, over the whole width.
  void add(std::unique_ptr<juce::Component> own, int height);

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
    bool rule = false, wraps = false, buttons = false;
  };
  Row& row(const Text& name);
  juce::Label& label(std::unique_ptr<juce::Label>& at, const Text& text, float size, float alpha);
  int lay(int width, bool place);

  std::vector<Row> rows_;
  std::vector<std::function<void()>> readers_;
  bool reading_ = false;
};

}  // namespace mp::editor
