// The composite written as a definition Masterpiece loads: structure from the
// composite, sound rows copied from the sources, the page from the layout and
// the images from the console art. No sample is copied; each keeps its
// package, or its place on disk when its set has no package number.
#pragma once

#include "../blend/Composite.h"
#include "../console/ConsoleArt.h"
#include "../console/Layout.h"

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace composite {

struct CompileReport {
  bool ok = false;
  std::vector<std::string> errors, warnings;
  int divisions = 0, stops = 0, couplers = 0, combinations = 0;
  int ranks = 0, pipes = 0, samples = 0, images = 0;
  int leftOut = 0;            // controls the page has no room for
  long long sampleBytes = 0;  // of the sample files found on disk
  struct Package {
    long long id = 0;
    std::string name;
    int samples = 0;
    std::string folder;   // the folder holding OrganInstallationPackages; empty when not found
    std::string archive;  // or the archive its organ was opened from
    // Every archive with its number, when there are several: two editions of a
    // set can carry the same one and not the same samples.
    std::vector<std::string> editions;
  };
  std::vector<Package> packages;
  // Which rank of the definition plays each part of each stop.
  struct Part {
    int stop = 0, part = 0, rank = 0;
    bool tremulant = false;  // its recording with the tremulant running
  };
  std::vector<Part> parts;
  std::map<int, int> outputs;  // rank of the definition -> stereo pair, for those that ask for one
  std::string definition;  // the file written
  ConsoleLayout layout;
  std::string text() const;
};

// The outputs asked for, beside the organ's folders: a rank and its pair on
// each line. The definition itself has no place for them.
constexpr const char* kOutputsFile = "sound-outputs.txt";

// Where packages were found, kept from one compile to the next: every archive
// of a library is opened to look for one.
struct KnownPackages {
  struct Where {
    std::string folder, archive;
    std::vector<std::string> editions;
  };
  std::mutex lock;
  std::map<long long, Where> found;
  std::set<long long> absent;
};

struct CompileOptions {
  std::string folder;    // the composite's own: OrganDefinitions and the rest go here; empty writes nothing
  bool selfTest = true;  // read the result with Masterpiece's loader
  // Folders that hold OrganInstallationPackages, or the archives of sets,
  // asked for a package its own source folder does not have.
  std::vector<std::string> packagePlaces;
  std::shared_ptr<KnownPackages> known;  // none: all are looked for
  bool lookAgain = true;                 // for those `known` says are absent
  std::string cache;                     // the lists of archives, as in Shelf.h
  // Samples still in an archive, for a definition that plays at once: puts
  // them in a folder that holds OrganInstallationPackages and gives its name,
  // empty to leave them to the player.
  std::function<std::string(const std::string& archive, const std::vector<std::pair<long long, std::string>>& files)> atHand;
};

// `c` keeps the numbers given to its output ranks, so save it afterwards.
bool compile(Composite& c, const SourceShelf& shelf, ConsoleArt& art, const CompileOptions& options, HwDocument& out,
             CompileReport& report);

// A name with only what every file system takes.
std::string safeFileName(const std::string& name);

}  // namespace composite
