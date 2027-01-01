# SPDX-License-Identifier: GPL-3.0-only
# Manette Directe : l'appli Mac, et, sur n'importe quel système, son noyau avec
# ses essais automatiques.
cmake_minimum_required(VERSION 3.25)
set(MANETTE_VERSION "2.0.0" CACHE STRING "Numéro de version, donné par la compilation automatique")
project(ManetteDirecte VERSION ${MANETTE_VERSION} LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_OBJCXX_STANDARD 20)
set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
set(CMAKE_OBJCXX_EXTENSIONS OFF)
# Les chemins de l'ordinateur qui compile ne partent pas avec l'appli.
add_compile_options("-ffile-prefix-map=${CMAKE_SOURCE_DIR}=." "-ffile-prefix-map=${CMAKE_BINARY_DIR}=build")

include(CTest)
include(FetchContent)
find_package(Threads REQUIRED)
find_package(CURL REQUIRED)

function(manette_add_jansson)
    set(CMAKE_POLICY_VERSION_MINIMUM 3.13)
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
    set(JANSSON_BUILD_DOCS OFF)
    set(JANSSON_BUILD_SHARED_LIBS OFF)
    set(JANSSON_EXAMPLES OFF)
    set(JANSSON_WITHOUT_TESTS ON)
    set(JANSSON_INSTALL OFF)
    FetchContent_Declare(jansson
        URL "${CMAKE_CURRENT_SOURCE_DIR}/third_party/jansson/jansson-2.14.tar.gz"
        URL_HASH SHA256=c739578bf6b764aa0752db9a2fdadcfe921c78f1228c7ec0bb47fa804c55d17b
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(jansson)
    target_include_directories(jansson INTERFACE "$<BUILD_INTERFACE:${jansson_BINARY_DIR}/include>")
endfunction()
manette_add_jansson()

include(cmake/MbedTLS.cmake)
include(cmake/StreamingDependencies.cmake)

# Le noyau : compte, bibliothèque, réglages, manette et mises à jour.
add_library(manette_core STATIC
    app/src/core/app_paths.cpp
    app/src/core/playback_preferences.cpp
    app/src/core/decoder_history.cpp
    app/src/core/update_check.cpp
    app/src/core/self_update.cpp
    app/src/core/http_client.cpp
    app/src/core/i18n.cpp
    app/src/core/runtime_journal.cpp
    app/src/input/luna_client_messages.cpp
    app/src/input/luna_input_encoder.cpp
    app/src/input/touch_gamepad.cpp
    app/src/input/keyboard_relay.cpp
    app/src/input/keyboard_gamepad.cpp
    app/src/input/controller_labels.cpp
    app/src/luna/amazon_auth.cpp
    app/src/luna/cookie_jar.cpp
    app/src/luna/luna_client.cpp
    app/src/luna/luna_sdp.cpp
    app/src/luna/recent_games.cpp
    app/src/ui/device_qr.cpp
    app/src/ui/artwork_memory.cpp
    app/src/ui/image_cache.cpp
    app/src/ui/library_scene.cpp
    app/src/ui/library_sections.cpp
    app/src/ui/virtual_keyboard.cpp
    app/src/ui/game_keyboard.cpp
    third_party/qrcodegen/qrcodegen.c
    app/src/webrtc/shared.cpp)
add_library(Manette::Core ALIAS manette_core)
target_include_directories(manette_core PUBLIC app/src PRIVATE third_party/qrcodegen)
target_compile_features(manette_core PUBLIC cxx_std_20)
target_compile_definitions(manette_core PRIVATE MANETTE_VERSION="${PROJECT_VERSION}")
target_link_libraries(manette_core PRIVATE Threads::Threads jansson mbedcrypto CURL::libcurl)

# La liaison avec le jeu : image, son et manette.
add_library(manette_stream STATIC app/src/webrtc/luna_stream_session.cpp)
add_library(Manette::Stream ALIAS manette_stream)
target_link_libraries(manette_stream PUBLIC Manette::Core PRIVATE manette_peer Threads::Threads opus)

if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    enable_language(OBJCXX)
    include(cmake/AppliMac.cmake)
endif()

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
