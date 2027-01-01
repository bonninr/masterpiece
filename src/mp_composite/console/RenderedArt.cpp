#include "RenderedArt.h"

#include "MasterArt.h"

#include <juce_graphics/juce_graphics.h>

#include <array>
#include <atomic>
#include <cmath>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace composite {

namespace {

// Light, linear, colour times cover.
struct Pixel {
  float r = 0, g = 0, b = 0, a = 0;
};

struct Picture {
  int w = 0, h = 0;
  std::vector<Pixel> px;
  Pixel& at(int x, int y) { return px[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)]; }
  const Pixel& at(int x, int y) const { return px[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)]; }
};

float toLinear(float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }
float toScreen(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
}

const std::array<float, 256>& linearTable() {
  static const std::array<float, 256> t = [] {
    std::array<float, 256> x{};
    for (size_t i = 0; i < 256; ++i) x[i] = toLinear(static_cast<float>(i) / 255.0f);
    return x;
  }();
  return t;
}

Picture fromImage(const juce::Image& source, bool raw) {
  const juce::Image image = source.convertedToFormat(juce::Image::ARGB);
  const juce::Image::BitmapData d(image, juce::Image::BitmapData::readOnly);
  Picture p{image.getWidth(), image.getHeight(), {}};
  p.px.resize(static_cast<size_t>(p.w) * static_cast<size_t>(p.h));
  const auto& lin = linearTable();
  for (int y = 0; y < p.h; ++y)
    for (int x = 0; x < p.w; ++x) {
      const juce::Colour c = d.getPixelColour(x, y);
      const float a = c.getFloatAlpha();
      if (raw) p.at(x, y) = {c.getFloatRed() * a, c.getFloatGreen() * a, c.getFloatBlue() * a, a};
      else p.at(x, y) = {lin[c.getRed()] * a, lin[c.getGreen()] * a, lin[c.getBlue()] * a, a};
    }
  return p;
}

