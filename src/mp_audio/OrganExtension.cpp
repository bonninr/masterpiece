#include "OrganExtension.h"

#if defined(MP_SYNTH)
#include "../mp_synth/SynthExtension.h"
#endif

namespace mp {

std::unique_ptr<OrganExtension> makeOrganExtension() {
#if defined(MP_SYNTH)
  return std::make_unique<synth::SynthExtension>();
#else
  return nullptr;
#endif
}

}  // namespace mp
