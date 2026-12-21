if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "The integrated terminal requires Linux.")
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(VTERM REQUIRED IMPORTED_TARGET vterm>=0.3)
find_library(CEDIT_UTIL util)

add_library(cedit_terminal STATIC)
target_include_directories(cedit_terminal PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_sources(cedit_terminal PRIVATE pty_process.cpp terminal_session.cpp
    terminal_input.cpp terminal_widget.cpp terminal_panel.cpp)
target_link_libraries(cedit_terminal PUBLIC cedit_support PkgConfig::VTERM)
if(CEDIT_UTIL)
    target_link_libraries(cedit_terminal PRIVATE ${CEDIT_UTIL})
endif()
target_sources(cedit PRIVATE terminal_preferences.cpp terminal_app.cpp)
target_link_libraries(cedit PRIVATE cedit_terminal)