juce::Image toImage(const Picture& p) {
  juce::Image image(juce::Image::ARGB, p.w, p.h, true, juce::SoftwareImageType());
  juce::Image::BitmapData d(image, juce::Image::BitmapData::writeOnly);
  const auto byte = [](float v) { return static_cast<juce::uint8>(juce::roundToInt(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
  for (int y = 0; y < p.h; ++y)
    for (int x = 0; x < p.w; ++x) {
      const Pixel& q = p.at(x, y);
      if (q.a <= 0.002f) continue;
      d.setPixelColour(x, y, juce::Colour(byte(toScreen(q.r / q.a)), byte(toScreen(q.g / q.a)), byte(toScreen(q.b / q.a)), byte(q.a)));
    }
  return image;
}

// Lanczos, three lobes, wide enough for the reduction: sharp and without the
// shimmer a plain scaling of a photograph leaves.
Picture scaled(const Picture& p, int w, int h) {
  if (p.w == w && p.h == h) return p;
  struct Tap {
    int first = 0;
    std::vector<float> weight;
  };
  const auto taps = [](int from, int to) {
    std::vector<Tap> all(static_cast<size_t>(to));
    const double ratio = static_cast<double>(from) / to, wide = std::max(1.0, ratio), reach = 3.0 * wide;
    for (int i = 0; i < to; ++i) {
      const double centre = (i + 0.5) * ratio - 0.5;
      const int a = static_cast<int>(std::ceil(centre - reach)), b = static_cast<int>(std::floor(centre + reach));
      Tap& t = all[static_cast<size_t>(i)];
      t.first = std::max(0, a);
      const int last = std::min(from - 1, b);
      t.weight.assign(static_cast<size_t>(std::max(1, last - t.first + 1)), 0.0f);
      double sum = 0;
      for (int k = a; k <= b; ++k) {
        const double x = (k - centre) / wide;
        const double pi = 3.14159265358979323846;
        const double v = std::abs(x) < 1e-9 ? 1.0 : std::abs(x) >= 3.0 ? 0.0 : 3.0 * std::sin(pi * x) * std::sin(pi * x / 3.0) / (pi * pi * x * x);
        const int at = std::clamp(k, t.first, last);
        t.weight[static_cast<size_t>(at - t.first)] += static_cast<float>(v);
        sum += v;
      }
      for (float& v : t.weight) v = static_cast<float>(v / sum);
    }
    return all;
  };
  const auto across = taps(p.w, w), down = taps(p.h, h);
  Picture mid{w, p.h, std::vector<Pixel>(static_cast<size_t>(w) * static_cast<size_t>(p.h))};
  for (int y = 0; y < p.h; ++y)
    for (int x = 0; x < w; ++x) {
      Pixel s;
      const Tap& t = across[static_cast<size_t>(x)];
      for (size_t k = 0; k < t.weight.size(); ++k) {
        const Pixel& q = p.at(t.first + static_cast<int>(k), y);
        const float f = t.weight[k];
        s.r += q.r * f, s.g += q.g * f, s.b += q.b * f, s.a += q.a * f;
      }
      mid.at(x, y) = s;
    }
  Picture out{w, h, std::vector<Pixel>(static_cast<size_t>(w) * static_cast<size_t>(h))};
  for (int y = 0; y < h; ++y) {
    const Tap& t = down[static_cast<size_t>(y)];
    for (int x = 0; x < w; ++x) {
      Pixel s;
      for (size_t k = 0; k < t.weight.size(); ++k) {
        const Pixel& q = mid.at(x, t.first + static_cast<int>(k));
        const float f = t.weight[k];
        s.r += q.r * f, s.g += q.g * f, s.b += q.b * f, s.a += q.a * f;
      }
      s.a = std::clamp(s.a, 0.0f, 1.0f);
      s.r = std::max(0.0f, s.r), s.g = std::max(0.0f, s.g), s.b = std::max(0.0f, s.b);
      out.at(x, y) = s;
    }
  }
  return out;
}

struct Ink {
  float r, g, b;
};
// Round the keys, their bed.
constexpr int kBedX = 15, kBedY = 7;

Ink inkOf(juce::Colour c) {
  const auto& lin = linearTable();
  return {lin[c.getRed()], lin[c.getGreen()], lin[c.getBlue()]};
}

// A master in its two lights, with its mask and where its face is.
struct Master {
  Picture light, dark, mask;
  bool tinted = false;
  juce::Rectangle<int> face;
};

juce::Typeface::Ptr typeface(const char* name) {
  int size = 0;
  const char* data = MasterArt::getNamedResource(name, size);
  return data != nullptr ? juce::Typeface::createSystemTypefaceFor(data, static_cast<size_t>(size)) : nullptr;
}

juce::Font fontAt(const juce::Typeface::Ptr& face, float height) {
  return juce::Font(face != nullptr ? juce::FontOptions(face).withHeight(height) : juce::FontOptions(height));
}

// Words common on stops, for a name too long for its control. Tried only
// when the whole name would be too small to read.
juce::String shorter(const juce::String& name) {
  static const std::pair<const char*, const char*> words[] = {
      {"Principal", "Princ."},   {"Prinzipal", "Princ."}, {"Violoncello", "Cello"}, {"Harmonique", "Harm."}, {"harmonique", "harm."},
      {"Clairon", "Clair."},     {"Trompette", "Tromp."}, {"Trompete", "Tromp."},   {"Trumpet", "Trpt."},    {"Diapason", "Diap."},
      {"Fourniture", "Fourn."},  {"Bombarde", "Bomb."},   {"Contre", "C."},         {"Contra", "C."},        {"Double", "D."},
      {"Gedackt", "Ged."},       {"Gedeckt", "Ged."},     {"Rohrflöte", "Rohrfl."}, {"flöte", "fl."},        {"Clarinette", "Clar."},
      {"Clarinet", "Clar."},     {"Chimney Flute", "Ch. Fl."}, {"Octave", "Oct."},  {"Oktave", "Okt."},      {"Open", "Op."},
      {"Stopped", "St."},        {"Céleste", "Cél."},     {"céleste", "cél."},      {"Celeste", "Cel."},     {"Salicional", "Salic."},
      {"Geigen", "Gg."},         {"Horizontal", "Hor."},  {"en chamade", "ch."},    {"Tremulant", "Trem."},  {"Tremblant", "Trem."},
      {"Positif", "Pos."},       {"Pedal", "Ped."},       {"Récit", "Réc."},        {"Swell", "Sw."},        {"Great", "Gt."},
      {"Choir", "Ch."},          {"Unison off", "U. off"}, {"Montre", "Montre"}};
  juce::String s = name;
  for (const auto& [from, to] : words) s = s.replace(juce::String::fromUTF8(from), juce::String::fromUTF8(to));
  return s;
}

std::vector<juce::StringArray> waysToBreak(const juce::String& name) {
  juce::StringArray words = juce::StringArray::fromTokens(name, " ", "");
  words.removeEmptyStrings();
  while (words.size() > 7) {  // the tail stays together
    words.set(words.size() - 2, words[words.size() - 2] + " " + words[words.size() - 1]);
    words.remove(words.size() - 1);
  }
  std::vector<juce::StringArray> ways;
  const int gaps = std::max(0, words.size() - 1);
  for (int bits = 0; bits < (1 << gaps); ++bits) {
    juce::StringArray lines;
    juce::String line = words.isEmpty() ? juce::String() : words[0];
    for (int i = 0; i < gaps; ++i) {
      if (((bits >> i) & 1) != 0) {
        lines.add(line);
        line = words[i + 1];
      } else {
        line << " " << words[i + 1];
      }
    }
    lines.add(line);
    if (lines.size() <= 3) ways.push_back(lines);
  }
  return ways;
}

struct Lettering {
  juce::StringArray lines;
  float height = 0;
};

// The largest letters that fit the face with some break of the name, the
// footage on a line of its own.
Lettering fitted(const juce::String& name, const juce::String& footage, const juce::Typeface::Ptr& face, float w, float h, bool round,
                 float most) {
  Lettering best;
  for (juce::StringArray lines : waysToBreak(name)) {
    if (footage.isNotEmpty()) lines.add(footage);
    lines.removeEmptyStrings();
    if (lines.isEmpty()) continue;
    const juce::Font unit = fontAt(face, 100.0f);
    std::vector<float> widths;
    for (const auto& l : lines) widths.push_back(juce::GlyphArrangement::getStringWidth(unit, l) / 100.0f);
    const float n = static_cast<float>(lines.size());
    for (float size = most; size > best.height && size > 1.0f; size *= 0.97f) {
      const float step = size * 0.92f, block = step * n;
      if (block > h) continue;
      bool fits = true;
      for (size_t i = 0; i < widths.size() && fits; ++i) {
        float room = w;
        if (round) {
          // Of a round face, the chord at the line's outer edge.
          const float top = std::abs(-block / 2 + step * static_cast<float>(i) + step * 0.15f);
          const float bottom = std::abs(-block / 2 + step * static_cast<float>(i + 1) - step * 0.15f);
          const float y = std::max(top, bottom) / (h / 2), chord = 1.0f - y * y;
          room = chord > 0 ? w * std::sqrt(chord) : 0.0f;
        }
        fits = widths[i] * size <= room;
      }
      if (fits) {
        best = {lines, size};
        break;
      }
    }
  }
  return best;
}

juce::Colour colourOf(const std::string& hex) {
  return hex.size() == 7 ? juce::Colour(0xff000000u | static_cast<juce::uint32>(juce::String(hex.substr(1)).getHexValue32()))
                         : juce::Colour(0xff8a8f98);
}

}  // namespace

struct RenderedArt::Shop {
  juce::File folder;
  int package = 0;
  bool writes = false;

  struct Order {
    std::string master;      // with its variant, without the state
    std::string file;        // without the state's ending; a stage's whole name
    int w = 0, h = 0;        // the picture's
    int beyondX = 0, beyondY = 0;  // of it outside the control
    juce::Colour ring;
    juce::Colour ink;
    juce::String name, footage;
    bool round = false;
    bool painted = true;     // a serif face in the painted manner
    std::vector<std::string> states;
  };
  std::map<std::string, Order> orders;  // by file
  std::set<std::string> kept;           // files a control uses

  std::mutex lock;
  std::map<std::string, std::shared_ptr<const Master>> masters;
  juce::Typeface::Ptr painted = typeface("CrimsonTextSemiBold_ttf"), plain = typeface("BarlowSemiCondensedMedium_ttf");

  // drawknob-0-off-l.png is linked in as drawknob0offl_png.
  static juce::String resourceOf(const std::string& name, const char* layer) {
    return juce::String(name).removeCharacters("-") + layer + "_png";
  }
  static bool drawn(const std::string& piece, const char* state) {
    int size = 0;
    return MasterArt::getNamedResource(resourceOf(piece + state, "l").toRawUTF8(), size) != nullptr;
  }
  // The variant asked for, or the first where the art has fewer.
  static std::string variant(const std::string& piece, int n) {
    const std::string name = piece + "-" + std::to_string(n);
    return drawn(name, "-off") ? name : piece + "-0";
  }

  std::shared_ptr<const Master> master(const std::string& name) {
    {
      const std::lock_guard<std::mutex> l(lock);
      if (const auto it = masters.find(name); it != masters.end()) return it->second;
    }
    const auto load = [&name](const char* layer, bool raw) {
      const juce::String resource = resourceOf(name, layer);
      int size = 0;
      const char* data = MasterArt::getNamedResource(resource.toRawUTF8(), size);
      return data != nullptr ? fromImage(juce::ImageFileFormat::loadFrom(data, static_cast<size_t>(size)), raw) : Picture{};
    };
    auto m = std::make_shared<Master>();
    if (name.rfind("round", 0) == 0) {
      *m = roundKnob(name.find("-trem-") != std::string::npos ? "03" : "01", name.size() > 3 && name.compare(name.size() - 3, 3, "-on") == 0);
    } else {
      m->light = load("l", false);
      m->dark = load("d", false);
      m->mask = load("m", true);
    }
    m->tinted = !m->dark.px.empty() && !m->mask.px.empty();
    int x0 = m->mask.w, y0 = m->mask.h, x1 = -1, y1 = -1;
    for (int y = 0; y < m->mask.h; ++y)
      for (int x = 0; x < m->mask.w; ++x)
        if (m->mask.at(x, y).g > 0.5f) x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y);
    if (x1 >= x0) m->face = {x0, y0, x1 - x0 + 1, y1 - y0 + 1};
    const std::lock_guard<std::mutex> l(lock);
    return masters.emplace(name, std::move(m)).first->second;
  }

  // Masterpiece's own knob, its silver ring taking the division's colour,
  // enlarged so that the letters are cut finer than its pixels.
  static Master roundKnob(const char* face, bool on) {
    const auto part = [on](const char* number) {
      int size = 0;
      const juce::String resource = juce::String("GOStockdrawstop") + number + (on ? "_on_png" : "_off_png");
      const char* data = MasterArt::getNamedResource(resource.toRawUTF8(), size);
      return data != nullptr ? fromImage(juce::ImageFileFormat::loadFrom(data, static_cast<size_t>(size)), false) : Picture{};
    };
    Master m;
    Picture knob = part(face);
    const Picture silver = part("06");
    if (knob.px.empty() || silver.w != knob.w || silver.h != knob.h) return m;
    const float middle = static_cast<float>(knob.w - 1) / 2.0f, faceTo = 27.0f / 65.0f * static_cast<float>(knob.w);
    Picture mask{knob.w, knob.h, std::vector<Pixel>(knob.px.size())};
    for (int y = 0; y < knob.h; ++y)
      for (int x = 0; x < knob.w; ++x) {
        const float r = std::hypot(static_cast<float>(x) - middle, static_cast<float>(y) - middle);
        const float inside = std::clamp(faceTo + 0.5f - r, 0.0f, 1.0f);
        const Pixel &a = knob.at(x, y), &b = silver.at(x, y);
        const auto ring = [&](float v) { return std::min(b.a, 1.9f * v); };
        knob.at(x, y) = {a.r * inside + ring(b.r) * (1 - inside), a.g * inside + ring(b.g) * (1 - inside),
                         a.b * inside + ring(b.b) * (1 - inside), a.a * inside + b.a * (1 - inside)};
        mask.at(x, y) = {1 - inside, inside, 0.0f, 1.0f};
      }
    constexpr int kTimes = 4;
    m.light = scaled(knob, knob.w * kTimes, knob.h * kTimes);
    m.mask = scaled(mask, knob.w * kTimes, knob.h * kTimes);
    m.dark = {m.light.w, m.light.h, std::vector<Pixel>(m.light.px.size())};
    return m;
  }

  Picture make(const Order& o, const std::string& state) {
    const auto m = master(o.master + (state.empty() ? std::string() : "-" + state));
    if (m->light.px.empty()) return {};
    if (!m->tinted) return scaled(m->light, o.w, o.h);
    const int w = m->light.w, h = m->light.h;
    juce::Image letters(juce::Image::SingleChannel, w, h, true, juce::SoftwareImageType());
    if (o.name.isNotEmpty() || o.footage.isNotEmpty()) {
      const float mw = static_cast<float>(m->face.getWidth()), mh = static_cast<float>(m->face.getHeight());
      // Letters of the finished control, in its own pixels.
      const float perPixel = static_cast<float>(w) / static_cast<float>(o.w);
      const auto& face = o.painted && o.w - 2 * o.beyondX >= 44 ? painted : plain;
      // The round knob's face runs up to its ring.
      const bool rim = o.master.rfind("round", 0) == 0;
      const float roomW = mw * (rim ? 0.82f : o.round ? 0.93f : 0.90f), roomH = mh * (rim ? 0.80f : o.round ? 0.86f : 0.88f);
      const float most = mh * (o.footage.isEmpty() && o.name.length() <= 4 ? 0.62f : o.round ? (o.name.length() <= 5 ? 0.34f : 0.30f) : (o.name.length() <= 5 ? 0.42f : 0.36f));
      Lettering text = fitted(o.name, o.footage, face, roomW, roomH, o.round, most);
      if (text.height / perPixel < 9.0f)
        if (const juce::String less = shorter(o.name); less != o.name)
          if (Lettering other = fitted(less, o.footage, face, roomW, roomH, o.round, most); other.height > text.height) text = other;
      // Too small to read even so: the footage and the name's beginning.
      if (text.height / perPixel < 6.0f && o.name.length() > 6) {
        const juce::String less = shorter(o.name).upToFirstOccurrenceOf(" ", false, false).substring(0, 6);
        if (Lettering other = fitted(less, o.footage, face, roomW, roomH, o.round, most); other.height > text.height) text = other;
      }
      juce::Graphics g(letters);
      g.setColour(juce::Colours::white);
      g.setFont(fontAt(face, text.height));
      const float step = text.height * 0.92f;
      float y = static_cast<float>(m->face.getCentreY()) - step * static_cast<float>(text.lines.size()) / 2.0f;
      for (const auto& line : text.lines) {
        // Drawn twice, a part of a finished pixel apart: thin strokes go
        // pale as the picture is made smaller.
        for (const float side : {-0.22f, 0.22f})
          g.drawText(line, juce::Rectangle<float>(static_cast<float>(m->face.getX()) - mw + side * perPixel, y, mw * 3.0f, step),
                     juce::Justification::centred, false);
        y += step;
      }
    }
    const juce::Image::BitmapData text(letters, juce::Image::BitmapData::readOnly);
    const Ink ring = inkOf(o.ring), ink = inkOf(o.ink);
    // Seen from the front a stem says little: a knob pushed in lies in the
    // shade, a drawn one in the light.
    const bool stem = o.master.rfind("ivory", 0) == 0 || o.master.rfind("ringed", 0) == 0;
    const float lit = stem && state == "off" ? 0.55f : 1.0f;
    Picture out{w, h, std::vector<Pixel>(m->light.px.size())};
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x) {
        const Pixel &l = m->light.at(x, y), &d = m->dark.at(x, y), &k = m->mask.at(x, y);
        const float t = static_cast<float>(*text.getPixelPointer(x, y)) / 255.0f, rest = std::max(0.0f, 1.0f - k.r - k.g);
        const auto mix = [&](float light, float dark, float ringC, float inkC) {
          const float colour = k.r * ringC + k.g * (1.0f - t * (1.0f - inkC)) + rest;
          // Ink is dull: little of the face's shine shows on it, so a name
          // stays dark across a reflection.
          return lit * (dark * (1.0f - 0.85f * t * k.g) + colour * (light - dark));
        };
        out.at(x, y) = {mix(l.r, d.r, ring.r, ink.r), mix(l.g, d.g, ring.g, ink.g), mix(l.b, d.b, ring.b, ink.b), l.a};
      }
    return scaled(out, o.w, o.h);
  }

  // All wood, with nothing to see through.
  static bool isPhoto(const std::string& name) { return name == "oak" || name == "panel"; }
  static std::string fileOf(const Order& o, const std::string& state) {
    return o.file + (state.empty() ? "" : "-" + state) + (isPhoto(o.master) ? ".jpg" : ".png");
  }

  ArtImage take(Order o) {
    // Named by all that makes it, so an unchanged control keeps its file and
    // a changed one never meets a stale picture.
    const juce::String what = juce::String(artVersion()) + "|" + juce::String(o.master) + "|" + juce::String(o.w) + "x" + juce::String(o.h) + "|" +
                              o.ring.toString() + "|" + o.ink.toString() + "|" + o.name + "|" + o.footage;
    o.file = "console/" + o.master + "-" + juce::String::toHexString(what.hashCode64()).toStdString();
    ArtImage a{package, o.w, o.h, {}, o.beyondX, o.beyondY};
    for (const std::string& s : o.states) a.files.push_back(fileOf(o, s));
    kept.insert(a.files.begin(), a.files.end());
    orders.emplace(o.file, std::move(o));
    return a;
  }
  // Of the linked-in art, with a number to raise when the way it is put
  // together changes: new art never meets the pictures of the old.
  static juce::int64 artVersion() {
    static const juce::int64 v = [] {
      juce::String all("5");
      for (int i = 0; i < MasterArt::namedResourceListSize; ++i) {
        int size = 0;
        const char* data = MasterArt::getNamedResource(MasterArt::namedResourceList[i], size);
        juce::uint32 sum = 0;
        for (int k = 0; k < size; ++k) sum = sum * 16777619u + static_cast<juce::uint8>(data[k]);
        all << "|" << MasterArt::namedResourceList[i] << juce::String(sum);
      }
      return all.hashCode64();
    }();
    return v;
  }

  static bool writeImage(const juce::Image& image, const juce::File& to) {
    to.getParentDirectory().createDirectory();
    const juce::File part = to.withFileExtension("part");
    part.deleteFile();
    {
      juce::FileOutputStream out(part);
      juce::PNGImageFormat png;
      juce::JPEGImageFormat jpeg;
      jpeg.setQuality(0.92f);
      const bool photo = to.hasFileExtension("jpg");
      if (!out.openedOk() || !(photo ? jpeg.writeImageToStream(image, out) : png.writeImageToStream(image, out))) return false;
    }
    return part.moveFileTo(to);
  }

  juce::Image wood(const char* resource) const {
    int size = 0;
    const char* data = MasterArt::getNamedResource(resource, size);
    return data != nullptr ? juce::ImageFileFormat::loadFrom(data, static_cast<size_t>(size)) : juce::Image();
  }

  juce::Image backgroundImage(const ConsoleLayout& page) const;
  // Its pieces, on whatever is there.
  void tiled(juce::Graphics& g, const juce::Image& tile, juce::Rectangle<int> r, float scale, juce::Colour over) const;
  void page(juce::Graphics& g, juce::Rectangle<int> r) const;
  void panel(juce::Graphics& g, juce::Rectangle<int> r) const;
  void plate(juce::Graphics& g, juce::Rectangle<float> r) const;
  void desk(juce::Graphics& g, juce::Rectangle<int> r) const;
  void keybed(juce::Graphics& g, juce::Rectangle<int> keys, bool pedal) const;
  juce::Image partImage(const std::string& name, int width, int height) const;

  // What pageImage() made last, for the next one.
  std::map<std::string, juce::Image> made;
  juce::Image behind;
  juce::int64 behindKey = 0;

  // All the background shows, as one number.
  static juce::int64 pageKey(const ConsoleLayout& page) {
    juce::String text;
    text << page.width << "x" << page.height;
    const auto box = [&text](const Box& b) { text << "," << b.x << "," << b.y << "," << b.w << "," << b.h; };
    for (const Block& b : page.blocks) {
      text << "|" << juce::String::fromUTF8(b.title.c_str()) << b.colour << b.titleHeight;
      box(b.box);
    }
    text << "|" << juce::String::fromUTF8(page.deskTitle.c_str());
    box(page.desk);
    for (const ConsoleKey& k : page.keys) box(k.box);
    for (const Control& c : page.controls)
      if (c.what == Control::What::Shoe) {
        text << "|" << juce::String::fromUTF8(c.label.c_str());
        box(c.box);
      }
    return text.hashCode64();
  }

  template <typename Work>
  static void onEveryCore(size_t count, Work work) {
    std::atomic<size_t> next{0};
    std::vector<std::thread> workers;
    const size_t many = std::min<size_t>(count, std::clamp(std::thread::hardware_concurrency(), 1u, 16u));
    for (size_t i = 0; i < many; ++i)
      workers.emplace_back([&] {
        for (size_t n = next++; n < count; n = next++) work(n);
      });
    for (std::thread& t : workers) t.join();
  }
};

