// Samples of an archive at hand while voices are listened to. RAR is read
// front to back, and a solid one has to be decompressed from its start to
// reach any file: minutes for each voice of a large set. So what a pass comes
// by stays in a folder of the program's own, up to a size the player sets,
// and the next voice of that set is read from there.
#pragma once

#include "Shelf.h"

#include <cstdint>

namespace composite {

class SampleBench {
 public:
  // `cache` holds the lists of the archives, as in Shelf.h.
  SampleBench(std::string folder, std::string cache, int64_t limitBytes)
      : folder_(std::move(folder)), cache_(std::move(cache)), limit_(limitBytes) {}

  struct File {
    long long package = 0;
    std::string path;  // in its package's folder, as the definition writes it
  };
  // Puts `files` of the archive's set into `root`, a folder that holds
  // OrganInstallationPackages, and calls `ready` as soon as they are all
  // there. In a solid archive the pass then goes on and keeps the set's other
  // samples as well, while they fit the limit and `progress` says so.
  // False when one of `files` could not be read, or when none of them is in
  // the archive; `absent` counts those that are not.
  bool fetch(const std::string& archive, const std::vector<File>& files, std::string& root, std::string& error,
             const OpenProgress& progress = {}, const std::function<void()>& ready = {}, size_t* absent = nullptr);

  int64_t held() const;  // bytes in the folder
  void clear();          // only what fetch() made

 private:
  // Removes the sets longest unused, never `keep`, until `room` more fits.
  void makeRoom(const std::string& keep, int64_t room);
  std::string folder_, cache_;
  int64_t limit_;
};

}  // namespace composite
