#include "HwDocument.h"

#include <pugixml.hpp>

#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <unordered_map>

namespace composite {

namespace {
// Paths are UTF-8 everywhere here; a narrow path on Windows is not.
std::filesystem::path utf8Path(const std::string& s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); }
}  // namespace


namespace {

struct NamePool {
  std::mutex lock;
  std::deque<std::string> texts{std::string{}};  // 0 is no name; a deque keeps its elements in place
  std::unordered_map<std::string, NameId> ids;
};
NamePool& pool() {
  static NamePool p;
  return p;
}

struct DictionaryRow {
  const char* table;
  const char* field;
  const char* letter;
};
constexpr DictionaryRow kDictionary[] = {
#include "CompactFields.inc"
};

std::string trimmed(const char* s) {
  const char* a = s;
  while (*a == ' ' || *a == '\t' || *a == '\r' || *a == '\n') ++a;
  const char* b = a + std::strlen(a);
  while (b > a && (b[-1] == ' ' || b[-1] == '\t' || b[-1] == '\r' || b[-1] == '\n')) --b;
  return std::string(a, b);
}

void appendEscaped(std::string& out, const std::string& v) {
  for (const char c : v) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      default: out += c;
    }
  }
}

}  // namespace

NameId nameId(std::string_view text) {
  if (text.empty()) return kNoName;
  NamePool& p = pool();
  const std::lock_guard<std::mutex> hold(p.lock);
  const std::string key(text);
  const auto it = p.ids.find(key);
  if (it != p.ids.end()) return it->second;
  const NameId id = static_cast<NameId>(p.texts.size());
  p.texts.push_back(key);
  p.ids.emplace(key, id);
  return id;
}

const std::string& nameText(NameId id) {
  NamePool& p = pool();
  const std::lock_guard<std::mutex> hold(p.lock);
  return id < p.texts.size() ? p.texts[id] : p.texts[0];
}

const std::string* Row::find(NameId name) const {
  if (name == kNoName) return nullptr;
  for (const Field& f : fields)
    if (f.name == name) return &f.value;
  return nullptr;
}

void Row::set(NameId name, std::string_view value) {
  for (Field& f : fields)
    if (f.name == name) {
      f.value.assign(value);
      return;
    }
  fields.push_back({name, std::string(value)});
}

bool Row::remove(NameId name) {
  for (size_t i = 0; i < fields.size(); ++i)
    if (fields[i].name == name) {
      fields.erase(fields.begin() + static_cast<std::ptrdiff_t>(i));
      return true;
    }
  return false;
}

Column column(std::string_view table, std::string_view field) {
  Column c;
  c.full = nameId(field);
  for (const DictionaryRow& r : kDictionary)
    if (table == r.table && field == r.field) {
      c.letter = nameId(r.letter);
      break;
    }
  return c;
}

const std::string* Column::find(const Row& row) const {
  if (const std::string* v = row.find(full)) return v;
  return row.compact ? row.find(letter) : nullptr;
}

std::string Column::text(const Row& row, std::string_view fallback) const {
  const std::string* v = find(row);
  return v != nullptr ? *v : std::string(fallback);
}

double Column::number(const Row& row, double fallback) const {
  const std::string* v = find(row);
  if (v == nullptr || v->empty()) return fallback;
  char* end = nullptr;
  const double d = std::strtod(v->c_str(), &end);
  return end == v->c_str() || !std::isfinite(d) ? fallback : d;
}

long long Column::integer(const Row& row, long long fallback) const {
  const std::string* v = find(row);
  if (v == nullptr || v->empty()) return fallback;
  char* end = nullptr;
  errno = 0;
  const long long whole = std::strtoll(v->c_str(), &end, 10);
  if (end == v->c_str()) return fallback;
  if (*end == '.' || *end == 'e' || *end == 'E') {
    const double d = std::strtod(v->c_str(), nullptr);
    return std::isfinite(d) ? std::llround(d) : fallback;
  }
  return whole;
}

void Column::set(Row& row, std::string_view value) const {
  if (row.compact && letter != kNoName && row.find(full) == nullptr) row.set(letter, value);
  else row.set(full, value);
}

const Table* HwDocument::table(std::string_view type) const {
  for (const Table& t : tables)
    if (t.type == type) return &t;
  return nullptr;
}

Table* HwDocument::table(std::string_view type) {
  for (Table& t : tables)
    if (t.type == type) return &t;
  return nullptr;
}

Table& HwDocument::tableOrAdd(std::string_view type) {
  if (Table* t = table(type)) return *t;
  tables.push_back({std::string(type), {}});
  return tables.back();
}

size_t HwDocument::rowCount(std::string_view type) const {
  const Table* t = table(type);
  return t != nullptr ? t->rows.size() : 0;
}

