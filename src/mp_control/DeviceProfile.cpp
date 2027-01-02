#include "DeviceProfile.h"

#include <algorithm>
#include <cctype>
#include <functional>
#include <initializer_list>
#include <map>
#include <set>
#include <sstream>

#include <pugixml.hpp>

namespace mp {

namespace {

std::string lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string trim(const std::string& s) {
  const auto a = s.find_first_not_of(" \t\r");
  if (a == std::string::npos) return {};
  const auto b = s.find_last_not_of(" \t\r");
  return s.substr(a, b - a + 1);
}

bool readKind(const std::string& word, MidiSourceKind& kind) {
  const std::string w = lower(word);
  if (w == "note") kind = MidiSourceKind::Note;
  else if (w == "cc" || w == "controller") kind = MidiSourceKind::ControlChange;
  else return false;
  return true;
}

const char* kindWord(MidiSourceKind k) { return k == MidiSourceKind::ControlChange ? "cc" : "note"; }

bool inRange(int v, int lo, int hi) { return v >= lo && v <= hi; }

MidiSource sourceOf(const DevicePad& pad) {
  MidiSource s;
  s.kind = pad.kind;
  s.channel = pad.channel;
  s.number = pad.number;
  s.deviceId = pad.deviceId;
  return s;
}

bool lightsPad(const MidiSend& s, const DevicePad& pad) {
  return s.kind == pad.kind && s.channel == pad.lampChannelOr() && s.number == pad.number && s.sysExOn.empty() &&
         s.display == MidiDisplay::None;
}

MidiSource faderSource(const DeviceFader& f) {
  MidiSource s;
  s.kind = f.kind;
  s.channel = f.channel;
  s.number = f.number;
  return s;
}

bool showsFader(const MidiSend& s, const DeviceFader& f) {
  return s.kind == f.kind && s.channel == f.channel && s.number == f.number && s.sysExOn.empty() &&
         s.display == MidiDisplay::None;
}

// As a message finds its binding: one naming the device beats one for any
// device, and one on the channel beats one on any channel. The lowest wins.
int rankOf(const MidiSource& s) {
  return (s.deviceId == MidiDeviceMap::kAnyDevice ? 2 : 0) + (s.channel == 0 ? 1 : 0);
}

// Every binding `works` picks, the ones other windows made included, taken
// off with what its targets showed there.
void takeOff(MidiMap& map, const std::function<bool(const MidiBinding&)>& works,
             const std::function<bool(const MidiSend&)>& shown) {
  std::vector<PadTarget> had;
  for (const auto& b : map.bindings())
    if (works(b)) had.push_back({b.targetKind, b.targetId});
  map.removeBindings(works);
  for (const auto& t : had) {
    auto sends = map.sendsFor(t.kind, t.id);
    sends.erase(std::remove_if(sends.begin(), sends.end(), shown), sends.end());
    map.setSendsFor(t.kind, t.id, sends);
  }
}

// The target's light on the pad, in place of the one it had there.
void light(const DeviceProfile& device, MidiMap& map, const DevicePad& pad, PadTarget target,
           const std::string& output, int lamp, int off) {
  // A device without lamps has nothing to light, and a sequencer step has
  // no state to show.
  if (!device.lights || !(target.kind == MidiTargetKind::Switch || MidiMap::sendsOnOff(target.kind))) return;
  auto sends = map.sendsFor(target.kind, target.id);
  sends.erase(std::remove_if(sends.begin(), sends.end(), [&](const MidiSend& s) { return lightsPad(s, pad); }),
              sends.end());
  MidiSend s;
  s.targetKind = target.kind;
  s.targetId = target.id;
  s.kind = pad.kind;
  s.channel = pad.lampChannelOr();
  s.number = pad.number;
  s.high = lamp >= 0 ? lamp : device.lampOn;
  s.low = off >= 0 ? off : device.lampOff;
  s.device = output;
  sends.push_back(s);
  map.setSendsFor(target.kind, target.id, sends);
}

}  // namespace

PadFamily padFamily(const std::string& name) {
  const std::string n = lower(name);
  auto any = [&](std::initializer_list<const char*> words) {
    for (const char* w : words)
      if (n.find(w) != std::string::npos) return true;
    return false;
  };
  // Flutes whose names hold a reed or principal word.
  if (any({"nachthorn", "cor de nuit", "waldfl", "holzfl", "hohlfl", "nachtfl"})) return PadFamily::Flute;
  if (any({"mixtur", "mixture", "fourniture", "plein jeu", "cymbel", "cimbel", "zimbel", "scharf", "sharp",
           "sesquialt", "cornet", "rauschpfeife", "terzian", "acuta", "ripieno", "furniture", "mixtuur",
           "scherp", "carillon"}))
    return PadFamily::Mixture;
  // The woodwind reeds (#1653): oboes, bassoons, clarinets and their kin.
  if (any({"oboe", "hautbois", "hobo", "cor anglais", "english horn", "basson", "bassoon", "fagott", "clarinet",
           "clarinette", "chalumeau", "cromorne", "krumm", "kromhoorn", "musette", "schalm", "dulzian"}))
    return PadFamily::Woodwind;
  // Mutations: a single rank at a fifth, third or seventh. A quintade is a flute.
  if (any({"nasard", "nazard", "tierce", "larigot", "septi", "twelfth", "nineteenth", "terz"}) ||
      (n.find("quint") != std::string::npos && !any({"quintad", "quintat"})))
    return PadFamily::Mutation;
  if (any({"trompet", "trumpet", "trompette", "posaun", "bazuin", "bombard", "basson", "bassoon", "fagott",
           "oboe", "hautbois", "hobo", "clarinet", "clarinette", "cromorne", "krumm", "kromhoorn", "regal",
           "vox humana", "voix humaine", "tuba", "clairon", "clarion", "cornopean", "trombone", "schalm",
           "dulzian", "rankett", "cor anglais", "basun", "batten", "ophicleide", "horn", "chamade", "zink",
           "contrafagott", "musette", "bärpfeife"}))
    return PadFamily::Reed;
  if (any({"gamba", "gambe", "salicional", "viol", "céleste", "celeste", "vox angelica", "aeoline", "éoline",
           "dulciana", "fugara", "unda maris", "keraulophon", "string", "cello", "salicet", "voix cél"}))
    return PadFamily::String;
  if (any({"flöt", "flote", "flute", "flûte", "fluit", "bourdon", "gedackt", "gedeckt", "gedakt", "rohr",
           "subbas", "soubasse", "quintade", "quintaton", "nason", "nasard", "nazard", "tierce", "larigot",
           "clarabella", "doppel", "spitz", "koppel", "holpijp", "stopped", "sifflet", "piccolo", "terz",
           "bordun", "pommer", "flageolet", "bourdon", "rörfl", "gemshorn"}))
    return PadFamily::Flute;
  if (any({"principal", "prinzipal", "prestant", "praestant", "montre", "diapason", "octav", "octave", "oktav",
           "doublette", "fifteenth", "twelfth", "quint", "contrebasse", "choralbass", "open wood", "superoct",
           "double", "fourteenth", "nineteenth", "twentysecond", "italian", "octaaf"}))
    return PadFamily::Principal;
  return PadFamily::Other;
}

const char* familyColourName(PadFamily f) {
  switch (f) {
    case PadFamily::Principal: return "Blue";
    case PadFamily::Flute: return "Green";
    case PadFamily::String: return "Yellow";
    case PadFamily::Reed: return "Red";
    case PadFamily::Mixture: return "Violet";
    case PadFamily::Woodwind: return "Orange";
    case PadFamily::Mutation: return "Violet";
    case PadFamily::Other: break;
  }
  return "White";
}

const DevicePad* DeviceProfile::padAt(int row, int col) const {
  for (const auto& p : pads)
    if (p.row == row && p.col == col) return &p;
  return nullptr;
}

const DevicePad* DeviceProfile::padFor(MidiSourceKind kind, int channel, int number) const {
  for (const auto& p : pads)
    if (p.kind == kind && p.channel == channel && p.number == number) return &p;
  return nullptr;
}

bool DeviceProfile::matchesPort(const std::string& portName) const {
  const std::string n = lower(portName);
  for (const auto& p : ports)
    if (!p.empty() && n.find(p) != std::string::npos) return true;
  return false;
}

bool DeviceProfile::isPort(const std::string& portName) const {
  return matchesPort(portName) ||
         (!faderPort.empty() && lower(portName).find(lower(faderPort)) != std::string::npos);
}

bool DeviceProfile::parse(const std::string& text, DeviceProfile& out, std::string* why) {
  DeviceProfile p;
  auto fail = [&](int line, const std::string& what) {
    if (why != nullptr) *why = "line " + std::to_string(line) + ": " + what;
    return false;
  };
  std::istringstream in(text);
  std::string raw;
  int lineNo = 0;
  while (std::getline(in, raw)) {
    ++lineNo;
    const std::string line = trim(raw);
    if (line.empty() || line[0] == '#') continue;
    std::istringstream ls(line);
    std::string key;
    ls >> key;
    key = lower(key);
    std::string rest;
    std::getline(ls, rest);
    rest = trim(rest);
    std::istringstream rs(rest);
    if (key == "name") {
      p.name = rest;
    } else if (key == "port") {
      if (!rest.empty()) p.ports.push_back(lower(rest));
    } else if (key == "grid") {
      if (!(rs >> p.rows >> p.cols) || !inRange(p.rows, 1, 32) || !inRange(p.cols, 1, 32))
        return fail(lineNo, "grid needs rows and columns, 1 to 32");
    } else if (key == "pads") {
      std::string kw;
      int channel = 0, first = 0, rowStep = 0, colStep = 0;
      MidiSourceKind kind;
      if (!(rs >> kw >> channel >> first >> rowStep >> colStep) || !readKind(kw, kind) || !inRange(channel, 1, 16))
        return fail(lineNo, "pads needs a kind, a channel, a first number, a row step and a column step");
      if (p.rows == 0) return fail(lineNo, "grid comes before pads");
      for (int r = 0; r < p.rows; ++r)
        for (int c = 0; c < p.cols; ++c) {
          const int n = first + r * rowStep + c * colStep;
          if (!inRange(n, 0, 127)) return fail(lineNo, "a pad number falls outside 0 to 127");
          p.pads.push_back({r, c, kind, channel, n});
        }
    } else if (key == "pad") {
      DevicePad pad;
      std::string kw;
      if (!(rs >> pad.row >> pad.col >> kw >> pad.channel >> pad.number) || !readKind(kw, pad.kind) ||
          !inRange(pad.channel, 1, 16) || !inRange(pad.number, 0, 127) || pad.row < 0 || pad.col < 0)
        return fail(lineNo, "pad needs a row, a column, a kind, a channel and a number");
      p.rows = std::max(p.rows, pad.row + 1);
      p.cols = std::max(p.cols, pad.col + 1);
      p.pads.erase(std::remove_if(p.pads.begin(), p.pads.end(),
                                  [&](const DevicePad& o) { return o.row == pad.row && o.col == pad.col; }),
                   p.pads.end());
      p.pads.push_back(pad);
    } else if (key == "lamp") {
      if (!(rs >> p.lampOn >> p.lampOff) || !inRange(p.lampOn, 0, 127) || !inRange(p.lampOff, 0, 127))
        return fail(lineNo, "lamp needs an on value and an off value, 0 to 127");
    } else if (key == "colours" || key == "colors") {
      std::string name;
      int v = 0;
      while (rs >> name >> v) {
        if (!inRange(v, 0, 127)) return fail(lineNo, "a colour value falls outside 0 to 127");
        p.colours.emplace_back(name, v);
      }
    } else if (key == "init") {
      if (!parseMidiText(rest, p.init)) return fail(lineNo, "init needs whole MIDI messages in hex");
    } else {
      return fail(lineNo, "unknown setting " + key);
    }
  }
  if (p.pads.empty()) return fail(lineNo, "the profile names no pads");
  if (p.name.empty()) p.name = "Controller";
  out = std::move(p);
  return true;
}

std::string DeviceProfile::toText() const {
  std::ostringstream o;
  o << "name " << name << "\n";
  for (const auto& port : ports) o << "port " << port << "\n";
  o << "grid " << rows << " " << cols << "\n";
  for (const auto& pad : pads)
    o << "pad " << pad.row << " " << pad.col << " " << kindWord(pad.kind) << " " << pad.channel << " " << pad.number
      << "\n";
  o << "lamp " << lampOn << " " << lampOff << "\n";
  if (!colours.empty()) {
    o << "colours";
    for (const auto& [n, v] : colours) o << " " << n << " " << v;
    o << "\n";
  }
  if (!init.empty()) o << "init " << midiText(init) << "\n";
  return o.str();
}

const std::vector<DeviceProfile>& DeviceProfile::builtIn() {
  static const std::vector<DeviceProfile> profiles = [] {
    // The Launchpad line comes as matrix controller files
    // (resources/controllers); these are the text profiles.
    // Notes 0 to 63, bottom-left 0; velocity 1 green, 3 red, 5 yellow.
    const char* apcMini =
        "name APC mini\nport apc mini\ngrid 8 8\npads note 1 56 -8 1\nlamp 1 0\ncolours green 1 red 3 yellow 5\n";
    std::vector<DeviceProfile> out;
    for (const char* t : {apcMini}) {
      DeviceProfile p;
      if (parse(t, p)) out.push_back(std::move(p));
    }
    return out;
  }();
  return profiles;
}

int DeviceProfile::forPort(const std::vector<DeviceProfile>& profiles, const std::string& portName) {
  // "launchpad" matches every Launchpad; "lpx midi" only the X: the longest
  // piece that matches names the device.
  const std::string n = lower(portName);
  int best = -1;
  size_t bestLength = 0;
  for (size_t i = 0; i < profiles.size(); ++i)
    for (const auto& piece : profiles[i].ports)
      if (!piece.empty() && n.find(piece) != std::string::npos && piece.size() > bestLength) {
        best = static_cast<int>(i);
        bestLength = piece.size();
      }
  return best;
}

namespace {

// A port's name with every piece of its profile taken out: what tells one
// unit of a model from another ("2- " before a second Launchpad's ports).
std::string unitKey(const DeviceProfile& p, const std::string& portName) {
  std::string n = lower(portName);
  std::vector<std::string> pieces = p.ports;
  if (!p.faderPort.empty()) pieces.push_back(lower(p.faderPort));
  std::sort(pieces.begin(), pieces.end(), [](const std::string& a, const std::string& b) { return a.size() > b.size(); });
  for (const auto& piece : pieces)
    for (size_t at; !piece.empty() && (at = n.find(piece)) != std::string::npos;) n.erase(at, piece.size());
  std::string key;
  for (char c : n)
    if (c != ' ' && c != '-' && c != '_') key += c;
  return key;
}

} // namespace

std::vector<DeviceUnit> DeviceProfile::units(const std::vector<DeviceProfile>& profiles,
                                             const std::vector<std::string>& portNames) {
  std::vector<DeviceUnit> out;
  std::vector<std::string> keys;
  auto unitFor = [&](int profile, const std::string& key) -> DeviceUnit& {
    for (size_t i = 0; i < out.size(); ++i)
      if (out[i].profile == profile && keys[i] == key) return out[i];
    out.push_back({profile, {}, {}});
    keys.push_back(key);
    return out.back();
  };
  for (const auto& port : portNames) {
    const std::string n = lower(port);
    // A fader port first: "LPMiniMK3 DAW" also holds "launchpad mini mk3"
    // on some systems, and it is never a device of its own.
    int faderOf = -1;
    for (size_t i = 0; i < profiles.size() && faderOf < 0; ++i)
      if (!profiles[i].faderPort.empty() && n.find(lower(profiles[i].faderPort)) != std::string::npos)
        faderOf = static_cast<int>(i);
    if (faderOf >= 0) {
      DeviceUnit& u = unitFor(faderOf, unitKey(profiles[static_cast<size_t>(faderOf)], port));
      if (u.faderPort.empty()) u.faderPort = port;
      continue;
    }
    const int p = forPort(profiles, port);
    if (p < 0) continue;
    DeviceUnit& u = unitFor(p, unitKey(profiles[static_cast<size_t>(p)], port));
    if (u.padPort.empty()) u.padPort = port;
  }
  // A fader port with no pad port is no device to show.
  std::vector<DeviceUnit> shown;
  for (auto& u : out)
    if (!u.padPort.empty()) shown.push_back(std::move(u));
  return shown;
}

namespace {

bool readShape(const std::string& word, PadShape& shape) {
  const std::string w = lower(word);
  if (w.empty() || w == "square") shape = PadShape::Square;
  else if (w == "round") shape = PadShape::Round;
  else if (w == "logo") shape = PadShape::Logo;
  else if (w == "white") shape = PadShape::WhiteKey;
  else if (w == "black") shape = PadShape::BlackKey;
  else return false;
  return true;
}

void placePad(DeviceProfile& p, const DevicePad& pad) {
  p.rows = std::max(p.rows, pad.row + 1);
  p.cols = std::max(p.cols, pad.col + 1);
  p.pads.erase(std::remove_if(p.pads.begin(), p.pads.end(),
                              [&](const DevicePad& o) { return o.row == pad.row && o.col == pad.col; }),
               p.pads.end());
  p.pads.push_back(pad);
}

}  // namespace

bool DeviceProfile::parseXml(const std::string& text, DeviceProfile& out, std::string* why) {
  auto fail = [&](const std::string& what) {
    if (why != nullptr) *why = what;
    return false;
  };
  pugi::xml_document doc;
  if (!doc.load_buffer(text.data(), text.size())) return fail("not XML");
  const auto root = doc.child("controller");
  if (!root) return fail("no controller element");
  DeviceProfile p;
  p.name = trim(root.attribute("name").as_string());
  p.ownDevice = lower(root.attribute("type").as_string()) == "keyboard";
  p.lights = lower(root.attribute("lights").as_string()) != "none";
  for (const auto port : root.children("port")) {
    const std::string m = lower(trim(port.attribute("match").as_string()));
    if (!m.empty()) p.ports.push_back(m);
  }
  if (const auto grid = root.child("grid")) {
    p.rows = grid.attribute("rows").as_int();
    p.cols = grid.attribute("columns").as_int();
    if (!inRange(p.rows, 1, 32) || !inRange(p.cols, 1, 32)) return fail("grid needs rows and columns, 1 to 32");
  }
  for (const auto el : root.children()) {
    const std::string tag = el.name();
    if (tag != "pads" && tag != "pad") continue;
    DevicePad base;
    if (!readKind(el.attribute("kind").as_string("note"), base.kind)) return fail(tag + ": kind is note or cc");
    if (!readShape(el.attribute("shape").as_string(), base.shape)) return fail(tag + ": shape is square, round, logo, white or black");
    base.channel = el.attribute("channel").as_int(1);
    base.row = el.attribute("row").as_int();
    base.col = el.attribute("column").as_int();
    base.lampChannel = el.attribute("lampChannel").as_int(0);
    if (!inRange(base.lampChannel, 0, 16)) return fail(tag + ": lampChannel 1 to 16");
    if (!inRange(base.channel, 1, 16) || !inRange(base.row, 0, 31) || !inRange(base.col, 0, 31))
      return fail(tag + ": channel 1 to 16, row and column 0 to 31");
    if (tag == "pad") {
      base.label = el.attribute("label").as_string();
      base.number = el.attribute("number").as_int(-1);
      if (!inRange(base.number, 0, 127)) return fail("pad: number 0 to 127");
      placePad(p, base);
      continue;
    }
    const int rows = el.attribute("rows").as_int(1), cols = el.attribute("columns").as_int(1);
    const int first = el.attribute("first").as_int(), rowStep = el.attribute("rowStep").as_int();
    const int colStep = el.attribute("columnStep").as_int(1);
    if (!inRange(rows, 1, 32) || !inRange(cols, 1, 32)) return fail("pads: rows and columns 1 to 32");
    // Printed labels, row by row, separated by '|'.
    std::vector<std::string> labels;
    {
      const std::string all = el.attribute("labels").as_string();
      size_t from = 0;
      while (!all.empty() && from <= all.size()) {
        const size_t bar = all.find('|', from);
        labels.push_back(all.substr(from, bar == std::string::npos ? std::string::npos : bar - from));
        if (bar == std::string::npos) break;
        from = bar + 1;
      }
    }
    for (int r = 0; r < rows; ++r)
      for (int c = 0; c < cols; ++c) {
        DevicePad pad = base;
        if (const size_t k = static_cast<size_t>(r * cols + c); k < labels.size()) pad.label = labels[k];
        pad.row = base.row + r;
        pad.col = base.col + c;
        pad.number = first + r * rowStep + c * colStep;
        if (!inRange(pad.number, 0, 127)) return fail("pads: a pad number falls outside 0 to 127");
        placePad(p, pad);
      }
  }
  if (const auto lamp = root.child("lamp")) {
    p.lampOn = lamp.attribute("on").as_int(127);
    p.lampOff = lamp.attribute("off").as_int(0);
    p.flashChannel = lamp.attribute("flashChannel").as_int(0);
    p.pulseChannel = lamp.attribute("pulseChannel").as_int(0);
    if (!inRange(p.lampOn, 0, 127) || !inRange(p.lampOff, 0, 127) || !inRange(p.flashChannel, 0, 16) ||
        !inRange(p.pulseChannel, 0, 16))
      return fail("lamp: values 0 to 127, channels 1 to 16");
  }
  for (const auto c : root.children("colour")) {
    const int v = c.attribute("value").as_int(-1);
    const std::string n = trim(c.attribute("name").as_string());
    if (!inRange(v, 0, 127) || n.empty()) return fail("colour needs a name and a value 0 to 127");
    p.colours.emplace_back(n, v);
  }
  if (const auto pal = root.child("palette")) {
    std::istringstream in(pal.child_value());
    std::string word;
    while (in >> word) {
      if (word.size() != 7 || word[0] != '#') return fail("palette: colours as #rrggbb");
      try {
        p.palette.push_back(static_cast<uint32_t>(std::stoul(word.substr(1), nullptr, 16)));
      } catch (...) {
        return fail("palette: colours as #rrggbb");
      }
      if (p.palette.size() > 128) return fail("palette: at most 128 colours");
    }
  }
  if (const auto s = root.child("setup"); s && !parseMidiText(s.child_value(), p.init))
    return fail("setup needs whole MIDI messages in hex");
  if (const auto s = root.child("release"); s && !parseMidiText(s.child_value(), p.release))
    return fail("release needs whole MIDI messages in hex");
  if (const auto f = root.child("faders")) {
    p.faderPort = lower(trim(f.attribute("port").as_string()));
    const bool feedback = f.attribute("feedback").as_bool(true);
    if (!parseMidiText(f.attribute("setup").as_string(), p.faderSetup) ||
        !parseMidiText(f.attribute("release").as_string(), p.faderRelease))
      return fail("faders: setup and release need whole MIDI messages in hex");
    for (const auto el : f.children("fader")) {
      DeviceFader fd;
      fd.column = el.attribute("column").as_int();
      fd.channel = el.attribute("channel").as_int(1);
      fd.number = el.attribute("number").as_int(-1);
      const std::string shape = lower(el.attribute("shape").as_string("fader"));
      if (shape == "fader") fd.shape = ControlShape::Fader;
      else if (shape == "knob") fd.shape = ControlShape::Knob;
      else if (shape == "encoder") fd.shape = ControlShape::Encoder;
      else return fail("fader shape is fader, knob or encoder");
      fd.row = el.attribute("row").as_int(0);
      fd.length = el.attribute("length").as_int(fd.shape == ControlShape::Fader ? 8 : 1);
      fd.horizontal = lower(el.attribute("orient").as_string("vertical")) == "horizontal";
      fd.feedback = el.attribute("feedback").as_bool(feedback);
      if (!inRange(fd.row, 0, 31) || !inRange(fd.length, 1, 32)) return fail("fader row 0 to 31, length 1 to 32");
      if (!readKind(el.attribute("kind").as_string("cc"), fd.kind) || !inRange(fd.channel, 1, 16) ||
          !inRange(fd.number, 0, 127) || !inRange(fd.column, 0, 31))
        return fail("fader needs a kind, a channel 1 to 16 and a number 0 to 127");
      p.faders.push_back(fd);
    }
  }
  if (p.pads.empty() && p.faders.empty()) return fail("the controller names no pads");
  if (p.name.empty()) p.name = "Controller";
  std::sort(p.pads.begin(), p.pads.end(),
            [](const DevicePad& a, const DevicePad& b) { return a.row != b.row ? a.row < b.row : a.col < b.col; });
  out = std::move(p);
  return true;
}

void DeviceProfile::bindTo(int deviceId) {
  if (!ownDevice) return;
  for (auto& pad : pads) pad.deviceId = deviceId;
}

uint32_t DeviceProfile::paletteColour(int value) const {
  if (value < 0 || value >= static_cast<int>(palette.size())) return 0;
  return palette[static_cast<size_t>(value)];
}

std::vector<std::pair<size_t, Id>> DeviceProfile::autoLayout(const std::vector<std::vector<Id>>& groups) const {
  // The square pads, row by row.
  // Pads given one by one (a keyboard's keys) come in any order.
  std::map<int, std::vector<size_t>> byRow;
  for (size_t i = 0; i < pads.size(); ++i)
    if (takesStops(pads[i].shape)) byRow[pads[i].row].push_back(i);
  std::vector<std::vector<size_t>> rowsOfPads;
  for (auto& [row, padsOfRow] : byRow) rowsOfPads.push_back(std::move(padsOfRow));
  for (auto& r : rowsOfPads)
    std::sort(r.begin(), r.end(), [&](size_t a, size_t b) { return pads[a].col < pads[b].col; });
  std::vector<std::pair<size_t, Id>> out;
  size_t row = 0;
  for (const auto& group : groups) {
    if (group.empty()) continue;
    size_t col = 0;
    for (Id id : group) {
      if (row >= rowsOfPads.size()) return out;
      out.emplace_back(rowsOfPads[row][col], id);
      if (++col == rowsOfPads[row].size()) {
        col = 0;
        ++row;
      }
    }
    if (col != 0) ++row;
  }
  return out;
}

void DeviceProfile::assign(MidiMap& map, const DevicePad& pad, Id switchId, const std::string& output,
                           int lamp, int off) const {
  assign(map, pad, PadTarget{MidiTargetKind::Switch, switchId}, output, lamp, off);
}

void DeviceProfile::assign(MidiMap& map, const DevicePad& pad, PadTarget target, const std::string& output,
                           int lamp, int off) const {
  clear(map, pad);
  if (!target.valid()) return;
  // A switch flips at each press, and so does Set, as its button on the
  // screen does; a program button fires on the press, as the MIDI window
  // binds it.
  const bool isSwitch = target.kind == MidiTargetKind::Switch;
  const bool flips = isSwitch || target.kind == MidiTargetKind::Setter ||
                     target.kind == MidiTargetKind::ScopeShow || target.kind == MidiTargetKind::ScopeSet;
  MidiBinding b;
  b.source = sourceOf(pad);
  b.targetKind = target.kind;
  b.targetId = target.id;
  b.trigger = flips ? MidiTrigger::Toggle : MidiTrigger::Momentary;
  b.latching = flips;
  map.bind(b);
  light(*this, map, pad, target, output, lamp, off);
}

void DeviceProfile::setColours(MidiMap& map, const DevicePad& pad, const std::string& output, int lamp,
                               int off) const {
  const PadTarget first = targetOf(map, pad);
  if (!first.valid()) return;
  // The pad shows whichever of its targets moved last, so the others that
  // light it change too.
  std::vector<PadTarget> lit{first};
  for (const auto& b : map.bindings()) {
    const PadTarget t{b.targetKind, b.targetId};
    if (t.kind == MidiTargetKind::Keyboard || !answers(map, b.source, pad) ||
        std::find(lit.begin(), lit.end(), t) != lit.end())
      continue;
    const auto sends = map.sendsFor(t.kind, t.id);
    if (std::any_of(sends.begin(), sends.end(), [&](const MidiSend& s) { return lightsPad(s, pad); }))
      lit.push_back(t);
  }
  for (const auto& t : lit) light(*this, map, pad, t, output, lamp, off);
}

int DeviceProfile::offOf(const MidiMap& map, const DevicePad& pad) const {
  const PadTarget t = targetOf(map, pad);
  if (!t.valid()) return -1;
  for (const auto& s : map.sendsFor(t.kind, t.id))
    if (lightsPad(s, pad)) return s.low;
  return -1;
}

int DeviceProfile::lampOf(const MidiMap& map, const DevicePad& pad) const {
  const PadTarget t = targetOf(map, pad);
  if (!t.valid()) return -1;
  for (const auto& s : map.sendsFor(t.kind, t.id))
    if (lightsPad(s, pad)) return s.high;
  return -1;
}

bool DeviceProfile::addLamp(MidiMap& map, const DevicePad& pad, Id switchId, const std::string& output,
                            int lamp) const {
  return addLamp(map, pad, PadTarget{MidiTargetKind::Switch, switchId}, output, lamp);
}

bool DeviceProfile::addLamp(MidiMap& map, const DevicePad& pad, PadTarget target, const std::string& output,
                            int lamp) const {
  if (!lights || !target.valid()) return false;
  if (target.kind != MidiTargetKind::Switch && !MidiMap::sendsOnOff(target.kind)) return false;
  auto sends = map.sendsFor(target.kind, target.id);
  for (const auto& s : sends)
    if (lightsPad(s, pad)) return false;
  MidiSend s;
  s.targetKind = target.kind;
  s.targetId = target.id;
  s.kind = pad.kind;
  s.channel = pad.lampChannelOr();
  s.number = pad.number;
  s.high = lamp >= 0 ? lamp : lampOn;
  s.low = lampOff;
  s.device = output;
  sends.push_back(s);
  map.setSendsFor(target.kind, target.id, sends);
  return true;
}

void DeviceProfile::clear(MidiMap& map, const DevicePad& pad) const {
  takeOff(
      map,
      [&](const MidiBinding& b) { return b.targetKind != MidiTargetKind::Keyboard && answers(map, b.source, pad); },
      [&](const MidiSend& s) { return lightsPad(s, pad); });
}

void DeviceProfile::putBack(MidiMap& map, const MidiMap& before, const std::vector<std::string>& outputs) const {
  const auto works = [this](const MidiMap& m, const MidiBinding& b) {
    return b.targetKind != MidiTargetKind::Keyboard &&
           (std::any_of(pads.begin(), pads.end(), [&](const DevicePad& p) { return answers(m, b.source, p); }) ||
            std::any_of(faders.begin(), faders.end(), [&](const DeviceFader& f) { return answers(m, b.source, f); }));
  };
  const auto itsOutput = [&](const MidiSend& s) {
    return !s.device.empty() &&
           (isPort(s.device) || std::find(outputs.begin(), outputs.end(), s.device) != outputs.end());
  };
  const auto shown = [&](const MidiSend& s) {
    return (s.device.empty() || itsOutput(s)) &&
           (std::any_of(pads.begin(), pads.end(), [&](const DevicePad& p) { return lightsPad(s, p); }) ||
            std::any_of(faders.begin(), faders.end(), [&](const DeviceFader& f) { return showsFader(s, f); }));
  };
  // What its pads and faders work, before and now, and what else lights them
  // on its own output. A light sent to every output may be another console's.
  // A manual's send names a shift of its keys, and no light.
  std::set<std::pair<MidiTargetKind, Id>> targets;
  for (const MidiMap* m : std::initializer_list<const MidiMap*>{&before, &map}) {
    for (const auto& b : m->bindings())
      if (works(*m, b)) targets.insert({b.targetKind, b.targetId});
    for (const auto& s : m->sends())
      if (s.targetKind != MidiTargetKind::Keyboard && itsOutput(s) && shown(s))
        targets.insert({s.targetKind, s.targetId});
  }
  map.removeBindings([&](const MidiBinding& b) { return works(map, b); });
  for (const auto& [kind, id] : targets) {
    auto sends = map.sendsFor(kind, id);
    sends.erase(std::remove_if(sends.begin(), sends.end(), shown), sends.end());
    for (const auto& s : before.sendsFor(kind, id))
      if (shown(s)) sends.push_back(s);
    map.setSendsFor(kind, id, sends);
  }
  for (const auto& b : before.bindings())
    if (works(before, b)) map.bindFrom(before, b);
}

void DeviceProfile::assignFader(MidiMap& map, const DeviceFader& fader, Id controlId,
                                const std::string& output) const {
  takeOff(
      map,
      [&](const MidiBinding& b) { return b.targetKind != MidiTargetKind::Keyboard && answers(map, b.source, fader); },
      [&](const MidiSend& s) { return showsFader(s, fader); });
  if (controlId == 0) return;
  MidiBinding b;
  b.source = faderSource(fader);
  b.targetKind = MidiTargetKind::ContinuousControl;
  b.targetId = controlId;
  b.trigger = fader.shape == ControlShape::Encoder ? MidiTrigger::Relative : MidiTrigger::Toggle;
  map.bind(b);
  auto sends = map.sendsFor(MidiTargetKind::ContinuousControl, controlId);
  MidiSend s;
  s.targetKind = MidiTargetKind::ContinuousControl;
  s.targetId = controlId;
  s.kind = fader.kind;
  s.channel = fader.channel;
  s.number = fader.number;
  s.low = 0;
  s.high = 127;
  s.device = output;
  // A fader with no lights or motor has nothing to show.
  if (fader.feedback) sends.push_back(s);
  map.setSendsFor(MidiTargetKind::ContinuousControl, controlId, sends);
}

Id DeviceProfile::controlOf(const MidiMap& map, const DeviceFader& fader) const {
  Id best = 0;
  int bestRank = 4;
  for (const auto& b : map.bindings()) {
    if (b.targetKind != MidiTargetKind::ContinuousControl || !answers(map, b.source, fader)) continue;
    if (const int rank = rankOf(b.source); rank < bestRank) {
      bestRank = rank;
      best = b.targetId;
    }
  }
  return best;
}

bool DeviceProfile::answers(const MidiMap& map, const MidiSource& source, const DeviceFader& fader) const {
  return source.kind == fader.kind && source.number == fader.number &&
         (source.channel == 0 || source.channel == fader.channel) &&
         (source.deviceId == MidiDeviceMap::kAnyDevice || isPort(map.devices().nameFor(source.deviceId)));
}

bool DeviceProfile::answers(const MidiMap& map, const MidiSource& source, const DevicePad& pad) const {
  if (source.kind != pad.kind || source.number != pad.number) return false;
  if (source.channel != 0 && pad.channel != 0 && source.channel != pad.channel) return false;
  if (source.deviceId == pad.deviceId || source.deviceId == MidiDeviceMap::kAnyDevice) return true;
  // A pad learned in another window names the input it came from.
  return pad.deviceId == MidiDeviceMap::kAnyDevice && matchesPort(map.devices().nameFor(source.deviceId));
}

PadTarget DeviceProfile::targetOf(const MidiMap& map, const DevicePad& pad) const {
  PadTarget best;
  int bestRank = 4;
  for (const auto& b : map.bindings()) {
    if (b.targetKind == MidiTargetKind::Keyboard || b.targetKind == MidiTargetKind::ContinuousControl ||
        b.targetKind == MidiTargetKind::None || !answers(map, b.source, pad))
      continue;
    if (const int rank = rankOf(b.source); rank < bestRank) {
      bestRank = rank;
      best = {b.targetKind, b.targetId};
    }
  }
  return best;
}

Id DeviceProfile::switchOf(const MidiMap& map, const DevicePad& pad) const {
  const PadTarget t = targetOf(map, pad);
  return t.kind == MidiTargetKind::Switch ? t.id : 0;
}

}  // namespace mp
