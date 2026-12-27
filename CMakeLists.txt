# Manwel Sampler: a stand-alone app (Windows and Android; it also builds on
# Linux and macOS) that records the player's own keyboard into a SoundFont,
# for Manwel Organ or any program that plays SoundFonts.
cmake_minimum_required(VERSION 3.22)
project(ManwelSampler VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(MS_JUCE_TAG "9.0.7" CACHE STRING "JUCE git tag")
set(MS_JUCE_SOURCE_DIR "" CACHE PATH "A local JUCE checkout (empty: fetch it)")

if(DEFINED JUCE_DIR OR ANDROID)
  # Android: Gradle prepares JUCE for the host and hands it over here.
  find_package(JUCE CONFIG REQUIRED)
elseif(MS_JUCE_SOURCE_DIR)
  add_subdirectory(${MS_JUCE_SOURCE_DIR} ${CMAKE_BINARY_DIR}/_juce)
else()
  include(FetchContent)
  FetchContent_Declare(juce GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
                       GIT_TAG ${MS_JUCE_TAG} GIT_SHALLOW TRUE)
  FetchContent_MakeAvailable(juce)
endif()

juce_add_gui_app(ManwelSampler
  VERSION "${PROJECT_VERSION}"
  PRODUCT_NAME "Manwel Sampler"
  COMPANY_NAME "Manwel Organs"
  BUNDLE_ID "org.manwel.sampler"
  ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/packaging/icon.png"
  MICROPHONE_PERMISSION_ENABLED TRUE
  MICROPHONE_PERMISSION_TEXT "Manwel Sampler records your keyboard's sound."
  BLUETOOTH_PERMISSION_ENABLED TRUE
  BLUETOOTH_PERMISSION_TEXT "Manwel Sampler can reach Bluetooth MIDI keyboards."
)
target_sources(ManwelSampler PRIVATE Source/Main.cpp Source/Engine.cpp Source/Cleanup.cpp)
if(ANDROID)
  set_target_properties(ManwelSampler PROPERTIES OUTPUT_NAME juce_jni)
endif()
target_compile_definitions(ManwelSampler PRIVATE
  MS_VERSION="${PROJECT_VERSION}"
  JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
  JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:ManwelSampler,JUCE_PRODUCT_NAME>"
  JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:ManwelSampler,JUCE_VERSION>"
  JUCE_DISPLAY_SPLASH_SCREEN=0)
# ASIO on Windows: the audio interface's own driver (Focusrite USB ASIO, for
# example), steadier for recording than Windows Audio. The ASIO SDK JUCE
# carries is offered under the GPL version 3 since October 2025; Manwel Sampler
# is GPL-3.0-or-later and takes that arm. Nothing extra is downloaded.
if(WIN32)
  target_compile_definitions(ManwelSampler PRIVATE JUCE_ASIO=1)
endif()
target_link_libraries(ManwelSampler PRIVATE
  juce::juce_gui_basics juce::juce_audio_utils juce::juce_audio_devices juce::juce_audio_formats juce::juce_dsp
  juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

# Manwel Cleaner: a program of its own that cleans sounds already recorded.
if(NOT ANDROID AND NOT IOS)
  juce_add_gui_app(ManwelCleaner
    VERSION "${PROJECT_VERSION}"
    PRODUCT_NAME "Manwel Cleaner"
    COMPANY_NAME "Manwel Organs"
    BUNDLE_ID "org.manwel.cleaner"
    ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/packaging/icon.png")
  target_sources(ManwelCleaner PRIVATE Source/CleanerMain.cpp Source/Engine.cpp Source/Cleanup.cpp)
  target_compile_definitions(ManwelCleaner PRIVATE
    MS_VERSION="${PROJECT_VERSION}" JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_APPLICATION_NAME_STRING="Manwel Cleaner" JUCE_APPLICATION_VERSION_STRING="${PROJECT_VERSION}")
  target_link_libraries(ManwelCleaner PRIVATE
    juce::juce_gui_basics juce::juce_audio_utils juce::juce_audio_devices juce::juce_audio_formats juce::juce_dsp
    juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
endif()

# The window-less test: a whole session against a pretend keyboard.
if(NOT ANDROID AND NOT IOS)
  juce_add_console_app(ManwelSamplerTest PRODUCT_NAME "manwel-sampler-test")
  target_sources(ManwelSamplerTest PRIVATE Source/TestMain.cpp Source/Engine.cpp Source/Cleanup.cpp)
  target_compile_definitions(ManwelSamplerTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  target_link_libraries(ManwelSamplerTest PRIVATE
    juce::juce_gui_basics juce::juce_audio_devices juce::juce_audio_formats juce::juce_dsp juce::juce_recommended_config_flags)
endif()

# Windows: a setup program, and a portable zip.
set(CPACK_PACKAGE_NAME "Manwel Sampler")
set(CPACK_PACKAGE_VENDOR "Manwel Organs")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "Manwel Sampler")
set(CPACK_PACKAGE_FILE_NAME "manwel-sampler-windows-setup")
set(CPACK_NSIS_DISPLAY_NAME "Manwel Sampler")
set(CPACK_NSIS_CREATE_ICONS_EXTRA "CreateShortCut '$SMPROGRAMS\\\\$STARTMENU_FOLDER\\\\Manwel Sampler.lnk' '$INSTDIR\\\\Manwel Sampler.exe'\nCreateShortCut '$SMPROGRAMS\\\\$STARTMENU_FOLDER\\\\Manwel Cleaner.lnk' '$INSTDIR\\\\Manwel Cleaner.exe'")
set(CPACK_NSIS_DELETE_ICONS_EXTRA "Delete '$SMPROGRAMS\\\\$START_MENU\\\\Manwel Sampler.lnk'\nDelete '$SMPROGRAMS\\\\$START_MENU\\\\Manwel Cleaner.lnk'")
set(CPACK_NSIS_EXTRA_INSTALL_COMMANDS "CreateShortCut '$DESKTOP\\\\Manwel Sampler.lnk' '$INSTDIR\\\\Manwel Sampler.exe'\nCreateShortCut '$DESKTOP\\\\Manwel Cleaner.lnk' '$INSTDIR\\\\Manwel Cleaner.exe'")
set(CPACK_NSIS_EXTRA_UNINSTALL_COMMANDS "Delete '$DESKTOP\\\\Manwel Sampler.lnk'\nDelete '$DESKTOP\\\\Manwel Cleaner.lnk'")
if(WIN32)
  install(PROGRAMS "$<TARGET_FILE:ManwelSampler>" "$<TARGET_FILE:ManwelCleaner>" DESTINATION .)
endif()
include(CPack)
