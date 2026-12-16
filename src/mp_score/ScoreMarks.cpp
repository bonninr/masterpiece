#include "ScoreMarks.h"

#include <pugixml.hpp>

#include <algorithm>
#include <map>
#include <sstream>
#include <vector>

namespace mp {

namespace {
constexpr const char* kNoteTag = "masterpiece-note";
constexpr const char* kRegistrationTag = "masterpiece-registration";
constexpr const char* kJumpTag = "masterpiece-jump";
constexpr const char* kCombinationTag = "masterpiece-combination";
constexpr const char* kManualsTag = "masterpiece-manuals";
constexpr const char* kSettingsField = "masterpiece-settings";

const char* tagOf(ScoreMark::Kind kind) {
  switch (kind) {
    case ScoreMark::Kind::Note: return kNoteTag;
    case ScoreMark::Kind::Registration: return kRegistrationTag;
    case ScoreMark::Kind::Jump: return kJumpTag;
    case ScoreMark::Kind::Combination: return kCombinationTag;
    case ScoreMark::Kind::Manuals: return kManualsTag;
  }
  return kNoteTag;
}

// Whitespace between elements, kept so a file saved again looks as it did.
bool blank(const pugi::xml_node& n) {
  if (n.type() != pugi::node_pcdata) return false;
  for (const char* c = n.value(); *c != 0; ++c)
    if (*c != ' ' && *c != '\t' && *c != '\n' && *c != '\r') return false;
  return true;
}

pugi::xml_node otherDirectionOf(const pugi::xml_node& direction) {
  for (auto type : direction.children("direction-type"))
    if (auto other = type.child("other-direction")) return other;
  return {};
}

std::string firstLine(const std::string& text) { return text.substr(0, text.find('\n')); }

std::string afterFirstLine(const std::string& text) {
  const auto nl = text.find('\n');
  return nl == std::string::npos ? std::string() : text.substr(nl + 1);
}

struct Writer : pugi::xml_writer {
  std::string out;
  void write(const void* data, size_t size) override { out.append(static_cast<const char*>(data), size); }
};
}  // namespace

struct ScoreMarks::Impl {
  pugi::xml_document doc;
  std::vector<pugi::xml_node> notes;
  std::map<std::string, size_t> byId;
  // The file's own text around the score's root element (the declaration,
  // the doctype, the lines between them), which the parser does not keep.
  std::string before, after;
  bool around = false;

  void keepAround(const std::string& text) {
    around = false;
    const auto root = doc.document_element();
    if (!root) return;
    const std::string name = root.name();
    const auto at = static_cast<size_t>(root.offset_debug());
    if (at == 0 || at > text.size() || text.compare(at - 1, name.size() + 1, "<" + name) != 0) return;
    const auto close = text.rfind("</" + name);
    if (close == std::string::npos || close < at) return;
    const auto end = text.find('>', close);
    if (end == std::string::npos) return;
    before = text.substr(0, at - 1);
    after = text.substr(end + 1);
    around = true;
  }

