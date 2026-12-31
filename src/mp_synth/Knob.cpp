#include "Knob.h"

#include <algorithm>
#include <cmath>

namespace mp::synth {
namespace {

struct Rgb {
  float r, g, b;
};
Rgb operator*(Rgb c, float f) { return {c.r * f, c.g * f, c.b * f}; }
Rgb operator+(Rgb a, Rgb b) { return {a.r + b.r, a.g + b.g, a.b + b.b}; }
Rgb operator+(Rgb a, float v) { return {a.r + v, a.g + v, a.b + v}; }

float unit(float v) { return std::clamp(v, 0.0f, 1.0f); }

// The colour of one point, as things are laid over it.
struct Point {
  Rgb c{0.0f, 0.0f, 0.0f};
  float a = 0.0f;
  void over(float cover, Rgb with) {
    cover = unit(cover);
    const float both = cover + a * (1.0f - cover);
    if (both <= 1.0e-6f) return;
    with = {std::clamp(with.r, 0.0f, 255.0f), std::clamp(with.g, 0.0f, 255.0f), std::clamp(with.b, 0.0f, 255.0f)};
    c = (with * cover + c * (a * (1.0f - cover))) * (1.0f / both);
    a = both;
  }
};

struct Look {
  Rgb side, ring;  // the knob's side, and the ring round the cap
  // The cap in the room's light, lit in the middle, lit at its edge, and its
  // light on the wood.
  Rgb plastic, core, edge, spill;
};

}  // namespace

// Seen from a little above and to the left. In, the room lights the cap. Out,
// the lamp shines through it, on the ring's inner lip and on the wood.
juce::Image knobPicture(bool reed, bool lit, int size) {
  static constexpr Look kFlue{{150, 118, 60}, {196, 164, 96}, {238, 234, 224}, {255, 250, 232}, {255, 205, 120}, {255, 164, 50}};
  static constexpr Look kReed{{70, 40, 22}, {120, 82, 50}, {236, 150, 136}, {255, 214, 200}, {255, 110, 84}, {255, 110, 84}};
  const Look& look = reed ? kReed : kFlue;
  // Worked out on a square of 65, whatever the size.
  constexpr float kSquare = 65.0f, kMiddle = 32.5f, kRing = 25.4f, kCap = 21.9f;
  const float out = lit ? 5.0f : 2.0f;  // how far the knob stands out
  const float footX = kMiddle - out * 0.45f, footY = kMiddle - out * 0.8f;
  const float foot = kRing * (lit ? 0.93f : 0.98f);
  // The room's light comes from the top left.
  const float lx = -0.62f / std::hypot(0.62f, 0.78f), ly = -0.78f / std::hypot(0.62f, 0.78f);

  juce::Image img(juce::Image::ARGB, size, size, true);
  juce::Image::BitmapData to(img, juce::Image::BitmapData::writeOnly);
  for (int row = 0; row < size; ++row)
    for (int column = 0; column < size; ++column) {
      const float x = (static_cast<float>(column) + 0.5f) * kSquare / static_cast<float>(size);
      const float y = (static_cast<float>(row) + 0.5f) * kSquare / static_cast<float>(size);
      const auto disc = [&](float cx, float cy, float r) { return unit((r - std::hypot(x - cx, y - cy)) / 0.3f + 0.5f); };
      const float d = std::hypot(x - kMiddle, y - kMiddle);
      Point p;

      // The shadow on the wood, gone before the picture's edge, and the lamp's
      // light on it.
      const float soft = lit ? 5.0f : 3.0f;
      const float shadow = unit((foot + 3.0f + soft / 2.0f - std::hypot(x - footX - 1.2f - out * 0.6f, y - footY - 1.8f - out * 0.95f)) / soft);
      p.over(std::pow(shadow, 1.5f) * (lit ? 0.22f : 0.36f) * unit((64.6f - std::max(x, y)) / 4.0f), {0.0f, 0.0f, 0.0f});
      if (lit) {
        const float away = std::max(0.0f, d - kRing);
        p.over(std::exp(-away * away / 30.0f) * 0.88f * unit((32.4f - d) / 3.5f), look.spill);
      }

      // The knob's side, from the wood to the ring. The ring covers the rest.
      constexpr int kSteps = 40;
      if (d > kRing - 0.5f)
        for (int i = 0; i <= kSteps; ++i) {
          const float t = static_cast<float>(i) / kSteps;
          const float cx = footX + (kMiddle - footX) * t, cy = footY + (kMiddle - footY) * t;
          const float cover = disc(cx, cy, foot + (kRing - foot) * t);
          if (cover <= 0.0f) continue;
          const float towards = ((x - cx) * lx + (y - cy) * ly) / std::max(std::hypot(x - cx, y - cy), 1.0e-3f);
          p.over(cover, look.side * ((0.62f + 0.3f * t) * (1.0f + 0.45f * towards)));
        }

      // The ring, rounded: its outer half faces the room, its inner half the
      // cap.
      const float along = (x - kMiddle) * lx + (y - kMiddle) * ly;
      const float towards = along / std::max(d, 1.0e-3f);
      const float u = unit((d - kCap) / (kRing - kCap));
      const float facing = (u - 0.5f) * 2.0f;
      Rgb ring = look.ring * (0.80f + 0.42f * towards * facing + 0.10f * (1.0f - facing * facing));
      if (lit) {
        const float lip = 1.25f * std::pow(1.0f - u, 1.5f) * unit(0.35f - 0.75f * facing) / 255.0f;
        const Rgb glow = look.ring * 0.55f + 70.0f;
        ring = ring + Rgb{glow.r * look.edge.r, glow.g * look.edge.g, glow.b * look.edge.b} * lip;
      }
      p.over(disc(kMiddle, kMiddle, kRing), ring);
      p.over(disc(kMiddle, kMiddle, kCap + 0.9f), lit ? look.edge * 0.92f : look.side * 0.3f);  // the gap round the cap

      // The cap, with a narrow bevel and the room's faint reflection.
      const float q = unit(d / kCap);
      const float bevel = unit((q - 0.84f) / 0.16f);
      const float gx = (x - kMiddle + 6.0f) / 9.0f, gy = (y - kMiddle + 10.0f) / 4.2f;
      const float gloss = std::exp(-(gx * gx + gy * gy));
      Rgb cap;
      if (lit) {
        const float k = std::pow(q, 2.6f);
        cap = (look.core * (1.0f - k) + look.edge * k) * (1.0f + 0.05f * towards * bevel - 0.10f * bevel) + gloss * 8.0f;
      } else {
        cap = look.plastic * (0.74f * (1.0f + 0.07f * along / kCap + 0.30f * towards * bevel)) + gloss * 22.0f;
      }
      p.over(disc(kMiddle, kMiddle, kCap), cap);

      const auto byte = [](float v) { return static_cast<juce::uint8>(std::clamp(v + 0.5f, 0.0f, 255.0f)); };
      to.setPixelColour(column, row, juce::Colour(byte(p.c.r), byte(p.c.g), byte(p.c.b), byte(p.a * 255.0f)));
    }
  return img;
}

}  // namespace mp::synth
