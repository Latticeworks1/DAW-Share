cmake_minimum_required(VERSION 3.22)
project(DawShare VERSION 0.5.7 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON) # the static dependencies are linked into shared plugin modules
set(JUCE_SOURCE_DIR "" CACHE PATH "Existing JUCE 8.0.15 checkout (optional)")
set(LIBDATACHANNEL_SOURCE_DIR "" CACHE PATH "Existing libdatachannel checkout with submodules (optional)")
set(OPUS_SOURCE_DIR "" CACHE PATH "Existing Opus 1.6.1 checkout (optional)")
if(JUCE_SOURCE_DIR)
    add_subdirectory("${JUCE_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/juce")
else()
    include(FetchContent)
    FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.15 GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)
    set(JUCE_SOURCE_DIR "${juce_SOURCE_DIR}")
endif()

# libdatachannel provides WebRTC data channels, ICE (STUN) and DTLS; OpenSSL is linked statically.
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(NO_MEDIA ON CACHE BOOL "" FORCE)
set(NO_WEBSOCKET ON CACHE BOOL "" FORCE)
set(NO_EXAMPLES ON CACHE BOOL "" FORCE)
set(NO_TESTS ON CACHE BOOL "" FORCE)
set(OPENSSL_USE_STATIC_LIBS ON)
if(APPLE AND NOT OPENSSL_ROOT_DIR AND EXISTS /opt/homebrew/opt/openssl@3)
    set(OPENSSL_ROOT_DIR /opt/homebrew/opt/openssl@3)
endif()
find_package(OpenSSL REQUIRED)
if(LIBDATACHANNEL_SOURCE_DIR)
    add_subdirectory("${LIBDATACHANNEL_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/libdatachannel")
else()
    include(FetchContent)
    FetchContent_Declare(libdatachannel GIT_REPOSITORY https://github.com/paullouisageneau/libdatachannel.git
        GIT_TAG bdc5ff28e9d3b863144c94a677ecf5bf043aaf15 GIT_SHALLOW FALSE GIT_SUBMODULES_RECURSE TRUE)
    FetchContent_MakeAvailable(libdatachannel)
endif()

# libjuice declares failure 39.5 s after it has the remote description. The joining side reaches that point before the
# host has pasted its reply code, so the timer is raised to ten minutes.
if(LIBDATACHANNEL_SOURCE_DIR)
    set(juice_agent_header "${LIBDATACHANNEL_SOURCE_DIR}/deps/libjuice/src/agent.h")
else()
    set(juice_agent_header "${libdatachannel_SOURCE_DIR}/deps/libjuice/src/agent.h")
endif()
file(READ "${juice_agent_header}" juice_agent)
string(REPLACE "#define ICE_PAC_TIMEOUT 39500 " "#define ICE_PAC_TIMEOUT 600000 " juice_patched "${juice_agent}")
if(NOT juice_patched MATCHES "ICE_PAC_TIMEOUT 600000")
    message(FATAL_ERROR "libjuice connectivity timer was not found; check ${juice_agent_header}")
endif()
if(NOT juice_patched STREQUAL juice_agent)
    file(WRITE "${juice_agent_header}" "${juice_patched}")
endif()

