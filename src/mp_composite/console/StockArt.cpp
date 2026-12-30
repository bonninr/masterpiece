#include "ConsoleArt.h"

#include <cstdio>

namespace composite {

namespace {
std::string stock(const std::string& name) { return "GrandOrgueStandIns/GOStock-" + name + ".png"; }
}  // namespace

ArtImage StockArt::control(const Control& c) {
  if (c.what == Control::What::Shoe) {
    ArtImage a{1, 46, 61, {}};
    for (int i = 0; i < 18; ++i) {
      char name[24];
      std::snprintf(name, sizeof name, "enclosureA%02d", i);
      a.files.push_back(stock(name));
    }
    return a;
  }
  if (c.style == "stock-piston") return {1, 32, 32, {stock("piston01_off"), stock("piston01_on")}};
  // Speaking stops, couplers and tremulants each their own knob.
  const char* knob = c.what == Control::What::Coupler     ? "drawstop02"
                     : c.what == Control::What::Tremulant ? "drawstop03"
                                                          : "drawstop01";
  return {1, 65, 65, {stock(std::string(knob) + "_off"), stock(std::string(knob) + "_on")}};
}

ArtImage StockArt::key(const ConsoleKey& k) {
  const std::string type = k.pedal ? "Pedal01" : "Manual01";
  return {1, k.box.w, k.box.h, {stock(type + "Off_" + k.shape), stock(type + "On_" + k.shape)}};
}

}  // namespace composite
