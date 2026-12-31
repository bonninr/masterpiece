// The length of a rank's pipes, as organ builders write it.
#pragma once

#include <string>

namespace mp {

// 8, 2-2/3, 2 2/3, 1 3/5, 2.667. 0 for anything else.
double parseFeet(const std::string& written);

// The number a rank of `feet` has in the 64' series: 8 for 8', 16 for 4'.
int harmonicOf(double feet);

// The length a rank has at a key. `breaks` says where a mixture's rank goes
// back: "48:4, 60:5 1/3" is 4' from key 48 on and 5 1/3' from 60 on.
double feetAt(const std::string& feet, const std::string& breaks, int key);

}  // namespace mp
