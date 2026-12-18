#include "SynthOrgan.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstdlib>

namespace mastersynth::organ {
namespace {

std::string pipeKey(int i) {
  char b[16];
  std::snprintf(b, sizeof b, "Pipe%03d", i);
  return b;
}

// "49:2-2/3,61:4" -> {49: 2.667, 61: 4}
std::map<int, double> parseBreaks(const std::string& text) {
  std::map<int, double> out;
  size_t at = 0;
  while (at < text.size()) {
    auto comma = text.find(',', at);
    if (comma == std::string::npos) comma = text.size();
    const auto item = text.substr(at, comma - at);
    const auto colon = item.find(':');
    if (colon != std::string::npos) out[std::atoi(item.c_str())] = parseFeet(item.substr(colon + 1));
    at = comma + 1;
  }
  return out;
}

// A time factor: a positive number, else `fallback`.
float positiveOr(const std::string& text, float fallback) {
  const double v = std::atof(text.c_str());
  return v > 0.0 ? static_cast<float>(v) : fallback;
}

}  // namespace

std::string rankKeyOf(const std::string& fileName) {
  std::string s = fileName;
  std::replace(s.begin(), s.end(), '\\', '/');
  const auto last = s.find_last_of('/');
  if (last == std::string::npos) return s;
  const auto before = s.find_last_of('/', last - 1);
  return s.substr(before == std::string::npos || last == 0 ? 0 : before + 1);
}

bool writeSilentWav(const juce::File& file) {
  constexpr uint32_t kFrames = 16, kRate = 48000;
  std::string c;
  auto put16 = [&c](uint16_t v) { c.push_back(char(v & 0xff)); c.push_back(char(v >> 8)); };
  auto put32 = [&c](uint32_t v) { for (int b = 0; b < 4; ++b) c.push_back(char((v >> (8 * b)) & 0xff)); };
  c += "RIFF";
  put32(36 + kFrames * 2);
  c += "WAVEfmt ";
  put32(16); put16(1); put16(1); put32(kRate); put32(kRate * 2); put16(2); put16(16);
  c += "data";
  put32(kFrames * 2);
  c.append(kFrames * 2, '\0');
  return file.replaceWithData(c.data(), c.size());
}

static long long idOf(const std::string& stem) {
  uint64_t h = 1469598103934665603ull;
  for (unsigned char c : "mastersynth/" + stem) {
    h ^= c;
    h *= 1099511628211ull;
  }
  return 1000000000ll + static_cast<long long>(h % 1000000000ull);
}

Expanded expand(const juce::String& source, const StopTypes& types, const std::string& stem) {
  Expanded out;
  juce::StringArray lines;
  lines.addLines(source);
  std::vector<std::string> section;
  std::string style;  // [Organ] SynthStyle: how the whole organ is voiced
  auto flush = [&] {
    if (section.empty()) return;
    const std::string head = section.front();
    if (head == "[Organ]") {
      bool ownId = false;
      for (const auto& l : section) {
        if (l.rfind("SynthStyle=", 0) == 0) {
          style = l.substr(11);
          if (!types.knownStyle(style)) out.unknownTypes.push_back("style " + style);
          continue;
        }
        if (l.rfind("UniqueOrganID=", 0) == 0) ownId = true;
        out.odf += l + "\n";
      }
      // An ID from the file's name: the organ's saved settings are keyed by
      // it, and they must survive every edit of the source.
      if (!ownId) out.odf += "UniqueOrganID=" + std::to_string(idOf(stem)) + "\n";
      section.clear();
      return;
    }
    std::string type, breaksText, gainText;
    double footage = 0, level = 0;
    Voicing own;  // the rank's own voicing keys
    int rankNo = 0, first = 36, count = 0;
    if (head.rfind("[Rank", 0) == 0) rankNo = std::atoi(head.c_str() + 5);
    for (const auto& l : section) {
      const auto eq = l.find('=');
      if (eq == std::string::npos) continue;
      const auto k = l.substr(0, eq), v = l.substr(eq + 1);
      if (k == "StopType") type = v;
      else if (k == "Footage") footage = parseFeet(v);
      else if (k == "Breaks") breaksText = v;
      else if (k == "LevelDb") level = std::atof(v.c_str());
      else if (k == "TiltDb") own.tiltDb = static_cast<float>(std::atof(v.c_str()));
      else if (k == "EvenDb") own.evenDb = static_cast<float>(std::atof(v.c_str()));
      else if (k == "Harmonics") own.harmonics = std::max(0, std::atoi(v.c_str()));
      else if (k == "Attack") own.attack = positiveOr(v, 1.0f);
      else if (k == "ChiffDb") own.chiffDb = static_cast<float>(std::atof(v.c_str()));
      else if (k == "WindDb") own.windDb = static_cast<float>(std::atof(v.c_str()));
      else if (k == "CelesteCents") own.celesteCents = static_cast<float>(std::atof(v.c_str()));
      else if (k == "Release") own.release = positiveOr(v, 1.0f);
      else if (k == "FirstMidiNoteNumber") first = std::atoi(v.c_str());
      else if (k == "NumberOfLogicalPipes") count = std::atoi(v.c_str());
      else if (k == "Gain") gainText = v;
    }
    if (type.empty() || rankNo == 0) {
      for (const auto& l : section) out.odf += l + "\n";
      section.clear();
      return;
    }
    if (!types.known(type)) {
      out.unknownTypes.push_back(type);
      for (const auto& l : section) out.odf += l + "\n";
      section.clear();
      return;
    }
    if (!(footage > 0)) footage = 8.0;
    const auto breaks = parseBreaks(breaksText);
    auto feetAt = [&](int key) {
      double f = footage;
      for (const auto& [from, feet] : breaks)
        if (key >= from) f = feet;
      return f;
    };
    // The rank's level: its Gain, the source's LevelDb and the type's own.
    ms::PipeParams probe;
    float typeDb = 0;
    types.pipe(type, footage, first, probe, typeDb, style, &own);
    const double gain = (gainText.empty() ? -10.0 : std::atof(gainText.c_str())) + level + typeDb;
    for (const auto& l : section) {
      const auto eq = l.find('=');
      const auto k = eq == std::string::npos ? l : l.substr(0, eq);
      if (k == "StopType" || k == "Footage" || k == "Breaks" || k == "LevelDb" || k == "Gain" ||
          k == "HarmonicNumber" || k == "TiltDb" || k == "EvenDb" || k == "Harmonics" || k == "Attack" ||
          k == "ChiffDb" || k == "WindDb" || k == "CelesteCents" || k == "Release" || k.empty())
        continue;
      out.odf += l + "\n";
    }
    // GrandOrgue counts pitch in harmonics of 64': 8 is 8', 16 is 4', 24 is 2-2/3'.
    out.odf += "HarmonicNumber=" + std::to_string(std::lround(64.0 / footage)) + "\n";
    char gainLine[64];
    std::snprintf(gainLine, sizeof gainLine, "Gain=%.2f\n", gain);
    out.odf += gainLine;
    char file[32];
    std::snprintf(file, sizeof file, "Rank%03d.wav", rankNo);
    auto& rank = out.ranks[stem + "/" + file];
    for (int i = 0; i < count; ++i) {
      const int key = first + i;
      const double feet = feetAt(key);
      ms::PipeParams params;
      float unused = 0;
      if (!types.pipe(type, feet, key, params, unused, style, &own)) continue;
      rank[key] = params;
      out.odf += pipeKey(i + 1) + "=" + stem + "\\" + file + "\n";
      if (feet != footage)
        out.odf += pipeKey(i + 1) + "HarmonicNumber=" + std::to_string(std::lround(64.0 / feet)) + "\n";
    }
    out.odf += "\n";
    section.clear();
  };
  for (const auto& line : lines) {
    const std::string l = line.trimEnd().toStdString();
    if (!l.empty() && l[0] == '[') flush();
    if (l.empty() && section.empty()) {
      out.odf += "\n";
      continue;
    }
    if (section.empty() && (l.empty() || l[0] != '[')) {
      out.odf += l + "\n";
      continue;
    }
    section.push_back(l);
  }
  flush();
  return out;
}

}  // namespace mastersynth::organ
