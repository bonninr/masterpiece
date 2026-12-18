// Masterpiece's own wood (tools/gen-wood.py): eight photographed tiles, CC0,
// embedded in the build, each 512 px with the grain across and seamless, so
// a page tiled with it shows no join.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include <juce_graphics/juce_graphics.h>
#include "MpAssets.h"

#include <cmath>
#include <string>

using mp::test::Category;

namespace {

// The mean difference between two rows or columns of pixels, 0 to 255.
double edgeGap(const juce::Image& img, bool columns) {
  const int n = columns ? img.getHeight() : img.getWidth();
  const int last = columns ? img.getWidth() - 1 : img.getHeight() - 1;
  double sum = 0.0;
  for (int i = 0; i < n; ++i) {
    const auto a = columns ? img.getPixelAt(0, i) : img.getPixelAt(i, 0);
    const auto b = columns ? img.getPixelAt(last, i) : img.getPixelAt(i, last);
    sum += (std::abs(a.getRed() - b.getRed()) + std::abs(a.getGreen() - b.getGreen()) +
            std::abs(a.getBlue() - b.getBlue())) / 3.0;
  }
  return sum / n;
}

// The same between two neighbouring rows inside the tile: the wood's own
// grain, which a seam must not exceed by much.
double innerGap(const juce::Image& img, bool columns) {
  const int n = columns ? img.getHeight() : img.getWidth();
  const int mid = (columns ? img.getWidth() : img.getHeight()) / 2;
  double sum = 0.0;
  for (int i = 0; i < n; ++i) {
    const auto a = columns ? img.getPixelAt(mid, i) : img.getPixelAt(i, mid);
    const auto b = columns ? img.getPixelAt(mid + 1, i) : img.getPixelAt(i, mid + 1);
    sum += (std::abs(a.getRed() - b.getRed()) + std::abs(a.getGreen() - b.getGreen()) +
            std::abs(a.getBlue() - b.getBlue())) / 3.0;
  }
  return sum / n;
}

class WoodTilesTest final : public mp::test::Test {
public:
  WoodTilesTest() : Test("functional.ui.wood-tiles", Category::Functional) {}

  void run() override {
    for (int tone = 1; tone <= 8; ++tone) {
      const std::string name = "woodh0" + std::to_string(tone) + "_jpg";
      int size = 0;
      const char* data = MpAssets::getNamedResource(name.c_str(), size);
      MP_CHECK(data != nullptr && size > 0, name + " is in the build");
      if (data == nullptr) continue;
      MP_CHECK(size < 120 * 1024, name + " stays small: " + std::to_string(size / 1024) + " KB");
      const auto img = juce::ImageFileFormat::loadFrom(data, static_cast<size_t>(size));
      MP_CHECK(img.isValid() && img.getWidth() == 512 && img.getHeight() == 512, name + " is a 512 px tile");
      if (!img.isValid()) continue;
      // Bright enough for a console's dark lettering (#1693): the default wood
      // above all, and no tile near black.
      double light = 0.0;
      for (int y = 0; y < 512; y += 4)
        for (int x = 0; x < 512; x += 4) {
          const auto p = img.getPixelAt(x, y);
          light += 0.2126 * p.getRed() + 0.7152 * p.getGreen() + 0.0722 * p.getBlue();
        }
      light /= 128.0 * 128.0;
      MP_CHECK(light > (tone == 1 ? 150.0 : 65.0), name + " is bright: " + std::to_string(light));
      // Seamless: the last column meets the first, the last row the first,
      // about as closely as two neighbouring rows of the wood itself.
      for (const bool columns : {true, false}) {
        const double seam = edgeGap(img, columns);
        const double grain = innerGap(img, columns);
        MP_CHECK(seam < grain * 2.5 + 6.0, name + (columns ? " joins left to right" : " joins top to bottom") +
                                              ": seam " + std::to_string(seam) + ", grain " + std::to_string(grain));
      }
    }
    int size = 0;
    MP_CHECK(MpAssets::getNamedResource("woodh01_png", size) == nullptr, "the old generated tiles are gone");
  }
};
static WoodTilesTest g_woodTiles;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
