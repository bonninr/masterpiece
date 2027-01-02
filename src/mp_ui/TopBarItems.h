#pragma once

#include "PlayerBar.h"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace mp::ui {

// The top bar's controls after its menus, in the player's order (View >
// Arrange top bar). As the program comes: the volume, Set, the frame between
// its steps, the tuning, Save state and Panic. More can join them.
struct TopBarItem {
  std::string key;
  int width = 0;  // in pixels; 0 takes the control's usual width
};

// Every control the bar can hold, those of the standard bar first.
const std::vector<std::string>& topBarCatalogue();
std::vector<std::string> standardTopBar();
// "space" may stand in the bar more than once; the others once.
inline constexpr const char* kTopBarSpace = "space";
juce::String topBarItemName(const std::string& key);
int topBarItemWidth(const std::string& key, bool mobile);

// The setting's text: the keys with commas between them, empty for the
// standard bar and "none" for a bar with no control. Reading drops a key it
// does not know and a second copy.
std::string writeTopBar(const std::vector<std::string>& keys);
std::vector<std::string> readTopBar(const std::string& text);

// `key` put before place `to` of `keys`, taken from place `from` first when
// it was in the bar already (-1: it was not).
std::vector<std::string> placeInTopBar(std::vector<std::string> keys, const std::string& key, int from, int to);
// The place a control let go at `at` goes to, among controls at `places`: by
// the middles of those in the row under the pointer.
int topBarPlaceAt(const std::vector<juce::Rectangle<int>>& places, juce::Point<int> at);

// The MIDI lights: the left one lit for a moment on each message in, the right
// one on each message out.
class MidiLight : public juce::Component, public juce::SettableTooltipClient, private juce::Timer {
public:
  explicit MidiLight(MasterpieceProcessor& p);
  void paint(juce::Graphics& g) override;
  bool lit() const { return in_.lit > 0; }
  bool outLit() const { return out_.lit > 0; }
  void look();  // one look at the counts, as the timer takes

private:
  void timerCallback() override { look(); }
  MasterpieceProcessor& proc_;
  struct Lamp {
    uint32_t seen = 0;
    int lit = 0;
    bool look(uint32_t now) {  // whether it went on or off
      const bool was = lit > 0;
      if (now != seen) lit = 4;  // long enough to see one short message
      else if (lit > 0) --lit;
      seen = now;
      return was != (lit > 0);
    }
  };
  Lamp in_, out_;
};

// The controls beyond the standard bar's: made when the bar first holds
// them, kept up to date by refresh().
class TopBarExtras {
public:
  TopBarExtras(MasterpieceProcessor& p, juce::Component& owner) : proc_(p), owner_(owner) {}
  std::function<void(const juce::String&)> onStatus;
  std::function<void()> onLocked;  // the padlock was closed
  std::function<void()> onFullScreenPressed;
  std::function<void()> onMinimise;
  std::function<void()> onMetronomeWindow;
  std::function<void()> onStatistics;
  // Makes what `keys` asks for and hides the rest.
  void show(const std::vector<std::string>& keys);
  juce::Component* find(const std::string& key) const;
  // The width a control needs in the language in force.
  int width(const std::string& key, bool mobile) const;
  void refresh(bool fullScreen);

private:
  std::unique_ptr<juce::Component> make(const std::string& key);
  MasterpieceProcessor& proc_;
  juce::Component& owner_;
  std::map<std::string, std::unique_ptr<juce::Component>> parts_;
};

// Over the top bar while it is arranged: each control outlined, to be
// dragged to its place or off the bar, and under the bar the controls it
// does not hold, to be dragged in.
class TopBarEditor : public juce::Component {
public:
  TopBarEditor();
  std::function<void(const std::vector<std::string>&)> onChange;
  std::function<void()> onDone;

  // The bar as it is laid out now, and the controls this window can offer.
  void setBar(std::vector<std::string> keys, std::vector<juce::Rectangle<int>> places, int barHeight,
              std::vector<std::string> offered);
  // The height it needs at `width`: the bar and the rows of controls.
  int heightFor(int width) const;

  void paint(juce::Graphics& g) override;
  void resized() override;
  void mouseDown(const juce::MouseEvent& e) override;
  void mouseDrag(const juce::MouseEvent& e) override;
  void mouseUp(const juce::MouseEvent& e) override;

  // The same as the mouse does, in this component's pixels; for a test too.
  void grab(juce::Point<int> at);
  void drag(juce::Point<int> at);
  void drop(juce::Point<int> at);
  juce::Rectangle<int> chipBounds(const std::string& key) const;
  juce::TextButton& standardButton() { return standard_; }
  juce::TextButton& doneButton() { return done_; }

private:
  struct Chip {
    std::string key;
    juce::Rectangle<int> at;
  };
  std::vector<Chip> chipsFor(int width) const;
  std::vector<std::string> keys_, offered_;
  std::vector<juce::Rectangle<int>> places_;
  int barHeight_ = 0;
  std::string held_;  // the control under the finger; empty for none
  int from_ = -1;     // its place in the bar, -1 from below
  bool moved_ = false;
  juce::Point<int> pressed_, pointer_;
  juce::TextButton standard_, done_;
};

} // namespace mp::ui
