// The three columns of the Composite window and the lists behind its tabs.
#pragma once

#include "../blend/Tuning.h"
#include "Look.h"
#include "Workshop.h"

namespace composite {

// The open organs as a tree: organ, division, stop, rank.
class SourcesPane : public juce::Component, private juce::ChangeListener {
 public:
  explicit SourcesPane(Workshop& w);
  ~SourcesPane() override;
  void resized() override;
  void paint(juce::Graphics& g) override;
  std::vector<Pick> picked() const;
  // All the filters leave, as picks: whole stops, and ranks no stop draws.
  std::vector<Pick> shown() const;
  std::function<void(const Pick&)> onAudition;
  std::function<void()> onAddOrgan;
  static constexpr const char* kDrag = "sources";

 private:
  class Node;
  void changeListenerCallback(juce::ChangeBroadcaster*) override;
  void rebuild();
  void fillChoices();
  Filter filter() const;
  void filtered();
  Workshop& shop_;
  juce::TextEditor search_;
  juce::ComboBox organ_, keys_, family_, footage_, position_;
  juce::TextButton more_{"More"}, noFilter_{"Clear"}, addShown_{"Add all"};
  bool recordedTremulant_ = false, enclosed_ = false, unused_ = false;
  std::vector<int> organIds_;
  std::vector<Found> found_;
  juce::String choices_;
  juce::TreeView tree_;
  std::unique_ptr<Node> root_;
  juce::TextButton addOrgan_{"Add organ..."}, add_{"Add to composite"}, hear_{"Listen"};
  juce::Label empty_;
  juce::String shown_;
};

// The divisions side by side, their stops as rows.
class StopsPane : public juce::Component, private juce::ChangeListener {
 public:
  StopsPane(Workshop& w, SourcesPane& sources);
  std::function<void(int stop)> onVoice;
  ~StopsPane() override;
  void resized() override;
  void paint(juce::Graphics& g) override;
  static constexpr const char* kDrag = "stops";

 private:
  class Column;
  void changeListenerCallback(juce::ChangeBroadcaster*) override;
  void rebuild();
  void place();
  Workshop& shop_;
  SourcesPane& sources_;
  juce::Viewport view_;
  juce::Component inside_;
  std::vector<std::unique_ptr<Column>> columns_;
  juce::TextButton addManual_{"+"};
};

// Rows of named controls, taller than the window when need be: the
// properties, and the tabs that are lists of settings.
class Form : public juce::Component {
 public:
  void clear();
  void heading(const juce::String& text);
  void note(const juce::String& text, int lines = 1);
  juce::Component& row(const juce::String& name, std::unique_ptr<juce::Component> control, int height = 26);
  juce::Component& wide(std::unique_ptr<juce::Component> control, int height = 26);
  // Several controls sharing one line in equal parts.
  void line(std::vector<std::unique_ptr<juce::Component>> controls, int height = 26);
  void text(const juce::String& name, const juce::String& value, std::function<void(const juce::String&)> set);
  void fader(const juce::String& name, double value, double from, double to, double step, const juce::String& unit,
             std::function<void(double)> set);
  void choice(const juce::String& name, const juce::StringArray& items, int chosen, std::function<void(int)> set);
  void tick(const juce::String& text, bool on, std::function<void(bool)> set, const juce::String& tip = {});
  void resized() override;
  void paint(juce::Graphics& g) override;

 private:
  struct Row {
    juce::String name;
    bool heading = false, note = false;
    int height = 26;
    std::vector<std::unique_ptr<juce::Component>> controls;
  };
  void add(Row row);
  class Inside : public juce::Component {
   public:
    explicit Inside(Form& f) : form(f) {}
    void paint(juce::Graphics& g) override;
    Form& form;
  } inside_{*this};
  juce::Viewport view_;
  bool viewed_ = false;
  std::vector<Row> rows_;
};

// What is selected, and all that can be set of it.
class PropertiesPane : public juce::Component, private juce::ChangeListener {
 public:
  PropertiesPane(Workshop& w, SourcesPane& sources);
  std::function<void(int stop)> onVoice;
  std::function<void()> onFolder;  // asks for a folder with organs
  ~PropertiesPane() override;
  void resized() override;
  void paint(juce::Graphics& g) override;

