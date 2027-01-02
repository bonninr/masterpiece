// Which organs a setting reaches, said in the same three labels in every
// window (D#1214): a tag over a tab, and beside a group of settings whose
// reach differs from the rest of its tab.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

#include "Styles.h"

#include <functional>
#include <memory>
#include <vector>

namespace mp::ui {

// OrganCopy: a setting every organ shares, of which the organ loaded keeps a
// copy of its own.
enum class SettingScope { AllOrgans, ThisOrgan, OrganCopy };

inline juce::String scopeName(SettingScope s) {
  switch (s) {
    case SettingScope::AllOrgans: return TRANS("All organs");
    case SettingScope::OrganCopy: return TRANS("This organ's copy");
    case SettingScope::ThisOrgan: break;
  }
  return TRANS("This organ");
}
inline juce::String scopeMeaning(SettingScope s) {
  switch (s) {
    case SettingScope::AllOrgans: return TRANS("The same on every organ");
    case SettingScope::OrganCopy: return TRANS("The organ loaded keeps its own copy of these settings");
    case SettingScope::ThisOrgan: break;
  }
  return TRANS("Saved for the organ loaded");
}

// The label itself. Its place is given by its left edge and its row.
class ScopeTag : public juce::Component, public juce::SettableTooltipClient {
public:
  explicit ScopeTag(SettingScope s) : scope_(s) {
    setTooltip(scopeMeaning(s));
    setTitle(scopeName(s));
  }
  SettingScope scope() const { return scope_; }
  void setScope(SettingScope s) {
    scope_ = s;
    setTooltip(scopeMeaning(s));
    setTitle(scopeName(s));
    repaint();
  }
  int width() const { return juce::GlyphArrangement::getStringWidthInt(font(), scopeName(scope_)) + 18; }
  // Takes its width from the left of `row`, and a gap after it.
  void place(juce::Rectangle<int>& row, int gap = 8) {
    setBounds(row.removeFromLeft(width()).withSizeKeepingCentre(width(), 20));
    row.removeFromLeft(gap);
  }
  void paint(juce::Graphics& g) override {
    const auto fill = scope_ == SettingScope::AllOrgans   ? juce::Colour(0xff2f5d8c)
                      : scope_ == SettingScope::ThisOrgan ? juce::Colour(0xff8a5a12)
                                                          : juce::Colour(0xff3c6e47);
    g.setColour(fill);
    g.fillRoundedRectangle(getLocalBounds().toFloat(), 5.0f);
    g.setColour(juce::Colours::white);
    g.setFont(font());
    g.drawText(scopeName(scope_), getLocalBounds(), juce::Justification::centred, false);
  }

private:
  static juce::Font font() { return juce::Font(juce::FontOptions(13.0f, juce::Font::bold)); }
  SettingScope scope_;
};

// A tab's contents under a bar with its tag, what the tag means, and the
// tab's Save buttons.
class ScopedTab : public juce::Component, private juce::Timer {
public:
  static constexpr int kBar = 30;
  // `meaning` in place of the tag's usual words, where the reach has more to it.
  ScopedTab(juce::Component& content, SettingScope s, const juce::String& meaning = {})
      : content_(content), tag_(s), ownMeaning_(meaning) {
    addAndMakeVisible(content_);
    addAndMakeVisible(tag_);
    addAndMakeVisible(meaning_);
    meaning_.setText(meaning.isNotEmpty() ? meaning : scopeMeaning(s), juce::dontSendNotification);
    meaning_.setColour(juce::Label::textColourId, juce::Colour(0xffb9c2d0));
    meaning_.setInterceptsMouseClicks(false, false);
    meaning_.setMinimumHorizontalScale(0.7f);
  }
  ~ScopedTab() override { stopTimer(); }
  SettingScope scope() const { return tag_.scope(); }

  // A button in the bar. `run` returns whether it went through, and the
  // button says so for a moment. `enabled`, asked now and then, greys it.
  juce::TextButton& addAction(const juce::String& name, const juce::String& tip, std::function<bool()> run,
                              std::function<bool()> enabled = {}, const juce::String& done = TRANS("Saved")) {
    auto a = std::make_unique<Action>();
    a->name = name;
    a->run = std::move(run);
    a->enabled = std::move(enabled);
    a->done = done;
    a->button.setButtonText(name);
    a->button.setTooltip(tip);
    auto* raw = a.get();
    a->button.onClick = [this, raw] {
      const bool ok = raw->run();
      raw->button.setButtonText(ok ? raw->done : TRANS("Could not save"));
      raw->until = juce::Time::getMillisecondCounter() + 2000;
      follow();
    };
    addAndMakeVisible(a->button);
    actions_.push_back(std::move(a));
    follow();
    startTimerHz(4);
    resized();
    return raw->button;
  }
  // Follows whether the organ loaded keeps a copy of its own.
  void followCopy(std::function<bool()> own) {
    own_ = std::move(own);
    follow();
    startTimerHz(4);
  }
  // The bar read again now, for tests and pictures.
  void follow() {
    if (own_) {
      const auto now = own_() ? SettingScope::OrganCopy : SettingScope::AllOrgans;
      if (now != tag_.scope()) {
        tag_.setScope(now);
        if (ownMeaning_.isEmpty()) meaning_.setText(scopeMeaning(now), juce::dontSendNotification);
        resized();
      }
    }
    for (auto& a : actions_) {
      if (a->enabled) a->button.setEnabled(a->enabled());
      if (a->until != 0 && juce::Time::getMillisecondCounter() >= a->until) {
        a->until = 0;
        a->button.setButtonText(a->name);
      }
    }
  }
  void resized() override {
    auto r = getLocalBounds();
    auto bar = r.removeFromTop(kBar).withTrimmedLeft(12).withTrimmedTop(6).withTrimmedRight(12);
    int wanted = 0;
    for (auto& a : actions_) wanted += widthOf(*a) + 6;
    // A narrow window: the buttons in a row of their own.
    auto buttons = !actions_.empty() && bar.getWidth() < tag_.width() + 8 + wanted
                       ? r.removeFromTop(kBar).withTrimmedLeft(12).withTrimmedTop(4).withTrimmedRight(12)
                       : bar.removeFromRight(wanted);
    const int room = buttons.getWidth();
    for (auto& a : actions_) {
      buttons.removeFromLeft(6);
      a->button.setBounds(buttons.removeFromLeft(wanted > room ? widthOf(*a) * room / wanted : widthOf(*a)));
    }
    tag_.place(bar);
    meaning_.setBounds(bar);
    content_.setBounds(r);
  }

private:
  struct Action {
    juce::TextButton button;
    juce::String name, done;
    std::function<bool()> run, enabled;
    juce::uint32 until = 0;
  };
  static int widthOf(Action& a) {
    const juce::Font font(juce::FontOptions(14.4f));
    return juce::jmax(juce::GlyphArrangement::getStringWidthInt(font, a.name),
                      juce::GlyphArrangement::getStringWidthInt(font, a.done)) + 24;
  }
  void timerCallback() override {
    if (isShowing()) follow();
  }
  juce::Component& content_;
  ScopeTag tag_;
  juce::Label meaning_;
  juce::String ownMeaning_;
  std::function<bool()> own_;
  std::vector<std::unique_ptr<Action>> actions_;
};

}  // namespace mp::ui
