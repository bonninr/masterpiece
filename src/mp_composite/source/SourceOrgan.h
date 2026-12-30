// One organ opened as a source: its definition as a document, and a
// catalogue of what it offers -- divisions, stops, ranks, packages -- read
// from the tables alone. No sample file is opened.
#pragma once

#include "../doc/HwDocument.h"

#include <memory>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace composite {

struct SourceRank {
  long long id = 0;
  std::string name;
  int pipes = 0;
  int lowestNote = -1, highestNote = -1;  // MIDI, of its pipes
  int layers = 0;         // most attack layers of one pipe
  int attacks = 0, releases = 0;  // sample uses over the whole rank
  double harmonicNumber = 0.0;    // 64 ft = 1, 8 ft = 8; 0 when not stated
  double cents = 0.0;             // its first pipe's tuning beside equal temperament
  bool sampledTremulant = false;
  bool noise = false;             // key, stop and blower noises: every pipe untuned
  std::string perspective;        // microphone position its name states, lower case
  long long enclosureId = 0;      // of its first enclosed pipe; 0 for none
  long long tremulantId = 0;      // of its first tremulated pipe; 0 for none
  std::set<long long> packages;
  // 64 / harmonic number as a footage, "8" or "2 2/3"; empty when unknown.
  std::string footage() const;
};

// One rank under a stop, over a run of keys: rank note = key + shift.
struct SourceStopRank {
  long long rankId = 0;
  int firstNote = 0, notes = 0, shift = 0;
  // The rank recorded with the tremulant running, which the set swaps in
  // while its tremulant is drawn; 0 for none.
  long long tremulantRankId = 0;
};

struct SourceStop {
  long long id = 0;
  std::string name;
  long long divisionId = 0;
  std::vector<SourceStopRank> ranks;  // what its keys sound; its noises are left out
  long long switchId = 0;
  int noiseRows = 0;    // StopRank rows that only play an action noise
  bool wired = false;   // its ranks were found through the switch network
  bool unused = false;  // its drawstop is none the source's console shows
};

struct SourceDivision {
  long long id = 0;
  std::string name;
  bool pedal = false;
  int firstNote = 36, keys = 61;
};

struct SourcePackage {
  long long id = 0;
  std::string name, supplier;
  int samples = 0;  // sample files the definition names in it
};

struct LayerSliders;

class SourceOrgan {
 public:
  std::string path;
  // The archive it was opened from and its place there; empty for a file.
  std::string archive, inside;
  std::string format;  // "Hauptwerk", "Hauptwerk, compact", "GrandOrgue"
  std::string name;
  long long organId = 0;
  HwDocument doc;
  // Worked out when first compiled (compile/Recorded.h).
  mutable std::shared_ptr<const LayerSliders> layerSliders;
  std::vector<SourceDivision> divisions;
  std::vector<SourceStop> stops;
  std::vector<SourceRank> ranks;
  std::vector<SourcePackage> packages;
  int samples = 0;
  int encryptedSamples = 0;
  std::vector<std::string> notes;

  // Opens a Hauptwerk definition or a GrandOrgue .organ file, which goes
  // through Masterpiece's converter first.
  static bool open(const std::string& path, SourceOrgan& out, std::string& error);
  // The catalogue again, from the document as it now is.
  void catalogue();

  const SourceRank* rank(long long id) const;
  const SourceStop* stop(long long id) const;
  // The microphone positions its ranks name, with how many ranks each; empty
  // for an organ recorded from one place.
  std::map<std::string, int> perspectives() const;
  // The folder a path of package 0 starts from: the definition's own, or the
  // folder above OrganDefinitions.
  std::string root() const;
  std::string asText() const;
  std::string asJson() const;

 private:
  // A drawstop of a GrandOrgue file, by the number its switch was given.
  struct Drawstop {
    std::string label;  // what the console writes on it
    bool shown = false;
  };
  void readDrawstops();
  void findWiredStops();
  void joinDrawstops();
  std::map<long long, Drawstop> drawstops_;
  std::map<long long, size_t> rankAt_;
};

// The package a sample path of a converted GrandOrgue composite names:
// "..\OrganInstallationPackages\001704\pipe\x.wav" gives 1704 and
// "pipe\x.wav". 0 when the path names none.
long long packageInPath(const std::string& path, std::string* rest = nullptr);

}  // namespace composite
