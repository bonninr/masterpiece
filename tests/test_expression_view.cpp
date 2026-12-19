// The expression pedals' strip, shown from the View menu, stays shown at the
// next start and with the next organ: it had to be chosen again at each load
// (Philorgue, D#1741).
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"

using mp::test::Category;

class ExpressionViewTest final : public mp::test::Test {
public:
  ExpressionViewTest() : Test("functional.ui.expression-view-kept", Category::Functional) {}

  void run() override {
    juce::MessageManager::getInstance();
    mp::MasterpieceProcessor proc;
    const juce::File global = proc.globalSettingsFile();
    const bool had = global.existsAsFile();
    const juce::String before = had ? global.loadFileAsString() : juce::String();

    proc.setShowExpressionPedals(true);
    {
      mp::MasterpieceProcessor again;
      again.loadGlobalDefaults();
      MP_CHECK(again.showExpressionPedals(), "the strip is shown again at the next start");
    }
    proc.setShowExpressionPedals(false);
    {
      mp::MasterpieceProcessor again;
      again.loadGlobalDefaults();
      MP_CHECK(!again.showExpressionPedals(), "and stays hidden once hidden");
    }

    if (had) global.replaceWithText(before);
    else global.deleteFile();
  }
};
static ExpressionViewTest g_expressionView;

#endif
