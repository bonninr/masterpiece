#include "OrganEdits.h"

#include "DivisionGround.h"
#include "Footage.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <locale>
#include <set>
#include <sstream>
#include <type_traits>
#include <utility>

namespace mp {
namespace {

constexpr const char* kOurs = "Masterpiece";
constexpr int kFar = 100000;  // pixels, past any console

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

std::string trim(const std::string& s) {
  size_t b = 0, e = s.size();
  while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
  while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
  return s.substr(b, e - b);
}

// A value stands on one line, and GrandOrgue ends it at a semicolon.
std::string oneLine(const std::string& s) {
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    const auto c = static_cast<unsigned char>(s[i]);
    if (c == '\n') {
      out += "\\n";
    } else if (c == '\\') {
      out += "\\\\";
    } else if (c < 0x20 || c == ';' || (c == ' ' && (i == 0 || i + 1 == s.size()))) {
      char b[8];
      std::snprintf(b, sizeof b, "\\x%02X", c);
      out += b;
    } else {
      out += s[i];
    }
  }
  return out;
}

std::string fromOneLine(const std::string& s) {
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] != '\\' || i + 1 == s.size()) {
      out += s[i];
    } else if (s[i + 1] == 'n') {
      out += '\n';
      ++i;
    } else if (s[i + 1] == '\\') {
      out += '\\';
      ++i;
    } else if (s[i + 1] == 'x' && i + 3 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 2])) &&
               std::isxdigit(static_cast<unsigned char>(s[i + 3]))) {
      out += static_cast<char>(std::strtol(s.substr(i + 2, 2).c_str(), nullptr, 16));
      i += 3;
    } else {
      out += s[i];
    }
  }
  return out;
}

std::optional<double> numberIn(const std::string& s) {
  std::istringstream in(s);
  in.imbue(std::locale::classic());
  double v = 0.0;
  if (!(in >> v) || !std::isfinite(v)) return {};
  in >> std::ws;
  if (!in.eof()) return {};
  return v;
}

// The shortest that reads back as the same number.
std::string decimal(double v) {
  for (int digits = 6;; ++digits) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out.precision(digits);
    out << v;
    if (digits == 17 || numberIn(out.str()) == v) return out.str();
  }
}

std::string three(int n) {
  char b[16];
  std::snprintf(b, sizeof b, "%03d", n);
  return b;
}

std::string written(EditRef r) { return (r.added ? "+" : "") + std::to_string(r.n); }

std::string spotPrefix(size_t layout) { return layout == 0 ? std::string() : "Layout" + std::to_string(layout); }

// ------------------------------------------------ a section, read and written

// Both have the same calls, so that `fields` names every key of the format
// once. A key that is not there leaves its value as it is.
class From {
public:
  From(const OrganText& text, std::string section, std::vector<std::string>& notes)
      : section_(std::move(section)), notes_(notes) {
    for (auto& [key, value] : text.keys(section_)) values_[lower(key)] = {key, value};
  }

  void id(const char* key, Id& v) {
    std::optional<int> n;
    whole(key, n, 0, 0x7fffffff);
    if (n) v = *n;
  }
  void ref(const std::string& key, EditRef& v) {
    const auto* s = value(key);
    if (s == nullptr || s->empty()) return;
    const bool added = s->front() == '+';
    const auto n = numberIn(added ? s->substr(1) : *s);
    if (!n || *n < 0 || *n > (added ? OrganEdits::kHighest : 0x7fffffff) || *n != std::floor(*n)) return wrong(key, *s);
    v = {static_cast<int>(*n), added && *n != 0};
  }
  void text(const char* key, std::string& v) {
    if (const auto* s = value(key)) v = fromOneLine(*s);
  }
  void text(const char* key, std::optional<std::string>& v) {
    if (const auto* s = value(key)) v = fromOneLine(*s);
  }
  void whole(const std::string& key, std::optional<int>& v, int lowest, int highest) {
    const auto* s = value(key);
    if (s == nullptr || s->empty()) return;
    const auto n = numberIn(*s);
    if (!n) return wrong(key, *s);
    v = static_cast<int>(std::clamp(std::round(*n), static_cast<double>(lowest), static_cast<double>(highest)));
    if (*v != *n) wrong(key, *s);
  }
  void whole(const char* key, int& v, int lowest, int highest) {
    std::optional<int> n;
    whole(key, n, lowest, highest);
    if (n) v = *n;
  }
  void real(const char* key, std::optional<double>& v, double lowest, double highest) {
    const auto* s = value(key);
    if (s == nullptr || s->empty()) return;
    const auto n = numberIn(*s);
    if (!n) return wrong(key, *s);
    v = std::clamp(*n, lowest, highest);
    if (*v != *n) wrong(key, *s);
  }
  void yes(const char* key, std::optional<bool>& v) {
    const auto* s = value(key);
    if (s == nullptr || s->empty()) return;
    const std::string w = lower(*s);
    if (w == "y" || w == "yes" || w == "true" || w == "1")
      v = true;
    else if (w == "n" || w == "no" || w == "false" || w == "0")
      v = false;
    else
      wrong(key, *s);
  }
  void colour(const char* key, std::optional<int>& v) {
    const auto* s = value(key);
    if (s == nullptr || s->empty()) return;
    if (s->size() != 7 || s->front() != '#' || s->find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos)
      return wrong(key, *s);
    v = static_cast<int>(std::strtol(s->c_str() + 1, nullptr, 16));
  }
  // One of a few words, the first of them 1.
  void word(const char* key, std::optional<int>& v, std::initializer_list<const char*> words) {
    const auto* s = value(key);
    if (s == nullptr || s->empty()) return;
    int n = 0;
    for (const char* w : words) {
      ++n;
      if (lower(*s) == lower(w)) v = n;
    }
    if (!v) wrong(key, *s);
  }
  void spots(OrganEdits::Spots& at) {
    for (size_t i = 0; i < at.size(); ++i) {
      const std::string p = spotPrefix(i);
      whole(p + "PositionX", at[i].x, -kFar, kFar);
      whole(p + "PositionY", at[i].y, -kFar, kFar);
      whole(p + "Width", at[i].width, 1, kFar);
      whole(p + "Height", at[i].height, 1, kFar);
      if (i != 0) ref(p + "Image", at[i].image);
    }
  }
  void numbers(const char* key, std::vector<int>& v) {
    const auto* s = value(key);
    if (s == nullptr) return;
    std::istringstream in(*s);
    for (std::string part; std::getline(in, part, ',');)
      if (const auto n = numberIn(part); n && *n >= 1 && *n <= 999)
        v.push_back(static_cast<int>(*n));
      else
        wrong(key, part);
  }
  void files(const char* key, std::vector<std::string>& v) {
    while (const auto* s = value(key + std::to_string(v.size() + 1))) v.push_back(fromOneLine(*s));
  }
  void ranks(std::vector<OrganEdits::StopRank>& v) {
    std::optional<int> count;
    whole("NumberOfRanks", count, 0, OrganEdits::kMostRanks);
    for (int i = 1; i <= count.value_or(0); ++i) {
      const std::string key = "Rank" + three(i);
      OrganEdits::StopRank r;
      ref(key, r.rank);
      whole(key + "FirstKey", r.firstKey, 0, 127);
      whole(key + "Keys", r.keys, 1, 128);
      whole(key + "Shift", r.shift, -127, 127);
      if (r.rank) v.push_back(r);
    }
  }
  // The keys that begin with this.
  void begun(const char* with, std::map<std::string, std::string>& v) {
    for (const auto& [key, had] : values_)
      if (key.rfind(lower(with), 0) == 0 && asked_.insert(key).second) v[had.first] = fromOneLine(had.second);
  }
  // Every other key, where this one is among them.
  void rest(const char* with, std::map<std::string, std::string>& v) {
    if (values_.count(lower(with)) != 0) begun("", v);
  }

private:
  const std::string* value(const std::string& key) {
    const auto it = values_.find(lower(key));
    if (it == values_.end()) return nullptr;
    asked_.insert(it->first);
    return &it->second.second;
  }
  void wrong(const std::string& key, const std::string& value) {
    notes_.push_back("[" + section_ + "] " + key + ": \"" + value + "\" makes no sense there");
  }

  std::string section_;
  std::vector<std::string>& notes_;
  std::map<std::string, std::pair<std::string, std::string>> values_;  // by the key in lower case
  std::set<std::string> asked_;
};

class To {
public:
  To(OrganText& text, std::string section) : text_(text), section_(std::move(section)) { text_.add(section_); }

