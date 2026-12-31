# The editor is compiled INTO mp_audio, not into a library layered above it.
# MasterpieceProcessor::createEditor() is a member of a class declared here, so
# its definition belongs here too: when it lived in mp_ui (which PUBLIC-links
# mp_audio) CMake put mp_ui first on the link line and the linker walked past
# Ui.o before mp_audio introduced the undefined vtable entry. Whole-archiving
# mp_ui "fixed" that by dragging in duplicate copies of JUCE's bundled libpng
# and FLAC. Owning the file outright is the fix; mp_ui stays an INTERFACE
# target so existing link lines keep working.
add_library(mp_audio STATIC
  MasterpieceProcessor.h MasterpieceProcessor.cpp
  HostParameters.h HostParameters.cpp
  ProcessorTrace.h ProcessorTrace.cpp
  ProfileSession.h ProfileSession.cpp
  SampleLibrary.h SampleLibrary.cpp
  RealtimeThread.h RealtimeThread.cpp
  BlockHints.h BlockHints.cpp
  ClockKeeper.h ClockKeeper.cpp
  WavPackFormat.h WavPackFormat.cpp
  InstallStorage.h InstallStorage.cpp
  Metronome.h Metronome.cpp
  OutputLimiter.h OutputLimiter.cpp
  OutputCompressor.h OutputCompressor.cpp
  OutputDynamicsPresets.h
  SpectrumTap.h SpectrumTap.cpp
  LiveStats.h
  SystemStats.h SystemStats.cpp
  AudioRecorder.h AudioRecorder.cpp
  MidiRecorder.h MidiRecorder.cpp
  ScorePlayer.h ScorePlayer.cpp
  MidiArchive.h MidiArchive.cpp
  MidiPorts.h MidiPorts.cpp
  PatientDevice.h PatientDevice.cpp
  SplitKeyboardHost.h SplitKeyboardHost.cpp
  OrganExtension.h OrganExtension.cpp
  DataFolder.h DataFolder.cpp
  SystemMemory.h SystemMemory.cpp
  Convolver.h Convolver.cpp
  PartitionedConvolver.h PartitionedConvolver.cpp
  RoomCorrection.h RoomCorrection.cpp
  EqCorrections.h EqCorrectionsBundle.cpp
  SpeakerCorrections.h SpeakerCorrections.cpp
  Translations.h Translations.cpp
  SettingsArchive.h SettingsArchive.cpp
  PerformanceCheck.h PerformanceCheck.cpp
  SystemConditions.h SystemConditions.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/Ui.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/Ui.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/AccessibleToggle.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/Announce.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/Announce.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/BmpImage.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/BmpImage.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/Console.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/Console.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/PageWindow.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/PageWindow.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/Panels.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/Panels.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/OpenWindow.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/StartScreen.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/InstallWindow.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/InstallWindow.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/Icons.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/Settings.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/Settings.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/OrganSettings.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/OrganSettings.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/CombinationsWindow.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/CombinationsWindow.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/PlayerBar.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/PlayerBar.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/TopBarItems.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/TopBarItems.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/CouplersWindow.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/CouplersWindow.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/ExtensionWindow.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/ExtensionWindow.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/LearnInTurnWindow.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/LearnInTurnWindow.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/ConsoleProfiles.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/ConsoleProfiles.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/ConsoleProfileWindow.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/ConsoleProfileWindow.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/SplitKeyboardWindow.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/SplitKeyboardWindow.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/TuningPanel.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/TuningPanel.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/TunerWindow.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/TunerWindow.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/StatisticsWindow.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/StatisticsWindow.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/MidiMonitorWindow.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/MidiMonitorWindow.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/VirtualDisplaysWindow.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/VirtualDisplaysWindow.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/SettingsPages.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/SettingsPages.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/ControllersWindow.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/ControllersWindow.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/PerformanceCheckWindow.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/PerformanceCheckWindow.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/MixerStrip.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/MixerStrip.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/Wizard.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/UpdateCheck.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/UpdateCheck.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/LoadingDialog.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/ManualDialog.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/ManualDialog.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/MidiEventDialog.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/LearnToast.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/Mobile.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/Mobile.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/StyleParts.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/Styles.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/LockUi.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/Styles.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/SettingsBackup.cpp
)
# An exported settings archive says which version wrote it.
set_property(SOURCE SettingsArchive.cpp APPEND PROPERTY COMPILE_DEFINITIONS MP_VERSION="${PROJECT_VERSION}")
set_property(SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/UpdateCheck.cpp APPEND PROPERTY COMPILE_DEFINITIONS
             MP_VERSION="${PROJECT_VERSION}" MP_BUILD_LABEL="${MP_BUILD_LABEL}")