bool HwDocument::readText(std::string_view xml, HwDocument& out, std::string& error) {
  out = HwDocument{};
  pugi::xml_document doc;
  const pugi::xml_parse_result parsed =
      doc.load_buffer(xml.data(), xml.size(), pugi::parse_default | pugi::parse_ws_pcdata_single);
  if (!parsed) {
    error = std::string("not XML: ") + parsed.description() + " at byte " + std::to_string(parsed.offset);
    return false;
  }
  const pugi::xml_node root = doc.document_element();
  if (std::string_view(root.name()) != "Hauptwerk") {
    error = std::string("the root element is <") + root.name() + ">, a definition's is <Hauptwerk>";
    return false;
  }
  for (const pugi::xml_attribute a : root.attributes()) out.rootAttributes.emplace_back(a.name(), a.value());
  for (const pugi::xml_node list : root.children()) {
    if (list.type() != pugi::node_element) continue;
    if (std::string_view(list.name()) != "ObjectList") {
      out.notes.push_back(std::string("left out: <") + list.name() + "> beside the tables");
      continue;
    }
    Table table;
    table.type = list.attribute("ObjectType").value();
    for (const pugi::xml_node rowNode : list.children()) {
      if (rowNode.type() != pugi::node_element) continue;
      Row row;
      const std::string_view tag = rowNode.name();
      row.compact = tag == "o";
      if (!row.compact && tag != table.type)
        out.notes.push_back("table " + table.type + ": a row named <" + std::string(tag) + ">");
      for (const pugi::xml_node f : rowNode.children()) {
        if (f.type() != pugi::node_element) continue;
        row.fields.push_back({nameId(f.name()), trimmed(f.child_value())});
      }
      table.rows.push_back(std::move(row));
    }
    out.tables.push_back(std::move(table));
  }
  return true;
}

bool HwDocument::readFile(const std::string& path, HwDocument& out, std::string& error) {
  std::ifstream in(utf8Path(path), std::ios::binary);
  if (!in) {
    error = "cannot open " + path;
    return false;
  }
  std::ostringstream all;
  all << in.rdbuf();
  return readText(all.str(), out, error);
}

std::string HwDocument::toText() const {
  std::string out;
  size_t fields = 0;
  for (const Table& t : tables)
    for (const Row& r : t.rows) fields += r.fields.size();
  out.reserve(fields * 40 + 4096);
  out += "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Hauptwerk";
  for (const auto& [name, value] : rootAttributes) {
    out += ' ';
    out += name;
    out += "=\"";
    appendEscaped(out, value);
    out += '"';
  }
  out += ">\n";
  for (const Table& t : tables) {
    out += "<ObjectList ObjectType=\"" + t.type + "\">\n";
    for (const Row& r : t.rows) {
      const std::string tag = r.compact ? "o" : t.type;
      if (r.compact) {
        out += "<o>";
        for (const Field& f : r.fields) {
          const std::string& n = nameText(f.name);
          out += '<';
          out += n;
          out += '>';
          appendEscaped(out, f.value);
          out += "</";
          out += n;
          out += '>';
        }
        out += "</o>\n";
        continue;
      }
      out += "\t<" + tag + ">\n";
      for (const Field& f : r.fields) {
        const std::string& n = nameText(f.name);
        out += "\t\t<";
        out += n;
        out += '>';
        appendEscaped(out, f.value);
        out += "</";
        out += n;
        out += ">\n";
      }
      out += "\t</" + tag + ">\n";
    }
    out += "</ObjectList>\n";
  }
  out += "</Hauptwerk>\n";
  return out;
}

bool HwDocument::writeFile(const std::string& path, std::string& error) const {
  std::ofstream out(utf8Path(path), std::ios::binary | std::ios::trunc);
  if (!out) {
    error = "cannot write " + path;
    return false;
  }
  const std::string text = toText();
  out.write(text.data(), static_cast<std::streamsize>(text.size()));
  if (!out) {
    error = "the write to " + path + " stopped";
    return false;
  }
  return true;
}

bool HwDocument::sameAs(const HwDocument& other, std::string* firstDifference) const {
  const auto differ = [&](const std::string& what) {
    if (firstDifference != nullptr) *firstDifference = what;
    return false;
  };
  if (rootAttributes != other.rootAttributes) return differ("the root attributes");
  if (tables.size() != other.tables.size()) return differ("the number of tables");
  for (size_t t = 0; t < tables.size(); ++t) {
    const Table& a = tables[t];
    const Table& b = other.tables[t];
    if (a.type != b.type) return differ("table " + std::to_string(t) + ": " + a.type + " and " + b.type);
    if (a.rows.size() != b.rows.size()) return differ("table " + a.type + ": the number of rows");
    for (size_t r = 0; r < a.rows.size(); ++r) {
      const Row& x = a.rows[r];
      const Row& y = b.rows[r];
      if (x.compact != y.compact || x.fields.size() != y.fields.size())
        return differ("table " + a.type + ", row " + std::to_string(r) + ": its form or number of fields");
      for (size_t f = 0; f < x.fields.size(); ++f)
        if (x.fields[f].name != y.fields[f].name || x.fields[f].value != y.fields[f].value)
          return differ("table " + a.type + ", row " + std::to_string(r) + ", field " +
                        nameText(x.fields[f].name) + ": \"" + x.fields[f].value + "\" and \"" +
                        y.fields[f].value + "\"");
    }
  }
  return true;
}

}  // namespace composite
