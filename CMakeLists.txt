cmake_minimum_required(VERSION 3.22)

project(Masterpiece VERSION 0.12.0 LANGUAGES C CXX)

# A release build linked to the DLL C runtime needs the Visual C++
# Redistributable installed on the machine it runs on; a plain download of
# the zip with nothing else on the system fails to launch at all, with an
# error naming VCRUNTIME140.dll or MSVCP140.dll. Statically linking it makes
# the standalone app and the plugin self-contained -- a few hundred KB larger,
# nothing else installed required. CMP0091 is NEW by default here because
# cmake_minimum_required above asks for 3.22.
if(MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# What the program calls itself in its title, its About box and its log: the
# version on a tagged release, and the commit on every other build, so a test
# build is never taken for a release. "main 3fa91" for a build of main,
# "dev 3fa91" for a pull request or a local build. Five characters: short
# enough to read off the title bar, and git lengthens it where it would be
# ambiguous. The version itself stays for the update check and the settings
# archives.
set(MP_BUILD_LABEL "${PROJECT_VERSION}")
find_package(Git QUIET)
if(GIT_FOUND AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.git")
  execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse --short=5 HEAD
                  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                  OUTPUT_VARIABLE _mp_commit OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  execute_process(COMMAND "${GIT_EXECUTABLE}" tag --points-at HEAD
                  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                  OUTPUT_VARIABLE _mp_tags OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  # CI's checkout carries no tags; it says itself what it is building. A
  # release published by hand runs on a branch, and is still the release
  # workflow (the name a called workflow sees is its caller's).
  if("$ENV{GITHUB_REF_TYPE}" STREQUAL "tag" OR "$ENV{GITHUB_WORKFLOW}" STREQUAL "release")
    set(_mp_release ON)
  else()
    string(FIND "\n${_mp_tags}\n" "\nv${PROJECT_VERSION}\n" _mp_tagged)
    if(_mp_tagged GREATER -1)
      set(_mp_release ON)
    endif()
  endif()
  if(_mp_commit AND NOT _mp_release)
    if(DEFINED ENV{GITHUB_REF_NAME})
      set(_mp_branch "$ENV{GITHUB_REF_NAME}")
    else()
      execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse --abbrev-ref HEAD
                      WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                      OUTPUT_VARIABLE _mp_branch OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    endif()
    if(_mp_branch STREQUAL "main")
      set(MP_BUILD_LABEL "main ${_mp_commit}")
    else()
      set(MP_BUILD_LABEL "dev ${_mp_commit}")
    endif()
  endif()
endif()
message(STATUS "Masterpiece build label: ${MP_BUILD_LABEL}")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(MP_FETCH_JUCE "Fetch JUCE via FetchContent (CLI-only, no Projucer)" ON)
option(MP_BUILD_STANDALONE "Build Masterpiece standalone app" ON)
option(MP_BUILD_PLUGIN "Build Masterpiece plugin (VST3 and AU on macOS, VST3 and LV2 elsewhere)" ON)
option(MP_BUILD_VALIDATOR "Build mp-validate-odf CLI" ON)
option(MP_BUILD_TESTS "Build + register CTest unit tests" ON)
option(MP_PRECOMPILED_HEADERS "Precompile the header most tests share (needs mp_audio)" ON)
option(MP_ENABLE_DSP "Compile full DSP (wind/trem/enclosure/voicing/IR). Runtime-togglable." ON)
option(MP_ENABLE_STREAMING "Compile disk-streaming sampler (for low-memory machines)" ON)
option(MP_BUILD_ASAN "Enable ASan+UBSan (GNU/Clang: Linux/macOS CI jobs)" OFF)
option(MP_BUILD_COVERAGE "Enable gcov coverage instrumentation (GNU/Clang)" OFF)

# Phones and tablets build the app alone. The plugin formats, the test suite
# and the developer tools have no form there, and the app is packaged by the
# platform's own tools rather than by CPack.
if(ANDROID OR CMAKE_SYSTEM_NAME STREQUAL "iOS")
  set(MP_MOBILE ON)
  set(MP_BUILD_PLUGIN OFF CACHE BOOL "" FORCE)
  set(MP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(MP_BUILD_VALIDATOR OFF CACHE BOOL "" FORCE)
else()
  set(MP_MOBILE OFF)
endif()

if(MP_BUILD_ASAN AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()
if(MP_BUILD_COVERAGE AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  add_compile_options(--coverage)
  add_link_options(--coverage)
endif()

# ---- macOS SIMD fix (JUCE DSP template compatibility with Apple Clang) ----
# JUCE 9.0.1 has template instantiation issues on macOS Clang.
# Add -fno-strict-aliasing to work around SIMD register width detection.
if(APPLE AND CMAKE_CXX_COMPILER_ID MATCHES "Clang|AppleClang")
  add_compile_options(-fno-strict-aliasing)
endif()

# ---- Performance compile flags (ADR-012) ----
option(MP_ENABLE_LTO "Enable IPO/LTO in Release builds (demanding DSP/mixing code)" ON)
option(MP_NATIVE_ARCH "Optimize for host CPU (-march=native, MSVC /arch:AVX2). OFF for portable/CI builds." OFF)

if(MP_ENABLE_LTO)
  include(CheckIPOSupported)
  check_ipo_supported(RESULT _mp_ipo_ok OUTPUT _mp_ipo_msg)
  if(_mp_ipo_ok)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
  else()
    message(STATUS "Masterpiece: IPO/LTO not supported (${_mp_ipo_msg})")
  endif()
endif()
if(MP_NATIVE_ARCH)
  if(MSVC)
    add_compile_options(/arch:AVX2)
  else()
    add_compile_options(-march=native)
  endif()
endif()

# A FetchContent pin as a cache variable. A build folder keeps the tag of its
# first configure, so a cached release older than the default is raised to it:
# an existing build gets the fixes too. So is any release when the default is
# a commit after the latest one. A branch or commit is kept.
function(mp_pin var default doc)
  set(doc "${doc} (an older release is raised to the default)")
  set(${var} "${default}" CACHE STRING "${doc}")
  string(REGEX REPLACE "^v" "" have "${${var}}")
  string(REGEX REPLACE "^v" "" want "${default}")
  set(release "^[0-9]+(\\.[0-9]+)*$")
  if(have MATCHES "${release}" AND (NOT want MATCHES "${release}" OR have VERSION_LESS want))
    message(STATUS "${var} ${${var}} is older than ${default}: using ${default}")
    set(${var} "${default}" CACHE STRING "${doc}" FORCE)
  endif()
endfunction()

# 9.0.5 hardened the JSON, XML, OSC, ZIP, WAV, AIFF and PNG readers: the
# control API parses network JSON and takes OSC.
mp_pin(MP_JUCE_TAG "9.0.7" "JUCE git tag for FetchContent")
set(MP_JUCE_REPO_URL "https://github.com/juce-framework/JUCE.git" CACHE STRING "JUCE repo URL")
set(MP_JUCE_SOURCE_DIR "" CACHE PATH "Use local JUCE checkout instead of fetching (empty = fetch)")

if(MP_FETCH_JUCE)
  include(FetchContent)
  if(MP_JUCE_SOURCE_DIR AND NOT MP_JUCE_SOURCE_DIR STREQUAL "")
    add_subdirectory(${MP_JUCE_SOURCE_DIR} ${CMAKE_BINARY_DIR}/_juce)
  else()
    # The desktop's window order decides a click on Linux, and a touch presses
    # once, applied as the source is fetched (#1639). A window placed with no
    # screen there is no crash.
    FetchContent_Declare(
      juce
      GIT_REPOSITORY ${MP_JUCE_REPO_URL}
      GIT_TAG ${MP_JUCE_TAG}
      GIT_SHALLOW TRUE
      GIT_PROGRESS TRUE
      PATCH_COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=<SOURCE_DIR>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/JuceLinuxWindowOrder.cmake"
        COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=<SOURCE_DIR>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/JuceLinuxTouch.cmake"
        COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=<SOURCE_DIR>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/JuceNoScreen.cmake"
    )
    FetchContent_MakeAvailable(juce)
  endif()
else()
  find_package(JUCE CONFIG REQUIRED)
endif()

# ---- pugixml (ODF XML parsing in mp_core, ADR-014) ----
option(MP_FETCH_PUGIXML "Fetch pugixml via FetchContent" ON)
mp_pin(MP_PUGIXML_TAG "v1.16" "pugixml git tag for FetchContent")
if(MP_FETCH_PUGIXML)
  include(FetchContent)
  FetchContent_Declare(
    pugixml
    GIT_REPOSITORY https://github.com/zeux/pugixml.git
    GIT_TAG ${MP_PUGIXML_TAG}
    GIT_SHALLOW TRUE
    GIT_PROGRESS TRUE
  )
  FetchContent_MakeAvailable(pugixml)
else()
  find_package(pugixml CONFIG REQUIRED)
endif()

# ---- cpp-httplib (the control API's HTTP server, src/mp_api) ----
# One header, MIT-licensed, no TLS and no compression: the server answers on
# the local network only. Not on phones and tablets, whose systems stop a
# server in the background anyway.
if(ANDROID OR IOS OR CMAKE_SYSTEM_NAME STREQUAL "iOS")
  set(MP_ENABLE_API_DEFAULT OFF)
else()
  set(MP_ENABLE_API_DEFAULT ON)
endif()
option(MP_ENABLE_API "The control API and web console (HTTP)" ${MP_ENABLE_API_DEFAULT})
# v0.44.0 stopped percent-decoding header values, which refused a cookie holding
# %0A (#1278); later releases closed more advisories on the server side.
mp_pin(MP_HTTPLIB_TAG "v0.70.0" "cpp-httplib git tag for FetchContent")
if(MP_ENABLE_API)
  include(FetchContent)
  # Only the header: its own CMake project would look for OpenSSL, zlib and
  # brotli, none of which this needs.
  FetchContent_Declare(
    httplib
    GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
    GIT_TAG ${MP_HTTPLIB_TAG}
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR do-not-build
  )
  FetchContent_MakeAvailable(httplib)
endif()

# ---- libarchive (organs played straight from their RAR packages) ----
# Read-only, and only for RAR: its own RAR and RAR5 decoders need no other
# library, so every optional codec, crypto backend and tool is switched off.
# BSD-licensed, which is what lets it ship inside a GPL program -- unlike the
# RAR project's own unrar source.
option(MP_FETCH_LIBARCHIVE "Fetch libarchive via FetchContent" ON)
mp_pin(MP_LIBARCHIVE_TAG "v3.8.11" "libarchive git tag for FetchContent")
if(MP_FETCH_LIBARCHIVE)
  include(FetchContent)
  foreach(opt ENABLE_MBEDTLS ENABLE_NETTLE ENABLE_OPENSSL ENABLE_LIBB2 ENABLE_LZ4
              ENABLE_LZO ENABLE_LZMA ENABLE_ZSTD ENABLE_ZLIB ENABLE_BZip2
              ENABLE_LIBXML2 ENABLE_EXPAT ENABLE_WIN32_XMLLITE ENABLE_PCREPOSIX
              ENABLE_PCRE2POSIX ENABLE_LIBGCC ENABLE_CNG ENABLE_TAR ENABLE_CPIO
              ENABLE_CAT ENABLE_UNZIP ENABLE_XATTR ENABLE_ACL ENABLE_ICONV
              ENABLE_TEST ENABLE_COVERAGE ENABLE_INSTALL)
    set(${opt} OFF CACHE BOOL "" FORCE)
  endforeach()
  # The regex library only serves the command-line tools; searching for one
  # stops the configure on Windows.
  set(POSIX_REGEX_LIB "NONE" CACHE STRING "" FORCE)
  # 3.8.10 and 3.8.11 report every file after an empty last RAR5 block as
  # damaged; the upstream fix, applied as the source is fetched (#1204).
  # Neither notices a damaged file that a RAR 4 archive stores uncompressed.
  set(_mp_libarchive_patch)
  if(MP_LIBARCHIVE_TAG MATCHES "^v3\\.8\\.1[01]$")
    list(APPEND _mp_libarchive_patch PATCH_COMMAND
      "${CMAKE_COMMAND}" "-DSOURCE_DIR=<SOURCE_DIR>"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/LibarchiveRar5.cmake"
      COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=<SOURCE_DIR>"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/LibarchiveRarStored.cmake")
  endif()
  FetchContent_Declare(
    libarchive
    GIT_REPOSITORY https://github.com/libarchive/libarchive.git
    GIT_TAG ${MP_LIBARCHIVE_TAG}
    GIT_SHALLOW TRUE
    GIT_PROGRESS TRUE
    ${_mp_libarchive_patch}
  )
  FetchContent_MakeAvailable(libarchive)
  # Linked statically; the headers come with the target only from the
  # source tree.
  set(MP_LIBARCHIVE_TARGET archive_static)
  target_include_directories(archive_static INTERFACE
    $<BUILD_INTERFACE:${libarchive_SOURCE_DIR}/libarchive>)
  target_compile_definitions(archive_static INTERFACE LIBARCHIVE_STATIC)
  # Its checksum without zlib takes a byte at a time; ours takes sixteen.
  get_target_property(_mp_libarchive_sources archive_static SOURCES)
  if(NOT "archive_crc32.c" IN_LIST _mp_libarchive_sources)
    message(FATAL_ERROR "libarchive ${MP_LIBARCHIVE_TAG} has no archive_crc32.c to replace")
  endif()
  list(REMOVE_ITEM _mp_libarchive_sources archive_crc32.c)
  set_target_properties(archive_static PROPERTIES SOURCES "${_mp_libarchive_sources}" CXX_STANDARD 20)
  target_sources(archive_static PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/mp_archive/ArchiveCrc32.cpp")
else()
  find_package(LibArchive REQUIRED)
  set(MP_LIBARCHIVE_TARGET LibArchive::LibArchive)
endif()

# ---- unarr (solid RAR 4, which libarchive refuses) ----
# Most Hauptwerk packages are RAR 4, and most of those are solid: libarchive
# stops at the first file of every one of them ("RAR solid archive support
# unavailable"). unarr reads them. LGPL-3.0, so it can ship inside this GPL-3
# program, as the RAR project's own unrar source could not.
#
# Only its RAR 4 reader is built, from the sources, rather than through its
# own CMake: that one asks for CMake 3.25 and builds 7z, ZIP and tar besides.
# v1.2.0 fixed an out-of-bounds write in its RAR filters and an out-of-bounds
# read in its RAR file names (GHSA-r5fr-9636-6xpp, GHSA-3pwm-h93f-p4qh), both
# in the reader built here. A tag now, so an older one in a build folder is
# raised; the commit pinned before had neither fix.
option(MP_FETCH_UNARR "Fetch unarr via FetchContent" ON)
mp_pin(MP_UNARR_TAG "v1.2.1" "unarr git tag for FetchContent")
if(MP_FETCH_UNARR)
  include(FetchContent)
  FetchContent_Declare(
    unarr
    GIT_REPOSITORY https://github.com/selmf/unarr.git
    GIT_TAG ${MP_UNARR_TAG}
    # Fetched, not configured: nothing lives in this subdirectory, so
    # MakeAvailable adds no project of its own.
    SOURCE_SUBDIR not-built
  )
  FetchContent_MakeAvailable(unarr)
  set(unarr_VERSION_MAJOR 1)
  set(unarr_VERSION_MINOR 2)
  set(unarr_VERSION_PATCH 1)
  set(unarr_VERSION 1.2.1)
  configure_file(${unarr_SOURCE_DIR}/unarr.h.in ${CMAKE_BINARY_DIR}/unarr-include/unarr.h @ONLY)
  # One fix to unarr's RAR 3 decoder, compiled from a copy in the build tree.
  # A block's new LZ tables start the repeated low distance afresh, as the
  # RAR format's own decoder does; unarr carried it over from the block
  # before, and a long distance then came out up to 15 bytes short. In
  # Saint-Jean-de-Luz (Choeur) that corrupted one sample 13 GB into the
  # solid stream, and the archive failed its checksum there.
  file(READ ${unarr_SOURCE_DIR}/rar/uncompress-rar.c _mp_unarr_lz)
  set(_mp_unarr_anchor "        bool ok = false;")
  string(FIND "${_mp_unarr_lz}" "${_mp_unarr_anchor}" _mp_unarr_first)
  string(FIND "${_mp_unarr_lz}" "${_mp_unarr_anchor}" _mp_unarr_last REVERSE)
  if(_mp_unarr_first EQUAL -1 OR NOT _mp_unarr_first EQUAL _mp_unarr_last)
    message(FATAL_ERROR "unarr: the LZ table reader changed; review the low-distance fix")
  endif()
  string(REPLACE "${_mp_unarr_anchor}"
    "${_mp_unarr_anchor}\n        uncomp_v3->lastlowoffset = 0;\n        uncomp_v3->numlowoffsetrepeats = 0;"
    _mp_unarr_lz "${_mp_unarr_lz}")
  file(CONFIGURE OUTPUT ${CMAKE_BINARY_DIR}/unarr-patched/uncompress-rar.c CONTENT "${_mp_unarr_lz}" @ONLY)
  add_library(mp_unarr STATIC
    ${unarr_SOURCE_DIR}/common/conv.c
    ${unarr_SOURCE_DIR}/common/crc32.c
    ${unarr_SOURCE_DIR}/common/stream.c
    ${unarr_SOURCE_DIR}/common/unarr.c
    ${unarr_SOURCE_DIR}/lzmasdk/CpuArch.c
    ${unarr_SOURCE_DIR}/lzmasdk/Ppmd7.c
    ${unarr_SOURCE_DIR}/lzmasdk/Ppmd7Dec.c
    ${unarr_SOURCE_DIR}/lzmasdk/Ppmd7aDec.c
    ${unarr_SOURCE_DIR}/rar/filter-rar.c
    ${unarr_SOURCE_DIR}/rar/huffman-rar.c
    ${unarr_SOURCE_DIR}/rar/parse-rar.c
    ${unarr_SOURCE_DIR}/rar/rar.c
    ${unarr_SOURCE_DIR}/rar/rarvm.c
    ${CMAKE_BINARY_DIR}/unarr-patched/uncompress-rar.c)
  target_include_directories(mp_unarr
    PUBLIC ${CMAKE_BINARY_DIR}/unarr-include
    PRIVATE ${unarr_SOURCE_DIR} ${unarr_SOURCE_DIR}/common ${unarr_SOURCE_DIR}/rar)
  target_compile_definitions(mp_unarr PRIVATE UNARR_EXPORT_SYMBOLS _FILE_OFFSET_BITS=64)
  if(UNIX)
    # unarr gates fseeko/ftello on this feature macro. Without it, its FILE
    # stream rejects offsets above INT32_MAX, even on 64-bit macOS.
    # Limit it to stream.c: CpuArch.c needs Darwin's non-POSIX sysctl types.
    set_property(SOURCE ${unarr_SOURCE_DIR}/common/stream.c APPEND PROPERTY
      COMPILE_DEFINITIONS _POSIX_C_SOURCE=200809L)
  endif()

  if(MSVC)
    target_compile_definitions(mp_unarr PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_options(mp_unarr PRIVATE /W3)
  endif()
  set_target_properties(mp_unarr PROPERTIES C_STANDARD 99 POSITION_INDEPENDENT_CODE ON)
  set(MP_UNARR_TARGET mp_unarr)
else()
  find_package(unarr REQUIRED)
  set(MP_UNARR_TARGET unarr::unarr)
endif()

# ---- WavPack (GrandOrgue sets ship their samples compressed with it) ----
# The decoder library only: no programs, plugins or hand-written assembly.
# BSD-licensed.
#
# A commit after 5.9.0, the latest release: it limits the size of the chunks
# read after the audio (GHSA-vhv9-59v4-pcp5), which WavPackFormat.cpp reads,
# and refuses a seek to a negative sample.
option(MP_FETCH_WAVPACK "Fetch WavPack via FetchContent" ON)
mp_pin(MP_WAVPACK_TAG "ee9afe66b5e51421f0c4efe55c0934a5b81b873f" "WavPack git tag or commit for FetchContent")
if(MP_FETCH_WAVPACK)
  include(FetchContent)
  foreach(opt WAVPACK_BUILD_PROGRAMS WAVPACK_BUILD_COOLEDIT_PLUGIN
              WAVPACK_BUILD_WINAMP_PLUGIN WAVPACK_BUILD_DOCS WAVPACK_ENABLE_ASM
              WAVPACK_ENABLE_LIBCRYPTO WAVPACK_INSTALL_CMAKE_MODULE
              WAVPACK_INSTALL_DOCS WAVPACK_INSTALL_PKGCONFIG_MODULE BUILD_TESTING)
    set(${opt} OFF CACHE BOOL "" FORCE)
  endforeach()
  # Files from WavPack 1 to 3 as well: organ sets outlive their encoders, and
  # a decoder without these refuses the oldest ones outright.
  set(WAVPACK_ENABLE_LEGACY ON CACHE BOOL "" FORCE)
  FetchContent_Declare(
    wavpack
    GIT_REPOSITORY https://github.com/dbry/WavPack.git
    GIT_TAG ${MP_WAVPACK_TAG}
    # A shallow clone holds only the tip of a branch or a tag.
    GIT_SHALLOW FALSE
    GIT_PROGRESS TRUE
  )
  FetchContent_MakeAvailable(wavpack)
  set(MP_WAVPACK_TARGET wavpack)
else()
  find_package(WavPack REQUIRED)
  set(MP_WAVPACK_TARGET WavPack::WavPack)
endif()

# JUCE feature flags. An organ player has no use for an embedded web browser,
# and pulling one in would make GTK + WebKit a hard build dependency on Linux
# for no gain. Curl is off for the same reason: nothing here talks HTTP.
# These are read by the JUCE module sources, which are compiled into each
# consuming target, so they must be set before those targets are declared.
if(TARGET juce::juce_core)
  add_compile_definitions(
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    # There is no VST2 build of Masterpiece, so the VST3 must not claim to
    # replace one: that switch changes parameter-automation IDs, and JUCE
    # raises a hard #error when it is left on without a VST2 target.
    JUCE_VST3_CAN_REPLACE_VST2=0
    # On by default since JUCE 9.0.2 and 9.0.3. No organ set ships MP3 or
    # Opus, and samples from a package are matched by their content against
    # every registered format: a damaged WAV must stay a failed sample, not
    # one an MP3 decoder makes something of.
    JUCE_USE_MP3AUDIOFORMAT=0
    JUCE_USE_OPUS=0
  )
  # ASIO, on Windows only. It is the driver model a player with a real audio
  # interface will look for, and without it the lowest latency on offer is
  # WASAPI exclusive. GrandOrgue reaches for WDM-KS instead -- its users
  # measure 10 ms at 64-sample buffers against WASAPI's 30 -- but JUCE has no
  # WDM-KS backend, so that answer is not available here and this is.
  #
  # The old blocker was the licence: the Steinberg SDK was proprietary and
  # needed a signed agreement, which is why GrandOrgue's sources can compile
  # with ASIO and its official builds ship without it. Steinberg relicensed in
  # October 2025, and the SDK JUCE bundles is now offered under "the Steinberg
  # ASIO License, or alternatively ... the General Public License (GPL)
  # Version 3", the choice being ours. Masterpiece is GPL-3.0-only, so we take
  # the GPL arm; nothing is signed and nothing extra is downloaded. The
  # headers travel with JUCE, in modules/juce_audio_devices/native/asio/.
  #
  # Windows-only because that is where the driver model exists. The flag is
  # harmless elsewhere -- JUCE guards the code with JUCE_WINDOWS -- but a
  # definition that only means something on one platform is clearer set on
  # that platform.
  if(WIN32)
    add_compile_definitions(JUCE_ASIO=1)
  endif()
  # JACK on Linux, which on a current distribution usually means PipeWire.
  # JUCE compiles ALSA only by default, so the audio panel had exactly one
  # device type and therefore no way to choose anything: Linux audio has moved
  # from ALSA to PulseAudio to PipeWire inside this project's lifetime, and a
  # player on a machine where one route is silent needs another to try.
  # GrandOrgue has offered this choice for years -- its device names carry the
  # API that reaches them -- and this is the same idea with JUCE's parts.
  #
  # Nothing is LINKED: JUCE dlopens libjack.so.0 when it scans, so a machine
  # without JACK simply does not list the type and the shipped .deb gains no
  # dependency. The headers are another matter -- juce_audio_devices.cpp
  # includes <jack/jack.h> to compile the backend at all -- so every Linux
  # builder needs libjack-jackd2-dev present, which the CI dependency lists
  # and cmake/ci-arm-multiarch.sh now install. A development box that already
  # had them will build this without noticing, which is exactly how it got
  # committed claiming otherwise.
  #
  # The device-type dropdown in AudioDeviceSelectorComponent appears by itself
  # once a second type exists, so this needs no UI work.
  #
  # Android is UNIX and not Apple too, and has no JACK.
  if(UNIX AND NOT APPLE AND NOT ANDROID)
    add_compile_definitions(
      JUCE_JACK=1
      # What a patchbay shows. The default is "JUCEJack", which tells an
      # organist nothing about which program is asking for their outputs.
      JUCE_JACK_CLIENT_NAME="Masterpiece"
    )
  endif()
  # macOS: prefer Apple's vDSP framework for audio processing to avoid SIMD
  # template instantiation issues with JUCE 9.0.1 on Apple Clang.
  if(APPLE)
    add_compile_definitions(JUCE_USE_VDSP_FRAMEWORK=1)
  endif()
endif()

# ---- Verovio (MusicXML engraving for the score panel) ----
# Only where the program itself is built: the panel is part of its window.
option(MP_ENABLE_SCORE "Compile the score panel (Verovio engraves MusicXML)" ON)
if(MP_ENABLE_SCORE AND TARGET juce::juce_gui_basics)
  include(cmake/MpVerovio.cmake)
endif()

add_subdirectory(src/mp_core)
add_subdirectory(src/mp_archive)
add_subdirectory(src/mp_jorgan)
if(TARGET mp_verovio)
  add_subdirectory(src/mp_score)
endif()
if(MP_ENABLE_STREAMING)
  add_subdirectory(src/mp_sampler)
endif()
if(MP_ENABLE_DSP)
  # mp_dsp links juce_dsp unconditionally (ADR-012: JUCE supplies the filters),
  # so this combination cannot work. Say so here rather than at link time.
  if(NOT TARGET juce::juce_dsp)
    message(FATAL_ERROR
      "MP_ENABLE_DSP=ON requires JUCE (juce::juce_dsp). Either enable "
      "MP_FETCH_JUCE / provide MP_JUCE_SOURCE_DIR, or configure with "
      "-DMP_ENABLE_DSP=OFF (the core-only preset does this).")
  endif()
  add_subdirectory(src/mp_dsp)
endif()
add_subdirectory(src/mp_control)
add_subdirectory(src/mp_split)
# JUCE-dependent layers: only when JUCE targets are available
# (core-only builds without JUCE still get mp_core/mp_control + validator + tests).
if(TARGET juce::juce_audio_processors)
  add_subdirectory(src/mp_audio)
endif()
if(TARGET juce::juce_gui_basics)
  add_subdirectory(src/mp_ui)
endif()
# The synthetic stops, all in one folder: without it, or with this off, the
# program is built without them.
option(MP_ENABLE_SYNTH "Compile the synthetic stops" ON)
if(MP_ENABLE_SYNTH AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/mp_synth/CMakeLists.txt")
  add_subdirectory(src/mp_synth)
endif()

# The organ editor, in the desktop program.
option(MP_ENABLE_EDITOR "Compile the organ editor" ON)
if(MP_ENABLE_EDITOR AND NOT MP_MOBILE AND TARGET mp_audio AND TARGET juce::juce_gui_basics)
  add_subdirectory(src/mp_editor)
endif()

if(MP_BUILD_STANDALONE)
  add_subdirectory(apps/MasterpieceApp)
endif()
if(MP_BUILD_PLUGIN)
  add_subdirectory(apps/MasterpiecePlugin)
endif()
# The developer tools and the test suite are not part of a release tree. They
# are built when present and skipped silently when they are not, so the same
# CMakeLists serves a full checkout and a source release that ships only the
# app and the plugin.
if(MP_BUILD_VALIDATOR AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/apps/mp-validate-odf")
  add_subdirectory(apps/mp-validate-odf)
endif()
# The headless renderer needs the full audio stack, so it follows the same
# availability rule as the app rather than the JUCE-free validator.
if(TARGET mp_audio AND NOT MP_MOBILE AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/apps/mp-render")
  add_subdirectory(apps/mp-render)
endif()

if(MP_BUILD_PLUGHOST AND TARGET juce::juce_audio_processors
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/plughost")
  add_subdirectory(tools/plughost)
endif()

# The network trace simulator, beside the test suite: mp_core and mp_control
# only, no JUCE.
if(MP_BUILD_TESTS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/mp-trace")
  # With link-time optimisation its link generates the whole engine's code
  # again, beside the program's and the tests'. It is then built by name only.
  if(MP_ENABLE_LTO)
    add_subdirectory(tools/mp-trace EXCLUDE_FROM_ALL)
  else()
    add_subdirectory(tools/mp-trace)
  endif()
endif()

if(MP_BUILD_TESTS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests")
  include(CTest)
  enable_testing()
  add_subdirectory(tests)
endif()

include(cmake/MpPgo.cmake)
mp_pgo(mp_core mp_sampler mp_control mp_dsp mp_audio mp_archive mp_split mp_score
       MasterpieceApp mp_tests mp-trace mp_plughost)

# Installers (NSIS on Windows, .deb on Linux). See cmake/Packaging.cmake.
if(NOT MP_MOBILE)
  include(cmake/Packaging.cmake)
endif()
