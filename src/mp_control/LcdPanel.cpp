#include "LcdPanel.h"

#include <cstdio>

namespace mp {
namespace {

// Latin Extended-A, U+0100 to U+017F in order, folded to the letters a console
// panel can draw. A star is two letters: foldLatin() has them.
constexpr char kExtendedA[] =
    "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIi**JjKkkLlLlLlLlLlNnNnNnnNn"
    "OoOoOo**RrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";
static_assert(sizeof kExtendedA == 128 + 1);

// Latin-1, and the signs and spaces a name is typeset with, folded likewise.
// Organ names come from all over Europe.
const char* foldLatin(uint32_t cp) {
  switch (cp) {
    case 0xA0: case 0x2009: case 0x202F: return " ";
    case 0xAB: case 0xBB: case 0x201C: case 0x201D: case 0x201E: case 0x2033: return "\"";
    case 0xB4: case 0x2018: case 0x2019: case 0x201A: case 0x2032: return "'";
    case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: case 0x2212: return "-";
    case 0x2026: return "...";
    case 0xB7: return ".";
    case 0xD7: return "x";
    case 0xAA: return "a";
    case 0xBA: return "o";
    case 0xBC: return "1/4";
    case 0xBD: return "1/2";
    case 0xBE: return "3/4";
    case 0x2153: return "1/3";
    case 0x2154: return "2/3";
    case 0x2155: return "1/5";
    case 0x2156: return "2/5";
    case 0x2157: return "3/5";
    case 0x2158: return "4/5";
    case 0xC0: case 0xC1: case 0xC2: case 0xC3: case 0xC5: return "A";
    case 0xC4: return "Ae";
    case 0xC6: return "AE";
    case 0xC7: return "C";
    case 0xC8: case 0xC9: case 0xCA: case 0xCB: return "E";
    case 0xCC: case 0xCD: case 0xCE: case 0xCF: return "I";
    case 0xD1: return "N";
    case 0xD2: case 0xD3: case 0xD4: case 0xD5: case 0xD8: return "O";
    case 0xD6: return "Oe";
    case 0xD9: case 0xDA: case 0xDB: return "U";
    case 0xDC: return "Ue";
    case 0xDD: return "Y";
    case 0xDF: return "ss";
    case 0xE0: case 0xE1: case 0xE2: case 0xE3: case 0xE5: return "a";
    case 0xE4: return "ae";
    case 0xE6: return "ae";
    case 0xE7: return "c";
    case 0xE8: case 0xE9: case 0xEA: case 0xEB: return "e";
    case 0xEC: case 0xED: case 0xEE: case 0xEF: return "i";
    case 0xF1: return "n";
    case 0xF2: case 0xF3: case 0xF4: case 0xF5: case 0xF8: return "o";
    case 0xF6: return "oe";
    case 0xF9: case 0xFA: case 0xFB: return "u";
    case 0xFC: return "ue";
    case 0xFD: case 0xFF: return "y";
    case 0x0132: return "IJ";
    case 0x0133: return "ij";
    case 0x0152: return "OE";
    case 0x0153: return "oe";
    case 0x0218: return "S";
    case 0x0219: return "s";
    case 0x021A: return "T";
    case 0x021B: return "t";
    default: return nullptr;
  }
}

}  // namespace

std::string LcdPanels::toDisplayAscii(const std::string& utf8) {
  std::string out;
  out.reserve(utf8.size());
  for (size_t i = 0; i < utf8.size();) {
    const unsigned char c = static_cast<unsigned char>(utf8[i]);
    if (c < 0x80) {
      // Control characters would be read as command bytes by some panels and
      // as garbage by the rest.
      out.push_back(c >= 0x20 && c < 0x7F ? static_cast<char>(c) : ' ');
      ++i;
      continue;
    }
    // Decode one UTF-8 sequence. A malformed byte is dropped rather than
    // passed through, since passing it through is what breaks the message.
    uint32_t cp = 0;
    int len = 0;
    if ((c & 0xE0) == 0xC0) { cp = c & 0x1Fu; len = 2; }
    else if ((c & 0xF0) == 0xE0) { cp = c & 0x0Fu; len = 3; }
    else if ((c & 0xF8) == 0xF0) { cp = c & 0x07u; len = 4; }
    else { ++i; continue; }

    if (i + static_cast<size_t>(len) > utf8.size()) break;
    bool ok = true;
    for (int k = 1; k < len; ++k) {
      const unsigned char cc = static_cast<unsigned char>(utf8[i + k]);
      if ((cc & 0xC0) != 0x80) { ok = false; break; }
      cp = (cp << 6) | (cc & 0x3Fu);
    }
    i += static_cast<size_t>(len);
    if (!ok) continue;

    // An accent written after its letter: the letter is there already.
    if (cp >= 0x0300 && cp <= 0x036F) continue;
    if (cp >= 0x0100 && cp <= 0x017F && kExtendedA[cp - 0x0100] != '*') {
      out.push_back(kExtendedA[cp - 0x0100]);
      continue;
    }
    const char* folded = foldLatin(cp);
    if (folded == nullptr) folded = "?";
    // "2" and the sign for two thirds are 2 2/3, not 22/3.
    if (folded[1] == '/' && !out.empty() && out.back() >= '0' && out.back() <= '9') out.push_back(' ');
    out += folded;
  }
  return out;
}

std::string LcdPanels::renderLine(const LcdLine& line, const LcdState& state,
                                  int width) {
  if (width < 1) width = 1;
  std::string value;
  char buf[64];
  switch (line.field) {
    case LcdField::Literal:
      break;
    case LcdField::OrganName:
      value = state.organName;
      break;
    case LcdField::Temperament:
      value = state.temperament;
      break;
    case LcdField::CombinationSet:
      value = state.combinationSet;
      break;
    case LcdField::Combination:
      value = state.combination;
      break;
    case LcdField::Level:
    case LcdField::General: {
      // In full on a line of its own, short when the label leaves no room.
      const std::string& place = line.field == LcdField::Level ? state.combinationLevel : state.combinationGeneral;
      const std::string full = longPlace(place);
      value = toDisplayAscii(line.label).size() + full.size() <= static_cast<size_t>(width) ? full : place;
      break;
    }
    case LcdField::PitchHz:
      std::snprintf(buf, sizeof buf, "A=%.1f Hz", state.pitchHz);
      value = buf;
      break;
    case LcdField::Transpose:
      // The sign is the information. "+2" and "-2" are opposite instructions
      // and a bare "2" is ambiguous at a glance.
      std::snprintf(buf, sizeof buf, "%+d", state.transpose);
      value = state.transpose == 0 ? "0" : buf;
      break;
    case LcdField::StopsDrawn:
      std::snprintf(buf, sizeof buf, "%d", state.stopsDrawn);
      value = buf;
      break;
    case LcdField::CrescendoStep:
      std::snprintf(buf, sizeof buf, "%d", state.crescendoStep);
      value = buf;
      break;
  }

  std::string text = toDisplayAscii(line.label) + toDisplayAscii(value);
  // Truncate, then pad: a panel does not clear what it is not sent, so a
  // shorter value must overwrite the tail of the longer one it replaces.
  if (static_cast<int>(text.size()) > width)
    text.resize(static_cast<size_t>(width));
  text.append(static_cast<size_t>(width) - text.size(), ' ');
  return text;
}

std::string LcdPanels::longPlace(const std::string& shortPlace) {
  if (shortPlace.size() < 2) return shortPlace;
  const std::string number = shortPlace.substr(1);
  for (char c : number)
    if (c < '0' || c > '9') return shortPlace;
  switch (shortPlace[0]) {
    case 'L': return "Level " + number;
    case 'G': return "General " + number;
    case 'D': return "Divisional " + number;
    default: return shortPlace;
  }
}

bool LcdPanels::setHeader(const std::vector<uint8_t>& bytes) {
  if (bytes.empty() || bytes.size() > 8) return false;
  for (uint8_t b : bytes)
    if (b > 0x7F) return false;
  header_ = bytes;
  rendered_.clear();  // the console will need telling again
  return true;
}

SysexMessage LcdPanels::encode(int hardwareId, int lineIndex,
                               const std::string& text) const {
  SysexMessage m;
  m.reserve(header_.size() + text.size() + 4);
  m.push_back(0xF0);
  for (uint8_t b : header_) m.push_back(b);
  m.push_back(static_cast<uint8_t>(hardwareId & 0x7F));
  m.push_back(static_cast<uint8_t>(lineIndex & 0x7F));
  for (char c : text) {
    const unsigned char u = static_cast<unsigned char>(c);
    m.push_back(u < 0x80 ? u : static_cast<uint8_t>('?'));
  }
  m.push_back(0xF7);
  return m;
}

SysexMessage LcdPanels::encodeHauptwerk(const LcdPanel& panel, const std::string& text) {
  const int id = panel.hardwareId < 0 ? 0 : (panel.hardwareId > 16383 ? 16383 : panel.hardwareId);
  SysexMessage m{0xF0, 0x7D, 0x01, static_cast<uint8_t>(id & 0x7F), static_cast<uint8_t>(id >> 7),
                 static_cast<uint8_t>(panel.colour & 0x7F)};
  m.reserve(39);
  for (size_t i = 0; i < 32; ++i) {
    const unsigned char u = i < text.size() ? static_cast<unsigned char>(text[i]) : ' ';
    m.push_back(u < 0x80 ? u : static_cast<uint8_t>('?'));
  }
  m.push_back(0xF7);
  return m;
}

std::vector<SysexMessage> LcdPanels::update(const LcdState& state) {
  std::vector<SysexMessage> out;
  rendered_.resize(panels_.size());
  for (size_t p = 0; p < panels_.size(); ++p) {
    LcdPanel noticed;
    if (!state.notice.empty()) {
      // A notice shows on every panel in place of its own lines.
      noticed = panels_[p];
      for (size_t l = 0; l < noticed.lines.size(); ++l)
        noticed.lines[l] = LcdLine{LcdField::Literal, l == 0 ? state.notice : l == 1 ? state.noticeDetail : ""};
    }
    const auto& panel = state.notice.empty() ? panels_[p] : noticed;
    auto& cache = rendered_[p];
    if (hauptwerkFrame()) {
      // The whole panel in one message: the lines side by side, 32 characters.
      std::string text;
      for (const auto& line : panel.lines) text += renderLine(line, state, panel.lineWidth);
      text.resize(32, ' ');
      cache.resize(1);
      if (cache[0] == text) continue;
      cache[0] = text;
      out.push_back(encodeHauptwerk(panel, text));
      continue;
    }
    cache.resize(panel.lines.size());
    for (size_t l = 0; l < panel.lines.size(); ++l) {
      const std::string text = renderLine(panel.lines[l], state, panel.lineWidth);
      if (cache[l] == text) continue;
      cache[l] = text;
      out.push_back(encode(panel.hardwareId, static_cast<int>(l), text));
    }
  }
  return out;
}

std::vector<SysexMessage> LcdPanels::blankAll() {
  LcdState blank;
  blank.notice = " ";
  rendered_.clear();
  auto out = update(blank);
  rendered_.clear();
  return out;
}

std::vector<SysexMessage> LcdPanels::refreshAll(const LcdState& state) {
  rendered_.clear();
  return update(state);
}

}  // namespace mp