 private:
  void changeListenerCallback(juce::ChangeBroadcaster*) override;
  void rebuild();
  void showStops();
  void showDivision();
  void showSource();
  void showComposite();
  juce::String signature() const;
  Workshop& shop_;
  SourcesPane& sources_;
  Form form_;
  juce::String title_, shown_;
};

// From each keyboard to each division, at 16, 8 and 4.
class CouplersPane : public juce::Component, private juce::ChangeListener {
 public:
  explicit CouplersPane(Workshop& w);
  ~CouplersPane() override;
  void resized() override;
  void paint(juce::Graphics& g) override;

 private:
  void changeListenerCallback(juce::ChangeBroadcaster*) override;
  void rebuild();
  Workshop& shop_;
  struct Tick {
    int id;
    int row, column, part;
    std::unique_ptr<juce::ToggleButton> button;
  };
  std::vector<Tick> ticks_;
  std::vector<std::unique_ptr<juce::TextButton>> groups_;
  juce::Component inside_;
  juce::Viewport view_;
  juce::String shown_;
  juce::Rectangle<int> grid_;
};

class SwellPane : public juce::Component, private juce::ChangeListener {
 public:
  explicit SwellPane(Workshop& w);
  ~SwellPane() override;
  void resized() override { form_.setBounds(getLocalBounds()); }

 private:
  void changeListenerCallback(juce::ChangeBroadcaster*) override;
  void rebuild();
  Workshop& shop_;
  Form form_;
  juce::String shown_;
};

class PistonsPane : public juce::Component, private juce::ChangeListener {
 public:
  explicit PistonsPane(Workshop& w);
  ~PistonsPane() override;
  void resized() override { form_.setBounds(getLocalBounds()); }

 private:
  void changeListenerCallback(juce::ChangeBroadcaster*) override;
  void rebuild();
  Workshop& shop_;
  Form form_;
  juce::String shown_;
};

// What the organs share: one pitch and temperament, the levels beside each
// other, one kind of control and one way of writing names.
class CommonPane : public juce::Component, private juce::ChangeListener {
 public:
  explicit CommonPane(Workshop& w);
  ~CommonPane() override;
  void resized() override { form_.setBounds(getLocalBounds()); }

 private:
  void changeListenerCallback(juce::ChangeBroadcaster*) override;
  void rebuild();
  void fill();
  void openTemperament();
  const OwnTuning& ownOf(int source);
  Workshop& shop_;
  Form form_;
  juce::String shown_;
  std::map<const SourceOrgan*, OwnTuning> own_;
  std::unique_ptr<juce::FileChooser> chooser_;
};

// The microphone positions: which play, how loud, and which go together to
// one slider and one output.
class SoundPane : public juce::Component, private juce::ChangeListener {
 public:
  explicit SoundPane(Workshop& w);
  ~SoundPane() override;
  void resized() override { form_.setBounds(getLocalBounds()); }

 private:
  void changeListenerCallback(juce::ChangeBroadcaster*) override;
  void rebuild();
  void fill();
  Workshop& shop_;
  Form form_;
  juce::String shown_;
  std::unique_ptr<juce::FileChooser> chooser_;
};

// The page as the player will show it. A stop dragged to another place keeps it.
class ConsolePane : public juce::Component, private juce::ChangeListener {
 public:
  explicit ConsolePane(Workshop& w);
  ~ConsolePane() override;
  void resized() override;
  void paint(juce::Graphics& g) override;

 private:
  class Page : public juce::Component, public juce::SettableTooltipClient {
   public:
    explicit Page(Workshop& w) : shop(w) {}
    void paint(juce::Graphics& g) override;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override;
    void mouseMove(const juce::MouseEvent& e) override;
    const Control* at(juce::Point<float> p) const;
    float scale() const;
    Workshop& shop;
    int dragged = 0;
    juce::Point<int> grip, now;
  };
  void changeListenerCallback(juce::ChangeBroadcaster*) override;
  void place();
  Workshop& shop_;
  juce::ToggleButton lit_{"Stops drawn"}, whole_{"Fit the window"};
  juce::TextButton flow_{"Reset moved stops"};
  juce::Viewport view_;
  Page page_{shop_};
};

}  // namespace composite
