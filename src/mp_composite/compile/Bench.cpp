#include "Bench.h"

#include "OrganArchive.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <unordered_map>
#include <unordered_set>

namespace composite {

namespace fs = std::filesystem;

namespace {

// Stands in every folder made here; no other folder is ever removed.
constexpr const char* kMark = "composite-bench.txt";

int64_t sizeOf(const fs::path& folder) {
  std::error_code ec;
  int64_t all = 0;
  for (auto it = fs::recursive_directory_iterator(folder, fs::directory_options::skip_permission_denied, ec);
       !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
    if (it->is_regular_file(ec)) all += static_cast<int64_t>(it->file_size(ec));
  return all;
}

bool isAudio(const std::string& key) {
  for (const char* end : {".wav", ".wv", ".flac"})
    if (const std::string e = end; key.size() > e.size() && key.compare(key.size() - e.size(), e.size(), e) == 0) return true;
  return false;
}

}  // namespace

bool SampleBench::fetch(const std::string& path, const std::vector<File>& files, std::string& root, std::string& error,
                        const OpenProgress& progress, const std::function<void()>& ready, size_t* absent) {
  mp::OrganArchive archive;
  if (!listArchive(path, cache_, archive, error, progress)) return false;
  const fs::path folder = mp::pathOf(folder_) / mp::pathOf(archive.identity());
  root = mp::utf8Of(folder);
  std::error_code ec;
  fs::create_directories(folder, ec);
  {
    std::ofstream mark(folder / kMark, std::ios::binary | std::ios::trunc);
    mark << path << "\n";
    if (!mark) {
      error = "cannot write in " + root;
      return false;
    }
  }

  const auto target = [&](const mp::OrganArchive::Entry& e) -> fs::path {
    // A stored path is somebody else's text: it stays inside the folder.
    const fs::path to = (folder / mp::pathOf(mp::OrganArchive::placedPath(e.path))).lexically_normal();
    const fs::path in = to.lexically_relative(folder.lexically_normal());
    return in.empty() || *in.begin() == ".." ? fs::path() : to;
  };
  const auto there = [&](const mp::OrganArchive::Entry& e, const fs::path& to) {
    return static_cast<int64_t>(fs::file_size(to, ec)) == e.size && !ec;
  };
  struct Wanted {
    fs::path to;
    bool asked = false;
  };
  std::map<size_t, std::unordered_map<std::string, Wanted>> byArchive;
  std::unordered_set<std::string> asked;
  int64_t need = 0;
  size_t left = 0, gone = 0;
  if (absent != nullptr) *absent = 0;
  for (const File& f : files) {
    char package[32];
    std::snprintf(package, sizeof package, "%06lld/", f.package);
    const mp::OrganArchive::Entry* e = archive.find("OrganInstallationPackages/" + std::string(package) + f.path);
    if (e == nullptr) {
      if (gone++ == 0) error = f.path + " is not in " + path;
      if (absent != nullptr) *absent = gone;
      if (gone == files.size()) return false;
      continue;
    }
    if (e->encrypted) {
      error = path + " is locked with a password";
      return false;
    }
    const std::string key = mp::OrganArchive::key(e->path);
    if (!asked.insert(key).second) continue;
    const fs::path to = target(*e);
    if (to.empty() || there(*e, to)) continue;
    byArchive[e->archive][key] = {to, true};
    need += e->size;
    ++left;
  }
  if (left == 0) {
    if (ready) ready();
    return true;
  }

  int64_t extra = 0;
  std::map<size_t, std::vector<const mp::OrganArchive::Entry*>> others;
  for (const mp::OrganArchive::Entry& e : archive.entries())
    if (byArchive.count(e.archive) != 0 && !e.encrypted && isAudio(mp::OrganArchive::key(e.path))) others[e.archive].push_back(&e);
  for (const auto& [number, entries] : others) {
    if (!mp::inspectArchive(archive.archives()[number].front()).solid) continue;
    const int64_t held = sizeOf(folder);
    for (const mp::OrganArchive::Entry* e : entries) {
      if (held + need + extra + e->size > limit_) break;
      const std::string key = mp::OrganArchive::key(e->path);
      const fs::path to = target(*e);
      if (to.empty() || byArchive[number].count(key) != 0 || there(*e, to)) continue;
      byArchive[number][key] = {to, false};
      extra += e->size;
    }
  }
  makeRoom(root, need + extra);

  const size_t all = left;
  bool written = true, stopped = false;
  for (auto& [number, wanted] : byArchive) {
    std::unordered_set<std::string> keys;
    size_t here = 0;
    for (const auto& [key, w] : wanted) keys.insert(key), here += w.asked ? 1 : 0;
    std::string trouble;
    archive.read(
        number, keys,
        [&](const std::string& stored, std::vector<char>&& bytes) {
          const auto it = wanted.find(mp::OrganArchive::key(stored));
          if (it == wanted.end()) return true;
          fs::create_directories(it->second.to.parent_path(), ec);
          // Whole or not at all: the size tells a later look.
          const fs::path part = fs::path(it->second.to).concat(".part");
          {
            std::ofstream f(part, std::ios::binary | std::ios::trunc);
            f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            f.flush();
            written = static_cast<bool>(f);
          }
          if (written) fs::rename(part, it->second.to, ec), written = !ec;
          if (!written) {
            fs::remove(part, ec);
            if (left > 0) error = "cannot write in " + root;
            return false;
          }
          if (it->second.asked) {
            it->second.asked = false;
            --here;
            if (--left == 0 && ready) ready();
          }
          stopped = progress && !progress(left > 0 ? static_cast<double>(all - left) / static_cast<double>(all) : -1.0);
          // Another archive still holds a part of the voice: that first.
          return !stopped && !(here == 0 && left > 0);
        },
        trouble, [&] { return stopped || (progress && !progress(-1.0)); });
    if (left > 0 && error.empty() && !trouble.empty()) error = trouble;
    if (stopped || !written) break;
  }
  if (left > 0 && error.empty()) error = std::to_string(left) + " samples did not come out of " + path;
  return left == 0;
}

int64_t SampleBench::held() const {
  std::error_code ec;
  return fs::is_directory(mp::pathOf(folder_), ec) ? sizeOf(mp::pathOf(folder_)) : 0;
}

void SampleBench::clear() { makeRoom({}, limit_ + 1); }

void SampleBench::makeRoom(const std::string& keep, int64_t room) {
  std::error_code ec;
  struct Set {
    fs::path folder;
    fs::file_time_type used;
    int64_t size;
  };
  std::vector<Set> sets;
  int64_t held = 0;
  for (const auto& d : fs::directory_iterator(mp::pathOf(folder_), ec)) {
    if (!d.is_directory(ec) || d.is_symlink(ec) || !fs::exists(d.path() / kMark, ec)) continue;
    sets.push_back({d.path(), fs::last_write_time(d.path() / kMark, ec), sizeOf(d.path())});
    held += sets.back().size;
  }
  std::sort(sets.begin(), sets.end(), [](const Set& a, const Set& b) { return a.used < b.used; });
  for (const Set& s : sets) {
    if (held + room <= limit_) return;
    if (!keep.empty() && s.folder == mp::pathOf(keep)) continue;
    // The mark goes last: a file still being played leaves the rest for a
    // later look.
    for (const auto& in : fs::directory_iterator(s.folder, ec))
      if (in.path().filename() != kMark) fs::remove_all(in.path(), ec);
    if (sizeOf(s.folder) <= static_cast<int64_t>(fs::file_size(s.folder / kMark, ec))) fs::remove_all(s.folder, ec);
    held -= s.size;
  }
}

}  // namespace composite
