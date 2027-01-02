#include "MixerStrip.h"
#include "Mobile.h"

#include <iterator>

#include "../mp_audio/LiveLevels.h"

#include <algorithm>
#include <cmath>

namespace mp {

namespace {
// The cap's line and the strip's stripe, by what the strip moves: a desk's
// convention of grey channels, coloured groups and a red master.
juce::Colour kindColour(ChannelStrip::Kind k) {
  switch (k) {
    case ChannelStrip::Kind::Rank: return fader::kChannel;
    case ChannelStrip::Kind::Division: return fader::kDivision;
    case ChannelStrip::Kind::Group: return fader::kGroup;
    case ChannelStrip::Kind::Pair: return fader::kMaster;
  }
  return juce::Colours::white;
}

juce::String minus() { return juce::String(juce::CharPointer_UTF8("\xe2\x88\x92")); }

// A level in decibels as the scale and the readout write it.
juce::String dbText(float db, int decimals) {
  if (std::fabs(db) < 0.05f) return decimals > 0 ? juce::String(0.0, decimals) : "0";
  const juce::String n = juce::String(std::fabs(db), decimals);
  return (db > 0.0f ? juce::String("+") : minus()) + n;
}

// A tick's number: whole numbers plain, others to one place, a true minus.
juce::String tickText(double v) {
  if (std::abs(v) < 1.0e-9) return "0";
  const bool whole = std::abs(v - std::round(v)) < 1.0e-6;
  const juce::String n = whole ? juce::String(juce::roundToInt(std::abs(v))) : juce::String(std::abs(v), 1);
  return (v < 0.0 ? minus() : juce::String()) + n;
}

// The live levels' full and top, as the fader's range takes them.
constexpr double kFullValue = LiveLevels::kFull, kTopValue = LiveLevels::kTop;

const juce::Colour kTick{0xff7d8088}, kUnityTick{0xffeeeeee}, kTickText{0xff9a9da5}, kBrightTick{0xffc4c8d0},
    kFullVolumeTick{0xffffbe78};
}  // namespace

// ------------------------------------------------------------------ the look

FaderLook::FaderLook() = default;

FaderLook& FaderLook::shared() {
  static FaderLook look;
  return look;
}

int FaderLook::capLength(const juce::Slider& s) {
  // A mixer strip's fader has a desk's cap; every other fader a flat bar
  // (#1188).
  if (!s.getProperties().contains("longCap")) return kPlainCapLength;
  // The top bar's volume: as wide a cap as a mixer strip's, to grip.
  if (s.isHorizontal()) return s.getProperties().contains("brightTicks") ? kCapLength : kCapLengthHorizontal;
  return kCapLength;
}

int FaderLook::getSliderThumbRadius(juce::Slider& s) { return capLength(s) / 2; }

juce::PopupMenu::Options FaderLook::getOptionsForComboBoxPopupMenu(juce::ComboBox& box, juce::Label& label) {
  return mp::ui::closingClickStays(ui::FollowingLook::getOptionsForComboBoxPopupMenu(box, label));
}

void FaderLook::drawRotarySlider(juce::Graphics& g, int x, int y, int w, int h, float pos, float startAngle,
                                 float endAngle, juce::Slider& s) {
  const ui::ScopedTone toned(s, {juce::Slider::thumbColourId, juce::Slider::rotarySliderFillColourId,
                                juce::Slider::rotarySliderOutlineColourId});
  const float alpha = s.isEnabled() ? 1.0f : 0.45f;
  const auto box = juce::Rectangle<float>(static_cast<float>(x), static_cast<float>(y), static_cast<float>(w),
                                          static_cast<float>(h));
  const float radius = juce::jmin(box.getWidth(), box.getHeight()) / 2.0f - 1.0f;
  const auto centre = box.getCentre();
  const float angle = startAngle + pos * (endAngle - startAngle);

  // The travel, and the part of it up to the value.
  const float arcR = radius - 1.0f;
  juce::Path track;
  track.addCentredArc(centre.x, centre.y, arcR, arcR, 0.0f, startAngle, endAngle, true);
  g.setColour(juce::Colour(0xff050506).withMultipliedAlpha(alpha));
  g.strokePath(track, juce::PathStrokeType(2.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
  juce::Path lit;
  lit.addCentredArc(centre.x, centre.y, arcR, arcR, 0.0f, startAngle, angle, true);
  g.setColour(s.findColour(juce::Slider::thumbColourId).withMultipliedAlpha(0.8f * alpha));
  g.strokePath(lit, juce::PathStrokeType(2.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

  // The knob, lit from above, with its shadow and a dark rim.
  const float knobR = radius - 4.5f;
  const auto knob = juce::Rectangle<float>(knobR * 2.0f, knobR * 2.0f).withCentre(centre);
  g.setColour(juce::Colours::black.withAlpha(0.5f * alpha));
  g.fillEllipse(knob.translated(0.0f, 1.5f));
  juce::ColourGradient body(juce::Colour(0xff6c6f76), knob.getX(), knob.getY(), juce::Colour(0xff232428),
                            knob.getX(), knob.getBottom(), false);
  body.multiplyOpacity(alpha);
  g.setGradientFill(body);
  g.fillEllipse(knob);
  g.setColour(juce::Colour(0xff0c0c0e).withMultipliedAlpha(alpha));
  g.drawEllipse(knob, 1.0f);

  // The pointer, from near the middle to the rim.
  juce::Path pointer;
  pointer.addRoundedRectangle(-1.0f, -knobR + 1.5f, 2.0f, knobR * 0.6f, 1.0f);
  g.setColour(juce::Colour(0xffeeeeee).withMultipliedAlpha(alpha));
  g.fillPath(pointer, juce::AffineTransform::rotation(angle).translated(centre.x, centre.y));
}

juce::Font FaderLook::getComboBoxFont(juce::ComboBox&) { return juce::Font(juce::FontOptions(12.0f)); }

void FaderLook::drawComboBox(juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox& box) {
  const ui::ScopedTone toned(box, {juce::ComboBox::backgroundColourId, juce::ComboBox::outlineColourId,
                                  juce::ComboBox::arrowColourId});
  const auto bounds = juce::Rectangle<int>(0, 0, w, h).toFloat().reduced(0.5f);
  g.setColour(box.findColour(juce::ComboBox::backgroundColourId));
  g.fillRoundedRectangle(bounds, 3.0f);
  g.setColour(box.findColour(juce::ComboBox::outlineColourId));
  g.drawRoundedRectangle(bounds, 3.0f, 1.0f);
  const auto arrow = juce::Rectangle<float>(static_cast<float>(w - kComboArrow), 0.0f, kComboArrow - 3.0f,
                                            static_cast<float>(h));
  juce::Path p;
  const float cx = arrow.getCentreX(), cy = arrow.getCentreY();
  p.startNewSubPath(cx - 3.0f, cy - 1.5f);
  p.lineTo(cx, cy + 1.5f);
  p.lineTo(cx + 3.0f, cy - 1.5f);
  g.setColour(box.findColour(juce::ComboBox::arrowColourId).withAlpha(box.isEnabled() ? 0.9f : 0.2f));
  g.strokePath(p, juce::PathStrokeType(1.5f));
}

// The text takes the width up to the arrow, and squeezes a little before it
// is cut short.
void FaderLook::positionComboBoxText(juce::ComboBox& box, juce::Label& label) {
  label.setBounds(1, 1, box.getWidth() - kComboArrow - 1, box.getHeight() - 2);
  label.setBorderSize(juce::BorderSize<int>(0, 3, 0, 0));
  label.setMinimumHorizontalScale(0.75f);
  label.setFont(getComboBoxFont(box));
}

juce::Label* FaderLook::createSliderTextBox(juce::Slider& s) {
  auto* l = ui::FollowingLook::createSliderTextBox(s);
  l->setColour(juce::Label::textColourId, juce::Colour(0xff9fe0ff));
  l->setColour(juce::Label::backgroundColourId, juce::Colour(0xff0d0e10));
  l->setColour(juce::Label::outlineColourId, juce::Colour(0xff2c2e33));
  l->setColour(juce::Label::textWhenEditingColourId, juce::Colours::white);
  l->setColour(juce::Label::backgroundWhenEditingColourId, juce::Colour(0xff0d0e10));
  ui::setStyledColour(*l, juce::TextEditor::highlightColourId, juce::Colour(0xff2f5d7a));
  l->setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
  return l;
}

void FaderLook::drawLinearSlider(juce::Graphics& g, int x, int y, int w, int h, float sliderPos, float minPos,
                                 float maxPos, juce::Slider::SliderStyle style, juce::Slider& s) {
  const ui::ScopedTone toned(s, {juce::Slider::thumbColourId});
  if (style != juce::Slider::LinearVertical && style != juce::Slider::LinearHorizontal) {
    ui::FollowingLook::drawLinearSlider(g, x, y, w, h, sliderPos, minPos, maxPos, style, s);
    return;
  }
  const bool vertical = style == juce::Slider::LinearVertical;
  // The ends of the travel. JUCE hands over the places of a two-handle
  // slider's values, which a fader has not: on one from 50 to 5000 both fell
  // on its low end, and it had no slot.
  minPos = s.getPositionOfValue(s.getMinimum());
  maxPos = s.getPositionOfValue(s.getMaximum());
  // A fader that does not jump to a click is dragged by how far the pointer
  // moves, over a distance of its own: that distance is the travel drawn
  // here, so the cap stays under the pointer or the finger (#1012). JUCE's
  // default is a fixed distance, whatever the fader's length, and the cap
  // fell behind the pointer.
  if (!s.getSliderSnapsToMousePosition())
    if (const int travel = juce::roundToInt(std::abs(maxPos - minPos)); travel > 0) s.setMouseDragSensitivity(travel);
  const juce::Rectangle<float> area(static_cast<float>(x), static_cast<float>(y), static_cast<float>(w),
                                    static_cast<float>(h));
  const float alpha = s.isEnabled() ? 1.0f : 0.45f;
  const float length = static_cast<float>(capLength(s));
  const float across = vertical ? juce::jmin(static_cast<float>(kCapWidth), area.getWidth() - 2.0f)
                                : juce::jmin(static_cast<float>(kCapWidth), area.getHeight() - 2.0f);
  // The cap on whole screen pixels. At a fraction of one its edges and ribs
  // blurred differently at each value, the count of ribs either side of the
  // line changed as it moved, and the cap shimmered while dragged.
  const float px = juce::jmax(1.0f, g.getInternalContext().getPhysicalPixelScaleFactor());
  const auto snap = [px](float v) { return std::round(v * px) / px; };
  sliderPos = snap(sliderPos);
  const float crossStart = snap((vertical ? area.getCentreX() : area.getCentreY()) - across / 2.0f);

  // The slot: a narrow cut in the panel, dark inside, lit on its lower lip.
  const float slotW = 4.0f;
  juce::Rectangle<float> slot =
      vertical ? juce::Rectangle<float>(area.getCentreX() - slotW / 2.0f, maxPos - 3.0f, slotW, minPos - maxPos + 6.0f)
               : juce::Rectangle<float>(minPos - 3.0f, area.getCentreY() - slotW / 2.0f, maxPos - minPos + 6.0f, slotW);
  g.setColour(juce::Colour(0xff050506).withMultipliedAlpha(alpha));
  g.fillRoundedRectangle(slot, 2.5f);
  // The top bar's volume: a lighter lip, so the slot reads on the dark bar.
  g.setColour(juce::Colour(s.getProperties().contains("brightTicks") ? 0xff6a6e78 : 0xff45474d)
                  .withMultipliedAlpha(alpha));
  g.drawRoundedRectangle(slot.translated(0.0f, 0.5f), 2.5f, 1.0f);
  g.setColour(juce::Colour(0xff000000).withMultipliedAlpha(alpha));
  g.drawRoundedRectangle(slot, 2.5f, 1.0f);

  // The marks from the "ticks" property, the "unity" one longer and brighter.
  const auto& props = s.getProperties();
  if (const auto* ticks = props["ticks"].getArray()) {
    const double unity = props.getWithDefault("unity", 0.0);
    g.setFont(juce::Font(juce::FontOptions(9.5f)));
    if (vertical) {
      // Either side of the cap; the numbers on the left where they fit.
      const float capLeft = area.getCentreX() - across / 2.0f, capRight = area.getCentreX() + across / 2.0f;
      const float textRight = capLeft - 9.0f;
      const bool numbers = textRight - area.getX() >= 16.0f;
      // The unity number first, so a crowded neighbour gives way to it.
      std::vector<double> order;
      for (const auto& t : *ticks) order.push_back(static_cast<double>(t));
      std::stable_partition(order.begin(), order.end(), [unity](double v) { return std::abs(v - unity) < 1.0e-6; });
      std::vector<float> written;
      for (double v : order) {
        const float py = static_cast<float>(s.getPositionOfValue(v));
        const bool isUnity = std::abs(v - unity) < 1.0e-6;
        const float len = isUnity ? 6.0f : 4.0f;
        const float thick = isUnity ? 1.5f : 1.0f;
        g.setColour(ui::tone((isUnity ? kUnityTick : kTick).withMultipliedAlpha(alpha)));
        g.fillRect(capLeft - 2.0f - len, py - thick / 2.0f, len, thick);
        g.fillRect(capRight + 2.0f, py - thick / 2.0f, len, thick);
        if (!numbers) continue;
        bool clear = true;
        for (float wy : written) clear = clear && std::abs(wy - py) >= 10.0f;
        if (!clear) continue;
        written.push_back(py);
        g.setColour(ui::tone((isUnity ? kUnityTick : kTickText).withMultipliedAlpha(alpha)));
        g.drawText(tickText(v), juce::Rectangle<float>(area.getX(), py - 5.5f, textRight - area.getX(), 11.0f),
                   juce::Justification::centredRight, false);
      }
    } else {
      // Above and below the slot; the numbers under the cap where the slider
      // is tall enough to leave them a line.
      const float capBottom = area.getCentreY() + across / 2.0f;
      const bool numbers = area.getBottom() - capBottom >= 10.0f;
      std::vector<juce::Rectangle<float>> written;
      for (const auto& t : *ticks) {
        const double v = t;
        const float px = static_cast<float>(s.getPositionOfValue(v));
        const bool isUnity = std::abs(v - unity) < 1.0e-6;
        // The top bar's volume: longer, wider and lighter marks, to read on
        // its dark bar at a glance.
        const bool bright = props.contains("brightTicks");
        // 0 dB reaches past the cap, so it shows with the cap on it.
        const float len = isUnity ? (bright ? 10.0f : 5.0f) : (bright ? 5.0f : 3.0f);
        const float thick = isUnity ? (bright ? 2.0f : 1.5f) : (bright ? 1.5f : 1.0f);
        g.setColour(ui::tone((isUnity ? (bright ? kFullVolumeTick : kUnityTick) : bright ? kBrightTick : kTick)
                        .withMultipliedAlpha(alpha)));
        g.fillRect(px - thick / 2.0f, slot.getY() - len - 1.0f, thick, len);
        g.fillRect(px - thick / 2.0f, slot.getBottom() + 1.0f, thick, len);
        // 100 %, 0 dB on the top bar's volume: one light orange line through the slot
        // as well, to find by eye at once.
        if (bright && isUnity) g.fillRect(px - thick / 2.0f, slot.getY() - 1.0f, thick, slot.getHeight() + 2.0f);
        if (!numbers) continue;
        const juce::String text = tickText(v);
        const float tw = static_cast<float>(text.length()) * 5.5f + 4.0f;
        juce::Rectangle<float> box(px - tw / 2.0f, capBottom, tw, 10.0f);
        box.setX(juce::jlimit(area.getX(), juce::jmax(area.getX(), area.getRight() - tw), box.getX()));
        bool clear = true;
        for (const auto& w : written) clear = clear && !w.expanded(2.0f, 0.0f).intersects(box);
        if (!clear) continue;
        written.push_back(box);
        g.setColour(ui::tone((isUnity ? kUnityTick : kTickText).withMultipliedAlpha(alpha)));
        g.drawText(text, box, juce::Justification::centred, false);
      }
    }
  }

  // Outside a mixer strip, a flat bar in the fader's colour across the slot,
  // centred on the value (#1188).
  if (!props.contains("longCap")) {
    const float thick = static_cast<float>(kPlainCapLength) - 2.0f;
    const juce::Rectangle<float> bar =
        vertical ? juce::Rectangle<float>(crossStart, snap(sliderPos - thick / 2.0f), across, thick)
                 : juce::Rectangle<float>(snap(sliderPos - thick / 2.0f), crossStart, thick, across);
    g.setColour(s.findColour(juce::Slider::thumbColourId).withMultipliedAlpha(alpha));
    g.fillRoundedRectangle(bar, 1.5f);
    return;
  }

  // The cap, centred on the value.
  const juce::Rectangle<float> cap =
      vertical ? juce::Rectangle<float>(crossStart, snap(sliderPos - length / 2.0f), across, length)
               : juce::Rectangle<float>(snap(sliderPos - length / 2.0f), crossStart, length, across);

  // Its shadow on the panel below it.
  g.setColour(juce::Colours::black.withAlpha(0.5f * alpha));
  g.fillRoundedRectangle(cap.translated(0.0f, 2.0f).expanded(0.5f), 2.5f);

  // The body, lit from above: a lighter top face falling to a dark lower edge.
  // The top bar's volume: a light grey cap, to stand out on the dark bar.
  const bool light = props.contains("brightTicks");
  juce::ColourGradient body(juce::Colour(light ? 0xff94989f : 0xff6c6f76), cap.getX(), cap.getY(),
                            juce::Colour(light ? 0xff3b3e43 : 0xff232428), cap.getX(), cap.getBottom(), false);
  body.addColour(0.12, juce::Colour(light ? 0xff7c8087 : 0xff4d5056));
  body.addColour(0.5, juce::Colour(light ? 0xff63676d : 0xff35373c));
  body.multiplyOpacity(alpha);
  g.setGradientFill(body);
  g.fillRoundedRectangle(cap, 2.0f);

  // The ribs a finger grips, either side of the line.
  const auto ribs = [&](float from, float to) {
    for (float p = from; p + 1.0f < to; p += 3.0f) {
      if (vertical) {
        g.setColour(juce::Colour(0xff17181a).withMultipliedAlpha(alpha));
        g.fillRect(cap.getX() + 2.0f, p, cap.getWidth() - 4.0f, 1.0f);
        g.setColour(juce::Colour(0xff6a6d73).withMultipliedAlpha(alpha));
        g.fillRect(cap.getX() + 2.0f, p + 1.0f, cap.getWidth() - 4.0f, 1.0f);
      } else {
        g.setColour(juce::Colour(light ? 0xff4a4d53 : 0xff17181a).withMultipliedAlpha(alpha));
        g.fillRect(p, cap.getY() + 3.0f, 1.0f, cap.getHeight() - 6.0f);
        g.setColour(juce::Colour(light ? 0xffd6d9de : 0xff6a6d73).withMultipliedAlpha(alpha));
        g.fillRect(p + 1.0f, cap.getY() + 3.0f, 1.0f, cap.getHeight() - 6.0f);
      }
    }
  };
  if (vertical) {
    ribs(cap.getY() + 3.0f, sliderPos - 3.0f);
    ribs(sliderPos + 3.0f, cap.getBottom() - 2.0f);
  } else {
    ribs(cap.getX() + 3.0f, sliderPos - 3.0f);
    ribs(sliderPos + 3.0f, cap.getRight() - 2.0f);
  }

  // The line across the middle that reads against the scale.
  g.setColour(s.findColour(juce::Slider::thumbColourId).withMultipliedAlpha(alpha));
  if (vertical) g.fillRect(cap.getX() + 1.0f, sliderPos - 1.0f, cap.getWidth() - 2.0f, 2.0f);
  else g.fillRect(sliderPos - 1.0f, cap.getY() + 1.0f, 2.0f, cap.getHeight() - 2.0f);

  // A bevel: light along the top, dark around.
  g.setColour(juce::Colour(0xff8d9097).withMultipliedAlpha(alpha));
  g.drawLine(cap.getX() + 2.5f, cap.getY() + 0.75f, cap.getRight() - 2.5f, cap.getY() + 0.75f, 1.0f);
  g.setColour(juce::Colour(0xff0c0c0e).withMultipliedAlpha(alpha));
  g.drawRoundedRectangle(cap, 2.0f, 1.0f);
}

void styleFader(juce::Slider& s, const std::vector<double>& ticks, double unity, juce::Colour colour) {
  s.setLookAndFeel(&FaderLook::shared());
  s.setColour(juce::Slider::thumbColourId, colour);
  s.setSliderSnapsToMousePosition(false);
  juce::Array<juce::var> marks;
  for (double t : ticks) marks.add(t);
  s.getProperties().set("ticks", marks);
  s.getProperties().set("unity", unity);
  s.repaint();
}

// ----------------------------------------------------------------- the meter

StripMeter::StripMeter() {
  setOpaque(false);
}

int StripMeter::lampsFor(float level) {
  if (level <= 0.0f) return 0;
  const float db = 20.0f * std::log10(level);
  if (db < kFloorDb) return 0;
  return juce::jlimit(0, kLamps, static_cast<int>(std::floor((db - kFloorDb) / kStepDb)) + 1);
}

void StripMeter::setLevel(float level) {
  const int lit = lampsFor(level);
  int held = held_;
  if (lit >= held) {
    held = lit;
    holdTicks_ = 6;  // a second and a half at the mixer's 4 looks a second
  } else if (holdTicks_ > 0) {
    --holdTicks_;
  } else {
    held = lit;
  }
  if (lit == lit_ && held == held_) return;
  lit_ = lit;
  held_ = held;
  repaint();
}

void StripMeter::paint(juce::Graphics& g) {
  const auto r = getLocalBounds().toFloat();
  g.setColour(juce::Colour(0xff08080a));
  g.fillRoundedRectangle(r, 2.0f);
  const float gap = 1.0f;
  const float lampH = (r.getHeight() - 2.0f - gap * (kLamps - 1)) / static_cast<float>(kLamps);
  if (lampH <= 0.5f) return;
  for (int i = 0; i < kLamps; ++i) {
    const float db = kFloorDb + kStepDb * static_cast<float>(i);
    const juce::Colour on = showsClipping_ && db >= -6.0f ? juce::Colour(0xffff4433)
                            : db >= -18.0f               ? juce::Colour(0xffffc233)
                                                         : juce::Colour(0xff44dd55);
    const bool lit = i < lit_ || i == held_ - 1;
    const float bottom = r.getBottom() - 1.0f - static_cast<float>(i) * (lampH + gap);
    const juce::Rectangle<float> lamp(r.getX() + 1.0f, bottom - lampH, r.getWidth() - 2.0f, lampH);
    g.setColour(lit ? on : on.withAlpha(0.13f));
    g.fillRect(lamp);
  }
}

// ----------------------------------------------------------------- the strip

namespace {
// The travel of a level in dB, from -40 dB up to 0 dB, between the marks
// around it.
double travelOfDb(double db) {
  const auto& dbs = ChannelStrip::kTravelDb;
  const auto& at = ChannelStrip::kTravelAt;
  for (size_t i = 1; i < std::size(dbs); ++i)
    if (db >= dbs[i]) {
      const double t = (db - dbs[i]) / (dbs[i - 1] - dbs[i]);
      return at[i] + t * (at[i - 1] - at[i]);
    }
  return at[std::size(at) - 1];
}
double dbOfTravel(double p) {
  const auto& dbs = ChannelStrip::kTravelDb;
  const auto& at = ChannelStrip::kTravelAt;
  for (size_t i = 1; i < std::size(at); ++i)
    if (p >= at[i]) {
      const double t = (p - at[i]) / (at[i - 1] - at[i]);
      return dbs[i] + t * (dbs[i - 1] - dbs[i]);
    }
  return dbs[std::size(dbs) - 1];
}
// The level of a step under 0 dB, as the live levels have it.
double dbOfStep(double v) { return -40.0 * (1.0 - v / kFullValue); }
}  // namespace

double ChannelStrip::travelOf(double v) {
  v = juce::jlimit(0.0, kTopValue, v);
  if (v >= kFullValue) return kUnityAt + (1.0 - kUnityAt) * (v - kFullValue) / (kTopValue - kFullValue);
  // Silence to the lowest step takes the bottom of the travel.
  const double lowest = travelOfDb(dbOfStep(1.0));
  if (v <= 1.0) return lowest * v;
  return travelOfDb(dbOfStep(v));
}

double ChannelStrip::valueAt(double p) {
  p = juce::jlimit(0.0, 1.0, p);
  if (p >= kUnityAt) return kFullValue + (kTopValue - kFullValue) * (p - kUnityAt) / (1.0 - kUnityAt);
  const double lowest = travelOfDb(dbOfStep(1.0));
  if (p <= lowest) return p / lowest;
  return kFullValue * (1.0 + dbOfTravel(p) / 40.0);
}

ChannelStrip::ChannelStrip(Kind kind, const juce::String& name, const juce::String& tooltip)
    : kind_(kind), name_(name) {
  fader.setLookAndFeel(&FaderLook::shared());
  fader.getProperties().set("longCap", true);
  fader.setColour(juce::Slider::thumbColourId, kindColour(kind));
  // A desk's travel: 0 dB three quarters up, the 24 dB of boost in the top
  // quarter, the cut below. Only where the cap stands changes; the values,
  // what MIDI sends and what is saved, are the live levels' own.
  fader.setNormalisableRange(juce::NormalisableRange<double>(
      0.0, kTopValue, [](double, double, double p) { return valueAt(p); },
      [](double, double, double v) { return travelOf(v); },
      [](double, double, double v) { return std::round(juce::jlimit(0.0, kTopValue, v)); }));
  fader.setDoubleClickReturnValue(true, LiveLevels::kFull);
  fader.setSliderSnapsToMousePosition(false);
  fader.setScrollWheelEnabled(true);
  fader.setTooltip(TRANS("A live level, heard at once: 0 dB is the level as voiced"));
  fader.textFromValueFunction = [this](double v) {
    const int n = juce::roundToInt(v);
    if (n <= 0) return TRANS("Off");
    return dbText(LiveLevels::dbOf(n), 1) + (narrow_ ? juce::String() : juce::String(" dB"));
  };
  // A level typed in dB, "+6" or "-12 dB"; "Off" is silence. Anything else
  // leaves the level where it was.
  fader.valueFromTextFunction = [this](const juce::String& text) {
    const auto t = text.trim().replace(minus(), "-");
    if (t.equalsIgnoreCase(TRANS("Off"))) return 0.0;
    if (!t.containsAnyOf("0123456789")) return fader.getValue();
    return static_cast<double>(LiveLevels::valueOf(static_cast<float>(t.getDoubleValue())));
  };
  fader.onValueChange = [this] {
    showValue();
    if (onLevel) onLevel(level());
  };
  addAndMakeVisible(fader);

  value_.setJustificationType(juce::Justification::centred);
  value_.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
  value_.setColour(juce::Label::textColourId, juce::Colour(0xff9fe0ff));
  value_.setColour(juce::Label::backgroundColourId, juce::Colour(0xff0d0e10));
  value_.setColour(juce::Label::outlineColourId, juce::Colour(0xff2c2e33));
  value_.setMinimumHorizontalScale(0.7f);
  value_.setEditable(false, true, false);
  value_.setTooltip(TRANS("Double-click to type a level in dB"));
  value_.onTextChange = [this] { fader.setValue(fader.getValueFromText(value_.getText()), juce::sendNotificationSync); showValue(); };
  addAndMakeVisible(value_);

  const auto styleSwitch = [](juce::TextButton& b, juce::Colour on, const juce::String& tip) {
    b.setClickingTogglesState(true);
    b.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff34363b));
    b.setColour(juce::TextButton::buttonOnColourId, on);
    b.setColour(juce::TextButton::textColourOffId, juce::Colour(0xffb8bac0));
    b.setColour(juce::TextButton::textColourOnId, juce::Colours::black);
    b.setTooltip(tip);
  };
  styleSwitch(mute, juce::Colour(0xffe2503a), TRANS("Mute: silences this strip, the fader stays where it is"));
  styleSwitch(solo, juce::Colour(0xffe8c53a),
              kind == Kind::Pair ? TRANS("Solo: only the soloed outputs sound")
                                 : TRANS("Solo: only the ranks under a soloed strip sound"));
  mute.onClick = [this] { if (onMute) onMute(mute.getToggleState()); };
  solo.onClick = [this] { if (onSolo) onSolo(solo.getToggleState()); };
  addAndMakeVisible(mute);
  addAndMakeVisible(solo);

  midi.setButtonText(TRANS("MIDI"));
  midi.setTooltip(TRANS("Learn a knob or a pedal for the level, and buttons for mute and solo"));
  addAndMakeVisible(midi);

  label_.setText(name, juce::dontSendNotification);
  label_.setJustificationType(juce::Justification::centred);
  label_.setFont(juce::Font(juce::FontOptions(12.0f)));
  label_.setMinimumHorizontalScale(0.7f);
  label_.setColour(juce::Label::textColourId, juce::Colour(0xffe9e4cf));
  label_.setColour(juce::Label::backgroundColourId, juce::Colour(0xff15161a));
  label_.setColour(juce::Label::outlineColourId, juce::Colour(0xff2c2e33));
  label_.setTooltip(tooltip.isNotEmpty() ? tooltip : name);
  addAndMakeVisible(label_);

  // An output pair's meter reads its own signal and shows where it nears
  // full scale; the others read a balance.
  meter_.setShowsClipping(kind == Kind::Pair);
  meter_.setTooltip(kind == Kind::Pair
                        ? TRANS("The output's level after its swell boxes and its room, before the master "
                                "volume. Red: near full scale.")
                        : TRANS("The balance of the pipes on this strip, after the faders, before the swell boxes "
                                "and the room."));
  addAndMakeVisible(meter_);
  showValue();
  // A right-click on any part of the strip reaches its menu.
  addMouseListener(&menuClick_, true);
}

ChannelStrip::~ChannelStrip() {
  removeMouseListener(&menuClick_);
  fader.setLookAndFeel(nullptr);
}

void ChannelStrip::setRenamable(std::function<void(const juce::String&)> renamed) {
  label_.setEditable(false, true, false);
  label_.onTextChange = [this, renamed = std::move(renamed)] {
    const auto text = label_.getText().trim();
    if (text.isEmpty()) {
      label_.setText(name_, juce::dontSendNotification);
      return;
    }
    name_ = text;
    if (renamed) renamed(text);
  };
}

void ChannelStrip::setMaster() {
  mute.setVisible(false);
  solo.setVisible(false);
  midi.setTooltip(TRANS("Learn a knob or a pedal for the master volume"));
  meter_.setShowsClipping(true);
  meter_.setTooltip(TRANS("The loudest output, after the master volume. Red: near full scale."));
}

void ChannelStrip::setLevel(int value) {
  if (juce::roundToInt(fader.getValue()) == value) return;
  fader.setValue(value, juce::dontSendNotification);
  showValue();
}

int ChannelStrip::level() const { return juce::roundToInt(fader.getValue()); }

void ChannelStrip::setTopControl(juce::Component* c) {
  top_ = c;
  if (auto* box = dynamic_cast<juce::ComboBox*>(c)) {
    // The strip's own look, keeping the colours the dialog gives a box.
    for (int id : {juce::ComboBox::backgroundColourId, juce::ComboBox::outlineColourId,
                   juce::ComboBox::arrowColourId, juce::ComboBox::textColourId})
      if (!ui::styleTones()) box->setColour(id, box->findColour(id));
    box->setLookAndFeel(&FaderLook::shared());
  }
  if (c != nullptr) addAndMakeVisible(c);
  resized();
}

void ChannelStrip::setNarrow(bool on) {
  if (narrow_ == on) return;
  narrow_ = on;
  label_.setFont(juce::Font(juce::FontOptions(on ? 10.5f : 12.0f)));
  value_.setFont(juce::Font(juce::FontOptions(on ? 11.0f : 12.0f, juce::Font::bold)));
  showValue();
  resized();
  repaint();
}

void ChannelStrip::showValue() { value_.setText(fader.getTextFromValue(fader.getValue()), juce::dontSendNotification); }

void ChannelStrip::resized() {
  auto r = getLocalBounds().reduced(narrow_ ? 3 : 4, 0);
  r.removeFromTop(5);  // the stripe
  // The top control takes the strip's whole width, so "Pair 1" reads in full.
  auto topRow = r.removeFromTop(22);
  if (top_ != nullptr) top_->setBounds(topRow.withX(1).withWidth(getWidth() - 2));
  r.removeFromTop(3);
  value_.setBounds(r.removeFromTop(18));
  r.removeFromTop(4);

  label_.setBounds(r.removeFromBottom(32));
  r.removeFromBottom(4);
  midi.setBounds(r.removeFromBottom(20));
  r.removeFromBottom(3);
  auto buttons = r.removeFromBottom(20);
  mute.setBounds(buttons.removeFromLeft(buttons.getWidth() / 2 - 1));
  buttons.removeFromLeft(2);
  solo.setBounds(buttons);
  r.removeFromBottom(6);

  // The fader's column: the scale, the slot and cap, the meter.
  scale_ = r.removeFromLeft(narrow_ ? 5 : 26);
  auto meterColumn = r.removeFromRight(narrow_ ? 6 : 8);
  r.removeFromRight(2);
  fader.setBounds(r);
  const int top = fader.getY() + juce::roundToInt(fader.getPositionOfValue(LiveLevels::kTop));
  const int bottom = fader.getY() + juce::roundToInt(fader.getPositionOfValue(0.0));
  meter_.setBounds(meterColumn.getX(), top - 2, meterColumn.getWidth(), bottom - top + 4);
}

void ChannelStrip::paint(juce::Graphics& g) {
  const auto r = getLocalBounds().toFloat().reduced(1.0f, 0.0f);
  juce::ColourGradient panel(ui::tone(juce::Colour(0xff2d2f34)), r.getX(), r.getY(), ui::tone(juce::Colour(0xff1d1e22)), r.getX(),
                             r.getBottom(), false);
  g.setGradientFill(panel);
  g.fillRoundedRectangle(r, 4.0f);
  g.setColour(ui::tone(juce::Colour(0xff3c3e44)));
  g.drawRoundedRectangle(r.reduced(0.5f), 4.0f, 1.0f);
  g.setColour(ui::tone(kindColour(kind_).withAlpha(0.85f)));
  g.fillRoundedRectangle(r.getX() + 3.0f, r.getY() + 1.0f, r.getWidth() - 6.0f, 3.0f, 1.5f);

  // The scale: every 2 dB a short tick, the marks labelled; 0 dB, the level
  // as voiced, longer and brighter. The ticks stand where the fader's line
  // stands at that level.
  if (scale_.isEmpty()) return;
  const float tickRight = static_cast<float>(scale_.getRight()) + 3.0f;
  const auto yOf = [this](double value) {
    return static_cast<float>(fader.getY()) + static_cast<float>(fader.getPositionOfValue(value));
  };
  // The minor ticks where at least 4 px apart.
  g.setColour(ui::tone(juce::Colour(0xff5c5f66)));
  float lastY = 1.0e9f;
  for (int db = -38; db <= 24; db += 2) {
    const float y = yOf(LiveLevels::valueOf(static_cast<float>(db)));
    if (std::abs(lastY - y) < 4.0f && db != 0) continue;
    lastY = y;
    g.fillRect(tickRight - 3.0f, y - 0.5f, 3.0f, 1.0f);
  }
  // The marks, the most useful first; one that would crowd a mark already
  // written keeps its tick and loses its number.
  g.setFont(juce::Font(juce::FontOptions(10.0f)));
  std::vector<float> written;
  const auto mark = [&](double value, const juce::String& text) {
    const float y = yOf(value);
    const bool unity = juce::roundToInt(value) == LiveLevels::kFull;
    g.setColour(ui::tone(unity ? kUnityTick : kTickText));
    g.fillRect(tickRight - (unity ? 8.0f : 5.0f), y - (unity ? 1.0f : 0.5f), unity ? 8.0f : 5.0f, unity ? 2.0f : 1.0f);
    if (narrow_) return;
    for (float wy : written)
      if (std::abs(wy - y) < 11.0f) return;
    written.push_back(y);
    g.drawText(text, juce::Rectangle<float>(static_cast<float>(scale_.getX()) - 2.0f, y - 6.0f, static_cast<float>(scale_.getWidth()) - 5.0f, 12.0f),
               juce::Justification::centredRight, false);
  };
  mark(LiveLevels::kFull, "0");
  mark(0.0, minus() + juce::String(juce::CharPointer_UTF8("\xe2\x88\x9e")));
  for (int db : {24, -10, 12, -20, -30, 6, -5, -15})
    mark(static_cast<double>(LiveLevels::valueOf(static_cast<float>(db))), dbText(static_cast<float>(db), 0));
}

}  // namespace mp
