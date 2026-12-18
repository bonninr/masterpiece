#!/bin/sh
# The Flatpak's build of Masterpiece, run by flatpak-builder in its sandbox.
# Profile-guided when the CI job asked for it by leaving a file named .pgo in
# the source tree: an instrumented build, a training run of the program, as the
# other desktop builds train, and the build that uses what it recorded. The test
# suite stays out of both: built twice and run once, it took two of the job's
# three hours.
set -e
config="-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/app -DMP_BUILD_PLUGIN=OFF -DMP_BUILD_VALIDATOR=OFF -DMP_BUILD_TESTS=OFF"
if [ -f .pgo ]; then
  cmake -S . -B _build $config -DMP_PGO=GENERATE
  cmake --build _build
  _build/apps/MasterpieceApp/MasterpieceApp_artefacts/Release/Masterpiece --train-profile \
    || echo "training -- the program's exercise did not run"
  cmake _build -DMP_PGO=USE
else
  cmake -S . -B _build $config
fi
cmake --build _build
cmake --install _build