  void id(const char* key, Id v) { put(key, v != 0 ? std::optional(std::to_string(v)) : std::nullopt); }
  void ref(const std::string& key, EditRef v) { put(key, v ? std::optional(written(v)) : std::nullopt); }
  void text(const char* key, const std::string& v) { put(key, v.empty() ? std::nullopt : std::optional(oneLine(v))); }
  void text(const char* key, const std::optional<std::string>& v) { put(key, v ? std::optional(oneLine(*v)) : std::nullopt); }
  void whole(const std::string& key, const std::optional<int>& v, int, int) {
    put(key, v ? std::optional(std::to_string(*v)) : std::nullopt);
  }
  void whole(const char* key, int v, int, int) { put(key, v != 0 ? std::optional(std::to_string(v)) : std::nullopt); }
  void real(const char* key, const std::optional<double>& v, double, double) {
    put(key, v ? std::optional(decimal(*v)) : std::nullopt);
  }
  void yes(const char* key, const std::optional<bool>& v) { put(key, v ? std::optional<std::string>(*v ? "Y" : "N") : std::nullopt); }
  void colour(const char* key, const std::optional<int>& v) {
    char b[16] = {};
    if (v) std::snprintf(b, sizeof b, "#%06X", static_cast<unsigned>(*v) & 0xffffffu);
    put(key, v ? std::optional<std::string>(b) : std::nullopt);
  }
  void word(const char* key, const std::optional<int>& v, std::initializer_list<const char*> words) {
    put(key, v && *v >= 1 && *v <= static_cast<int>(words.size()) ? std::optional<std::string>(*(words.begin() + *v - 1)) : std::nullopt);
  }
  void spots(const OrganEdits::Spots& at) {
    for (size_t i = 0; i < at.size(); ++i) {
      const std::string p = spotPrefix(i);
      whole(p + "PositionX", at[i].x, 0, 0);
      whole(p + "PositionY", at[i].y, 0, 0);
      whole(p + "Width", at[i].width, 0, 0);
      whole(p + "Height", at[i].height, 0, 0);
      if (i != 0) ref(p + "Image", at[i].image);
    }
  }
  void numbers(const char* key, const std::vector<int>& v) {
    std::string s;
    for (const int n : v) s += (s.empty() ? "" : ",") + std::to_string(n);
    put(key, s.empty() ? std::nullopt : std::optional(s));
  }
  void files(const char* key, const std::vector<std::string>& v) {
    for (size_t i = 0; i < v.size(); ++i) put(key + std::to_string(i + 1), oneLine(v[i]));
    for (size_t i = v.size() + 1; text_.get(section_, key + std::to_string(i)); ++i) put(key + std::to_string(i), std::nullopt);
  }
  void ranks(const std::vector<OrganEdits::StopRank>& v) {
    const int had = std::atoi(text_.get(section_, "NumberOfRanks").value_or("0").c_str());
    put("NumberOfRanks", v.empty() ? std::nullopt : std::optional(std::to_string(v.size())));
    const int most = std::min(OrganEdits::kMostRanks, std::max(had, static_cast<int>(v.size())));
    for (int i = 1; i <= most; ++i) {
      const std::string key = "Rank" + three(i);
      const auto r = i <= static_cast<int>(v.size()) ? v[static_cast<size_t>(i - 1)] : OrganEdits::StopRank{};
      ref(key, r.rank);
      whole(key + "FirstKey", r.firstKey, 0, 0);
      whole(key + "Keys", r.keys, 0, 0);
      whole(key + "Shift", r.shift, 0, 0);
    }
  }
  void begun(const char* with, const std::map<std::string, std::string>& v) {
    for (const auto& [key, had] : text_.keys(section_))
      if (lower(key).rfind(lower(with), 0) == 0 && asked_.count(lower(key)) == 0 && v.count(key) == 0) put(key, std::nullopt);
    for (const auto& [key, value] : v) put(key, oneLine(value));
  }
  void rest(const char* with, const std::map<std::string, std::string>& v) {
    if (!v.empty() || text_.get(section_, with)) begun("", v);
  }

private:
  void put(const std::string& key, const std::optional<std::string>& v) {
    asked_.insert(lower(key));
    if (v)
      text_.set(section_, key, *v);
    else
      text_.remove(section_, key);
  }

  OrganText& text_;
  std::string section_;
  std::set<std::string> asked_;
};

// Every key of the format, for reading and for writing.
template <class IO, class T>
void fields(IO& io, T& t) {
  using E = OrganEdits;
  using K = std::remove_const_t<T>;
  if constexpr (std::is_same_v<K, E::Page>) {
    io.id("Base", t.base);
    io.text("Name", t.name);
    io.whole("Order", t.order, 1, 9999);
    io.whole("Width", t.width, 1, kFar);
    io.whole("Height", t.height, 1, kFar);
    io.yes("Hidden", t.hidden);
  } else if constexpr (std::is_same_v<K, E::Image>) {
    io.files("Bitmap", t.files);
    io.text("Mask", t.mask);
    io.begun("Library", t.library);
    io.whole("MouseRectLeft", t.touch.x, 0, kFar);
    io.whole("MouseRectTop", t.touch.y, 0, kFar);
    io.whole("MouseRectWidth", t.touch.width, 1, kFar);
    io.whole("MouseRectHeight", t.touch.height, 1, kFar);
  } else if constexpr (std::is_same_v<K, E::Element>) {
    io.id("Base", t.base);
    io.ref("Page", t.page);
    io.ref("Image", t.image);
    io.spots(t.at);
    io.whole("Layer", t.layer, 0, 999);
    io.yes("Tiled", t.tiled);
    io.yes("Hidden", t.hidden);
    io.ref("Stop", t.stop);
    io.id("Switch", t.switchId);
    io.id("Control", t.controlId);
    io.whole("FrameOn", t.frameOn, 1, 999);
    io.whole("FrameOff", t.frameOff, 1, 999);
  } else if constexpr (std::is_same_v<K, E::Label>) {
    io.id("Base", t.base);
    io.ref("Page", t.page);
    io.text("DispLabelText", t.text);
    io.spots(t.at);
    io.text("DispLabelFontName", t.font);
    io.whole("DispLabelFontSize", t.size, 1, 999);
    io.yes("Bold", t.bold);
    io.yes("Italic", t.italic);
    io.colour("DispLabelColour", t.colour);
    io.word("Across", t.across, {"Left", "Right", "Centre"});
    io.word("Down", t.down, {"Top", "Bottom", "Middle"});
    io.ref("Element", t.element);
    io.yes("Hidden", t.hidden);
  } else if constexpr (std::is_same_v<K, E::Keyboard>) {
    io.id("Base", t.base);
    io.ref("Page", t.page);
    io.spots(t.at);
    io.yes("Hidden", t.hidden);
  } else if constexpr (std::is_same_v<K, E::Named>) {
    io.id("Base", t.base);
    io.text("Name", t.name);
  } else if constexpr (std::is_same_v<K, E::Division>) {
    io.id("Base", t.base);
    io.text("Name", t.name);
    io.whole("Enclosure", t.enclosure, 0, 0x7fffffff);
    io.whole("Tremulant", t.tremulant, 0, 0x7fffffff);
  } else if constexpr (std::is_same_v<K, E::Source>) {
    io.text("Name", t.name);
    io.id("OrganID", t.organId);
    io.text("File", t.file);
  } else if constexpr (std::is_same_v<K, E::Rank>) {
    io.text("Name", t.name);
    io.whole("Source", t.source, 0, E::kHighest);
    io.id("Rank", t.rank);
    io.text("RankName", t.rankName);
    io.real("Gain", t.gain, -120.0, 40.0);
    io.real("PitchTuning", t.tuning, -4800.0, 4800.0);
    io.real("ReleaseDecay", t.releaseDecay, 0.0, 240.0);
    io.numbers("LayersLeftOut", t.layersLeftOut);
    io.rest("StopType", t.recipe);
  } else if constexpr (std::is_same_v<K, E::Stop>) {
    io.id("Base", t.base);
    io.text("Was", t.was);
    io.text("Name", t.name);
    io.id("Division", t.division);
    io.yes("Hidden", t.hidden);
    io.yes("DefaultToEngaged", t.drawn);
    io.ranks(t.ranks);
  }
}

// The organ's own keys, in its [Organ] section beside GrandOrgue's.
template <class IO, class T>
void organFields(IO& io, T& e) {
  io.text("ChurchName", e.name);
  io.id("MasterpieceOrganID", e.organId);
  io.text("MasterpieceBase", e.baseFile);
  io.text("MasterpieceBaseName", e.baseName);
  io.id("MasterpieceBaseID", e.baseId);
  io.real("MasterpieceReverb", e.reverbSeconds, 0.3, 12.0);
  io.real("MasterpieceWidth", e.reverbWidth, 0.0, 1.0);
  io.whole("MasterpieceNext", e.next, 1, OrganEdits::kHighest);
}

template <class E, class F>
void eachKind(E& e, F f) {
  f("Page", e.pages);
  f("Image", e.images);
  f("Element", e.elements);
  f("Label", e.labels);
  f("Keyboard", e.keyboards);
  f("Switch", e.switches);
  f("Control", e.controls);
  f("Division", e.divisions);
  f("Source", e.sources);
  f("Rank", e.ranks);
  f("Stop", e.stops);
}

// "MasterpieceStop012" is Stop, 12. Nothing for a section of another's.
std::pair<std::string, int> kindOf(const std::string& section) {
  const std::string s = lower(section), ours = lower(kOurs);
  if (s.rfind(ours, 0) != 0) return {};
  const auto digits = s.find_first_of("0123456789");
  if (digits == std::string::npos || s.find_first_not_of("0123456789", digits) != std::string::npos || s.size() - digits > 6) return {};
  return {s.substr(ours.size(), digits - ours.size()), std::atoi(s.c_str() + digits)};
}

}  // namespace

// ----------------------------------------------------------- the file's text

