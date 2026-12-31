// The layer over the console in edit mode: marks things with the mouse,
// moves them, sizes them, and draws what is marked.
#pragma once

#include "EditSession.h"

#include "../mp_ui/Console.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <vector>

namespace mp::editor {

class EditLayer final : public juce::Component, public juce::TooltipClient {
public:
  // What lies over the console asks of the editor.
  class Host {
  public:
    virtual ~Host() = default;
    virtual EditSession* session() = 0;
    // Runs `f` on the session and shows what it made of the console.
    virtual void edit(const std::function<void(EditSession&)>& f) = 0;
    virtual void marksChanged() = 0;
    // The menu of what is marked, or of the page.
    virtual void menu(juce::Point<int> onScreen, juce::Point<int> onPage) = 0;
    // The thing was clicked twice: its name or its text is to be typed.
    virtual void open(Thing thing) = 0;
    virtual bool key(const juce::KeyPress& key) = 0;
    virtual juce::String nameOf(Thing thing) const = 0;
  };
  EditLayer(Host& host, mp::ui::ConsoleView& console);

  // What stands on the page on show, read again after a change.
  void refresh();
  const std::vector<Thing>& marked() const { return marked_; }
  void mark(std::vector<Thing> things);
  bool isMarked(Thing thing) const;
  void markAll();
  // The part of it that is touched: of a knob its face, with its stem and its
  // shadow left out.
  juce::Rectangle<int> boundsOf(Thing thing) const;
  // The place of the whole picture when that part is to be `touch`.
  juce::Rectangle<int> wholeFor(Thing thing, juce::Rectangle<int> touch) const;
  // The pictures that lie behind the others.
  std::vector<Id> backdrops() const;
  // The knobs work: the mouse goes through to the console.
  void setPlaying(bool playing);
  bool isPlaying() const { return playing_; }
  // The foremost thing there; a backdrop only when `backdrops`.
  std::optional<Thing> at(juce::Point<int> onPage, bool backdrops) const;
  // By the arrow keys, in pixels of the page.
  void nudge(juce::Point<int> by);
  // Where something new is well placed: the middle of what the page shows.
  juce::Point<int> middle() const;

  void paint(juce::Graphics& g) override;
  void mouseMove(const juce::MouseEvent& e) override;
  void mouseExit(const juce::MouseEvent& e) override;
  void mouseDown(const juce::MouseEvent& e) override;
  void mouseDrag(const juce::MouseEvent& e) override;
  void mouseUp(const juce::MouseEvent& e) override;
  void mouseDoubleClick(const juce::MouseEvent& e) override;
  bool keyPressed(const juce::KeyPress& key) override { return host_.key(key); }
  juce::String getTooltip() override;

private:
  using Drawn = mp::ui::ConsoleView::Drawn;
  struct Placed {
    Thing thing;
    juce::Rectangle<int> bounds, whole;
    bool background = false;
    Id with = 0;                // the picture a text goes with
    std::vector<Drawn> drawn;   // what the console draws of it
  };
  enum class Doing { Nothing, Pressing, Moving, Sizing, Marking };

  const Placed* find(Thing thing) const;
  juce::Point<int> onPage(juce::Point<float> here) const;
  juce::Rectangle<float> onLayer(juce::Rectangle<int> page) const;
  float scale() const;
  // The eight handles round the only thing marked, from the top left
  // clockwise; none for what has no size of its own.
  std::vector<juce::Rectangle<float>> handles() const;
  int handleAt(juce::Point<float> here) const;
  juce::Rectangle<int> sized(juce::Point<int> by, bool free) const;
  // Lines up the things in hand with those round them.
  juce::Point<int> snapped(juce::Point<int> by);
  void setHover(std::optional<Thing> thing);

  Host& host_;
  mp::ui::ConsoleView& console_;
  std::vector<Placed> placed_;
  std::vector<Thing> marked_;
  std::optional<Thing> hover_;
  Doing doing_ = Doing::Nothing;
  juce::Point<int> start_, by_;
  juce::Rectangle<int> hold_, area_;   // the things in hand; the marking box
  std::vector<Drawn> held_;
  std::vector<Thing> before_;
  std::vector<juce::Line<int>> guides_;
  int handle_ = -1;
  bool playing_ = false;
};

}  // namespace mp::editor
