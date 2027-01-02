#pragma once
// A file's bytes in one string. Through a string stream an 80 MB definition
// took as long to read as to parse.
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

namespace mp {

// False when the file cannot be opened.
inline bool readFile(const std::filesystem::path& path, std::string& out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  out.clear();
  std::error_code ec;
  if (const auto size = std::filesystem::file_size(path, ec); !ec) out.reserve(static_cast<size_t>(size));
  std::vector<char> block(size_t{1} << 18);
  while (in.read(block.data(), static_cast<std::streamsize>(block.size())) || in.gcount() > 0)
    out.append(block.data(), static_cast<size_t>(in.gcount()));
  return true;
}

}  // namespace mp
