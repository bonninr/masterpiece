// The checks of the composite organ module, which test_composite.cpp runs and
// reports: names, sources, blending, the console page, the definition written.
#pragma once

#include <string>
#include <vector>

namespace compositechecks {
inline std::vector<std::string> failed;
inline int checks = 0;

inline void check(bool ok, const std::string& what) {
  ++checks;
  if (!ok) failed.push_back(what);
}
}  // namespace compositechecks

void allCompositeChecks();
void compositeTests();
void compileTests(const std::string& shims, const std::string& go);