RenderedArt::RenderedArt() : shop_(std::make_unique<Shop>()) {}
RenderedArt::~RenderedArt() = default;

void RenderedArt::begin(const std::string& folder, int package) {
  shop_->writes = !folder.empty();
  shop_->folder = folder.empty() ? juce::File() : juce::File(juce::String::fromUTF8(folder.c_str()));
  shop_->package = package;
  shop_->orders.clear();
  shop_->kept.clear();
}

ArtImage RenderedArt::control(const Control& c) {
  using What = Control::What;
  Shop::Order o;
  o.w = c.box.w;
  o.h = c.box.h;
  if (c.what == What::Shoe) {
    ArtImage all{shop_->package, o.w, o.h, {}};
    for (int i = 0; i < 18; ++i) {
      char name[16];
      std::snprintf(name, sizeof name, "shoe-%02d", i);
      Shop::Order stage = o;
      stage.master = name;
      stage.states = {""};
      all.files.push_back(shop_->take(std::move(stage)).files.front());
    }
    return all;
  }
  o.states = {"off", "on"};
  o.ring = colourOf(c.colour);
  o.ink = c.reed ? juce::Colour(0xff8e1410) : juce::Colour(0xff17120e);
  o.name = juce::String::fromUTF8(c.label.c_str());
  o.footage = juce::String::fromUTF8(c.footage.c_str());
  if (c.style == "piston") {
    o.master = Shop::variant("piston", 0);
    o.round = true;
    o.painted = false;
  } else if (c.style == "round") {
    o.master = c.what == What::Tremulant ? "round-trem" : "round-stop";
    o.round = true;
  } else if (c.style == "ivory" || c.style == "ringed") {
    // Seen from before the middle of the page: a picture for each part of it.
    o.master = c.style + "-" + std::to_string(c.viewX) + std::to_string(c.viewY);
    if (!Shop::drawn(o.master, "-off")) o.master = c.style + "-21";
    // The picture is half as large again as the control, for its shadow.
    o.beyondX = c.box.w / 4;
    o.beyondY = c.box.h / 4;
    o.w += 2 * o.beyondX;
    o.h += 2 * o.beyondY;
    o.round = true;
  } else {
    const std::string piece = c.style == "tablet" ? c.style : "tab";
    // Neighbours are numbered one after the other: no two alike in a row.
    o.master = Shop::variant(piece, (c.ref + (c.what == What::Coupler ? c.ref / 10 : 0)) % 4);
    o.painted = piece != "tablet";
  }
  return shop_->take(std::move(o));
}

