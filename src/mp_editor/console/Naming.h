// What a stop's name says.
#pragma once

#include <string>

namespace mp::editor::console {

// The family a stop's name puts it in: principal, flute, string, reed,
// mixture or other.
std::string familyOf(const std::string& stopName);
// The footage it states, "8" or "2 2/3"; empty when it states none.
std::string footageIn(const std::string& stopName);
// The name without its footage: "Principal 8'" -> "Principal".
std::string nameWithoutFootage(const std::string& stopName);
double feet(const std::string& footage);  // 0 when it is no length
// Small letters without their accents, for a search.
std::string plainLetters(const std::string& text);
const char* roman(int n);

}  // namespace mp::editor::console
