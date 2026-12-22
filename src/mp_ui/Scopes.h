// Which organs a setting reaches, said in the same three labels in every
// window (D#1214): a tag over a tab, and beside a group of settings whose
// reach differs from the rest of its tab.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

#include "Styles.h"

namespace mp::ui {

enum class SettingScope { AllOrgans, ThisOrgan, NewOrgans };

inline juce::String scopeName(SettingScope s) {
  switch (s) {
    case SettingScope::AllOrgans: return TRANS("All organs");
    case SettingScope::NewOrgans: return TRANS("New organs");
    case SettingScope::ThisOrgan: break;
  }
  return TRANS("This organ");
}
inline juce::String scopeMeaning(SettingScope s) {
  switch (s) {
    case SettingScope::AllOrgans: return TRANS("The same on every organ");
    case SettingScope::NewOrgans: return TRANS("The starting point for an organ with no settings of its own");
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

// A tab's contents under a bar with its tag and what the tag means.
class ScopedTab : public juce::Component {
public:
  static constexpr int kBar = 30;
  // `meaning` in place of the tag's usual words, where the reach has more to it.
  ScopedTab(juce::Component& content, SettingScope s, const juce::String& meaning = {}) : content_(content), tag_(s) {
    addAndMakeVisible(content_);
    addAndMakeVisible(tag_);
    addAndMakeVisible(meaning_);
    meaning_.setText(meaning.isNotEmpty() ? meaning : scopeMeaning(s), juce::dontSendNotification);
    meaning_.setColour(juce::Label::textColourId, juce::Colour(0xffb9c2d0));
    meaning_.setInterceptsMouseClicks(false, false);
  }
  SettingScope scope() const { return tag_.scope(); }
  void resized() override {
    auto r = getLocalBounds();
    auto bar = r.removeFromTop(kBar).withTrimmedLeft(12).withTrimmedTop(6);
    tag_.place(bar);
    meaning_.setBounds(bar);
    content_.setBounds(r);
  }

private:
  juce::Component& content_;
  ScopeTag tag_;
  juce::Label meaning_;
};

}  // namespace mp::ui