# Opus carries the lower-quality preview that is heard while a take is being recorded. SIMD is left off so that one
# configuration builds every architecture, including the Intel build made on Apple silicon.
set(OPUS_DISABLE_INTRINSICS ON CACHE BOOL "" FORCE)
set(OPUS_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(OPUS_INSTALL_PKG_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
set(OPUS_INSTALL_CMAKE_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
if(MSVC AND CMAKE_MSVC_RUNTIME_LIBRARY STREQUAL "MultiThreaded")
    set(OPUS_STATIC_RUNTIME ON CACHE BOOL "" FORCE)
endif()
set(BUILD_TESTING OFF) # Opus would otherwise register its own tests here
if(OPUS_SOURCE_DIR)
    add_subdirectory("${OPUS_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/opus" EXCLUDE_FROM_ALL)
else()
    include(FetchContent)
    FetchContent_Declare(opus GIT_REPOSITORY https://github.com/xiph/opus.git GIT_TAG v1.6.1 GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(opus)
endif()
unset(BUILD_TESTING)

set(DAW_SHARE_SERVER "https://daw-share-codes-92848558.us-central1.run.app" CACHE STRING
    "URL of the short-code server (server/); empty keeps the long pasted codes")
# Shown in the window beside the version, so that two builds of the same version can be told apart.
execute_process(COMMAND git describe --always --dirty=-modified --exclude=* WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    OUTPUT_VARIABLE DAW_SHARE_BUILD OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
add_compile_definitions(DAW_SHARE_SERVER="${DAW_SHARE_SERVER}" DAW_SHARE_VERSION="${PROJECT_VERSION}" DAW_SHARE_BUILD="${DAW_SHARE_BUILD}")

set(FORMATS VST3 Standalone)
if(APPLE)
    list(APPEND FORMATS AU)
endif()
juce_add_plugin(DawShare
    COMPANY_NAME "Local Audio" BUNDLE_ID "audio.local.daw-share"
    PLUGIN_MANUFACTURER_CODE Loca PLUGIN_CODE Dshr
    PRODUCT_NAME "DAW Share" FORMATS ${FORMATS}
    IS_SYNTH FALSE NEEDS_MIDI_INPUT FALSE NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    COPY_PLUGIN_AFTER_BUILD FALSE NEEDS_WEBVIEW2 TRUE)
target_sources(DawShare PRIVATE src/PluginProcessor.cpp src/PluginEditor.cpp src/ChatPanel.cpp src/Glass.cpp src/Backdrop.cpp src/LinkAudio.cpp src/Transfer.cpp)
target_include_directories(DawShare PRIVATE src)
target_compile_definitions(DawShare PUBLIC JUCE_WEB_BROWSER=1 JUCE_USE_WIN_WEBVIEW2_WITH_STATIC_LINKING=1 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(DawShare PRIVATE LibDataChannel::LibDataChannelStatic OpenSSL::Crypto Opus::opus juce::juce_audio_utils
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

target_sources(DawShare_Standalone PRIVATE src/StandaloneApp.cpp)
target_compile_definitions(DawShare_Standalone PRIVATE JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP=1)

include(CTest)
if(BUILD_TESTING)
    add_executable(TransferTest tests/transfer_test.cpp src/Transfer.cpp)
    target_include_directories(TransferTest PRIVATE src)
    target_link_libraries(TransferTest PRIVATE LibDataChannel::LibDataChannelStatic OpenSSL::Crypto)
    add_test(NAME transfer COMMAND TransferTest 64)

    juce_add_console_app(TimelineTest PRODUCT_NAME "Timeline Test")
    target_sources(TimelineTest PRIVATE tests/timeline_test.cpp)
    target_include_directories(TimelineTest PRIVATE src)
    target_compile_definitions(TimelineTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(TimelineTest PRIVATE Opus::opus juce::juce_audio_utils juce::juce_recommended_config_flags)
    add_test(NAME timeline COMMAND TimelineTest)

    juce_add_console_app(LinkAudioTest PRODUCT_NAME "Link Audio Test")
    target_sources(LinkAudioTest PRIVATE tests/link_audio_test.cpp src/LinkAudio.cpp)
    target_include_directories(LinkAudioTest PRIVATE src)
    target_compile_definitions(LinkAudioTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 DAW_SHARE_SERVER="")
    target_link_libraries(LinkAudioTest PRIVATE Opus::opus OpenSSL::Crypto juce::juce_audio_utils juce::juce_recommended_config_flags)
    add_test(NAME link_audio COMMAND LinkAudioTest)

    juce_add_console_app(ProcessorTest PRODUCT_NAME "Processor Test" NEEDS_WEBVIEW2 TRUE)
    target_sources(ProcessorTest PRIVATE tests/processor_test.cpp src/PluginProcessor.cpp src/PluginEditor.cpp src/ChatPanel.cpp src/Glass.cpp src/Backdrop.cpp src/LinkAudio.cpp src/Transfer.cpp)
    target_include_directories(ProcessorTest PRIVATE src)
    target_compile_definitions(ProcessorTest PRIVATE JUCE_WEB_BROWSER=1 JUCE_USE_WIN_WEBVIEW2_WITH_STATIC_LINKING=1 JUCE_USE_CURL=0 JUCE_STANDALONE_APPLICATION=1 JUCE_MODAL_LOOPS_PERMITTED=1)
    target_link_libraries(ProcessorTest PRIVATE LibDataChannel::LibDataChannelStatic OpenSSL::Crypto Opus::opus
        juce::juce_audio_utils juce::juce_cryptography juce::juce_recommended_config_flags)
    add_test(NAME processor COMMAND ProcessorTest)

    # The code server on this computer, then two processors that find each other by username through it.
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME usernames COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/server/test_friends.py" $<TARGET_FILE:ProcessorTest>)
    endif()
endif()
