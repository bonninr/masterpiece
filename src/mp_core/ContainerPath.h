// The app folder an iPhone or iPad gives the program changes its name on a
// reinstall, and on an update from a computer: ".../Containers/Data/
// Application/<new id>/". Paths saved before it still name the old id, and
// every organ in the favourites showed "not found" (#1638). A saved path in
// an earlier app folder is read as the same place in the current one.
//
// JUCE-free and plain strings, so the fast loop tests it on every platform;
// elsewhere the home folder has no such part and nothing changes.
#pragma once
#include <string>

namespace mp {

// The end of "<...>/Containers/Data/Application/<id>" in path, or npos.
inline std::string::size_type appFolderEnd(const std::string& path) {
  static const std::string mark = "/Containers/Data/Application/";
  const auto at = path.find(mark);
  if (at == std::string::npos) return std::string::npos;
  const auto idStart = at + mark.size();
  const auto idEnd = path.find('/', idStart);
  const auto end = idEnd == std::string::npos ? path.size() : idEnd;
  return end > idStart ? end : std::string::npos;
}

// path moved into home's app folder, when both name one and they differ.
inline std::string inCurrentAppFolder(const std::string& path, const std::string& home) {
  const auto pathEnd = appFolderEnd(path);
  const auto homeEnd = appFolderEnd(home);
  if (pathEnd == std::string::npos || homeEnd == std::string::npos) return path;
  if (path.compare(0, pathEnd, home, 0, homeEnd) == 0) return path;
  return home.substr(0, homeEnd) + path.substr(pathEnd);
}

}  // namespace mp