OrganText::OrganText(const std::string& utf8) {
  parts_.emplace_back();
  for (size_t at = 0; at < utf8.size();) {
    const auto end = std::min(utf8.find('\n', at), utf8.size());
    Line line;
    line.raw = utf8.substr(at, end - at);
    at = end + 1;
    const std::string t = trim(line.raw);
    if (!t.empty() && t.front() == '[') {
      parts_.emplace_back();
      const auto close = t.find(']');
      parts_.back().name = trim(t.substr(1, close == std::string::npos ? std::string::npos : close - 1));
      parts_.back().id = lower(parts_.back().name);
    } else if (!t.empty() && t.front() != ';' && t.front() != '#') {
      if (const auto eq = t.find('='); eq != std::string::npos) {
        line.key = trim(t.substr(0, eq));
        line.value = trim(t.substr(eq + 1));
      }
    }
    parts_.back().lines.push_back(std::move(line));
  }
}

std::string OrganText::text() const {
  std::string out;
  for (const auto& s : parts_)
    for (const auto& l : s.lines) out += l.raw + "\n";
  return out;
}

bool OrganText::has(const std::string& section) const {
  const std::string id = lower(section);
  return std::any_of(parts_.begin(), parts_.end(), [&](const Section& s) { return !s.lines.empty() && s.id == id && !s.name.empty(); });
}

std::vector<std::string> OrganText::sections() const {
  std::vector<std::string> out;
  std::set<std::string> seen;
  for (const auto& s : parts_)
    if (!s.name.empty() && seen.insert(s.id).second) out.push_back(s.name);
  return out;
}

std::vector<std::pair<std::string, std::string>> OrganText::keys(const std::string& section) const {
  std::vector<std::pair<std::string, std::string>> out;
  std::map<std::string, size_t> at;
  const std::string id = lower(section);
  for (const auto& s : parts_) {
    if (s.id != id || s.name.empty()) continue;
    for (const auto& l : s.lines) {
      if (l.key.empty()) continue;
      // A later line wins, as in GrandOrgue.
      const auto had = at.emplace(lower(l.key), out.size());
      if (had.second)
        out.emplace_back(l.key, l.value);
      else
        out[had.first->second] = {l.key, l.value};
    }
  }
  return out;
}

OrganText::Line* OrganText::find(const std::string& section, const std::string& key) {
  const std::string id = lower(section), k = lower(key);
  Line* found = nullptr;
  for (auto& s : parts_)
    if (s.id == id && !s.name.empty())
      for (auto& l : s.lines)
        if (!l.key.empty() && lower(l.key) == k) found = &l;
  return found;
}

std::optional<std::string> OrganText::get(const std::string& section, const std::string& key) const {
  const Line* l = const_cast<OrganText*>(this)->find(section, key);
  return l != nullptr ? std::optional(l->value) : std::nullopt;
}

void OrganText::add(const std::string& section) {
  if (has(section)) return;
  // An empty line before it, whatever the file ends with.
  for (auto s = parts_.rbegin(); s != parts_.rend(); ++s) {
    if (s->lines.empty()) continue;
    if (!trim(s->lines.back().raw).empty()) s->lines.emplace_back();
    break;
  }
  Section s;
  s.name = section;
  s.id = lower(section);
  s.lines.push_back({"[" + section + "]", {}, {}});
  parts_.push_back(std::move(s));
}

void OrganText::set(const std::string& section, const std::string& key, const std::string& value) {
  if (Line* l = find(section, key)) {
    if (l->value == value) return;
    l->value = value;
    l->raw = l->key + "=" + value;
    return;
  }
  add(section);
  const std::string id = lower(section);
  for (auto s = parts_.rbegin(); s != parts_.rend(); ++s) {
    if (s->id != id || s->name.empty()) continue;
    // After its last key, before the empty lines that end it.
    size_t at = s->lines.size();
    while (at > 1 && trim(s->lines[at - 1].raw).empty()) --at;
    s->lines.insert(s->lines.begin() + static_cast<std::ptrdiff_t>(at), Line{key + "=" + value, key, value});
    return;
  }
}

void OrganText::remove(const std::string& section, const std::string& key) {
  const std::string id = lower(section), k = lower(key);
  for (auto& s : parts_)
    if (s.id == id && !s.name.empty())
      std::erase_if(s.lines, [&](const Line& l) { return !l.key.empty() && lower(l.key) == k; });
}

void OrganText::removeSection(const std::string& section) {
  const std::string id = lower(section);
  std::erase_if(parts_, [&](const Section& s) { return !s.name.empty() && s.id == id; });
}

bool OrganEdits::isOne(const OrganText& text) {
  if (text.get("Organ", "MasterpieceFormat")) return true;
  const auto all = text.sections();
  return std::any_of(all.begin(), all.end(), [](const std::string& s) { return !kindOf(s).first.empty(); });
}

OrganEdits OrganEdits::read(const OrganText& text, std::vector<std::string>& notes) {
  OrganEdits e;
  From organ(text, "Organ", notes);
  int format = 0;
  organ.whole("MasterpieceFormat", format, 0, 0x7fffffff);
  if (format > kFormat) notes.push_back("the file is of a later version: what this one does not know is left out");
  organFields(organ, e);
  for (const auto& section : text.sections()) {
    const auto [kind, n] = kindOf(section);
    if (kind.empty()) continue;
    if (n < 1 || n > kHighest) {
      notes.push_back("[" + section + "]: no such number");
      continue;
    }
    From in(text, section, notes);
    eachKind(e, [&, kind = kind, n = n](const char* name, auto& all) {
      if (kind != lower(name)) return;
      fields(in, all[n]);
      e.next = std::min(kHighest, std::max(e.next, n + 1));
    });
  }
  return e;
}

void OrganEdits::write(OrganText& text) const {
  To organ(text, "Organ");
  organ.whole("MasterpieceFormat", kFormat, 0, 0);
  organFields(organ, *this);
  for (const auto& section : text.sections()) {
    const auto [kind, n] = kindOf(section);
    bool gone = false;
    eachKind(*this, [&, kind = kind, n = n](const char* name, const auto& all) { gone = gone || (kind == lower(name) && all.count(n) == 0); });
    if (gone) text.removeSection(section);
  }
  eachKind(*this, [&](const char* name, const auto& all) {
    for (const auto& [n, t] : all) {
      To out(text, kOurs + (name + three(n)));
      fields(out, t);
    }
  });
}

// --------------------------------------------------------------- the numbers

namespace {
constexpr Id kIds = 0x24000000;
constexpr Id kBlock = 0x00100000;  // for each kind
constexpr Id kPipes = 0x25000000;  // 128 a rank
constexpr Id kStyles = 0x00040000; // apart, one for each layout of a label
constexpr Id kSamples = 0x38000000;
constexpr Id kIdsEnd = 0x40000000;
static_assert(OrganEdits::kHighest < kStyles && kPipes + (OrganEdits::kHighest + 1) * 128 < kSamples);
}  // namespace

Id editId(EditKind kind, int number) { return kIds + (static_cast<int>(kind) - 1) * kBlock + number; }
Id editPipeId(int rank, int place) { return kPipes + rank * 128 + place; }
bool isEditId(Id id) { return id >= kIds && id < kIdsEnd; }
int editNumber(EditKind kind, Id id) {
  const int n = id - editId(kind, 0);
  return n > 0 && n <= OrganEdits::kHighest ? n : 0;
}

const std::string* recipeValue(const std::map<std::string, std::string>& recipe, const std::string& key) {
  for (const auto& [k, v] : recipe)
    if (lower(k) == lower(key)) return &v;
  return nullptr;
}

std::string recipeName(const std::map<std::string, std::string>& recipe) {
  const auto *type = recipeValue(recipe, "StopType"), *feet = recipeValue(recipe, "Footage");
  return (type != nullptr ? *type : std::string()) + (feet != nullptr && !feet->empty() ? " " + *feet + "'" : std::string());
}

// --------------------------------------------------- the changes in the model

namespace {

// The stops, their names and what is drawn: what an outline has as well.
class Look {
public:
  Look(const OrganEdits& e, OrganModel& m, std::vector<std::string>& notes) : e_(e), m_(m), notes_(notes) {
    // The base organ may be another edition, with its stops numbered anew.
    for (const auto& [n, s] : e_.stops) {
      if (s.base == 0) {
        stopIds_[n] = editId(EditKind::Stop, n);
        continue;
      }
      const auto had = m_.stops.find(s.base);
      Id id = had != m_.stops.end() ? s.base : 0;
      if (!s.was.empty() && (id == 0 || had->second.name != s.was))
        for (const auto& [other, stop] : m_.stops)
          if (stop.name == s.was && (id == s.base || id == 0 || other < id)) id = other;
      if (id == 0) note("the organ no longer has the stop " + (s.was.empty() ? std::to_string(s.base) : s.was));
      stopIds_[n] = id;
    }
  }

  void note(const std::string& s) { notes_.push_back(s); }

  // The stop of a section, in the model; 0 when the organ has it no more.
  Id stopOfSection(int n) const {
    const auto it = stopIds_.find(n);
    return it != stopIds_.end() ? it->second : 0;
  }
  Id stopOf(EditRef r) const {
    if (r.added) return stopOfSection(r.n);
    for (const auto& [n, s] : e_.stops)
      if (s.base == r.n) return stopOfSection(n);
    return r.n;
  }

