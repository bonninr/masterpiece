// How a voice sounds beside its recording: every element of a pipe that a
// definition states, and the length and level of its releases, each an offset
// from the recorded value. The same elements stand on the composite, an
// organ, a perspective, a division, a stop, a rank and a pipe, and add up.
#pragma once

#include "../doc/HwDocument.h"

#include <map>
#include <string>
#include <vector>

namespace composite {

enum class Element {
  Harmonics, Treble, TrebleFrom, TrebleWidth,
  ReleaseLevel, ReleaseDecay, ReleaseBlend,
  TremulantLevel, TremulantPitch, TremulantWander,
  WindLevel, WindPitch, WindHarmonics, AirFlow, WindDrift,
  Touch, TuningError, TremulantHarmonics, WindThirdHarmonic
};

struct ElementInfo {
  Element id;
  const char* key;    // in the composite's file
  const char* name;
  const char* group;  // Tone, Release, Tremulant, Wind, Touch
  const char* unit;
  double lowest, highest, step;
  const char* help;
  bool wind = false;    // moves only with the wind model of its organ
  bool played = true;   // false: written, and not played by Masterpiece yet
};
const std::vector<ElementInfo>& elements();
const ElementInfo& info(Element e);

class Sound {
 public:
  double get(Element e) const {
    const auto it = values_.find(e);
    return it != values_.end() ? it->second : 0.0;
  }
  void set(Element e, double v);
  void add(const Sound& o);
  // Takes over from `o` the elements of one group, or of all with none named,
  // those at 0 included.
  void take(const Sound& o, const std::string& group = {});
  bool plain() const { return values_.empty(); }
  void clear() { values_.clear(); }
  bool operator==(const Sound&) const = default;
  // "harmonics=1.5 release-decay=12"; empty for a plain one.
  std::string text() const;
  static Sound read(const std::string& text);

 private:
  std::map<Element, double> values_;  // none at 0
};

// Puts the elements into the rows of a pipe, of one of its layers and of one
// of its releases. A field the row leaves out counts as the format's default.
void shape(const Sound& s, Row& pipe);
void shapeLayer(const Sound& s, Row& layer);
void shapeRelease(const Sound& s, Row& release, int note);

}  // namespace composite
