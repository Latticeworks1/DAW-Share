cmake_minimum_required(VERSION 3.22)
project(PuterDawShare VERSION 0.1.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(JUCE_SOURCE_DIR "" CACHE PATH "Existing JUCE 8.0.15 checkout (optional)")
if(JUCE_SOURCE_DIR)
    add_subdirectory("${JUCE_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/juce")
else()
    include(FetchContent)
    FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.15 GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)
    set(JUCE_SOURCE_DIR "${juce_SOURCE_DIR}")
endif()
set(FORMATS VST3 Standalone)
if(APPLE)
    list(APPEND FORMATS AU)
endif()
juce_add_plugin(PuterDawShare
    COMPANY_NAME "Local Audio" BUNDLE_ID "audio.local.puter-daw-share"
    PLUGIN_MANUFACTURER_CODE Loca PLUGIN_CODE Ptds
    PRODUCT_NAME "Puter DAW Share" FORMATS ${FORMATS}
    IS_SYNTH FALSE NEEDS_MIDI_INPUT FALSE NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    COPY_PLUGIN_AFTER_BUILD FALSE NEEDS_WEB_BROWSER TRUE NEEDS_WEBVIEW2 TRUE
    VST3_CATEGORIES Fx Tools)
juce_add_binary_data(ShareWebAssets NAMESPACE ShareAssets SOURCES
    assets/web/index.html assets/web/app.js assets/web/style.css assets/web/puter-service.js
    "${JUCE_SOURCE_DIR}/modules/juce_gui_extra/native/javascript/index.js"
    "${JUCE_SOURCE_DIR}/modules/juce_gui_extra/native/javascript/check_native_interop.js")
target_sources(PuterDawShare PRIVATE src/PluginProcessor.cpp src/PluginEditor.cpp src/LoopbackAuth.cpp)
target_compile_definitions(PuterDawShare PUBLIC JUCE_WEB_BROWSER=1 JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0 JUCE_USE_WIN_WEBVIEW2_WITH_STATIC_LINKING=1)
target_link_libraries(PuterDawShare PRIVATE ShareWebAssets juce::juce_audio_utils
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

include(CTest)
if(BUILD_TESTING)
    juce_add_console_app(AuthNavigationTests PRODUCT_NAME "Auth Navigation Tests")
    target_sources(AuthNavigationTests PRIVATE tests/auth_navigation_test.cpp src/LoopbackAuth.cpp)
    target_compile_definitions(AuthNavigationTests PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0)
    target_link_libraries(AuthNavigationTests PRIVATE juce::juce_core
        juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
    add_test(NAME auth_navigation COMMAND AuthNavigationTests)
endif()
