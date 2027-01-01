# SPDX-License-Identifier: GPL-3.0-only
# L'appli « Manette Directe.app ».
add_library(manette_apple STATIC
    app/apple/playback_support.mm
    app/apple/hid_gamepads.mm
    app/apple/controller_rumble.mm
    app/apple/video_decoder.mm
    app/apple/metal_video_renderer.mm
    app/apple/picture_presenter.mm
    app/apple/timed_hand_over.mm
    app/apple/measures_note.mm
    app/apple/router_timer.cpp
    app/apple/game_keyboard_view.mm
    app/apple/audio_output.cpp
    app/apple/macos_window.mm
    app/apple/macos_keyboard_mouse.mm
    app/apple/macos_player.mm)
target_compile_options(manette_apple PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc> -Wall -Wextra -Wno-unused-parameter)
target_include_directories(manette_apple PUBLIC app/apple app)
target_link_libraries(manette_apple PUBLIC manette_stream opus)
# Carbon donne les touches W, A, S et D de la disposition du clavier.
foreach(framework IN ITEMS AppKit AudioToolbox Carbon CoreHaptics CoreMedia CoreText CoreVideo CoreWLAN Foundation GameController
        ImageIO IOKit Metal Network QuartzCore VideoToolbox)
    find_library(MANETTE_${framework} ${framework} REQUIRED)
    target_link_libraries(manette_apple PUBLIC "${MANETTE_${framework}}")
endforeach()

add_executable(manette_appli MACOSX_BUNDLE
    app/apple/macos_scene.mm
    app/apple/applications_folder.mm
    ressources/ManetteDirecte.icns
    ressources/Logo.png)
set_source_files_properties(ressources/ManetteDirecte.icns ressources/Logo.png PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
set_target_properties(manette_appli PROPERTIES
    OUTPUT_NAME "Manette Directe"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/ressources/Info.plist.in"
    MACOSX_BUNDLE_EXECUTABLE_NAME "Manette Directe"
    MACOSX_BUNDLE_GUI_IDENTIFIER app.manettedirecte.mac
    MACOSX_BUNDLE_ICON_FILE ManetteDirecte.icns
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}")
target_compile_options(manette_appli PRIVATE -fobjc-arc -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(manette_appli PRIVATE manette_apple CURL::libcurl)
# Les licences voyagent avec l'appli.
add_custom_command(TARGET manette_appli POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:manette_appli>/Resources/Licences"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE" "${CMAKE_CURRENT_SOURCE_DIR}/NOTICE"
        "${CMAKE_CURRENT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md"
        "$<TARGET_BUNDLE_CONTENT_DIR:manette_appli>/Resources/Licences"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/licenses"
        "$<TARGET_BUNDLE_CONTENT_DIR:manette_appli>/Resources/Licences/licenses")
