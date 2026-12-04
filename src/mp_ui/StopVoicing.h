// A stop's voicing from its right-click menu (#1391): its level, treble and
// bass, on every rank the stop sounds, without opening Organ settings. The
// values are the Voicing tab's own, saved with the organ the same way.
#pragma once

#include "../mp_audio/MasterpieceProcessor.h"
#include "../mp_audio/VoicingSelection.h"

#include <juce_gui_basics/juce_gui_basics.h>

namespace mp::ui {

class StopVoicing final : public juce::Component {
public:
  StopVoicing(MasterpieceProcessor& proc, std::vector<Id> ranks, const juce::String& name)
      : proc_(proc), ranks_(std::move(ranks)) {
    addAndMakeVisible(title_);
    title_.setText(name, juce::dontSendNotification);
    title_.setFont(juce::FontOptions(15.0f, juce::Font::bold));
    title_.setJustificationType(juce::Justification::centred);
    const PipeVoicing now = ranks_.empty() ? PipeVoicing{} : proc_.voicing().live().rank(ranks_.front());
    setUp(level_, levelName_, TRANS("Volume"), juce::Slider::LinearHorizontal, now.gainDb, kVoicingLevel,
          VoicingField::Level);
    setUp(treble_, trebleName_, TRANS("Treble"), juce::Slider::RotaryHorizontalVerticalDrag, now.brightnessDb,
          kVoicingBrightness, VoicingField::Brightness);
    setUp(bass_, bassName_, TRANS("Bass"), juce::Slider::RotaryHorizontalVerticalDrag, now.bassDb, kVoicingBass,
          VoicingField::Bass);
    setSize(300, 190);
  }

  // The window for the stop on this switch, at the area clicked; nothing for
  // a switch that sounds no rank.
  static void show(MasterpieceProcessor& proc, Id switchId, const juce::String& name, juce::Rectangle<int> area) {
    auto ranks = ranksOfSwitch(proc.organModel(), switchId);
    if (ranks.empty()) return;
    juce::CallOutBox::launchAsynchronously(std::make_unique<StopVoicing>(proc, std::move(ranks), name), area,
                                           nullptr);
  }

  juce::Slider& level() { return level_; }
  juce::Slider& treble() { return treble_; }
  juce::Slider& bass() { return bass_; }

  void resized() override {
    auto r = getLocalBounds().reduced(10);
    title_.setBounds(r.removeFromTop(22));
    auto row = r.removeFromTop(30);
    levelName_.setBounds(row.removeFromLeft(70));
    level_.setBounds(row);
    r.removeFromTop(6);
    auto knobs = r;
    auto left = knobs.removeFromLeft(knobs.getWidth() / 2);
    trebleName_.setBounds(left.removeFromBottom(18));
    treble_.setBounds(left);
    bassName_.setBounds(knobs.removeFromBottom(18));
    bass_.setBounds(knobs);
  }

private:
  void setUp(juce::Slider& s, juce::Label& name, const juce::String& text, juce::Slider::SliderStyle style,
             float value, unsigned which, VoicingField field) {
    addAndMakeVisible(name);
    name.setText(text, juce::dontSendNotification);
    name.setJustificationType(juce::Justification::centred);
    addAndMakeVisible(s);
    s.setSliderStyle(style);
    s.setTextBoxStyle(juce::Slider::TextBoxRight, false, 64, 20);
    const double range = voicingRange(field);
    s.setRange(-range, range, 0.1);
    s.setTextValueSuffix(" dB");
    s.setDoubleClickReturnValue(true, 0.0);
    s.setValue(value, juce::dontSendNotification);
    s.onValueChange = [this, &s, which, field] {
      PipeVoicing v;
      setVoicingValue(v, field, static_cast<float>(s.getValue()));
      {
        const MasterpieceProcessor::AudioLock audio(proc_);
        setVoicing(proc_.voicing().live(), proc_.organModel(), VoicingTarget{ranks_, VoicingScope::Rank, 60}, v,
                   which);
      }
      // The shelves are the rank group's filters, heard at once.
      if (field != VoicingField::Level) proc_.applyVoicingEq();
      proc_.voicingChanged();
    };
  }

  MasterpieceProcessor& proc_;
  std::vector<Id> ranks_;
  juce::Label title_, levelName_, trebleName_, bassName_;
  juce::Slider level_, treble_, bass_;
};

}  // namespace mp::ui