juce::Image RenderedArt::keyImage(const ConsoleKey& k, bool on) {
  Shop::Order o;
  o.w = k.box.w;
  o.h = k.box.h;
  const bool sharp = k.shape == "Sharp";
  o.master = Shop::variant(std::string(k.pedal ? "pedal" : "") + (sharp ? "sharp" : "natural"), k.note % (sharp ? 2 : 3));
  const Picture p = shop_->make(o, on ? "on" : "off");
  return p.px.empty() ? juce::Image() : toImage(p);
}

ArtImage RenderedArt::key(const ConsoleKey& k) {
  Shop::Order o;
  o.w = k.box.w;
  o.h = k.box.h;
  o.states = {"off", "on"};
  const bool sharp = k.shape == "Sharp";
  o.master = std::string(k.pedal ? "pedal" : "") + (sharp ? "sharp" : "natural");
  o.master = Shop::variant(o.master, k.note % (sharp ? 2 : 3));
  return shop_->take(std::move(o));
}

void RenderedArt::Shop::tiled(juce::Graphics& g, const juce::Image& tile, juce::Rectangle<int> r, float scale, juce::Colour over) const {
  if (tile.isValid()) {
    const juce::Graphics::ScopedSaveState s(g);
    g.reduceClipRegion(r);
    g.setFillType(juce::FillType(tile, juce::AffineTransform::scale(scale).translated(static_cast<float>(r.getX() * 0.37f), static_cast<float>(r.getY()))));
    g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
    g.fillRect(r);
  }
  g.setColour(over);
  g.fillRect(r);
}

