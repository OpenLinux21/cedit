cmake_minimum_required(VERSION 3.20)
project(cedit LANGUAGES CXX)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
find_package(FLTK 1.4 CONFIG REQUIRED)
find_package(Threads REQUIRED)

add_executable(cedit
    src/main.cpp
    src/app.cpp
    src/diagnostics.cpp
    src/documents.cpp
    src/editor_view.cpp
    src/file_io.cpp
    src/find.cpp
    src/highlight.cpp
    src/workspace.cpp
)
set_target_properties(cedit PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS NO)
target_link_libraries(cedit PRIVATE fltk::fltk Threads::Threads)
if(WIN32)
    target_link_libraries(cedit PRIVATE shell32)
endif()

include(GNUInstallDirs)
install(TARGETS cedit RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
