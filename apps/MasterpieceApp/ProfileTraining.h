#pragma once

namespace mp::app {

// The exercise a profile-guided build is trained on (--train-profile): the
// session of src/mp_audio/ProfileSession.h, an organ written to the temporary
// folder and played offline as an organist plays it, in the settings players
// use, with no audio device and no window. Returns the exit code: 0 when
// every pass loaded and every stop sounded.
int trainProfile();

} // namespace mp::app