void RenderedArt::Shop::page(juce::Graphics& g, juce::Rectangle<int> r) const {
  tiled(g, wood("oak_jpg"), r, 0.55f, juce::Colour(0x00000000));
  // The room's light falls from the upper left.
  g.setGradientFill(juce::ColourGradient(juce::Colour(0x14fff0d8), 0.0f, 0.0f, juce::Colour(0x66000000), static_cast<float>(r.getWidth()),
                                         static_cast<float>(r.getHeight()), false));
  g.fillRect(r);
}

// A panel of veneer let into the oak, flush with it, a black line round it.
void RenderedArt::Shop::panel(juce::Graphics& g, juce::Rectangle<int> r) const {
  tiled(g, wood("rosewood_jpg"), r, 0.5f, juce::Colour(0x38000000));
  g.setColour(juce::Colour(0xff100b08));
  g.drawRect(r, 1);
  g.drawRect(r.reduced(4), 2);
}

// The small ivory plate for a name.
void RenderedArt::Shop::plate(juce::Graphics& g, juce::Rectangle<float> r) const {
  for (int i = 3; i > 0; --i) {
    g.setColour(juce::Colours::black.withAlpha(0.16f));
    g.fillRoundedRectangle(r.translated(static_cast<float>(i) * 0.7f, static_cast<float>(i)), 3.0f);
  }
  g.setGradientFill(juce::ColourGradient(juce::Colour(0xfff0e6cd), r.getX(), r.getY(), juce::Colour(0xffcfc2a2), r.getRight(), r.getBottom(), false));
  g.fillRoundedRectangle(r, 2.5f);
  g.setColour(juce::Colour(0x90ffffff));
  g.drawLine(r.getX() + 2, r.getY() + 0.8f, r.getRight() - 2, r.getY() + 0.8f, 0.8f);
}

