// An organ package small enough for a test: a RAR 4 archive with its files
// stored, and the definitions a package holds.
#pragma once

#include "../src/mp_archive/OrganArchive.h"
#include "../src/mp_archive/OrganInstaller.h"
#include "../src/mp_core/Utf8Path.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace mp::test {

// The files of a package: each one's path in it, and what it holds.
using Files = std::vector<std::pair<std::string, std::string>>;

// A RAR 4 archive, as a package is laid out. `main`, `each` and `last`: more
// flags for its main header, its files and its end, as a volume has them.
inline std::string rar4(const Files& files, bool solid = false, uint32_t main = 0, uint32_t each = 0,
                        uint32_t last = 0) {
  const auto crc32 = [](const std::string& d) {
    uint32_t c = 0xFFFFFFFFu;
    for (unsigned char b : d) {
      c ^= b;
      for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
  };
  const auto le = [](uint32_t v, int bytes) {
    std::string out;
    for (int i = 0; i < bytes; ++i) out += static_cast<char>((v >> (8 * i)) & 0xff);
    return out;
  };
  const auto header = [&](const std::string& body) { return le(crc32(body) & 0xffff, 2) + body; };
  std::string b("Rar!\x1a\x07\x00", 7);
  b += header(std::string("\x73", 1) + le((solid ? 8 : 0) | main, 2) + le(13, 2) + std::string(6, '\0'));
  for (const auto& [name, data] : files) {
    b += header(std::string("\x74", 1) + le(0x8000 | each, 2) + le(32 + static_cast<uint32_t>(name.size()), 2) +
                le(static_cast<uint32_t>(data.size()), 4) + le(static_cast<uint32_t>(data.size()), 4) +
                std::string("\x02", 1) + le(crc32(data), 4) + le(0x5A2E0000u, 4) +
                std::string("\x14\x30", 2) + le(static_cast<uint32_t>(name.size()), 2) + le(0x20, 4) + name);
    b += data;
  }
  return b + header(std::string("\x7b", 1) + le(0x4000 | last, 2) + le(7, 2));
}

inline std::string pattern(int k, int n) {
  std::string out(static_cast<size_t>(n), '\0');
  for (int i = 0; i < n; ++i) out[static_cast<size_t>(i)] = static_cast<char>((i * 7 + k * 13) % 251);
  return out;
}

inline std::string slurp(const std::filesystem::path& f) {
  std::ifstream in(f, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), {});
}

inline std::string organXml(const std::vector<int>& packages, int version) {
  std::string x = "<?xml version=\"1.0\"?>\n<Hauptwerk FileFormat=\"Organ\">\n"
                  "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Tiny</Identification_Name>"
                  "<Control_OrganVersion>" + std::to_string(version) + "</Control_OrganVersion></_General></ObjectList>\n"
                  "<ObjectList ObjectType=\"RequiredInstallationPackage\">";
  for (int p : packages)
    x += "<RequiredInstallationPackage><InstallationPackageID>" + std::to_string(p) +
         "</InstallationPackageID></RequiredInstallationPackage>";
  return x + "</ObjectList>\n</Hauptwerk>\n";
}

inline std::string packageXml(const std::string& id, const std::string& name, const std::string& version) {
  return "<?xml version=\"1.0\"?>\n<Hauptwerk FileFormat=\"InstallationPackage\">\n<ObjectList ObjectType=\"_General\">"
         "<_General><UniqueInstallationPackageID>" + id + "</UniqueInstallationPackageID><Name>" + name +
         "</Name><SupplierName>Tiny &amp; Sons</SupplierName><PackageVersion>" + version +
         "</PackageVersion></_General></ObjectList>\n</Hauptwerk>\n";
}

// A package written to `dir`, opened and indexed, its small files in `dir/small-<name>`.
inline bool openPackage(const std::filesystem::path& dir, const std::string& name, const std::string& bytes,
                        OrganArchive& a, std::string& small) {
  const std::filesystem::path file = dir / name;
  std::ofstream(file, std::ios::binary) << bytes;
  small = utf8Of(dir / ("small-" + name));
  std::string error;
  return a.discover(utf8Of(file), error) && a.inspect(error) && a.index(error, {}, small);
}

inline const InstallComponent* byId(const std::vector<InstallComponent>& list, const std::string& id) {
  for (const auto& c : list)
    if (c.id == id) return &c;
  return nullptr;
}

}  // namespace mp::test