  std::string text() const {
    Writer w;
    if (!around) {
      doc.save(w, "", pugi::format_raw | pugi::format_no_declaration);
      return w.out;
    }
    doc.document_element().print(w, "", pugi::format_raw);
    return before + w.out + after;
  }
};

ScoreMarks::ScoreMarks() : impl_(new Impl) {}
ScoreMarks::~ScoreMarks() = default;

bool ScoreMarks::hasNote(const std::string& id) const { return impl_->byId.count(id) != 0; }

bool ScoreMarks::load(const std::string& musicXml) {
  Impl& i = *impl_;
  i.doc.reset();
  i.notes.clear();
  i.byId.clear();
  noteIds_.clear();
  marks.clear();
  staffTexts.clear();
  settings.clear();
  engraving_ = musicXml;
  // The line ends kept as they are, so a file is written back as it was read.
  const auto parsed = i.doc.load_buffer(musicXml.data(), musicXml.size(),
                                        (pugi::parse_full | pugi::parse_ws_pcdata) & ~pugi::parse_eol);
  if (!parsed) {
    i.doc.reset();
    return false;
  }
  i.keepAround(musicXml);

  // The notes in the file's order. Ids of their own for the engraver, which
  // takes a note's id from the file: "mpn1", "mpn2", ... never clash with a
  // file's, since those are put back once the copy is made.
  for (const auto& x : i.doc.select_nodes("//note")) i.notes.push_back(x.node());
  for (size_t k = 0; k < i.notes.size(); ++k) {
    std::string id = "mpn" + std::to_string(k + 1);
    i.byId.emplace(id, k);
    noteIds_.push_back(std::move(id));
  }

  // The marks, each belonging to the note after it in its measure; one
  // written after the measure's last note belongs to that note.
  std::vector<pugi::xml_node> taken;
  for (const auto& x : i.doc.select_nodes("//direction")) {
    const auto direction = x.node();
    const auto other = otherDirectionOf(direction);
    if (!other) continue;
    const std::string body = other.child_value();
    const std::string head = firstLine(body);
    if (head != kNoteTag && head != kRegistrationTag && head != kJumpTag && head != kCombinationTag &&
        head != kManualsTag)
      continue;
    pugi::xml_node note;
    for (auto n = direction.next_sibling(); n && !note; n = n.next_sibling())
      if (std::string(n.name()) == "note") note = n;
    for (auto n = direction.previous_sibling(); n && !note; n = n.previous_sibling())
      if (std::string(n.name()) == "note") note = n;
    taken.push_back(direction);
    if (!note) continue;
    size_t index = 0;
    while (index < i.notes.size() && i.notes[index] != note) ++index;
    if (index == i.notes.size()) continue;
    ScoreMark m;
    m.note = noteIds_[index];
    if (head == kNoteTag) {
      m.kind = ScoreMark::Kind::Note;
      m.text = afterFirstLine(body);
    } else {
      m.kind = head == kJumpTag          ? ScoreMark::Kind::Jump
               : head == kCombinationTag ? ScoreMark::Kind::Combination
               : head == kManualsTag     ? ScoreMark::Kind::Manuals
                                         : ScoreMark::Kind::Registration;
      const std::string rest = afterFirstLine(body);
      m.text = firstLine(rest);
      m.states = afterFirstLine(rest);
    }
    marks.push_back(std::move(m));
  }
  // The score's own words, for the manual changes they may name. A part's
  // staves follow the staves of the parts before it.
  {
    int offset = 0;
    for (const auto& px : i.doc.select_nodes("//part")) {
      const auto part = px.node();
      int staves = 1;
      if (const auto s = part.select_node(".//attributes/staves")) staves = std::max(1, s.node().text().as_int(1));
      for (const auto& dx : part.select_nodes(".//direction")) {
        const auto direction = dx.node();
        if (std::find(taken.begin(), taken.end(), direction) != taken.end()) continue;
        std::string words;
        for (const auto& w : direction.select_nodes("direction-type/words")) words += w.node().child_value();
        if (words.empty() || words.size() > 24) continue;
        const int staff = direction.child("staff") ? direction.child("staff").text().as_int(1) : 1;
        // The next note on its staff, else the next note.
        pugi::xml_node note, any;
        for (auto n = direction.next_sibling(); n && !note; n = n.next_sibling()) {
          if (std::string(n.name()) != "note") continue;
          if (!any) any = n;
          if ((n.child("staff") ? n.child("staff").text().as_int(1) : 1) == staff) note = n;
        }
        if (!note) note = any;
        if (!note) continue;
        size_t index = 0;
        while (index < i.notes.size() && i.notes[index] != note) ++index;
        if (index == i.notes.size()) continue;
        staffTexts.push_back({noteIds_[index], offset + staff, words});
      }
      offset += staves;
    }
  }
  // The settings, out of the score until it is saved again.
  for (const auto& x : i.doc.select_nodes("//identification/miscellaneous/miscellaneous-field")) {
    auto field = x.node();
    if (std::string(field.attribute("name").value()) != kSettingsField) continue;
    settings = field.child_value();
    auto misc = field.parent();
    if (const auto before = field.previous_sibling(); blank(before)) misc.remove_child(before);
    misc.remove_child(field);
    // A <miscellaneous> left empty but for blanks was the program's own.
    bool empty = true;
    for (auto c = misc.first_child(); c && empty; c = c.next_sibling()) empty = blank(c);
    if (empty) {
      auto ident = misc.parent();
      if (const auto before = misc.previous_sibling(); blank(before)) ident.remove_child(before);
      ident.remove_child(misc);
    }
    break;
  }
  // Out of the score, with the line each stood on.
  for (auto& direction : taken) {
    auto parent = direction.parent();
    if (const auto before = direction.previous_sibling(); blank(before)) parent.remove_child(before);
    parent.remove_child(direction);
  }

  // The copy for the engraver, the file's own ids put back after it.
  std::vector<std::pair<bool, std::string>> kept;
  kept.reserve(i.notes.size());
  for (size_t k = 0; k < i.notes.size(); ++k) {
    auto& n = i.notes[k];
    auto a = n.attribute("id");
    kept.emplace_back(static_cast<bool>(a), a.value());
    if (!a) a = n.append_attribute("id");
    a.set_value(noteIds_[k].c_str());
  }
  engraving_ = i.text();
  for (size_t k = 0; k < i.notes.size(); ++k) {
    auto& n = i.notes[k];
    if (kept[k].first) n.attribute("id").set_value(kept[k].second.c_str());
    else n.remove_attribute("id");
  }
  return true;
}

std::string ScoreMarks::save() const {
  Impl& i = *impl_;
  if (i.notes.empty() && !i.doc.first_child()) return engraving_;
  std::vector<std::pair<pugi::xml_node, pugi::xml_node>> added;  // the parent, the node
  for (const auto& m : marks) {
    const auto found = i.byId.find(m.note);
    if (found == i.byId.end()) continue;
    const auto note = i.notes[found->second];
    // A chord's notes start together, and nothing may come between them: the
    // mark goes before the chord's first.
    auto head = note;
    while (head.child("chord")) {
      auto prev = head.previous_sibling("note");
      if (!prev) break;
      head = prev;
    }
    auto parent = head.parent();
    auto direction = parent.insert_child_before("direction", head);
    direction.append_attribute("placement").set_value("above");
    auto other = direction.append_child("direction-type").append_child("other-direction");
    other.append_attribute("print-object").set_value("no");
    std::string body;
    if (m.kind == ScoreMark::Kind::Note) {
      body = std::string(kNoteTag) + "\n" + m.text;
    } else {
      std::string name = m.text;
      for (auto& c : name)
        if (c == '\n' || c == '\r') c = ' ';
      body = std::string(tagOf(m.kind)) + "\n" + name + "\n" + m.states;
    }
    other.append_child(pugi::node_pcdata).set_value(body.c_str());
    if (const auto staff = note.child("staff")) direction.append_copy(staff);
    added.emplace_back(parent, direction);
    // On a line of its own, indented as the note is.
    if (const auto before = direction.previous_sibling(); blank(before))
      added.emplace_back(parent, parent.insert_copy_after(before, direction));
  }
  // The settings, in the identification, made where the score has none:
  // after the work and movement titles, before the defaults, the credits and
  // the part list, as MusicXML orders them.
  auto root = i.doc.document_element();
  if (!settings.empty() && root) {
    auto ident = root.child("identification");
    if (!ident) {
      pugi::xml_node before;
      for (const char* name : {"defaults", "credit", "part-list"})
        if (!before) before = root.child(name);
      ident = before ? root.insert_child_before("identification", before) : root.prepend_child("identification");
      added.emplace_back(root, ident);
    }
    auto misc = ident.child("miscellaneous");
    if (!misc) {
      misc = ident.append_child("miscellaneous");
      added.emplace_back(ident, misc);
    }
    auto field = misc.append_child("miscellaneous-field");
    field.append_attribute("name").set_value(kSettingsField);
    field.append_child(pugi::node_pcdata).set_value(settings.c_str());
    added.emplace_back(misc, field);
  }
  std::string out = i.text();
  for (auto it = added.rbegin(); it != added.rend(); ++it) it->first.remove_child(it->second);
  return out;
}

namespace {
std::string lowerAscii(std::string s) {
  for (char& c : s)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return s;
}
}  // namespace

int manualWordCode(const std::string& words, const std::vector<std::pair<int, std::string>>& keyboards) {
  // The words, lower-case, without their dots, colons and spaces at the ends.
  std::string w = lowerAscii(words);
  const auto strip = [](char c) { return c == ' ' || c == '.' || c == ':' || c == '\t' || c == '\n' || c == '\r'; };
  while (!w.empty() && strip(w.back())) w.pop_back();
  size_t start = 0;
  while (start < w.size() && strip(w[start])) ++start;
  w = w.substr(start);
  if (w.empty()) return -1;
  // "Man. II", "Manual 2", "II": the keyboard by its place, as Hauptwerk counts
  // (1 the pedal, 2 the first manual).
  {
    std::string rest = w;
    for (const char* lead : {"manual", "man.", "man"})
      if (rest.rfind(lead, 0) == 0) {
        rest = rest.substr(std::string(lead).size());
        while (!rest.empty() && strip(rest.front())) rest.erase(rest.begin());
        break;
      }
    static const char* roman[] = {"i", "ii", "iii", "iv", "v", "vi"};
    int place = 0;
    for (int k = 0; k < 6; ++k)
      if (rest == roman[k]) place = k + 1;
    if (place == 0 && rest.size() == 1 && rest[0] >= '1' && rest[0] <= '6') place = rest[0] - '0';
    if (place > 0 && rest != w)  // a bare "II" says nothing of a manual
      for (const auto& [code, name] : keyboards)
        if (code == place + 1) return code;
  }
  // Each kind of manual: the words a score writes, and what its name holds.
  struct Kind {
    std::vector<const char*> words, names;
  };
  static const std::vector<Kind> kinds = {
      {{"gt", "gr", "great", "go", "g.o", "gd-o", "grand-orgue", "grand orgue", "hw", "hauptwerk", "hw.", "gw"},
       {"great", "grand", "haupt", "g.o", "hw", "hoofdwerk", "organo"}},
      {{"sw", "swell", "rec", "rec.", "récit", "recit", "réc", "sw.", "schw", "schwellwerk", "sw-"},
       {"swell", "récit", "recit", "schwell", "zwel", "expressif", "espressivo"}},
      {{"pos", "positif", "positiv", "pos.", "rp", "rückpositiv", "ruckpositiv", "rück", "rueckpositiv", "ch", "choir"},
       {"posit", "rück", "ruck", "rueck", "choir", "rugwerk"}},
      {{"solo", "so", "bomb", "bombarde"}, {"solo", "bombard"}},
      {{"ob", "oberwerk", "ow"}, {"ober"}},
      {{"bw", "brustwerk", "brust"}, {"brust", "borstwerk"}},
      {{"echo", "ec"}, {"echo"}},
      {{"ped", "pedal", "pédale", "pedale", "péd", "pd"}, {"ped", "péd"}},
  };
  for (const auto& kind : kinds) {
    if (std::none_of(kind.words.begin(), kind.words.end(), [&w](const char* x) { return w == x; })) continue;
    for (const auto& [code, name] : keyboards) {
      const std::string n = lowerAscii(name);
      if (std::any_of(kind.names.begin(), kind.names.end(),
                      [&n](const char* x) { return n.find(x) != std::string::npos; }))
        return code;
    }
    // The pedal by its code when no keyboard is named so.
    if (kind.names.front() == std::string("ped"))
      for (const auto& [code, name] : keyboards)
        if (code == 1) return code;
  }
  return -1;
}

}  // namespace mp
