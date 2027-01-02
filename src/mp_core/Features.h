#pragma once

#include <cctype>
#include <cstdlib>
#include <string>

namespace mp {

// A performance option's switch from the environment, for measuring one build
// with each option on and off: MP_FEAT_<NAME>=0 or 1, the name in capitals
// with '_' for '-'. Absent: the default. Read at prepare time, never while
// playing.
inline bool featureOn(const char* name, bool byDefault) {
  std::string key = "MP_FEAT_";
  for (const char* p = name; *p != '\0'; ++p)
    key += *p == '-' ? '_' : static_cast<char>(std::toupper(static_cast<unsigned char>(*p)));
  const char* v = std::getenv(key.c_str());
  if (v == nullptr || *v == '\0') return byDefault;
  return *v != '0';
}

}  // namespace mp
