#include "Shelf.h"

#include "OrganArchive.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>

namespace composite {

namespace fs = std::filesystem;

namespace {

std::string lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// The archive listed, from the list kept beside its unpacked definitions
// when there is one. `folder` is where those go.
bool list(const std::string& path, const std::string& cache, mp::OrganArchive& archive, fs::path& folder, std::string& error,
          const OpenProgress& progress) {
  if (!archive.discover(path, error)) return false;
  folder = mp::pathOf(cache) / mp::pathOf(archive.identity());
  std::error_code ec;
  fs::create_directories(folder, ec);
  const std::string index = mp::utf8Of(folder / "index.txt");
  if (fs::exists(mp::pathOf(index), ec) && archive.loadIndexFor(index)) return true;
  if (!archive.index(error, progress)) return false;
  archive.saveIndex(index);
  return true;
}

}  // namespace

bool listArchive(const std::string& path, const std::string& cache, mp::OrganArchive& archive, std::string& error,
                 const OpenProgress& progress) {
  fs::path folder;
  return list(path, cache, archive, folder, error, progress);
}

bool isArchive(const std::string& path) {
  const std::string end = lower(mp::utf8Of(mp::pathOf(path).extension()));
  return end == ".rar" || end == ".zip" || end == ".7z" || end == ".orgue" || end == ".comppkg_hauptwerk_rar";
}

std::string defaultCache() {
  std::error_code ec;
  return mp::utf8Of(fs::temp_directory_path(ec) / "masterpiece-composite");
}

bool definitionsIn(const std::string& path, const std::string& cache, std::vector<std::string>& found, std::string& error,
                   const OpenProgress& progress) {
  mp::OrganArchive archive;
  fs::path folder;
  if (!list(path, cache, archive, folder, error, progress)) return false;
  found = archive.definitions();
  if (found.empty()) error = "no organ definition in " + path;
  return !found.empty();
}

bool openSource(const std::string& path, const std::string& inside, const std::string& cache, SourceOrgan& out,
                std::string& error, const OpenProgress& progress) {
  if (!isArchive(path)) return SourceOrgan::open(path, out, error);
  mp::OrganArchive archive;
  fs::path folder;
  if (!list(path, cache, archive, folder, error, progress)) return false;
  const std::vector<std::string> all = archive.definitions();
  std::string wanted = inside;
  if (wanted.empty()) {
    if (all.size() != 1) {
      error = all.empty() ? "no organ definition in " + path : "several definitions in " + path + ":";
      for (const std::string& d : all) error += "\n  " + d;
      return false;
    }
    wanted = all.front();
  }
  const mp::OrganArchive::Entry* entry = archive.find(wanted);
  if (entry == nullptr) {
    error = wanted + " is not in " + path;
    return false;
  }
  // A stored path is somebody else's text: it stays inside the cache.
  const fs::path file = (folder / mp::pathOf(mp::OrganArchive::placedPath(entry->path))).lexically_normal();
  const fs::path inFolder = file.lexically_relative(folder.lexically_normal());
  if (inFolder.empty() || *inFolder.begin() == "..") {
    error = "a path in " + path + " leads out of it: " + entry->path;
    return false;
  }
  std::error_code ec;
  if (!fs::exists(file, ec)) {
    fs::create_directories(file.parent_path(), ec);
    bool written = false;
    const bool read = archive.read(
        entry->archive, {mp::OrganArchive::key(entry->path)},
        [&](const std::string&, std::vector<char>&& bytes) {
          std::ofstream f(file, std::ios::binary | std::ios::trunc);
          f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
          f.flush();
          written = static_cast<bool>(f);
          return false;
        },
        error);
    if (!written) {
      fs::remove(file, ec);
      if (error.empty()) error = read ? wanted + " did not come out of " + path : "cannot read " + path;
      return false;
    }
    error.clear();
  }
  if (!SourceOrgan::open(mp::utf8Of(file), out, error)) return false;
  out.archive = path;
  out.inside = wanted;
  return true;
}

bool adoptFolder(SourceOrgan& organ, const UnpackedFolder& from, const std::string& cache, int& leftOut, std::string& error,
                 const OpenProgress& progress) {
  leftOut = 0;
  mp::OrganArchive archive;
  fs::path place;
  if (!list(from.archive, cache, archive, place, error, progress)) return false;
  Table* samples = organ.doc.table("Sample");
  if (samples == nullptr) return true;
  const Column id = column("Sample", "SampleID"), package = column("Sample", "InstallationPackageID"),
               file = column("Sample", "SampleFilename");
  const std::string prefix = lower(from.name) + "/";
  std::set<long long> packages, gone;
  for (const auto& e : archive.entries())
    if (const long long p = packageInPath(e.path); p != 0) packages.insert(p);
  int taken = 0;
  for (Row& r : samples->rows) {
    if (package.integer(r) != 0) continue;
    std::string path = file.text(r);
    std::replace(path.begin(), path.end(), '\\', '/');
    if (lower(path).compare(0, prefix.size(), prefix) != 0) continue;
    const std::string rest = path.substr(prefix.size());
    long long found = 0;
    for (const long long p : packages) {
      char six[16];
      std::snprintf(six, sizeof six, "%06lld", p);
      if (archive.find("OrganInstallationPackages/" + std::string(six) + "/" + rest) != nullptr) found = p;
    }
    if (found == 0) {
      gone.insert(id.integer(r));
      continue;
    }
    package.set(r, std::to_string(found));
    file.set(r, rest);
    ++taken;
  }
  if (taken == 0) {
    error = "no file of \"" + from.name + "\" is in " + from.archive;
    return false;
  }
  for (const char* use : {"Pipe_SoundEngine01_AttackSample", "Pipe_SoundEngine01_ReleaseSample"}) {
    Table* t = organ.doc.table(use);
    if (t == nullptr) continue;
    const Column sample = column(use, "SampleID");
    std::erase_if(t->rows, [&](const Row& r) { return gone.count(sample.integer(r)) != 0; });
  }
  leftOut = static_cast<int>(gone.size());
  std::erase_if(samples->rows, [&](const Row& r) { return gone.count(id.integer(r)) != 0; });
  organ.catalogue();
  return true;
}

bool openShelf(const Composite& c, const std::string& cache, SourceShelf& shelf, std::vector<std::string>& errors) {
  bool all = true;
  for (const SourceRef& s : c.sources) {
    if (shelf.count(s.id) != 0) continue;
    auto organ = std::make_shared<SourceOrgan>();
    std::string error;
    if (openSource(s.path, s.inside, cache, *organ, error)) {
      for (const UnpackedFolder& f : s.folders) {
        int leftOut = 0;
        if (!adoptFolder(*organ, f, cache, leftOut, error)) errors.push_back(s.name + ": " + error);
      }
      shelf[s.id] = std::move(organ);
    } else {
      errors.push_back(s.name + ": " + error);
      all = false;
    }
  }
  return all;
}

}  // namespace composite
