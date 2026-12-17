# Wormhole's two plugins, from three folders under three licences
# (*Splitting the Jam Plugin in two* in docs/design/plugin-split.md):
#
#   common/  MIT       the relay client, keys, invites, features, notes (lib/,
#                      no JUCE) and the link, the meter, the join panel (juce/)
#   jam/     AGPLv3    Wormhole Jam: the band's audio on AOO, the mixer.
#                      VST3 and standalone, plugin code WhJm.
#   show/    closed    Wormhole Show: Live's sound to the host, the players'
#                      notes into Live. VST3 only, plugin code WhSh.
#
# jam/ and show/ each use common/ and never each other.
# See docs/user/jam-plugin.md for building them.
#
#   cmake -S plugin -B plugin/build                   # JUCE fetched, pinned below
#   cmake --build plugin/build --config Release       # both plugins
#   ctest --test-dir plugin/build -C Release --output-on-failure
#
# Options:
#   JAM_PLUGIN=OFF        only the lib/ folders and their tests: no JUCE, any compiler
#   JAM_BUILD_JAM=OFF     leave Wormhole Jam out (and AOO and Opus with it)
#   JAM_BUILD_SHOW=OFF    leave Wormhole Show out
#   JAM_JUCE_DIR=<path>   a JUCE checkout of your own instead of fetching it
#   JAM_AOO_DIR=<path>    an AOO checkout of your own instead of fetching it
#   JAM_OPUS_DIR=<path>   an Opus checkout of your own instead of fetching it
#
# In the Wormhole checkout the tests need Node on PATH: they ask core/ for
# their fixtures (`node tools/features-check.mjs --fixture` and the like), so
# no definition is ever copied into this folder. In Wormhole Jam's published
# copy (github.com/kernel-panic1/WormholeJam: this file, common/, jam/, and
# no show/, core/ or tools/) the same fixtures are files the sync wrote and
# checked in beside this file, in fixtures/, and the tests that drive the
# relay's own code are left out (*The mirror, built* in
# docs/design/plugin-split.md).

cmake_minimum_required(VERSION 3.22)