// The desk: a lighter board that leans back, its ledge under it.
void RenderedArt::Shop::desk(juce::Graphics& g, juce::Rectangle<int> r) const {
  const juce::Image oak = wood("oak_jpg");
  const juce::Rectangle<int> ledge = r.withTop(r.getBottom() - 12), board = r.withTrimmedBottom(12).reduced(14, 0);
  for (int i = 6; i > 0; --i) {
    g.setColour(juce::Colours::black.withAlpha(0.07f));
    g.fillRect(board.expanded(i, 0).translated(2, i));
    g.fillRect(ledge.translated(0, i));
  }
  tiled(g, oak, board, 0.45f, juce::Colour(0x30401c08));
  g.setGradientFill(juce::ColourGradient(juce::Colour(0x30fff0d0), 0.0f, static_cast<float>(board.getY()), juce::Colour(0x50000000), 0.0f,
                                         static_cast<float>(board.getBottom()), false));
  g.fillRect(board);
  g.setColour(juce::Colour(0x70000000));
  g.drawRect(board, 1);
  g.drawRect(board.reduced(12), 1);
  g.setColour(juce::Colour(0x30ffe8c0));
  g.drawRect(board.reduced(13), 1);
  tiled(g, oak, ledge, 0.45f, juce::Colour(0x20401c08));
  g.setColour(juce::Colour(0x50fff0d0));
  g.fillRect(ledge.getX(), ledge.getY(), ledge.getWidth(), 2);
  g.setColour(juce::Colour(0x80000000));
  g.fillRect(ledge.getX(), ledge.getBottom() - 1, ledge.getWidth(), 1);
}

// A dark bed behind the keys, with its cheeks; boards under the pedals.
void RenderedArt::Shop::keybed(juce::Graphics& g, juce::Rectangle<int> keys, bool pedal) const {
  const juce::Image rose = wood("rosewood_jpg");
  const juce::Rectangle<int> cheeks = keys.expanded(12, 3);
  g.setColour(juce::Colours::black.withAlpha(0.35f));
  g.fillRoundedRectangle(cheeks.toFloat().translated(2.0f, 3.0f), 3.0f);
  tiled(g, rose, cheeks, 0.4f, juce::Colour(0x30000000));
  if (pedal) {
    const juce::Rectangle<int> boards = keys.expanded(3, 2);
    tiled(g, rose, boards, 0.5f, juce::Colour(0x18ffd0a0));
    // Darker towards the knee board, where the light does not reach.
    g.setGradientFill(juce::ColourGradient(juce::Colour(0x70000000), 0.0f, static_cast<float>(boards.getY()), juce::Colour(0x10000000), 0.0f,
                                           static_cast<float>(boards.getY() + boards.getHeight() / 2), false));
    g.fillRect(boards);
    g.setColour(juce::Colour(0x90000000));
    g.drawRect(boards, 1);
    return;
  }
  g.setColour(juce::Colour(0xff0d0a08));
  g.fillRect(keys.expanded(1, 2));
  // Red felt behind the keys.
  g.setColour(juce::Colour(0xff5a1512));
  g.fillRect(keys.getX(), keys.getY() - 2, keys.getWidth(), 2);
}

