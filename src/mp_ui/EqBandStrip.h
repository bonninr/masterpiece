#pragma once
// The bands of an EQ as columns (#1439): each its type, its frequency and
// width knobs, and its fader; a band added at the end, any band taken out
// from its type's menu. The organ's EQ and each output's EQ show it.

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <functional>

#include "../mp_audio/VoicingEq.h"
#include "MixerStrip.h"

namespace mp {

class EqBandStrip : public juce::Component {
public:
  static constexpr int kRemove = 100;  // the type menu's "Remove band"

  // `ticks` the faders' marks; `colour` their cap's line.
  EqBandStrip(std::vector<double> ticks, juce::Colour colour) {
    for (size_t i = 0; i < static_cast<size_t>(VoicingEqSettings::kMaxBands); ++i) {
      auto& sl = bands_[i];
      sl.setSliderStyle(juce::Slider::LinearVertical);
      sl.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 52, 18);
      sl.setRange(-VoicingEqSettings::kMaxDb, VoicingEqSettings::kMaxDb, 0.5);
      sl.setDoubleClickReturnValue(true, 0.0);
      sl.setTextValueSuffix(" dB");
      styleFader(sl, ticks, 0.0, colour);
      sl.onValueChange = [this] { edited(); };
      addChildComponent(sl);
      auto& f = hz_[i];
      knob(f, VoicingEqSettings::kMinHz, VoicingEqSettings::kMaxHz, 632.0,
           i < VoicingEqSettings::kFrequencies.size() ? VoicingEqSettings::kFrequencies[i] : VoicingEqSettings::kNewBandHz,
           TRANS("The band's frequency. Double-click for the frequency it came with."));
      f.textFromValueFunction = [](double v) {
        if (v >= 1000.0)
          return juce::String(v / 1000.0, v >= 10000.0 ? 1 : 2).trimCharactersAtEnd("0").trimCharactersAtEnd(".") + "k";
        return juce::String(v, v < 100.0 ? 1 : 0).upToFirstOccurrenceOf(".0", false, false);
      };
      f.valueFromTextFunction = [](const juce::String& t) {
        const auto v = t.trim().toLowerCase().removeCharacters(" hz");
        return v.endsWithChar('k') ? v.dropLastCharacters(1).getDoubleValue() * 1000.0 : v.getDoubleValue();
      };
      auto& w = q_[i];
      knob(w, VoicingEqSettings::kMinQ, VoicingEqSettings::kMaxQ, VoicingEqSettings::kDefaultQ,
           VoicingEqSettings::kDefaultQ, {});
      w.textFromValueFunction = [](double v) { return "Q " + juce::String(v, 1); };
      w.valueFromTextFunction = [](const juce::String& t) {
        return t.trim().toLowerCase().removeCharacters("q ").getDoubleValue();
      };
      auto& c = type_[i];
      c.addItem(TRANS("Peak"), 1 + static_cast<int>(EqBandType::Peak));
      c.addItem(TRANS("Low shelf"), 1 + static_cast<int>(EqBandType::LowShelf));
      c.addItem(TRANS("High shelf"), 1 + static_cast<int>(EqBandType::HighShelf));
      c.addItem(TRANS("Low pass"), 1 + static_cast<int>(EqBandType::LowPass));
      c.addItem(TRANS("High pass"), 1 + static_cast<int>(EqBandType::HighPass));
      c.addItem(TRANS("Notch"), 1 + static_cast<int>(EqBandType::Notch));
      c.addSeparator();
      c.addItem(TRANS("Remove band"), kRemove);
      c.setTooltip(TRANS("The band's filter"));
      c.setLookAndFeel(&FaderLook::shared());
      c.onChange = [this, i] {
        if (type_[i].getSelectedId() == kRemove) {
          auto eq = read();
          eq.removeBand(static_cast<int>(i));
          show(eq);
        }
        edited();
      };
      addChildComponent(c);
    }
    add_.setTooltip(TRANS("A band more: a peak at 1 kHz"));
    add_.onClick = [this] {
      auto eq = read();
      if (!eq.addBand()) return;
      show(eq);
      edited();
    };
    addAndMakeVisible(add_);
  }
  ~EqBandStrip() override {
    for (auto& k : hz_) k.setLookAndFeel(nullptr);
    for (auto& k : q_) k.setLookAndFeel(nullptr);
    for (auto& c : type_) c.setLookAndFeel(nullptr);
  }

  // A band moved, added, taken out or of another type.
  std::function<void()> onEdit;