  void names() {
    for (const auto& [n, d] : e_.divisions)
      if (const auto it = m_.divisions.find(d.base); it != m_.divisions.end() && d.name) it->second.name = *d.name;
    for (const auto& [n, s] : e_.switches)
      if (const auto it = m_.switches.find(s.base); it != m_.switches.end() && s.name) it->second.name = *s.name;
    for (const auto& [n, c] : e_.controls)
      if (const auto it = m_.continuousControls.find(c.base); it != m_.continuousControls.end() && c.name) it->second.name = *c.name;
  }

  // The stops themselves, without their ranks.
  void stops() {
    for (const auto& [n, s] : e_.stops) {
      const Id id = stopOfSection(n);
      if (id == 0) continue;
      if (s.hidden.value_or(false)) {
        m_.stops.erase(id);
        continue;
      }
      Stop& stop = m_.stops[id];
      if (s.base == 0) {
        Switch sw;
        sw.switchId = editId(EditKind::StopSwitch, n);
        sw.name = s.name.value_or("Stop");
        sw.clickable = true;
        m_.switches[sw.switchId] = sw;
        stop.stopId = id;
        stop.name = sw.name;
        stop.controllingSwitchId = sw.switchId;
      }
      if (s.name) stop.name = *s.name;
      if (s.division != 0) {
        if (m_.divisions.count(s.division) != 0)
          stop.divisionId = s.division;
        else
          note(stop.name + ": the organ has no division " + std::to_string(s.division));
      }
      if (s.drawn)
        if (const auto sw = m_.switches.find(stop.controllingSwitchId); sw != m_.switches.end()) sw->second.defaultEngaged = *s.drawn;
    }
  }

  void drawings() {
    for (const auto& [id, page] : m_.displayPages) {
      for (const auto& in : page.instances) pageOf_[in.instanceId] = id;
      for (const auto& t : page.texts) pageOfText_[t.textInstanceId] = id;
    }
    pages();
    images();
    // What is taken away first: a knob put in the place of another is then
    // the one its stop has.
    for (const auto& [n, el] : e_.elements)
      if (el.base != 0 && el.hidden.value_or(false)) hide(el.base);
    for (const auto& [n, el] : e_.elements)
      if (el.base != 0 && !el.hidden.value_or(false)) changed(n, el);
    for (const auto& [n, el] : e_.elements)
      if (el.base == 0 && !el.hidden.value_or(false)) added(n, el);
    for (const auto& [n, l] : e_.labels) label(n, l);
    for (const auto& [n, k] : e_.keyboards) keyboard(k);
    for (const auto& [n, p] : e_.pages)
      if (p.hidden.value_or(false)) m_.displayPages.erase(p.base != 0 ? p.base : editId(EditKind::Page, n));
  }

private:
  void pages() {
    for (const auto& [n, p] : e_.pages) {
      const Id id = p.base != 0 ? p.base : editId(EditKind::Page, n);
      if (p.base != 0 && m_.displayPages.count(id) == 0) {
        note("the organ no longer has the page " + p.name.value_or(std::to_string(p.base)));
        continue;
      }
      DisplayPage& page = m_.displayPages[id];
      page.pageId = id;
      if (p.name) page.name = *p.name;
      if (p.order) page.order = *p.order;
      if (p.width) page.widthPx = *p.width;
      if (p.height) page.heightPx = *p.height;
    }
  }

  void images() {
    for (const auto& [n, i] : e_.images) {
      ImageSet set;
      set.imageSetId = editId(EditKind::Image, n);
      set.packageId = kOwnFolderPackage;
      set.transparencyMaskFile = i.mask;
      if (!i.files.empty()) set.name = i.files.front();
      for (size_t f = 0; f < i.files.size(); ++f) {
        ImageSetElement one;
        one.index = static_cast<int>(f) + 1;
        one.bitmapFile = i.files[f];
        set.elements.push_back(std::move(one));
      }
      if (i.touch.width && i.touch.height) {
        set.clickLeftPx = i.touch.x.value_or(0);
        set.clickTopPx = i.touch.y.value_or(0);
        set.clickRightPx = set.clickLeftPx + *i.touch.width;
        set.clickBottomPx = set.clickTopPx + *i.touch.height;
      }
      m_.imageSets[set.imageSetId] = std::move(set);
    }
  }

  // A page that is there: the one named, or else the first.
  DisplayPage* pageFor(EditRef r, const std::string& what) {
    if (const auto it = m_.displayPages.find(idOf(EditKind::Page, r)); it != m_.displayPages.end()) return &it->second;
    if (r) note(what + ": the organ has no page " + written(r));
    DisplayPage* first = nullptr;
    for (auto& [id, page] : m_.displayPages)
      if (first == nullptr || id < first->pageId) first = &page;
    return first;
  }

  void hide(Id instance) {
    const auto at = pageOf_.find(instance);
    if (at == pageOf_.end()) return;
    std::erase_if(m_.displayPages[at->second].instances, [&](const ImageSetInstance& in) { return in.instanceId == instance; });
    pageOf_.erase(at);
  }

  static void put(int& left, int& top, int& right, int& bottom, int& width, int& height, bool tiles, const OrganEdits::Element& el,
                  const OrganEdits::Spot& at) {
    // What a tiled picture covers moves with it.
    const int w = at.width.value_or(tiles ? right - left : width), h = at.height.value_or(tiles ? bottom - top : height);
    left = at.x.value_or(left);
    top = at.y.value_or(top);
    if (el.tiled.value_or(tiles)) {
      right = left + w;
      bottom = top + h;
      width = height = 0;
    } else {
      right = bottom = -1;
      width = w;
      height = h;
    }
  }

  static void place(ImageSetInstance& in, const OrganEdits::Element& el) {
    put(in.leftPx, in.topPx, in.tileRightPx, in.tileBottomPx, in.widthPx, in.heightPx, in.tiles(), el, el.at[0]);
    for (size_t i = 0; i < 3; ++i) {
      auto& a = in.alternates[i];
      if (a.imageSetId != 0) put(a.leftPx, a.topPx, a.tileRightPx, a.tileBottomPx, a.widthPx, a.heightPx, a.tiles(), el, el.at[i + 1]);
    }
    if (el.layer) in.layer = *el.layer;
  }

  Id imageFor(EditRef r) {
    const Id id = idOf(EditKind::Image, r);
    if (m_.imageSets.count(id) != 0) return id;
    note("the organ has no picture " + written(r));
    return 0;
  }

  void changed(int n, const OrganEdits::Element& el) {
    const auto at = pageOf_.find(el.base);
    if (at == pageOf_.end()) return note("the console no longer has the picture " + std::to_string(el.base));
    auto& from = m_.displayPages[at->second].instances;
    const auto it = std::find_if(from.begin(), from.end(), [&](const ImageSetInstance& in) { return in.instanceId == el.base; });
    if (it == from.end()) return;
    if (el.image)
      if (const Id image = imageFor(el.image); image != 0) {
        it->imageSetId = image;
        for (auto& a : it->alternates)
          if (a.imageSetId != 0) a.imageSetId = image;
      }
    for (size_t i = 0; i < 3; ++i)
      if (el.at[i + 1].image)
        if (const Id image = imageFor(el.at[i + 1].image); image != 0) it->alternates[i].imageSetId = image;
    place(*it, el);
    if (el.page) {
      DisplayPage* to = pageFor(el.page, "[MasterpieceElement" + three(n) + "]");
      if (to != nullptr && to->pageId != at->second) {
        const ImageSetInstance in = *it;
        from.erase(it);
        to->instances.push_back(in);
        at->second = to->pageId;
      }
    }
    auto& shows = shownBy(el.base);
    if (el.stop || el.switchId != 0 || el.controlId != 0) {
      // It works another thing now.
      for (const Id id : shows.switches) {
        auto& sw = m_.switches.at(id);
        if (sw.dispInstanceId == el.base) sw.dispInstanceId = 0;
        std::erase_if(sw.otherDrawings, [&](const Switch::Drawing& d) { return d.instanceId == el.base; });
      }
      for (const Id id : shows.controls) {
        auto& c = m_.continuousControls.at(id);
        if (c.imageSetInstanceId == el.base) c.imageSetInstanceId = 0;
        std::erase(c.otherInstanceIds, el.base);
      }
      shows = {};
      works(el, el.base, imageOf(el.base));
      return;
    }
    for (const Id id : shows.switches) {
      auto& sw = m_.switches.at(id);
      if (sw.dispInstanceId == el.base) {
        sw.dispIndexEngaged = el.frameOn.value_or(sw.dispIndexEngaged);
        sw.dispIndexDisengaged = el.frameOff.value_or(sw.dispIndexDisengaged);
      }
      for (auto& d : sw.otherDrawings) {
        if (d.instanceId != el.base) continue;
        d.indexEngaged = el.frameOn.value_or(d.indexEngaged);
        d.indexDisengaged = el.frameOff.value_or(d.indexDisengaged);
      }
    }
    if (el.image && !shows.controls.empty()) stagesOf(imageOf(el.base));
  }

