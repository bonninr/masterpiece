#include "Footage.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace mp {

double parseFeet(const std::string& written) {
  std::string s = written;
  std::replace(s.begin(), s.end(), '-', ' ');
  const auto slash = s.find('/');
  if (slash == std::string::npos) return std::atof(s.c_str());
  const auto space = s.rfind(' ', slash);
  const double whole = space != std::string::npos ? std::atof(s.substr(0, space).c_str()) : 0.0;
  const double part = std::atof(s.substr(space == std::string::npos ? 0 : space + 1).c_str());
  const double of = std::atof(s.substr(slash + 1).c_str());
  return whole + (of > 0.0 ? part / of : 0.0);
}

int harmonicOf(double feet) { return feet > 0.0 ? std::max(1, static_cast<int>(std::lround(64.0 / feet))) : 8; }

double feetAt(const std::string& feet, const std::string& breaks, int key) {
  double f = parseFeet(feet);
  int from = -1;
  for (size_t at = 0; at < breaks.size();) {
    const auto comma = std::min(breaks.find(',', at), breaks.size());
    const auto item = breaks.substr(at, comma - at);
    if (const auto colon = item.find(':'); colon != std::string::npos) {
      const int here = std::atoi(item.c_str());
      if (const double to = parseFeet(item.substr(colon + 1)); to > 0.0 && here <= key && here >= from) {
        from = here;
        f = to;
      }
    }
    at = comma + 1;
  }
  return f > 0.0 ? f : 8.0;
}

}  // namespace mp
