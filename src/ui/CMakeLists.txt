target_sources(cedit PRIVATE appearance.cpp breadcrumb.cpp debug_view.cpp diagnostics.cpp editor_view.cpp editor_folding.cpp find.cpp toolbar.cpp
    font_dialog.hpp keyboard.cpp preferences.cpp project_view.cpp widgets.hpp workspace.cpp workspace_actions.cpp
    workspace_search_view.cpp navigation.cpp)
target_sources(cedit_support PRIVATE document_tabs.cpp fonts.cpp fonts.hpp palette.cpp palette.hpp picker.cpp picker.hpp)
target_include_directories(cedit_support PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

# Keep this order in sync with Icon. Binary input is local, including on clean builds.
set(silk_icons folder page_white_c page_white_cplusplus page_white_h page_white
    page_white_add disk find cog control_play_blue control_stop_blue bug error
    application_xp_terminal cross bricks brick control_pause_blue control_fastforward_blue control_end_blue
    page_white_find)
set(icon_definitions "")
set(icon_entries "")
foreach(name IN LISTS silk_icons)
    set(png "${CMAKE_CURRENT_SOURCE_DIR}/icons/${name}.png")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${png}")
    file(READ "${png}" bytes HEX)
    string(REGEX REPLACE "(..)" "0x\\1," bytes "${bytes}")
    string(APPEND icon_definitions "constexpr unsigned char ${name}[] = {${bytes}};\n")
    string(APPEND icon_entries "    {${name}, sizeof(${name})},\n")
endforeach()
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/embedded_icons.inc"
    CONTENT "@icon_definitions@\nconstexpr Png images[] = {\n@icon_entries@};\n" @ONLY)
target_sources(cedit_support PRIVATE icons.cpp)
target_include_directories(cedit_support PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(cedit_support PRIVATE fltk::images)