  // What a picture is the knob of.
  struct Shows {
    std::vector<Id> switches, controls;
  };
  Shows& shownBy(Id instance) {
    if (!std::exchange(known_, true)) {
      for (const auto& [id, sw] : m_.switches) {
        if (sw.dispInstanceId != 0) shows_[sw.dispInstanceId].switches.push_back(id);
        for (const auto& d : sw.otherDrawings) shows_[d.instanceId].switches.push_back(id);
      }
      for (const auto& [id, c] : m_.continuousControls) {
        if (c.imageSetInstanceId != 0) shows_[c.imageSetInstanceId].controls.push_back(id);
        for (const Id other : c.otherInstanceIds) shows_[other].controls.push_back(id);
      }
    }
    return shows_[instance];
  }

  // The frames of a control's picture that tells no more, one after the other.
  void stagesOf(Id image) {
    auto& stages = m_.continuousControlStages[image];
    const auto set = m_.imageSets.find(image);
    if (!stages.empty() || set == m_.imageSets.end()) return;
    const int frames = static_cast<int>(set->second.elements.size());
    for (int f = 0; f < frames; ++f) stages.push_back({(f + 1) * 128 / frames - 1, f + 1});
  }

  Id imageOf(Id instance) {
    for (const auto& in : m_.displayPages[pageOf_[instance]].instances)
      if (in.instanceId == instance) return in.imageSetId;
    return 0;
  }

  void added(int n, const OrganEdits::Element& el) {
    const std::string what = "[MasterpieceElement" + three(n) + "]";
    DisplayPage* page = pageFor(el.page, what);
    if (page == nullptr) return;
    ImageSetInstance in;
    in.instanceId = editId(EditKind::Element, n);
    in.imageSetId = imageFor(el.image);
    if (in.imageSetId == 0) return;
    in.defaultImageIndex = el.frameOff.value_or(1);
    in.layer = 1;
    // The same picture on the console's other layouts, where it has a place
    // on them.
    for (size_t i = 0; i < 3; ++i) {
      const auto& at = el.at[i + 1];
      if (at.image)
        in.alternates[i].imageSetId = imageFor(at.image);
      else if (at.x || at.y)
        in.alternates[i].imageSetId = in.imageSetId;
    }
    place(in, el);
    page->instances.push_back(in);
    pageOf_[in.instanceId] = page->pageId;
    works(el, in.instanceId, in.imageSetId);
  }

  // The stop, switch or control a picture works.
  void works(const OrganEdits::Element& el, Id instance, Id image) {
    Id sw = el.switchId;
    if (el.stop)
      if (const auto stop = m_.stops.find(stopOf(el.stop)); stop != m_.stops.end()) sw = stop->second.controllingSwitchId;
    if (const auto it = m_.switches.find(sw); it != m_.switches.end()) {
      const int on = el.frameOn.value_or(2), off = el.frameOff.value_or(1);
      if (it->second.dispInstanceId == 0 || pageOf_.count(it->second.dispInstanceId) == 0) {
        it->second.dispInstanceId = instance;
        it->second.dispIndexEngaged = on;
        it->second.dispIndexDisengaged = off;
        it->second.clickable = true;
      } else {
        it->second.otherDrawings.push_back({instance, on, off});
      }
    }
    if (const auto it = m_.continuousControls.find(el.controlId); it != m_.continuousControls.end()) {
      if (it->second.imageSetInstanceId == 0 || pageOf_.count(it->second.imageSetInstanceId) == 0) {
        it->second.imageSetInstanceId = instance;
        it->second.clickable = true;
      } else {
        it->second.otherInstanceIds.push_back(instance);
      }
      stagesOf(image);
    }
  }

  void label(int n, const OrganEdits::Label& l) {
    const std::string what = "[MasterpieceLabel" + three(n) + "]";
    std::vector<TextInstance>* in = nullptr;
    size_t place = 0;
    if (l.base != 0) {
      const auto at = pageOfText_.find(l.base);
      if (at == pageOfText_.end()) return note("the console no longer has the text " + l.text.value_or(std::to_string(l.base)));
      in = &m_.displayPages[at->second].texts;
      while (place < in->size() && (*in)[place].textInstanceId != l.base) ++place;
      if (place == in->size()) return;
      if (l.hidden.value_or(false)) {
        in->erase(in->begin() + static_cast<std::ptrdiff_t>(place));
        return;
      }
      if (l.page)
        if (DisplayPage* to = pageFor(l.page, what); to != nullptr && to->pageId != at->second) {
          const TextInstance t = (*in)[place];
          in->erase(in->begin() + static_cast<std::ptrdiff_t>(place));
          in = &to->texts;
          place = in->size();
          in->push_back(t);
        }
    } else {
      if (l.hidden.value_or(false)) return;
      DisplayPage* page = pageFor(l.page, what);
      if (page == nullptr) return;
      TextInstance t;
      t.textInstanceId = editId(EditKind::Label, n);
      in = &page->texts;
      place = in->size();
      in->push_back(t);
    }
    TextInstance& t = (*in)[place];
    if (l.text) {
      t.text = *l.text;
      for (auto& a : t.alternates) a.text.clear();
    }
    t.xPx = l.at[0].x.value_or(t.xPx);
    t.yPx = l.at[0].y.value_or(t.yPx);
    t.boxWidthPx = l.at[0].width.value_or(t.boxWidthPx);
    t.boxHeightPx = l.at[0].height.value_or(t.boxHeightPx);
    for (size_t i = 0; i < 3; ++i) {
      auto& a = t.alternates[i];
      a.xPx = l.at[i + 1].x.value_or(a.xPx);
      a.yPx = l.at[i + 1].y.value_or(a.yPx);
      a.boxWidthPx = l.at[i + 1].width.value_or(a.boxWidthPx);
      a.boxHeightPx = l.at[i + 1].height.value_or(a.boxHeightPx);
    }
    if (l.element) {
      t.attachedInstanceId = idOf(EditKind::Element, l.element);
      t.posRelativeToInstance = true;
    }
    if (l.base == 0 || l.font || l.size || l.bold || l.italic || l.colour || l.across || l.down)
      for (size_t i = 0; i < 4; ++i) {
        Id& id = i == 0 ? t.styleId : t.alternates[i - 1].styleId;
        if (i != 0 && id == 0) continue;
        TextStyle s;
        if (const auto had = m_.textStyles.find(id); had != m_.textStyles.end()) {
          s = had->second;
        } else {
          s.faceWindows = s.faceMac = "Georgia";
          s.faceLinux = "DejaVu Serif";
          s.sizePx = 16;
          s.red = s.green = s.blue = 0;
        }
        s.styleId = editId(EditKind::Style, n) + static_cast<int>(i) * kStyles;
        if (l.font) s.faceWindows = s.faceMac = s.faceLinux = *l.font;
        if (l.size) s.sizePx = *l.size;
        if (l.bold) s.weightCode = *l.bold ? 3 : 2;
        if (l.italic) s.italic = *l.italic;
        if (l.across) s.hAlignCode = *l.across;
        if (l.down) s.vAlignCode = *l.down;
        if (l.colour) {
          s.red = (*l.colour >> 16) & 255;
          s.green = (*l.colour >> 8) & 255;
          s.blue = *l.colour & 255;
        }
        id = s.styleId;
        m_.textStyles[s.styleId] = s;
      }
  }

  void keyboard(const OrganEdits::Keyboard& k) {
    const auto it = m_.keyboards.find(k.base);
    if (it == m_.keyboards.end()) return note("the organ no longer has the keyboard " + std::to_string(k.base));
    Keyboard& kb = it->second;
    if (k.page)
      if (const DisplayPage* page = pageFor(k.page, kb.name)) kb.displayPageId = page->pageId;
    kb.dispLeftPx = k.at[0].x.value_or(kb.dispLeftPx);
    kb.dispTopPx = k.at[0].y.value_or(kb.dispTopPx);
    for (size_t i = 0; i < 3; ++i) {
      kb.altLeftPx[i] = k.at[i + 1].x.value_or(kb.altLeftPx[i]);
      kb.altTopPx[i] = k.at[i + 1].y.value_or(kb.altTopPx[i]);
    }
    if (k.hidden.value_or(false)) kb.keyImageSetId = kb.altKeyImageSetId[0] = kb.altKeyImageSetId[1] = kb.altKeyImageSetId[2] = 0;
  }

  const OrganEdits& e_;
  OrganModel& m_;
  std::vector<std::string>& notes_;
  std::map<int, Id> stopIds_;
  std::unordered_map<Id, Id> pageOf_, pageOfText_;
  std::unordered_map<Id, Shows> shows_;
  bool known_ = false;
};

// The pipes of the stops.
class Sound {
public:
  Sound(const OrganEdits& e, const OrganOpener& open, OrganModel& m, Look& look, const std::optional<ScaleCents>& scale)
      : e_(e), open_(open), m_(m), look_(look), scale_(scale), wiring_(m) {}

