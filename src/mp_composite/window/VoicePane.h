// The Voice tab: one stop of the composite in the player, played from here or
// from the keyboards, with the level and tuning of each of its pipes under
// the mouse.
#pragma once

#include "../console/RenderedArt.h"
#include "Look.h"
#include "Player.h"

#include <map>
#include <tuple>

namespace composite {

class VoicePane : public juce::Component, private juce::ChangeListener, private juce::Timer {
 public:
  VoicePane(Workshop& w, Player& player);
  ~VoicePane() override;
  void resized() override;
  void paint(juce::Graphics& g) override;
  bool keyPressed(const juce::KeyPress& k) override;
  void visibilityChanged() override;
  // Loads the stop and shows it.
  void listen(int stop);

 private:
  class Bars;
  void changeListenerCallback(juce::ChangeBroadcaster*) override;
  void timerCallback() override;
  void refresh();
  void choose(int key);
  void press(int key);  // -1 lets go
  const Stop* stop() const;
  bool loaded() const;
  // The pipes of a rank that `key` plays, by the rank's own notes.
  static std::vector<int> notesOf(const RankUse& u, int key);
  PipeTrim trimAt(int key) const;
  // What a graph and its slider show: the level, the tuning, or an element.
  struct Quantity {
    juce::String name, unit;
    double lowest, highest, step;
    int element;  // -2 the level, -1 the tuning
    double of(const PipeTrim& t) const;
    void put(PipeTrim& t, double v) const;
  };
  static const std::vector<Quantity>& quantities();
  const Quantity& shownIn(int graph) const { return quantities()[static_cast<size_t>(graph_[graph])]; }
  void setGraph(int graph, int quantity);
  void set(int key, double value, int graph);
  void push();

  Workshop& shop_;
  Player& player_;
  int stop_ = 0, key_ = 60, down_ = -1;
  int part_ = -1;  // -1 for every rank of the stop
  juce::uint32 seen_ = 0;
  juce::String shown_;
  juce::TextButton listen_{"Load and play"}, reset_{"Reset its pipes"};
  juce::ToggleButton recorded_{"As recorded"}, hold_{"Hold the key"}, sounds_{"Sound while drawing"};
  juce::ComboBox parts_, which_[2];
  int graph_[2] = {0, 1};
  juce::TextButton whole_{"Whole rank..."};
  juce::Slider level_, tuning_;
  juce::Label about_;
  juce::ToggleButton names_{"Note names"};
  // The two graphs over the keyboard or the pedalboard: one strip, which
  // slides when its keys are wider than the pane.
  juce::Viewport view_;
  juce::Component strip_;
  std::unique_ptr<Bars> levels_, tunings_, keys_;
  bool pedal_ = false;
  RenderedArt art_;
  std::map<std::tuple<bool, bool, int, int, int, bool>, juce::Image> keyArt_;
  const juce::Image& keyArt(int note, bool sharp, int w, int h, bool down);
  void layStrip();
  void show(int key);  // slides the strip until the key is in view
};

}  // namespace composite
