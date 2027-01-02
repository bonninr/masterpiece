#pragma once

// A name in lower case, UTF-8 in and out, the accented capitals of western
// European alphabets included: "PÉDALE" and "Pédale" are one word. Every other
// letter stays as it is.

#include <cstddef>
#include <string>

namespace mp {

inline std::string lowerCase(std::string s) {
  for (std::size_t i = 0; i < s.size(); ++i) {
    const auto c = static_cast<unsigned char>(s[i]);
    if (c >= 'A' && c <= 'Z') {
      s[i] = static_cast<char>(c - 'A' + 'a');
    } else if (c == 0xC3 && i + 1 < s.size()) {
      // U+00C0 to U+00DE and, 32 on, their small letters; 0xD7 is the times sign.
      const auto d = static_cast<unsigned char>(s[++i]);
      if (d >= 0x80 && d <= 0x9E && d != 0x97) s[i] = static_cast<char>(d + 0x20);
    }
  }
  return s;
}

}  // namespace mp