  // What is read from the organ before any stop of it changes.
  void before() {
    for (const auto& [n, s] : e_.stops) {
      const Id id = look_.stopOfSection(n);
      if (id == 0) continue;
      const auto had = m_.stops.find(id);
      const Id division = s.division != 0 ? s.division : had != m_.stops.end() ? had->second.divisionId : 0;
      if (grounds_.count(division) == 0) grounds_[division] = wiring_.groundOf(division);
      if (s.base == 0) continue;
      const Stop& stop = had->second;
      const bool hidden = s.hidden.value_or(false);
      const bool moved = s.division != 0 && s.division != stop.divisionId;
      if (!hidden && s.ranks.empty() && !moved) continue;
      const bool named = std::any_of(stop.ranks.begin(), stop.ranks.end(), [](const StopRankEntry& r) { return !r.isActionNoise(); });
      if (!named) {
        // Its pipes speak through their pallets, for the keys of its own
        // division.
        const auto reached = wiring_.ranksOfStop(stop);
        if (moved && s.ranks.empty() && !reached.empty()) look_.note(stop.name + ": the file must name its ranks to move it");
        if (hidden || !s.ranks.empty()) {
          for (const auto& r : reached) left_.insert(r.rankId);
          const auto wires = wiring_.wiresToPallets(stop.controllingSwitchId);
          cut_.insert(wires.begin(), wires.end());
        }
      }
      if (hidden || !s.ranks.empty())
        for (const auto& r : stop.ranks) {
          left_.insert(r.rankId);
          if (r.alternateRankId != 0) left_.insert(r.alternateRankId);
        }
    }
    // The switches that draw each division's stops, for the organ's pistons.
    std::unordered_map<Id, std::vector<Id>> into;
    for (const auto& l : m_.switchLinkages)
      if (l.sourceSwitchId != 0 && l.sourceSwitchId != l.destSwitchId) into[l.destSwitchId].push_back(l.sourceSwitchId);
    for (const auto& [id, stop] : m_.stops) {
      if (stop.controllingSwitchId == 0) continue;
      std::vector<Id> at{stop.controllingSwitchId};
      std::set<Id> seen(at.begin(), at.end());
      for (int ring = 0; ring < 4 && !at.empty(); ++ring) {
        std::vector<Id> next;
        for (const Id s : at)
          if (const auto f = into.find(s); f != into.end())
            for (const Id from : f->second)
              if (m_.keyboardKeys.count(from) == 0 && seen.insert(from).second) next.push_back(from);
        at = std::move(next);
      }
      drawnBy_[stop.divisionId].push_back(std::move(seen));
    }
  }

  void stops() {
    for (const auto& [n, s] : e_.stops) {
      const auto it = m_.stops.find(look_.stopOfSection(n));
      if (it == m_.stops.end() || (s.ranks.empty() && s.base != 0)) continue;
      Stop& stop = it->second;
      const std::vector<StopRankEntry> had = stop.ranks;
      std::erase_if(stop.ranks, [](const StopRankEntry& r) { return !r.isActionNoise(); });
      stop.hintPrimaryRankId = 0;
      const DivisionGround& ground = grounds_[stop.divisionId];
      for (const auto& r : s.ranks) {
        const Id rank = idOf(EditKind::Rank, r.rank);
        if (!r.rank.added && m_.ranks.count(rank) == 0) {
          look_.note(stop.name + ": the organ no longer has the rank " + written(r.rank));
          continue;
        }
        StopRankEntry e;
        e.firstMappedDivisionNote = ground.plays() ? ground.lowest : 36;
        e.numMappedNotes = ground.plays() ? ground.highest - ground.lowest + 1 : 61;
        if (!r.rank.added) e = like(rank, had).value_or(e);
        e.rankId = rank;
        if (r.firstKey) e.firstMappedDivisionNote = *r.firstKey;
        if (r.keys) e.numMappedNotes = std::min(*r.keys, 128 - e.firstMappedDivisionNote);
        if (r.shift) e.midiIncrement = *r.shift;
        if (r.rank.added && !use(r.rank.n, stop, e)) continue;
        stop.ranks.push_back(e);
      }
      if (s.base == 0) pistons(stop);
    }
    make();
  }

  void after() {
    if (!cut_.empty()) {
      std::vector<SwitchLinkage> kept;
      for (size_t i = 0; i < m_.switchLinkages.size(); ++i)
        if (cut_.count(i) == 0) kept.push_back(m_.switchLinkages[i]);
      m_.switchLinkages = std::move(kept);
    }
    // The ranks no stop has any more are not loaded.
    for (const auto& [id, stop] : m_.stops) {
      for (const auto& r : stop.ranks) {
        left_.erase(r.rankId);
        left_.erase(r.alternateRankId);
      }
      left_.erase(stop.hintPrimaryRankId);
    }
    if (left_.empty()) return;
    std::set<Id> pallets;
    for (const Id r : left_)
      for (const auto& p : m_.ranks[r].pipes)
        if (p.palletSwitchId != 0) pallets.insert(p.palletSwitchId);
    std::set<Id> reached;
    if (!pallets.empty()) {
      // The wires as they are now: a rank may still speak for another stop.
      OrganWiring now(m_);
      for (const auto& [id, stop] : m_.stops)
        for (const auto& r : now.ranksOfStop(stop)) reached.insert(r.rankId);
    }
    for (const Id r : left_) {
      if (reached.count(r) != 0) continue;
      for (const auto& p : m_.ranks[r].pipes) {
        m_.pipeEnclosure.erase(p.pipeId);
        m_.pipeExtraEnclosures.erase(p.pipeId);
        m_.tremulantPipes.erase(p.pipeId);
      }
      m_.ranks.erase(r);
      m_.rankWindchests.erase(r);
      dropped_.push_back(r);
    }
  }

  std::string stamp() const {
    if (samples_.empty() && dropped_.empty()) return {};
    uint64_t h = 1469598103934665603ull;
    const auto mix = [&h](const std::string& s) {
      for (const unsigned char c : s + "|") h = (h ^ c) * 1099511628211ull;
    };
    for (const Id r : dropped_) mix(std::to_string(r));
    for (const auto& [from, id] : samples_) {
      const SampleRef& s = m_.samples.at(id);
      mix(std::to_string(id));
      mix(m_.packageFolders.at(s.installationPackageId) + "/" + s.fileName);
      mix(decimal(s.pitchHz));
    }
    return std::to_string(h);
  }

private:
  struct Use {
    Id division = 0;
    int lowest = 127, highest = 0;  // of its pipes
  };

  // How the organ itself plays a rank: from this stop, or else from the first
  // that has it.
  std::optional<StopRankEntry> like(Id rank, const std::vector<StopRankEntry>& own) const {
    for (const auto& e : own)
      if (e.rankId == rank && !e.isActionNoise()) return e;
    const Stop* first = nullptr;
    std::optional<StopRankEntry> out;
    for (const auto& [id, stop] : m_.stops)
      if (first == nullptr || id < first->stopId)
        for (const auto& e : stop.ranks)
          if (e.rankId == rank && !e.isActionNoise()) {
            first = &stop;
            out = e;
            break;
          }
    return out;
  }

  // False when the rank cannot be had, which leaves the stop silent.
  bool use(int n, const Stop& stop, const StopRankEntry& e) {
    const auto it = e_.ranks.find(n);
    if (it == e_.ranks.end()) {
      look_.note(stop.name + ": the file has no rank " + std::to_string(n));
      return false;
    }
    if (it->second.source != 0) {
      const auto& from = organ(it->second.source);
      if (from.model == nullptr) {
        const auto s = e_.sources.find(it->second.source);
        m_.silentStops[stop.stopId] = s != e_.sources.end() ? s->second.name : std::string();
        return false;
      }
    }
    auto& u = uses_[n];
    if (u.division == 0) u.division = stop.divisionId;
    u.lowest = std::clamp(std::min(u.lowest, e.firstMappedDivisionNote + e.midiIncrement), 0, 127);
    u.highest = std::clamp(std::max(u.highest, e.firstMappedDivisionNote + e.midiIncrement + e.numMappedNotes - 1), 0, 127);
    return true;
  }

  const OpenedOrgan& organ(int source) {
    const auto had = opened_.find(source);
    if (had != opened_.end()) return had->second;
    OpenedOrgan& out = opened_[source];
    const auto s = e_.sources.find(source);
    std::string why = "the file does not say which organ it is";
    if (s != e_.sources.end()) {
      why = "it is not installed";
      if (open_) out = open_(s->second, why);
    }
    if (out.model == nullptr)
      look_.note("no stop sounds from " + (s != e_.sources.end() ? s->second.name : "organ " + std::to_string(source)) + ": " + why);
    return out;
  }

  void make() {
    for (const auto& [n, u] : uses_) {
      const OrganEdits::Rank& r = e_.ranks.at(n);
      const DivisionGround& ground = grounds_[u.division];
      const OrganModel& from = r.source == 0 ? m_ : *organ(r.source).model;
      const auto named = from.ranks.find(r.rank);
      if (!r.recipe.empty() && (named == from.ranks.end() || !named->second.generated)) {
        generate(n, r, u, ground);
        continue;
      }
      const Rank* like = nullptr;
      if (const auto it = from.ranks.find(r.rank); it != from.ranks.end() && (r.rankName.empty() || it->second.name == r.rankName))
        like = &it->second;
      if (like == nullptr && !r.rankName.empty())
        for (const auto& [id, rank] : from.ranks)
          if (rank.name == r.rankName && (like == nullptr || id < like->rankId)) like = &rank;
      if (like == nullptr)
        if (const auto it = from.ranks.find(r.rank); it != from.ranks.end()) like = &it->second;
      if (like == nullptr) {
        look_.note("the rank " + (r.rankName.empty() ? std::to_string(r.rank) : r.rankName) + " is no longer in its organ");
        continue;
      }
      copy(n, r, from, *like, u, ground);
    }
    // A rank that could not be made leaves its stops.
    for (auto& [id, stop] : m_.stops)
      std::erase_if(stop.ranks, [this](const StopRankEntry& e) { return isEditId(e.rankId) && m_.ranks.count(e.rankId) == 0; });
  }