project(WormholePlugins VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(JAM_PLUGIN "Build the plugins (needs JUCE)" ON)
option(JAM_TESTS "Build the tests" ON)
option(JAM_BUILD_JAM "Build Wormhole Jam (open, AGPLv3)" ON)
option(JAM_BUILD_SHOW "Build Wormhole Show (closed)" ON)
set(JAM_JUCE_DIR "" CACHE PATH "A JUCE checkout to use instead of fetching one")

# The JUCE release the plugin is built and checked with. A new one is a change
# of its own, its licence read again (*JUCE's licence, read for the skeleton*).
set(JAM_JUCE_TAG "9.0.7")

# The band's audio (*The band's audio, peer to peer* in band-audio.md): Opus
# (BSD) and AOO, each pinned. AOO's licence is not confirmed (its file BSD,
# its site GPLv2+): it is linked only into jam/lib/JamAooTransport, behind the
# transport's one shape, so it can be swapped for a stream of our own.
set(JAM_OPUS_TAG "v1.5.2")
set(JAM_AOO_TAG "v2.0-pre4")
set(JAM_AOO_DIR "" CACHE PATH "An AOO checkout to use instead of fetching one")
set(JAM_OPUS_DIR "" CACHE PATH "An Opus checkout to use instead of fetching one")

# Where Wormhole Jam's source is published, shown in its About as AGPLv3 asks
# (*Where the open source lives* in plugin-split.md): the public mirror
# WormholeJam, kept by .github/workflows/jam-mirror.yml (*The mirror, built*).
set(JAM_SOURCE_URL "https://github.com/kernel-panic1/WormholeJam" CACHE STRING "Wormhole Jam's published source")

set(WORMHOLE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")

# The published copy has no show/ (closed, never published) and no core/ or
# tools/ beside it: what is there decides, never a setting to remember.
if(JAM_BUILD_SHOW AND NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/show")
  message(STATUS "No show/ here (Wormhole Jam's published copy): Wormhole Show left out")
  set(JAM_BUILD_SHOW OFF)
endif()
if(EXISTS "${WORMHOLE_ROOT}/tools/features-check.mjs")
  set(JAM_FROM_CORE ON)
else()
  set(JAM_FROM_CORE OFF)
  set(JAM_FIXTURES "${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
endif()

function(jam_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra)
  endif()
endfunction()

# ---- common/lib: plain C++ both plugins and the tests share, no JUCE (MIT) -------

add_library(common_lib STATIC
  common/lib/JamFeatures.cpp common/lib/JamFeatures.h
  common/lib/JamSavedState.cpp common/lib/JamSavedState.h
  common/lib/JamJson.cpp common/lib/JamJson.h
  common/lib/JamInvite.cpp common/lib/JamInvite.h
  common/lib/JamKeyStore.cpp common/lib/JamKeyStore.h
  common/lib/JamNotes.cpp common/lib/JamNotes.h
  common/lib/JamPeers.cpp common/lib/JamPeers.h
  common/lib/JamRelayClient.cpp common/lib/JamRelayClient.h
  common/lib/JamLocalLine.cpp common/lib/JamLocalLine.h
  common/lib/JamLocalServer.cpp common/lib/JamLocalServer.h
  common/lib/JamWebSocket.cpp common/lib/JamWebSocket.h)
# The relay's socket: WinHTTP's on Windows, none elsewhere yet (common/lib/JamWebSocket.h).
if(WIN32)
  target_sources(common_lib PRIVATE common/lib/JamWebSocketWin.cpp)
  # The local line's server on 127.0.0.1 (common/lib/JamLocalServer).
  target_link_libraries(common_lib PUBLIC winhttp ws2_32)
else()
  target_sources(common_lib PRIVATE common/lib/JamWebSocketNone.cpp)
endif()
find_package(Threads REQUIRED)
target_link_libraries(common_lib PUBLIC Threads::Threads)
target_include_directories(common_lib PUBLIC common/lib)
set_target_properties(common_lib PROPERTIES POSITION_INDEPENDENT_CODE ON)
jam_warnings(common_lib)

# ---- show/lib: Show's plain C++ (closed) -------------------------------------------

if(JAM_BUILD_SHOW)
  add_library(show_lib STATIC
    show/lib/ShowState.cpp show/lib/ShowState.h
    show/lib/JamMasterSound.cpp show/lib/JamMasterSound.h)
  target_link_libraries(show_lib PUBLIC common_lib)
  target_include_directories(show_lib PUBLIC show/lib)
  set_target_properties(show_lib PROPERTIES POSITION_INDEPENDENT_CODE ON)
  jam_warnings(show_lib)
endif()

# ---- jam/lib: the band's audio on Opus and AOO, and Jam's state (AGPLv3) -----------

if(JAM_BUILD_JAM)
  include(FetchContent)
  # Opus first, so AOO takes this one (jam/cmake/FindOpus.cmake) rather than its own copy.
  set(OPUS_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
  set(OPUS_BUILD_TESTING OFF CACHE BOOL "" FORCE)
  set(OPUS_INSTALL_PKG_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
  set(OPUS_INSTALL_CMAKE_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
  if(JAM_OPUS_DIR)
    add_subdirectory("${JAM_OPUS_DIR}" opus EXCLUDE_FROM_ALL)
  else()
    FetchContent_Declare(opus
      GIT_REPOSITORY https://github.com/xiph/opus.git
      GIT_TAG ${JAM_OPUS_TAG}
      GIT_SHALLOW ON)
    FetchContent_MakeAvailable(opus)
  endif()
  if(NOT TARGET Opus::opus)
    add_library(Opus::opus ALIAS opus)
  endif()
  set_target_properties(opus PROPERTIES POSITION_INDEPENDENT_CODE ON)

  # AOO as a library alone: no networking of its own (the plugin's link owns the
  # socket), its programs, Pd and SuperCollider parts and installs off.
  list(PREPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/jam/cmake")
  foreach(off AOO_NET AOO_LOCAL_OPUS AOO_BUILD_EXAMPLES AOO_BUILD_PD_EXTERNAL AOO_BUILD_SC_EXTENSION
              AOO_BUILD_SERVER AOO_BUILD_SHARED_LIBRARY AOO_BUILD_TESTS AOO_BUILD_DOCUMENTATION
              AOO_INSTALL_LIBRARY AOO_INSTALL_PKG_CONFIG_MODULE AOO_INSTALL_CMAKE_CONFIG_MODULE AOO_STATIC_RUNTIME)
    set(${off} OFF CACHE BOOL "" FORCE)
  endforeach()
  set(AOO_USE_OPUS ON CACHE BOOL "" FORCE)
  if(JAM_AOO_DIR)
    add_subdirectory("${JAM_AOO_DIR}" aoo EXCLUDE_FROM_ALL)
  else()
    FetchContent_Declare(aoo
      GIT_REPOSITORY https://github.com/Spacechild1/aoo.git
      GIT_TAG ${JAM_AOO_TAG}
      GIT_SHALLOW ON
      # Its submodules (its own Opus, PortAudio) are not wanted.
      GIT_SUBMODULES "")
    FetchContent_MakeAvailable(aoo)
  endif()
  set_target_properties(aoo PROPERTIES POSITION_INDEPENDENT_CODE ON)

  # The ways, the mixer, the listeners' stream and the band: plain C++. Only
  # JamAooTransport.cpp includes AOO's headers.
  add_library(jam_lib STATIC
    jam/lib/JamState.cpp jam/lib/JamState.h
    jam/lib/JamPaths.cpp jam/lib/JamPaths.h
    jam/lib/JamTransport.h
    jam/lib/JamAooTransport.cpp jam/lib/JamAooTransport.h
    jam/lib/JamMixer.cpp jam/lib/JamMixer.h
    jam/lib/JamMixStream.cpp jam/lib/JamMixStream.h
    jam/lib/JamBand.cpp jam/lib/JamBand.h)
  target_link_libraries(jam_lib PUBLIC common_lib PRIVATE Opus::opus Aoo::aoo)
  target_include_directories(jam_lib PUBLIC jam/lib)
  set_target_properties(jam_lib PROPERTIES POSITION_INDEPENDENT_CODE ON)
  jam_warnings(jam_lib)
endif()

if(JAM_TESTS)
  enable_testing()
  if(JAM_FROM_CORE)
    find_program(NODE node REQUIRED)
  endif()

  # A fixture a test reads, held to core/: written fresh by `node tools/<tool>
  # --fixture` (the test named `test`) in the checkout, the checked-in file in
  # the published copy. `var` gets its path, `setup` names the CTest fixture.
  function(jam_fixture var test tool file setup)
    if(JAM_FROM_CORE)
      set(path "${CMAKE_CURRENT_BINARY_DIR}/${file}")
      add_test(NAME ${test}
               COMMAND "${NODE}" tools/${tool} --fixture "${path}"
               WORKING_DIRECTORY "${WORMHOLE_ROOT}")
      set_tests_properties(${test} PROPERTIES FIXTURES_SETUP ${setup})
    else()
      set(path "${JAM_FIXTURES}/${file}")
    endif()
    set(${var} "${path}" PARENT_SCOPE)
  endfunction()

  # common/: the features held to core/audiofeatures.js's frames.
  add_executable(features_test common/tests/features_test.cpp)
  target_link_libraries(features_test PRIVATE common_lib)
  jam_fixture(JAM_FIXTURE features_fixture features-check.mjs features-fixture.json fixture)
  add_test(NAME features COMMAND features_test "${JAM_FIXTURE}")
  set_tests_properties(features PROPERTIES FIXTURES_REQUIRED fixture)

  # Joining the show (*The Jam Plugin joins the show* in docs/design/band-audio.md):
  # the plain parts, the links read as core/ reads them, and the relay client
  # driven against the relay's own code by `node tools/jamrelay-check.mjs`.
  add_executable(relay_test common/tests/relay_test.cpp)
  target_link_libraries(relay_test PRIVATE common_lib)
  add_test(NAME relay_parts COMMAND relay_test)
  # The players' notes as the MIDI out (*Bandmates' notes as the MIDI out*).
  add_executable(notes_test common/tests/notes_test.cpp)
  target_link_libraries(notes_test PRIVATE common_lib)
  add_test(NAME notes COMMAND notes_test)
  jam_fixture(JAM_INVITES invites_fixture jamrelay-check.mjs invites-fixture.json invites)
  add_test(NAME invites COMMAND relay_test --invites "${JAM_INVITES}")
  set_tests_properties(invites PROPERTIES FIXTURES_REQUIRED invites)
  # The local line (*Starting and joining a Jam show* in docs/design/jam-start.md):
  # its words held to core/localline.js, and its server on a real socket.
  add_executable(line_test common/tests/line_test.cpp)
  target_link_libraries(line_test PRIVATE common_lib)
  add_test(NAME line COMMAND line_test)
  jam_fixture(JAM_LINEFIX line_fixture_write localline-check.mjs line-fixture.json linefix)
  add_test(NAME line_words COMMAND line_test --fixture "${JAM_LINEFIX}")
  set_tests_properties(line_words PROPERTIES FIXTURES_REQUIRED linefix)
  add_executable(jam_relay_probe common/tests/relay_probe.cpp)
  target_link_libraries(jam_relay_probe PRIVATE common_lib)
  # Against the relay's own code, which only the checkout has.
  if(JAM_FROM_CORE)
    add_test(NAME relay_client
             COMMAND "${NODE}" tools/jamrelay-check.mjs --probe "$<TARGET_FILE:jam_relay_probe>"
             WORKING_DIRECTORY "${WORMHOLE_ROOT}")
  endif()
  if(WIN32 AND JAM_FROM_CORE)
    # And through the real socket, WinHTTP's, to the relay's code behind a local WebSocket.
    add_test(NAME relay_socket
             COMMAND "${NODE}" tools/jamrelay-check.mjs --probe "$<TARGET_FILE:jam_relay_probe>" --socket
             WORKING_DIRECTORY "${WORMHOLE_ROOT}")
  endif()

  if(JAM_BUILD_SHOW)
    # Show's state, a closed list as Jam's, read apart from Jam's.
    add_executable(show_state_test show/tests/show_state_test.cpp)
    target_link_libraries(show_state_test PRIVATE show_lib)
    add_test(NAME show_state COMMAND show_state_test)
    # Live's sound to the host (*Live's sound to the host, built*): the packets
    # held to core/mastersound.js's bytes, and the hand-over from the audio thread.
    add_executable(master_test show/tests/master_test.cpp)
    target_link_libraries(master_test PRIVATE show_lib)
    jam_fixture(JAM_MASTERFIX master_fixture mastersound-check.mjs master-fixture.json masterfix)
    add_test(NAME master COMMAND master_test "${JAM_MASTERFIX}")
    set_tests_properties(master PROPERTIES FIXTURES_REQUIRED masterfix)
  endif()

  if(JAM_BUILD_JAM)
    add_executable(state_test jam/tests/state_test.cpp)
    target_link_libraries(state_test PRIVATE jam_lib)
    add_test(NAME state COMMAND state_test)
    # The band's audio (*The band's audio, peer to peer*): the ways, the mixer,
    # the stream's chunks held to core/mixdown.js, then three players over UDP
    # on this machine, their chunks read back by core/'s own `readChunk`.
    add_executable(band_test jam/tests/band_test.cpp)
    target_link_libraries(band_test PRIVATE jam_lib Opus::opus)
    jam_fixture(JAM_MIXFIX mix_fixture jamband-check.mjs mix-fixture.json mixfix)
    add_test(NAME band_parts COMMAND band_test --fixture "${JAM_MIXFIX}")
    set_tests_properties(band_parts PROPERTIES FIXTURES_REQUIRED mixfix)
    add_executable(band_udp_test jam/tests/band_udp_test.cpp)
    target_link_libraries(band_udp_test PRIVATE jam_lib Opus::opus)
    if(WIN32)
      target_link_libraries(band_udp_test PRIVATE ws2_32 winmm)
    endif()
    set(JAM_CHUNKS "${CMAKE_CURRENT_BINARY_DIR}/band-chunks.txt")
    add_test(NAME band_udp COMMAND band_udp_test --chunks "${JAM_CHUNKS}")
    set_tests_properties(band_udp PROPERTIES FIXTURES_SETUP chunks TIMEOUT 60)
    # The chunks read back by core/mixdown.js, which only the checkout has.
    if(JAM_FROM_CORE)
      add_test(NAME band_chunks
               COMMAND "${NODE}" tools/jamband-check.mjs --chunks "${JAM_CHUNKS}"
               WORKING_DIRECTORY "${WORMHOLE_ROOT}")
      set_tests_properties(band_chunks PROPERTIES FIXTURES_REQUIRED chunks)
    endif()
  endif()
endif()

if(NOT JAM_PLUGIN)
  return()
endif()

# ---- JUCE ------------------------------------------------------------------------

include(FetchContent)

if(JAM_JUCE_DIR)
  add_subdirectory("${JAM_JUCE_DIR}" juce EXCLUDE_FROM_ALL)
else()
  FetchContent_Declare(juce
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG ${JAM_JUCE_TAG}
    GIT_SHALLOW ON)
  FetchContent_MakeAvailable(juce)
endif()

# common/juce: the link to the relay, the features' tap and meter, the join
# panel. JUCE builds its modules into each target that uses them, so these
# sources are compiled into each plugin too, never a library of their own.
set(COMMON_JUCE_SOURCES
  common/juce/JamRelayLink.cpp common/juce/JamRelayLink.h
  common/juce/JamFeatureTap.cpp common/juce/JamFeatureTap.h
  common/juce/JamLinkPanel.cpp common/juce/JamLinkPanel.h
  common/juce/JamAbout.cpp common/juce/JamAbout.h)

set(JAM_JUCE_DEFINITIONS
  JUCE_WEB_BROWSER=0
  JUCE_USE_CURL=0
  JUCE_VST3_CAN_REPLACE_VST2=0)

# A plugin's processor driven as a host drives it, with no host: its own console
# build of the plugin's sources.
function(jam_processor_test name product lib)
  juce_add_console_app(${name} PRODUCT_NAME "${product} processor test")
  target_sources(${name} PRIVATE ${ARGN} ${COMMON_JUCE_SOURCES})
  target_include_directories(${name} PRIVATE common/juce)
  target_compile_definitions(${name} PRIVATE "JucePlugin_Name=\"${product}\"" JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  target_link_libraries(${name} PRIVATE ${lib} juce::juce_audio_utils juce::juce_recommended_config_flags)
  add_test(NAME ${name} COMMAND ${name})
endfunction()

# ---- Wormhole Jam (AGPLv3) --------------------------------------------------------

if(JAM_BUILD_JAM)
  juce_add_plugin(WormholeJam
    PRODUCT_NAME "Wormhole Jam"
    COMPANY_NAME "Kernel Panic!"
    BUNDLE_ID "net.kernelpanic.wormhole.jam"
    PLUGIN_MANUFACTURER_CODE Krnp
    PLUGIN_CODE WhJm
    FORMATS VST3 Standalone
    IS_SYNTH FALSE
    # A player's notes come in, for the band to send later (*What each plugin
    # does* in plugin-split.md); none go out - the players' notes into Live are
    # Wormhole Show's. A DAW reads a plugin's buses once, so these are for good.
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    # Not copied into Common Files\VST3: that folder needs an administrator.
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES Fx Network)
  target_sources(WormholeJam PRIVATE
    jam/source/JamLink.cpp jam/source/JamLink.h
    jam/source/JamProcessor.cpp jam/source/JamProcessor.h
    jam/source/JamEditor.cpp jam/source/JamEditor.h
    ${COMMON_JUCE_SOURCES})
  target_include_directories(WormholeJam PRIVATE common/juce)
  # ASIO for the standalone's sound card: JUCE's bundled headers of Steinberg's
  # ASIO SDK, under its GPLv3, which Jam's AGPLv3 takes (*Jam's standalone with
  # ASIO* in plugin-split.md). A VST3 never opens a device, so only the
  # standalone lists it. Show stays without it: it lives in Live.
  target_compile_definitions(WormholeJam PUBLIC ${JAM_JUCE_DEFINITIONS} JUCE_ASIO=1
    "JAM_SOURCE_URL=\"${JAM_SOURCE_URL}\"")
  target_link_libraries(WormholeJam
    PRIVATE
      jam_lib
      juce::juce_audio_utils
    PUBLIC
      juce::juce_recommended_config_flags
      juce::juce_recommended_lto_flags
      juce::juce_recommended_warning_flags)
  if(JAM_TESTS)
    jam_processor_test(processor_test "Wormhole Jam" jam_lib
      jam/tests/processor_test.cpp
      jam/source/JamLink.cpp jam/source/JamProcessor.cpp jam/source/JamEditor.cpp)
    target_include_directories(processor_test PRIVATE jam/source)
    target_compile_definitions(processor_test PRIVATE "JAM_SOURCE_URL=\"${JAM_SOURCE_URL}\"")
  endif()
endif()

# ---- Wormhole Show (closed) -------------------------------------------------------

if(JAM_BUILD_SHOW)
  juce_add_plugin(WormholeShow
    PRODUCT_NAME "Wormhole Show"
    COMPANY_NAME "Kernel Panic!"
    BUNDLE_ID "net.kernelpanic.wormhole.show"
    PLUGIN_MANUFACTURER_CODE Krnp
    PLUGIN_CODE WhSh
    FORMATS VST3
    IS_SYNTH FALSE
    # The players' notes go out into Live (*MIDI From*); nothing comes in.
    # Fixed for good, as Jam's.
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT TRUE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES Fx Analyzer Network)
  target_sources(WormholeShow PRIVATE
    show/source/ShowLink.h
    show/source/JamHostSound.cpp show/source/JamHostSound.h
    show/source/ShowProcessor.cpp show/source/ShowProcessor.h
    show/source/ShowEditor.cpp show/source/ShowEditor.h
    ${COMMON_JUCE_SOURCES})
  target_include_directories(WormholeShow PRIVATE common/juce)
  target_compile_definitions(WormholeShow PUBLIC ${JAM_JUCE_DEFINITIONS})
  target_link_libraries(WormholeShow
    PRIVATE
      show_lib
      juce::juce_audio_utils
    PUBLIC
      juce::juce_recommended_config_flags
      juce::juce_recommended_lto_flags
      juce::juce_recommended_warning_flags)
  if(JAM_TESTS)
    jam_processor_test(show_processor_test "Wormhole Show" show_lib
      show/tests/show_processor_test.cpp
      show/source/JamHostSound.cpp show/source/ShowProcessor.cpp show/source/ShowEditor.cpp)
    target_include_directories(show_processor_test PRIVATE show/source)
  endif()
endif()
