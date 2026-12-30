// The composite organ window as the editor sees it. The desktop program
// registers one (src/mp_composite); a build without it has no menu entry.
#pragma once

#include <memory>

namespace mp {
class MasterpieceProcessor;
}

namespace mp::ui {

class MasterpieceEditor;

class CompositeTool {
public:
  virtual ~CompositeTool() = default;
  virtual void show(bool on) = 0;
  virtual bool isShown() const = 0;
  // After every load that ended well.
  virtual void organLoaded() = 0;
};

using CompositeMaker = std::unique_ptr<CompositeTool> (*)(MasterpieceEditor&, MasterpieceProcessor&);

inline CompositeMaker& compositeMaker() {
  static CompositeMaker maker = nullptr;
  return maker;
}

}  // namespace mp::ui
