// The composite's sources opened: a definition from its file, or from inside
// the archives a set is sold in. Of an archive only the definition is
// unpacked, into the cache folder, with the archive's list of files.
#pragma once

#include "../blend/Composite.h"

#include <functional>
#include <string>
#include <vector>

namespace mp {
class OrganArchive;
}

namespace composite {

// 0 to 1, or -1 when unknown; false stops at the next file.
using OpenProgress = std::function<bool(double)>;

bool isArchive(const std::string& path);

// The archive with its volumes and its list of files, from the list kept in
// `cache` when there is one.
bool listArchive(const std::string& path, const std::string& cache, mp::OrganArchive& archive, std::string& error,
                 const OpenProgress& progress = {});

// The definitions in an archive and its volumes, as stored paths. The first
// listing of a solid archive reads all of it, which takes minutes for a set
// of some gigabytes; the list is kept in `cache`.
bool definitionsIn(const std::string& archive, const std::string& cache, std::vector<std::string>& found, std::string& error,
                   const OpenProgress& progress = {});

// A definition file, a GrandOrgue file, or, with `inside`, one of an
// archive's. An archive with one definition needs no `inside`.
bool openSource(const std::string& path, const std::string& inside, const std::string& cache, SourceOrgan& out,
                std::string& error, const OpenProgress& progress = {});

// The samples the organ names in folder `name` taken from the package of the
// archive the folder was unpacked from. A sample that archive does not hold,
// such as an alternate attack of another edition, is left out and counted.
bool adoptFolder(SourceOrgan& organ, const UnpackedFolder& folder, const std::string& cache, int& leftOut, std::string& error,
                 const OpenProgress& progress = {});

// Every source of a composite. What does not open is left out, with a line in
// `errors`.
bool openShelf(const Composite& c, const std::string& cache, SourceShelf& shelf, std::vector<std::string>& errors);

// <temporary folder>/masterpiece-composite, for a program without a data folder.
std::string defaultCache();

}  // namespace composite
