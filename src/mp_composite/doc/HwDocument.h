// A Hauptwerk organ definition as it is written: tables of rows of fields.
//
// A composite is edited in this form, table by table, so that nothing
// a definition says is lost on the way through: every table and every field
// is kept, in order, known here or not. A document read and written
// back is the same definition.
//
// Definitions come in two forms. A full row is an element named after its
// table, with fields by their full names. A compact row is an <o> element
// whose fields are letters (a, b, ... a1, b1 ...). Rows keep the form they
// were read in; Column (below) reads a field from either.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace composite {

// A field or table name, held once. Definitions repeat a few hundred names
// millions of times.
using NameId = uint32_t;
inline constexpr NameId kNoName = 0;
NameId nameId(std::string_view text);
const std::string& nameText(NameId id);

struct Field {
  NameId name = kNoName;
  std::string value;
};

struct Row {
  bool compact = false;  // written as <o>, fields by letter
  std::vector<Field> fields;

  // The field's value, or null when the row does not hold it.
  const std::string* find(NameId name) const;
  void set(NameId name, std::string_view value);
  bool remove(NameId name);
};

// A field of one table under both of its names: the full one and the letter
// a compact row writes. The letter comes from the dictionary taken from
// Masterpiece's loader (CompactFields.inc); kNoName when it has none.
struct Column {
  NameId full = kNoName;
  NameId letter = kNoName;

  const std::string* find(const Row& row) const;
  std::string text(const Row& row, std::string_view fallback = {}) const;
  // Whole numbers, which a compact definition may write as "1.27e+2".
  long long integer(const Row& row, long long fallback = 0) const;
  double number(const Row& row, double fallback = 0.0) const;
  // Sets the field under the name the row's form uses.
  void set(Row& row, std::string_view value) const;
};
Column column(std::string_view table, std::string_view field);

struct Table {
  std::string type;  // ObjectType
  std::vector<Row> rows;
};

class HwDocument {
 public:
  // The attributes of the root element (FileFormat, FileFormatVersion...).
  std::vector<std::pair<std::string, std::string>> rootAttributes;
  std::vector<Table> tables;
  // What the reader met and did not keep, for the person at the screen.
  std::vector<std::string> notes;

  const Table* table(std::string_view type) const;
  Table* table(std::string_view type);
  Table& tableOrAdd(std::string_view type);
  size_t rowCount(std::string_view type) const;

  static bool readText(std::string_view xml, HwDocument& out, std::string& error);
  static bool readFile(const std::string& path, HwDocument& out, std::string& error);
  std::string toText() const;
  bool writeFile(const std::string& path, std::string& error) const;

  // The same tables, rows and fields, in the same order.
  bool sameAs(const HwDocument& other, std::string* firstDifference = nullptr) const;
};

}  // namespace composite