juce::Image RenderedArt::Shop::partImage(const std::string& name, int width, int height) const {
  juce::Image image(isPhoto(name) ? juce::Image::RGB : juce::Image::ARGB, width, height, true, juce::SoftwareImageType());
  juce::Graphics g(image);
  const juce::Rectangle<int> all = image.getBounds();
  if (name == "oak") page(g, all);
  else if (name == "panel") panel(g, all);
  else if (name == "plate") plate(g, all.toFloat().withTrimmedRight(3.0f).withTrimmedBottom(4.0f));
  else if (name == "desk") desk(g, all.withTrimmedBottom(6));
  else keybed(g, all.reduced(kBedX, kBedY), name == "boards");
  return image;
}

juce::Image RenderedArt::Shop::backgroundImage(const ConsoleLayout& page) const {
  juce::Image image(juce::Image::RGB, page.width, page.height, true, juce::SoftwareImageType());
  juce::Graphics g(image);
  const auto rect = [](const Box& b) { return juce::Rectangle<int>(b.x, b.y, b.w, b.h); };
  this->page(g, image.getBounds());
  for (const Block& b : page.blocks) {
    const juce::Rectangle<int> r = rect(b.box);
    panel(g, r);
    g.setColour(juce::Colour(0x24ffe2b8));
    g.fillRect(r.getX(), r.getBottom(), r.getWidth(), 1);
    g.fillRect(r.getRight(), r.getY(), 1, r.getHeight());
    if (b.title.empty()) continue;
    // Its name, a line of the division's colour under it.
    const juce::Font font = fontAt(painted, 16.0f);
    const juce::String title = juce::String::fromUTF8(b.title.c_str());
    const int w = std::min(r.getWidth() - 12, juce::roundToInt(juce::GlyphArrangement::getStringWidth(font, title)) + 24);
    const juce::Rectangle<float> at = juce::Rectangle<int>(r.getCentreX() - w / 2, r.getY() + 5, w, std::max(14, b.titleHeight - 4)).toFloat();
    plate(g, at);
    g.setColour(colourOf(b.colour));
    g.fillRect(at.reduced(5.0f, 0.0f).removeFromBottom(3.0f).withHeight(1.6f));
    g.setFont(font);
    g.setColour(juce::Colour(0xff17120e));
    g.drawText(title, at, juce::Justification::centred, true);
  }

  if (page.desk.h > 0) {
    desk(g, rect(page.desk));
    const juce::Rectangle<int> board = rect(page.desk).withTrimmedBottom(12).reduced(14, 0);
    if (!page.deskTitle.empty() && board.getHeight() >= 60) {
      const juce::Font font = fontAt(painted, juce::jlimit(18.0f, 34.0f, static_cast<float>(board.getHeight()) * 0.14f));
      const juce::Rectangle<int> at = board.reduced(24, 16);
      g.setFont(font);
      g.setColour(juce::Colour(0x60ffe8c0));
      g.drawFittedText(juce::String::fromUTF8(page.deskTitle.c_str()), at.translated(0, 1), juce::Justification::centred, 2, 0.6f);
      g.setColour(juce::Colour(0xe0201008));
      g.drawFittedText(juce::String::fromUTF8(page.deskTitle.c_str()), at, juce::Justification::centred, 2, 0.6f);
    }
  }

  std::map<int, juce::Rectangle<int>> beds;
  std::set<int> pedals;
  for (const ConsoleKey& k : page.keys) {
    const juce::Rectangle<int> r = rect(k.box);
    if (k.pedal) pedals.insert(k.division);
    const auto it = beds.find(k.division);
    if (it == beds.end()) beds[k.division] = r;
    else it->second = it->second.getUnion(r);
  }
  for (const auto& [division, bed] : beds) keybed(g, bed, pedals.count(division) != 0);

  for (const Control& c : page.controls) {
    if (c.what != Control::What::Shoe) continue;
    g.setFont(fontAt(plain, 12.0f));
    g.setColour(juce::Colour(0xb0000000));
    const juce::Rectangle<int> under(c.box.x - 8, c.box.bottom() + 1, c.box.w + 16, 13);
    g.drawText(juce::String::fromUTF8(c.label.c_str()), under.translated(1, 1), juce::Justification::centred, true);
    g.setColour(juce::Colour(0xfff0e2c4));
    g.drawText(juce::String::fromUTF8(c.label.c_str()), under, juce::Justification::centred, true);
  }
  return image;
}

bool RenderedArt::isPart(const std::string& name) {
  return name == "oak" || name == "panel" || name == "desk" || name == "plate" || name == "keybed" || name == "boards";
}

juce::Image RenderedArt::partImage(const std::string& name, int width, int height) { return shop_->partImage(name, width, height); }

ArtImage RenderedArt::part(const std::string& name, int width, int height) {
  Shop::Order o;
  o.master = name;
  o.w = width;
  o.h = height;
  o.states = {""};
  return shop_->take(std::move(o));
}

