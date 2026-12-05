# Contributing to Masterpiece

Thank you for helping. Bug reports, organ definitions that do not load, and
pull requests are all welcome.

## Before you open a pull request

- Branch from `dev` and open the pull request into `dev`, code and manual alike.
  Keep each pull request to one change.
- Run the test suite (`mp_tests`); CI runs it on every supported platform.
- Describe what the change does for a player, and how you tested it.

## Translating

The program's own text is translated with one plain-text file per language in
`resources/translations/`, named by the two-letter language code (`es.txt`,
`de.txt`). Names of organs, stops and pages come from the organ and are never
translated.

To add a language, run `python tools/i18n.py --write`, which writes
`resources/translations/strings.txt` (the list of every string, in English),
and copy it to `<code>.txt`; fill in the `language:` line with the
language's name in itself and the `countries:` line, and put the translation on
the right of each line. `%1`, `%2` stand for numbers and names the program puts
in; keep them, in whatever order the language wants. A string left out stays
English. The files are UTF-8 without a byte order mark.

`python tools/i18n.py` reports what each language lacks, read from the
`TRANS("...")` strings in the sources. `strings.txt` is a template that Git
ignores. The test suite fails when a language file lacks a string the code
has, or holds one the code no longer has.

## Testing the plugin without a DAW

`mp_plughost` (in `tools/plughost/`) loads the built plugin the way a DAW does
and checks it step by step: scan and load, buses and layouts, playing a chord,
<<<<<<< HEAD
an offline bounce, state saved and restored into a fresh instance, two unloads and reloads. Each
=======
state saved and restored into a fresh instance, two unloads and reloads. Each
>>>>>>> origin/dev
step prints `PASS`, `FAIL` or `INFO`; any failure gives exit code 1. It hosts
the formats the plugin is built in: VST3 and LV2 on Linux and Windows, VST3
and the Audio Unit on macOS.

```sh
cmake --preset dev-fast -DMP_BUILD_PLUGIN=ON -DMP_BUILD_PLUGHOST=ON
cmake --build build/dev-fast --target mp_plughost MasterpiecePlugin_All
out=build/dev-fast/apps/MasterpiecePlugin/MasterpiecePlugin_artefacts/Release
host=build/dev-fast/tools/plughost/mp_plughost_artefacts/Release/mp_plughost
$host $out/VST3/Masterpiece.vst3 --test-sound
$host $out/LV2/Masterpiece.lv2 --organ tests/fixtures/minimal.Organ_Hauptwerk_xml
```

- `--test-sound`: generates the Test Sound organ (one stop, drawn) and fails
  on a silent main bus.
- `--organ <file>`: any organ; its sound is reported, not required, since its
  stops may all be off.
- `--buses N`: also tries N stereo output buses, reported as information.
- `--seconds S`: playing time per run, 2 by default.

The organ reaches the plugin as a DAW project gives it back: the plugin's
saved state, inside the format's own container, through `setStateInformation`.
On macOS the Audio Unit is found only once installed in
`~/Library/Audio/Plug-Ins/Components`; `auval -v aumu Msp1 Mspc` validates
it there.

## Licence of contributions

By contributing to Masterpiece you agree that your contribution is licensed
under the GPL-3.0-only with the additional permission stated in
[`COPYING`](COPYING), and that it may be distributed as part of Masterpiece
through app stores and other channels, including under their terms.