  void copy(int n, const OrganEdits::Rank& r, const OrganModel& from, const Rank& like, const Use& u, const DivisionGround& ground) {
    const bool own = r.source == 0;
    Rank rank;
    rank.rankId = editId(EditKind::Rank, n);
    rank.name = r.name.empty() ? like.name : r.name;
    rank.percussive = like.percussive;
    rank.noiseEffect = like.noiseEffect;
    rank.generated = like.generated;
    rank.recipe = r.recipe.empty() ? like.recipe : r.recipe;
    const auto recorded = own ? std::nullopt : organ(r.source).recorded;
    // The two organs' own output levels, which their producers set.
    const double gain = r.gain.value_or(0.0) + (own ? 0.0 : from.audioOutputTrimDb - m_.audioOutputTrimDb);
    const std::optional<ScaleCents> apart = own ? std::nullopt : scaleAtHome(r.source);
    if (like.pipes.size() > 128) look_.note(rank.name + ": 128 of its " + std::to_string(like.pipes.size()) + " pipes");
    for (const auto& pipe : like.pipes) {
      if (rank.pipes.size() == 128) break;
      Pipe p = pipe;
      p.pipeId = editPipeId(n, static_cast<int>(rank.pipes.size()));
      p.palletSwitchId = 0;
      p.borrowedFromPipeId = 0;
      p.startIndex = -1;
      p.baseTuningDeviationCents += r.tuning.value_or(0.0);
      p.layers.clear();
      const auto rest = [&](Id control) {
        if (own || control == 0) return 127;
        const auto& at = organ(r.source).atRest;
        const auto it = at.find(control);
        return it != at.end() ? it->second : 127;
      };
      // One that is shut altogether until a pedal is moved sounds as with the
      // pedal down.
      const bool shut = std::all_of(pipe.layers.begin(), pipe.layers.end(), [&](const PipeLayer& l) { return rest(l.ampScalingControlId) <= 0; });
      for (size_t i = 0; i < pipe.layers.size(); ++i) {
        if (std::find(r.layersLeftOut.begin(), r.layersLeftOut.end(), static_cast<int>(i) + 1) != r.layersLeftOut.end()) continue;
        PipeLayer layer = pipe.layers[i];
        layer.gainDb += gain;
        layer.releaseDecayDbPerSec += r.releaseDecay.value_or(0.0);
        if (!own && !layer.generated) {
          // Controls of the other organ, which this one does not have: the
          // pipe stays as they stand when that organ opens. A take that is
          // shut then, as those with the tremulant are, is left out.
          const int open = shut ? 127 : rest(layer.ampScalingControlId);
          if (open <= 0) continue;
          layer.gainDb += 20.0 * std::log10(open / 127.0);
          const int attack = rest(layer.attackSelectControlId), release = rest(layer.releaseSelectControlId);
          std::erase_if(layer.attacks, [&](const AttackSample& a) { return a.ctsHigh < attack; });
          std::erase_if(layer.releases, [&](const ReleaseSample& e) { return e.ctsHigh < release || e.attackCtsHigh < attack; });
          if (layer.attacks.empty()) continue;
          for (auto& a : layer.attacks) a.ctsHigh = 127;
          for (auto& e : layer.releases) e.ctsHigh = e.attackCtsHigh = 127;
          layer.ampScalingControlId = layer.attackSelectControlId = layer.releaseSelectControlId = 0;
          layer.pitchControlId = layer.harmonicControlId = 0;
          const double off = recorded && !like.noiseEffect && pipe.midiNote >= 0 ? (*recorded)[static_cast<size_t>(pipe.midiNote % 12)] : 0.0;
          for (auto& a : layer.attacks) bring(r.source, a.sample, off);
          for (auto& e : layer.releases) bring(r.source, e.sample, off);
        }
        p.layers.push_back(std::move(layer));
      }
      if (own) {
        p.originalOrganPitchHz *= std::exp2(r.tuning.value_or(0.0) / 1200.0);
        standBeside(pipe, p, m_);
      } else {
        inTune(pipe, p, r, like.name, apart);
        p.baseTuningDeviationCents += fromItsA(p.midiNote);
        onGround(p, u, ground);
      }
      rank.pipes.push_back(std::move(p));
    }
    if (!own && !rank.pipes.empty()) widen(n, rank, u, ground);
    if (rank.generated) tuneGenerated(rank);
    windchest(rank.rankId, own ? &like : ground.rank);
    m_.ranks[rank.rankId] = std::move(rank);
  }

  // Another organ's keyboard may be shorter: the keys beyond the ends of its
  // rank play the last pipe there, up to an octave away.
  void widen(int n, Rank& rank, const Use& u, const DivisionGround& ground) {
    const auto [low, high] = std::minmax_element(rank.pipes.begin(), rank.pipes.end(), [](const Pipe& a, const Pipe& b) { return a.midiNote < b.midiNote; });
    const Pipe first = *low, last = *high;
    const auto add = [&](const Pipe& like, int note) {
      if (rank.pipes.size() == 128) return;
      Pipe p = like;
      p.pipeId = editPipeId(n, static_cast<int>(rank.pipes.size()));
      p.midiNote = note;
      p.borrowedFromPipeId = like.pipeId;
      p.baseTuningDeviationCents += fromItsA(note) - fromItsA(like.midiNote);
      if (const auto& here = scaleHere())
        p.originalOrganPitchHz *= std::exp2((100.0 * (note - like.midiNote) + (*here)[static_cast<size_t>(note % 12)] - (*here)[static_cast<size_t>(like.midiNote % 12)]) / 1200.0);
      onGround(p, u, ground);
      rank.pipes.push_back(std::move(p));
    };
    for (int note = std::max(u.lowest, first.midiNote - 12); note < first.midiNote; ++note) add(first, note);
    for (int note = last.midiNote + 1; note <= std::min(u.highest, last.midiNote + 12); ++note) add(last, note);
  }

  void generate(int n, const OrganEdits::Rank& r, const Use& u, const DivisionGround& ground) {
    Rank rank;
    rank.rankId = editId(EditKind::Rank, n);
    rank.name = r.name.empty() ? recipeName(r.recipe) : r.name;
    rank.generated = true;
    rank.recipe = r.recipe;
    for (int key = u.lowest; key <= u.highest; ++key) {
      Pipe p;
      p.pipeId = editPipeId(n, key);
      p.midiNote = key;
      p.baseTuningDeviationCents = r.tuning.value_or(0.0) + fromItsA(key);
      PipeLayer layer;
      layer.layerId = p.pipeId;
      layer.generated = true;
      layer.gainDb = r.gain.value_or(0.0);
      layer.attacks.emplace_back();
      layer.attacks.back().id = p.pipeId;
      p.layers.push_back(std::move(layer));
      rank.pipes.push_back(std::move(p));
    }
    tuneGenerated(rank);
    if (const auto& scale = scaleHere())
      for (auto& p : rank.pipes) p.originalOrganPitchHz = plainPitchHz(p) * std::exp2(((*scale)[static_cast<size_t>(p.midiNote % 12)] + r.tuning.value_or(0.0)) / 1200.0);
    // The air a pipe takes goes by its length.
    for (auto& p : rank.pipes) onGround(p, u, ground);
    windchest(rank.rankId, ground.rank);
    m_.ranks[rank.rankId] = std::move(rank);
  }

  // How far a note of this organ is beside equal temperament from its A, in
  // cents, where the definition does not say. The A is the processor's to find.
  double fromItsA(int note) const { return scale_ && note >= 0 ? (*scale_)[static_cast<size_t>(note % 12)] - (*scale_)[9] : 0.0; }

  // The pitches the pipes of an organ had where it stands, for the player who
  // has them played: this organ's, and another's at home.
  const std::optional<ScaleCents>& scaleHere() {
    if (!here_) here_ = scaleOf(m_, [](const Pipe& p) { return p.originalOrganPitchHz; });
    return *here_;
  }
  const std::optional<ScaleCents>& scaleAtHome(int source) {
    auto& at = home_[source];
    if (!at) at = scaleOf(*organ(source).model, [](const Pipe& p) { return p.originalOrganPitchHz; });
    return *at;
  }