# The score panel (Verovio) is compiled in like the rest of the window; the
# fonts it reads are carried as one zip and unpacked at first use.
if(TARGET mp_score)
  target_sources(mp_audio PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/ScorePanel.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/ScorePanel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/ScoreRegistration.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/ScoreRegistration.cpp)
  # And the fonts the page's text is drawn with: Bravura for the music
  # symbols, Liberation Serif for the words.
  file(GLOB MP_SCORE_TEXT_FONTS CONFIGURE_DEPENDS
       ${CMAKE_CURRENT_SOURCE_DIR}/../../resources/fonts/*.ttf)
  juce_add_binary_data(mp_score_fonts
    HEADER_NAME MpScoreFonts.h
    NAMESPACE MpScoreFonts
    SOURCES ${MP_SCORE_FONTS_ZIP} ${MP_SCORE_MUSIC_FONT} ${MP_SCORE_TEXT_FONTS})
  target_link_libraries(mp_audio PUBLIC mp_score mp_score_fonts)
  target_compile_definitions(mp_audio PUBLIC MP_HAS_SCORE=1)
endif()
# iPhone and iPad: picked documents read in place (#197).
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
  target_sources(mp_audio PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/IosAccess.mm)
elseif(APPLE)
  # macOS: the file dialogs stay with the program (#492).
  target_sources(mp_audio PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../mp_ui/MacWindows.mm)
endif()
target_include_directories(mp_audio PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_features(mp_audio PUBLIC cxx_std_20)
# Wood, dials, needles, shoes and list items for console pages built from a
# package the set does not ship. Prepared by tools/gen-wood.py and
# tools/gen-standard.py; see those files.
file(GLOB MP_WOOD_TILES CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/../../resources/wood/*.jpg)
file(GLOB MP_STANDARD_STANDINS CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/../../resources/standard/*.png)
# Stand-ins for GrandOrgue's stock console images, drawn by
# tools/gen-grandorgue.py; converted GrandOrgue organs reference them as
# standard components.
file(GLOB MP_GRANDORGUE_STANDINS CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/../../resources/grandorgue/*.png)
# Headphone corrections for the voicing EQ's presets (#1440), from AutoEq;
# generated by tools/gen-eq-corrections.py.
set(MP_EQ_CORRECTIONS ${CMAKE_CURRENT_SOURCE_DIR}/../../resources/eq/corrections.bin)
juce_add_binary_data(mp_assets
  HEADER_NAME MpAssets.h
  NAMESPACE MpAssets
  SOURCES ${MP_WOOD_TILES} ${MP_STANDARD_STANDINS} ${MP_GRANDORGUE_STANDINS} ${MP_EQ_CORRECTIONS})

# The program's words in other languages, one plain-text file each. Not
# strings.txt, which is the list translators start from and is never read.
file(GLOB MP_TRANSLATIONS CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/../../resources/translations/*.txt)
list(FILTER MP_TRANSLATIONS EXCLUDE REGEX "/strings[.]txt$")
# One file per language goes into the program, joined here in the order
# joinLanguageFiles() keeps: <language>.txt first, then the rest by name.
# Each file on its own was one more source to compile, over 900 of them.
list(SORT MP_TRANSLATIONS)
set(MP_JOINED_TRANSLATIONS "")
foreach(_main IN LISTS MP_TRANSLATIONS)
  get_filename_component(_name "${_main}" NAME)
  if(NOT _name MATCHES "^([^.]+)[.]txt$")
    continue()
  endif()
  set(_code "${CMAKE_MATCH_1}")
  set(_parts ${MP_TRANSLATIONS})
  list(FILTER _parts INCLUDE REGEX "/${_code}[.][^/]+[.]txt$")
  set(_text "")
  foreach(_part IN LISTS _main _parts)
    file(READ "${_part}" _words)
    string(APPEND _text "${_words}")
    if(NOT _words MATCHES "\n$")
      string(APPEND _text "\n")
    endif()
  endforeach()
  # Written only when its words change, so nothing is built again for nothing.
  file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/translations/${_code}.txt" CONTENT "${_text}"
    NEWLINE_STYLE UNIX)
  list(APPEND MP_JOINED_TRANSLATIONS "${CMAKE_CURRENT_BINARY_DIR}/translations/${_code}.txt")
endforeach()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${MP_TRANSLATIONS})
juce_add_binary_data(mp_translations
  HEADER_NAME MpTranslations.h
  NAMESPACE MpTranslations
  SOURCES ${MP_JOINED_TRANSLATIONS})

# Matrix controllers (pad grids such as the Launchpad line), one XML file
# each; a player's own files sit beside them in the settings folder.
file(GLOB MP_CONTROLLER_FILES CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/../../resources/controllers/*.xml)
juce_add_binary_data(mp_controllers
  HEADER_NAME MpControllers.h
  NAMESPACE MpControllers
  SOURCES ${MP_CONTROLLER_FILES})

target_link_libraries(mp_audio PUBLIC
  mp_assets mp_translations mp_controllers
  mp_core mp_control mp_split mp_archive ${MP_WAVPACK_TARGET}
  juce::juce_audio_processors juce::juce_audio_utils juce::juce_audio_devices
  juce::juce_audio_formats juce::juce_data_structures
  juce::juce_gui_basics juce::juce_graphics
)
if(TARGET mp_sampler)
  target_link_libraries(mp_audio PUBLIC mp_sampler)
endif()
# MMCSS, for real-time render threads (RealtimeThread.cpp).
if(WIN32)
  target_link_libraries(mp_audio PRIVATE avrt pdh)
endif()
# The control API (protocol/control.yaml) and the web console it serves.
if(MP_ENABLE_API)
  target_sources(mp_audio PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../mp_api/ControlProtocol.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../mp_api/ControlModel.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../mp_api/ControlModel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../mp_api/ApiServer.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../mp_api/ApiServer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../mp_api/ConsolePages.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../mp_api/ConsolePages.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../mp_api/SysexCodec.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../mp_api/SysexTransport.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../mp_api/SysexTransport.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../mp_api/OscTransport.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../mp_api/OscTransport.cpp)
  target_link_libraries(mp_audio PUBLIC juce::juce_osc)
  target_include_directories(mp_audio PRIVATE ${httplib_SOURCE_DIR})
  target_compile_definitions(mp_audio PUBLIC MP_ENABLE_API=1)
  # Identify answers with the program's version.
  set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/../mp_api/ControlModel.cpp PROPERTIES
    COMPILE_DEFINITIONS MP_VERSION="${PROJECT_VERSION}")
  file(GLOB MP_WEB_FILES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../../resources/web/*)
  juce_add_binary_data(mp_web
    HEADER_NAME MpWeb.h
    NAMESPACE MpWeb
    SOURCES ${MP_WEB_FILES})
  target_link_libraries(mp_audio PUBLIC mp_web)
  if(WIN32)
    target_link_libraries(mp_audio PRIVATE ws2_32)
  endif()
endif()
if(TARGET mp_dsp)
  target_link_libraries(mp_audio PUBLIC mp_dsp)
  target_compile_definitions(mp_audio PUBLIC MP_ENABLE_DSP=1)
endif()
