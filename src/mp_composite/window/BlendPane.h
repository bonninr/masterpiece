// The Blend tab: one instrument out of several organs. What their ranks sound
// like is measured from a few samples of each, and set side by side; then
// releases, levels and brightness are brought together, and perspectives made.
#pragma once

#include "../blend/Measure.h"
#include "Panes.h"

namespace composite {

// Every element of the sound of one thing: a pipe's row of the definition,
// as faders. `get` gives none when the thing is gone.
class SoundPanel : public juce::Component {
 public:
  using Get = std::function<const Sound*(const Composite&)>;
  SoundPanel(Workshop& w, const juce::String& title, Get get, const juce::String& key);
  void resized() override { form_.setBounds(getLocalBounds()); }
  static void open(juce::Component& beside, Workshop& w, const juce::String& title, Get get, const juce::String& key);

 private:
  void fill();
  Workshop& shop_;
  juce::String title_, key_;
  Get get_;
  Form form_;
};

// The button that opens it, telling how many elements are set. Dragged onto
// another one, or onto a stop, it gives its elements away.
class SoundButton : public juce::TextButton, public juce::DragAndDropTarget {
 public:
  static constexpr const char* kDrag = "composite-sound";
  // `rank`: the stop and the place in it, for the button of a rank.
  SoundButton(Workshop& w, const juce::String& title, SoundPanel::Get get, const juce::String& key, std::pair<int, int> rank);
  Sound sound() const;
  void mouseDrag(const juce::MouseEvent& e) override;
  void paintOverChildren(juce::Graphics& g) override;
  bool isInterestedInDragSource(const SourceDetails& d) override;
  void itemDragEnter(const SourceDetails&) override { setOver(true); }
  void itemDragExit(const SourceDetails&) override { setOver(false); }
  void itemDropped(const SourceDetails& d) override;
  const juce::String title;
  const std::pair<int, int> rank;

 private:
  void setOver(bool on) {
    over_ = on;
    repaint();
  }
  Workshop& shop_;
  SoundPanel::Get get_;
  bool over_ = false;
};
std::unique_ptr<juce::Component> soundButton(Workshop& w, const juce::String& title, SoundPanel::Get get, const juce::String& key, std::pair<int, int> rank = {0, 0});
// What dropping `from` on some stops can do, as a menu.
void dropSoundOnStops(Workshop& w, const SoundButton& from, std::vector<int> stops);

class BlendPane : public juce::Component, private juce::ChangeListener {
 public:
  explicit BlendPane(Workshop& w);
  ~BlendPane() override;
  void resized() override { form_.setBounds(getLocalBounds()); }

 private:
  void changeListenerCallback(juce::ChangeBroadcaster*) override;
  void rebuild();
  void fill();
  void told(const juce::String& what, const Evened& e);
  Workshop& shop_;
  Form form_;
  juce::String shown_;
  double seconds_ = 2.0;
  bool shortest_ = true;  // to the shortest organ's, rather than seconds_
  int like_ = 0;          // the organ the others follow; 0 for the first
  juce::String name_{"Room"};
  int from_ = 0;
  double roomDb_ = -6.0, roomTreble_ = -4.0;
};

}  // namespace composite