ArtImage RenderedArt::background(const ConsoleLayout& page) {
  const juce::Image image = shop_->backgroundImage(page);
  // Named by its pixels, for the same reason as the controls.
  juce::int64 sum = 2;
  const juce::Image::BitmapData d(image, juce::Image::BitmapData::readOnly);
  for (int y = 0; y < d.height; ++y)
    for (const juce::uint8* p = d.getLinePointer(y); p < d.getLinePointer(y) + d.width * d.pixelStride; ++p) sum = sum * 1099511628211LL + *p;
  const std::string name = "console/page-" + juce::String::toHexString(sum).toStdString() + ".png";
  shop_->kept.insert(name);
  if (shop_->writes) {
    const juce::File to = shop_->folder.getChildFile(juce::String(name));
    if (!to.existsAsFile()) Shop::writeImage(image, to);
  }
  return {shop_->package, page.width, page.height, {name}};
}

bool RenderedArt::write(std::string& error) {
  Shop& s = *shop_;
  if (!s.writes) return true;
  std::vector<std::pair<const Shop::Order*, std::string>> jobs;
  for (const auto& [file, o] : s.orders)
    for (const std::string& state : o.states)
      if (!s.folder.getChildFile(juce::String(Shop::fileOf(o, state))).existsAsFile()) jobs.emplace_back(&o, state);
  std::atomic<int> bad{0};
  Shop::onEveryCore(jobs.size(), [&](size_t n) {
    const auto& [order, state] = jobs[n];
    const juce::File to = s.folder.getChildFile(juce::String(Shop::fileOf(*order, state)));
    if (isPart(order->master)) {
      if (!Shop::writeImage(s.partImage(order->master, order->w, order->h), to)) ++bad;
      return;
    }
    const Picture p = s.make(*order, state);
    if (p.px.empty() || !Shop::writeImage(toImage(p), to)) ++bad;
  });
  if (bad > 0) {
    error = std::to_string(bad) + " of them could not be made in " + s.folder.getFullPathName().toStdString();
    return false;
  }
  return true;
}

juce::Image RenderedArt::picture(const Control& c, bool on) {
  const ArtImage a = control(c);
  const auto it = shop_->orders.find(a.files.front().substr(0, a.files.front().size() - (c.what == Control::What::Shoe ? 4 : 8)));
  if (it == shop_->orders.end()) return {};
  const auto& o = it->second;
  const Picture p = shop_->make(o, o.states.size() < 2 ? o.states.front() : on ? "on" : "off");
  return p.px.empty() ? juce::Image() : toImage(p);
}

bool RenderedArt::finish(std::string& error) {
  Shop& s = *shop_;
  if (!write(error)) return false;
  if (!s.writes) return true;
  // The folder is the compiler's own: what no control uses goes.
  for (const juce::File& f : s.folder.getChildFile("console").findChildFiles(juce::File::findFiles, false, "*.png"))
    if (s.kept.count("console/" + f.getFileName().toStdString()) == 0) f.deleteFile();
  return true;
}

juce::Image RenderedArt::pageImage(const ConsoleLayout& page, bool on) {
  begin({}, 0);
  Shop& s = *shop_;
  std::vector<std::pair<std::string, juce::Point<int>>> placed;
  const auto place = [&](const ArtImage& a, const Box& b, size_t which) {
    placed.emplace_back(a.files[std::min(which, a.files.size() - 1)], juce::Point<int>(b.x - a.beyondX, b.y - a.beyondY));
  };
  for (const int layer : {0, 1})
    for (const ConsoleKey& k : page.keys)
      if ((k.shape == "Sharp" ? 1 : 0) == layer) place(key(k), k.box, 0);
  for (const Control& c : page.controls)
    place(control(c), c.box, c.what == Control::What::Shoe ? (on ? 17u : 6u) : on ? 1u : 0u);

  // Only what no earlier page of this art had is made.
  std::map<std::string, std::pair<const Shop::Order*, std::string>> wanted;
  for (const auto& [file, o] : s.orders)
    for (const std::string& state : o.states) wanted[Shop::fileOf(o, state)] = {&o, state};
  std::vector<std::string> jobs;
  std::map<std::string, juce::Image> kept;
  for (const auto& [file, at] : placed) {
    if (kept.count(file) != 0) continue;
    const auto it = s.made.find(file);
    kept[file] = it != s.made.end() ? it->second : juce::Image();
    if (it == s.made.end()) jobs.push_back(file);
  }
  std::vector<juce::Image> done(jobs.size());
  Shop::onEveryCore(jobs.size(), [&](size_t n) {
    const auto& [order, state] = wanted.at(jobs[n]);
    done[n] = toImage(s.make(*order, state));
  });
  for (size_t n = 0; n < jobs.size(); ++n) kept[jobs[n]] = done[n];
  s.made = std::move(kept);

  const juce::int64 behind = Shop::pageKey(page);
  if (s.behindKey != behind || s.behind.isNull()) {
    s.behind = s.backgroundImage(page).convertedToFormat(juce::Image::ARGB);
    s.behindKey = behind;
  }
  juce::Image image = s.behind.createCopy();
  juce::Graphics g(image);
  for (const auto& [file, at] : placed) g.drawImageAt(s.made.at(file), at.x, at.y);
  return image;
}

bool RenderedArt::drawPage(const ConsoleLayout& page, bool on, const std::string& pngFile) {
  return Shop::writeImage(pageImage(page, on), juce::File::getCurrentWorkingDirectory().getChildFile(juce::String::fromUTF8(pngFile.c_str())));
}

std::unique_ptr<ConsoleArt> artFor(const std::string& style) {
  if (style == "stock") return std::make_unique<StockArt>();
  return std::make_unique<RenderedArt>();
}

}  // namespace composite
