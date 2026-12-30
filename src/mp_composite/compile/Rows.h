// What the compiler writes with: the output's tables, a source's sound rows
// by the numbers that tie them together, and the numbers of the output.
#pragma once

#include "../source/SourceOrgan.h"

#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace composite::rows {

// A control's number comes from its number in the composite, so MIDI learn
// and stored combinations outlive an edit.
constexpr int kStopSwitch = 10000;
constexpr int kCouplerSwitch = 20000;    // + coupler id, 1000 to 7999
constexpr int kTremulantSwitch = 3000;   // + division; itself the general one
constexpr int kGeneralSwitch = 4000;
constexpr int kDivisionalSwitch = 5000;  // + division * 100 + piston
constexpr int kSetSwitch = 6001, kCancelSwitch = 6002, kNextSwitch = 6003, kPreviousSwitch = 6004, kTuttiSwitch = 6005;
constexpr int kReversibleSwitch = 7000;  // + division
constexpr int kKeySwitch = 30000;        // + division * 200 + note
constexpr int kShoeControl = 100;        // + a shoe's ref
constexpr int kCopiedControl = 1000;
constexpr int kCouplerStop = 100000, kTremulantStop = 200000;
constexpr int kPipesPerRank = 10000;

inline std::string num(double v) {
  char b[40];
  std::snprintf(b, sizeof b, "%.6g", v);
  return b;
}

struct Writer {
  HwDocument& doc;
  std::map<std::string, size_t> index;

  explicit Writer(HwDocument& d) : doc(d) {}

  std::vector<Row>& rows(const std::string& table) {
    const auto it = index.find(table);
    if (it != index.end()) return doc.tables[it->second].rows;
    index[table] = doc.tables.size();
    doc.tables.push_back({table, {}});
    return doc.tables.back().rows;
  }
  // The fields of a new row, by their full names.
  struct Made {
    Row& row;
    Made& operator()(NameId name, const std::string& v) {
      row.fields.push_back({name, v});
      return *this;
    }
    Made& operator()(std::string_view name, const std::string& v) { return (*this)(nameId(name), v); }
    Made& operator()(std::string_view name, const char* v) { return (*this)(nameId(name), std::string(v)); }
    Made& operator()(std::string_view name, int v) { return (*this)(nameId(name), std::to_string(v)); }
    Made& operator()(std::string_view name, long long v) { return (*this)(nameId(name), std::to_string(v)); }
    Made& operator()(std::string_view name, double v) { return (*this)(nameId(name), num(v)); }
    Made& operator()(std::string_view name, bool v) { return (*this)(nameId(name), std::string(v ? "Y" : "N")); }
  };
  // Valid until the next row of the same table.
  Made add(const std::string& table) {
    std::vector<Row>& r = rows(table);
    r.emplace_back();
    return {r.back()};
  }
};

struct SourceIndex {
  using Many = std::unordered_map<long long, std::vector<const Row*>>;
  using One = std::unordered_map<long long, const Row*>;
  const SourceOrgan* organ = nullptr;
  Many pipes, layers, attacks, releases;
  One samples, enclosurePipes, waveformPipes, waveforms, tremulants, controls, switches;
  double formatVersion = 0.0;
  double generalDb = 0.0;

  explicit SourceIndex(const SourceOrgan& o) : organ(&o) {
    gather("Pipe_SoundEngine01", "RankID", pipes);
    gather("Pipe_SoundEngine01_Layer", "PipeID", layers);
    gather("Pipe_SoundEngine01_AttackSample", "LayerID", attacks);
    gather("Pipe_SoundEngine01_ReleaseSample", "LayerID", releases);
    gather("Sample", "SampleID", samples);
    gather("EnclosurePipe", "PipeID", enclosurePipes);
    gather("TremulantWaveformPipe", "PipeID", waveformPipes);
    gather("TremulantWaveform", "TremulantWaveformID", waveforms);
    gather("Tremulant", "TremulantID", tremulants);
    gather("ContinuousControl", "ControlID", controls);
    gather("Switch", "SwitchID", switches);
    for (const auto& [name, value] : o.doc.rootAttributes)
      if (name == "FileFormatVersion") formatVersion = std::strtod(value.c_str(), nullptr);
    if (const Table* t = o.doc.table("_General"); t != nullptr && !t->rows.empty())
      generalDb = column("_General", "AudioOut_AmplitudeLevelAdjustDecibels").number(t->rows.front(), 0.0);
  }

 private:
  void gather(const char* table, const char* field, Many& to) {
    if (const Table* t = organ->doc.table(table)) {
      const Column c = column(table, field);
      for (const Row& r : t->rows) to[c.integer(r)].push_back(&r);
    }
  }
  void gather(const char* table, const char* field, One& to) {
    if (const Table* t = organ->doc.table(table)) {
      const Column c = column(table, field);
      for (const Row& r : t->rows) to.emplace(c.integer(r), &r);
    }
  }
};

// The field gone, whichever form it was written in.
inline void drop(const Column& c, Row& row) {
  row.remove(c.full);
  if (row.compact && c.letter != kNoName) row.remove(c.letter);
}
inline void put(const Column& c, Row& row, long long v) { c.set(row, std::to_string(v)); }

// 000123: a package's folder.
inline std::string six(long long id) {
  const std::string s = std::to_string(id);
  return s.size() < 6 ? std::string(6 - s.size(), '0') + s : s;
}

}  // namespace composite::rows