  // A pipe of another organ, among this one's: as far beside them as it was
  // beside its own.
  void inTune(const Pipe& was, Pipe& p, const OrganEdits::Rank& r, const std::string& name, const std::optional<ScaleCents>& home) {
    const auto note = static_cast<size_t>(std::max(0, p.midiNote) % 12);
    double beside = 0.0;
    if (home && was.originalOrganPitchHz > 0.0) {
      beside = 1200.0 * std::log2(was.originalOrganPitchHz / plainPitchHz(was)) - (*home)[note];
      if (std::abs(beside) > 60.0) beside = 0.0;
    }
    const auto& here = scaleHere();
    p.originalOrganPitchHz = here ? plainPitchHz(p) * std::exp2(((*here)[note] + beside + r.tuning.value_or(0.0)) / 1200.0) : 0.0;
    // The beat of a celeste may be told by those pitches alone.
    if (here || !isCeleste(name) || was.baseTuningDeviationCents != 0.0 ||
        std::any_of(was.layers.begin(), was.layers.end(), [](const PipeLayer& l) { return l.detuneCents != 0.0; }))
      return;
    p.baseTuningDeviationCents += beside;
  }

  // The chest, the box and the tremulant of the division it is played in.
  void onGround(Pipe& p, const Use& u, const DivisionGround& ground) {
    if (const Pipe* like = ground.nearest(p.midiNote)) {
      standBeside(*like, p, m_);
      return;
    }
    p.windSourceCompartmentId = p.windOutputCompartmentId = 0;
    p.windMassFlowKgPerSec = 0.0;
    p.windFlowRandom = {};
    p.tremDepthRandom = {};
    for (const auto& [n, d] : e_.divisions) {
      if (d.base != u.division) continue;
      if (const auto box = m_.enclosures.find(d.enclosure.value_or(0)); box != m_.enclosures.end()) {
        m_.pipeEnclosure[p.pipeId] = box->first;
        ++box->second.numShades;
      }
      if (m_.tremulants.count(d.tremulant.value_or(0)) != 0) {
        TremulantPipeMod t;
        t.tremulantId = *d.tremulant;
        t.pitchDepthPct = 100.0;
        m_.tremulantPipes[p.pipeId] = t;
      }
    }
  }

  void windchest(Id rank, const Rank* like) {
    if (like == nullptr) return;
    if (const auto it = m_.rankWindchests.find(like->rankId); it != m_.rankWindchests.end()) {
      const std::string name = it->second;
      m_.rankWindchests[rank] = name;
    }
  }

  // A sample of another organ, with a number and a package of this one. `off`:
  // how far its pitch is from what its definition says, in cents.
  void bring(int source, SampleRef& s, double off) {
    // 100 Hz is the mark of a noise.
    if (s.pitchMethodCode == 4 && std::abs(s.pitchHz - 100.0) > 1e-9) s.pitchHz *= std::exp2(off / 1200.0);
    const OpenedOrgan& from = organ(source);
    const auto made = samples_.emplace(std::make_pair(source, s.sampleId), kSamples + static_cast<int>(samples_.size()));
    const auto package = packages_.emplace(std::make_pair(source, s.installationPackageId), kOwnFolderPackage - 1 - static_cast<int>(packages_.size()));
    if (package.second) {
      std::string& folder = m_.packageFolders[package.first->second];
      if (const auto f = from.folders.find(s.installationPackageId); f != from.folders.end()) {
        folder = f->second;
      } else if (const auto own = from.model->packageFolders.find(s.installationPackageId); own != from.model->packageFolders.end()) {
        folder = own->second;
      } else {
        folder = from.root;
        if (s.installationPackageId > 0) {
          char digits[16];
          std::snprintf(digits, sizeof digits, "%06d", s.installationPackageId);
          folder += std::string("/OrganInstallationPackages/") + digits;
        }
      }
    }
    s.sampleId = made.first->second;
    s.installationPackageId = package.first->second;
    s.packageId.clear();
    if (made.second) {
      m_.samples[s.sampleId] = s;
      m_.hasLicensedSamples = m_.hasLicensedSamples || s.licenceRequired;
      if (s.encrypted) {
        m_.hasEncryptedSamples = true;
        m_.encryptedFiles.push_back(s.fileName);
      }
    }
  }

  // The organ's own pistons take the stop in, drawn on none: those that set
  // the stops of its division.
  void pistons(const Stop& stop) {
    const auto with = drawnBy_.find(stop.divisionId);
    if (with == drawnBy_.end()) return;
    for (auto& [id, combo] : m_.combinations) {
      std::set<Id> set;
      for (const auto& e : combo.elements) set.insert(e.controlledSwitchId);
      size_t held = 0;
      for (const auto& by : with->second) held += std::any_of(by.begin(), by.end(), [&](Id s) { return set.count(s) != 0; }) ? 1 : 0;
      if (held == 0 || held * 2 < with->second.size()) continue;
      CombinationElement e;
      e.combinationId = id;
      e.controlledSwitchId = e.capturedSwitchId = stop.controllingSwitchId;
      combo.elements.push_back(e);
    }
  }

  const OrganEdits& e_;
  const OrganOpener& open_;
  OrganModel& m_;
  Look& look_;
  const std::optional<ScaleCents> scale_;
  OrganWiring wiring_;
  std::map<Id, DivisionGround> grounds_;
  std::map<Id, std::vector<std::set<Id>>> drawnBy_;  // division -> for each stop of it, the switches that draw it
  std::set<size_t> cut_;                             // linkages
  std::set<Id> left_;                                // ranks a stop had and has no more
  std::vector<Id> dropped_;                          // those of them that are not loaded
  std::map<int, Use> uses_;                          // added ranks that a stop has
  std::map<int, OpenedOrgan> opened_;
  std::optional<std::optional<ScaleCents>> here_;
  std::map<int, std::optional<std::optional<ScaleCents>>> home_;
  std::map<std::pair<int, Id>, Id> samples_, packages_;
};

}  // namespace

void tuneGenerated(Rank& rank) {
  const auto* feet = recipeValue(rank.recipe, "Footage");
  const auto* breaks = recipeValue(rank.recipe, "Breaks");
  for (auto& p : rank.pipes) {
    const double length = feetAt(feet != nullptr ? *feet : "8", breaks != nullptr ? *breaks : "", p.midiNote);
    const double was = plainPitchHz(p);
    p.basePitch64ftHarmonicNum = harmonicOf(length);
    p.originalOrganPitchHz *= plainPitchHz(p) / was;
    // The pitch its figures are written at, for the tuning to start from.
    const double hz = 440.0 * std::exp2((p.midiNote - 69) / 12.0) * 8.0 / length;
    for (auto& layer : p.layers)
      for (auto& a : layer.attacks) a.sample.resolvedPitchHz = hz;
  }
}

OrganModel outlineOf(const OrganModel& m) {
  OrganModel o;
  o.odfType = m.odfType;
  o.organName = m.organName;
  o.church = m.church;
  o.builder = m.builder;
  o.uniqueOrganId = m.uniqueOrganId;
  o.organVersion = m.organVersion;
  o.basePitchHz = m.basePitchHz;
  o.basePitchDeclared = m.basePitchDeclared;
  o.audioOutputTrimDb = m.audioOutputTrimDb;
  std::copy(std::begin(m.consoleWidthPx), std::end(m.consoleWidthPx), std::begin(o.consoleWidthPx));
  std::copy(std::begin(m.consoleHeightPx), std::end(m.consoleHeightPx), std::begin(o.consoleHeightPx));
  for (const auto& [id, r] : m.ranks) {
    Rank& rank = o.ranks[id];
    rank.rankId = r.rankId;
    rank.name = r.name;
    rank.percussive = r.percussive;
    rank.isNoise = r.isNoise;
    rank.noiseTriggerSwitchId = r.noiseTriggerSwitchId;
    rank.noiseEffect = r.noiseEffect;
    rank.generated = r.generated;
    rank.recipe = r.recipe;
  }
  o.rankWindchests = m.rankWindchests;
  o.stops = m.stops;
  o.switches = m.switches;
  o.switchLinkages = m.switchLinkages;
  o.divisions = m.divisions;
  o.keyboards = m.keyboards;
  o.everyKeyboardPlayable = m.everyKeyboardPlayable;
  o.keyActions = m.keyActions;
  o.keyboardKeys = m.keyboardKeys;
  o.divisionInputs = m.divisionInputs;
  o.textStyles = m.textStyles;
  o.combinations = m.combinations;
  o.enclosures = m.enclosures;
  o.tremulants = m.tremulants;
  o.continuousControls = m.continuousControls;
  o.continuousControlStages = m.continuousControlStages;
  o.displayPages = m.displayPages;
  o.imageSets = m.imageSets;
  o.keyImageSets = m.keyImageSets;
  o.packages = m.packages;
  o.packageFolders = m.packageFolders;
  return o;
}

void applyLook(const OrganEdits& edits, OrganModel& outline, std::vector<std::string>& notes) {
  if (!edits.name.empty()) outline.organName = edits.name;
  Look look(edits, outline, notes);
  look.names();
  look.stops();
  look.drawings();
}

std::string applyEdits(const OrganEdits& edits, const std::string& folder, const OrganOpener& open, OrganModel& model,
                       std::vector<std::string>& notes, const std::optional<ScaleCents>& scale) {
  if (!edits.name.empty()) model.organName = edits.name;
  if (edits.organId != 0) model.uniqueOrganId = edits.organId;
  model.packageFolders[kOwnFolderPackage] = folder;
  Look look(edits, model, notes);
  Sound sound(edits, open, model, look, scale);
  sound.before();
  look.names();
  look.stops();
  sound.stops();
  sound.after();
  look.drawings();
  return sound.stamp();
}

}  // namespace mp