  // The bands of `eq`, its number and its types.
  void show(const VoicingEqSettings& eq) {
    count_ = juce::jlimit(1, VoicingEqSettings::kMaxBands, eq.count);
    for (size_t i = 0; i < static_cast<size_t>(VoicingEqSettings::kMaxBands); ++i) {
      const bool used = static_cast<int>(i) < count_;
      bands_[i].setValue(eq.bandsDb[i], juce::dontSendNotification);
      hz_[i].setValue(eq.hz[i], juce::dontSendNotification);
      q_[i].setValue(eq.q[i], juce::dontSendNotification);
      type_[i].setSelectedId(1 + static_cast<int>(eq.type[i]), juce::dontSendNotification);
      type_[i].setItemEnabled(kRemove, count_ > 1);  // an EQ has one band at least
      for (juce::Component* c : {static_cast<juce::Component*>(&bands_[i]), static_cast<juce::Component*>(&hz_[i]),
                                 static_cast<juce::Component*>(&q_[i]), static_cast<juce::Component*>(&type_[i])})
        c->setVisible(used);
      showType(i);
    }
    add_.setEnabled(count_ < VoicingEqSettings::kMaxBands);
    resized();
  }
  // The bands as shown, into `eq`; its On and gain left as they are.
  void read(VoicingEqSettings& eq) const {
    eq.count = count_;
    for (size_t i = 0; i < static_cast<size_t>(VoicingEqSettings::kMaxBands); ++i) {
      const bool used = static_cast<int>(i) < count_;
      eq.bandsDb[i] = used ? bands_[i].getValue() : 0.0;
      eq.hz[i] = used ? hz_[i].getValue() : VoicingEqSettings::kNewBandHz;
      eq.q[i] = used ? q_[i].getValue() : VoicingEqSettings::kDefaultQ;
      const int id = type_[i].getSelectedId() - 1;
      eq.type[i] = used && id >= 0 && id < kEqBandTypes ? static_cast<EqBandType>(id) : EqBandType::Peak;
    }
  }
  VoicingEqSettings read() const {
    VoicingEqSettings eq;
    read(eq);
    return eq;
  }

  void resized() override {
    auto r = getLocalBounds();
    constexpr int kAdd = 28, kType = 22, kKnob = 40;
    add_.setBounds(r.removeFromRight(kAdd).removeFromTop(kType).reduced(2, 0));
    const int w = r.getWidth() / juce::jmax(1, count_);
    auto types = r.removeFromTop(kType);
    auto knobs = r.removeFromTop(2 * kKnob + 4);
    for (int i = 0; i < count_; ++i) {
      const auto b = static_cast<size_t>(i);
      type_[b].setBounds(types.withX(types.getX() + i * w).withWidth(w).reduced(1, 1));
      auto head = knobs.withX(knobs.getX() + i * w).withWidth(w);
      hz_[b].setBounds(head.removeFromTop(kKnob).reduced(2, 0));
      head.removeFromTop(4);
      q_[b].setBounds(head.removeFromTop(kKnob).reduced(2, 0));
      bands_[b].setBounds(r.withX(r.getX() + i * w).withWidth(w).reduced(2, 0));
    }
  }

  // The height above the faders: the types and the knobs.
  static constexpr int kHeadHeight = 22 + 2 * 40 + 4;

private:
  void knob(juce::Slider& k, double lo, double hi, double mid, double home, const juce::String& tip) {
    k.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    k.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 52, 16);
    k.setLookAndFeel(&FaderLook::shared());
    k.setColour(juce::Slider::thumbColourId, fader::kGroup);
    k.setRange(lo, hi, 0.0);
    k.setSkewFactorFromMidPoint(mid);
    k.setDoubleClickReturnValue(true, home);
    if (tip.isNotEmpty()) k.setTooltip(tip);
    k.onValueChange = [this] { edited(); };
    addChildComponent(k);
  }
  // A cut-off or a notch has no gain: its fader is greyed; a shelf's Q is its
  // slope.
  void showType(size_t i) {
    const int id = type_[i].getSelectedId() - 1;
    const auto t = id >= 0 && id < kEqBandTypes ? static_cast<EqBandType>(id) : EqBandType::Peak;
    bands_[i].setEnabled(eqTypeHasGain(t));
    const bool shelf = t == EqBandType::LowShelf || t == EqBandType::HighShelf;
    q_[i].setTooltip(shelf ? TRANS("The shelf's slope as a Q: 1.4 the steepest, less a gentler slope. Double-click for 1.4.")
                           : TRANS("The band's width as a Q: more is narrower. Double-click for 1.4."));
  }
  void edited() {
    for (size_t i = 0; i < static_cast<size_t>(count_); ++i) showType(i);
    if (onEdit) onEdit();
  }

  int count_ = VoicingEqSettings::kBands;
  std::array<juce::Slider, VoicingEqSettings::kMaxBands> bands_, hz_, q_;
  std::array<juce::ComboBox, VoicingEqSettings::kMaxBands> type_;
  juce::TextButton add_{"+"};
};

}  // namespace mp
