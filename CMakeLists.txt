cmake_minimum_required(VERSION 3.20)
project(cedit LANGUAGES C CXX)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
add_compile_options($<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
find_package(FLTK 1.4 CONFIG REQUIRED)
find_package(Threads REQUIRED)
find_package(nlohmann_json 3.9 CONFIG REQUIRED)
find_package(Clang CONFIG REQUIRED)
find_package(libuv CONFIG QUIET)
if(TARGET libuv::uv)
    set(CEDIT_UV libuv::uv)
elseif(TARGET uv)
    set(CEDIT_UV uv)
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(UV REQUIRED IMPORTED_TARGET libuv)
    set(CEDIT_UV PkgConfig::UV)
endif()

add_library(cedit_support STATIC
    src/child_process.cpp
    src/clang_highlight.cpp
    src/clangd_session.cpp
    src/commands.cpp
    src/file_io.cpp
    src/fonts.cpp
    src/highlight.cpp
    src/i18n.cpp
    src/language.cpp
    src/palette.cpp
    src/settings.cpp
)
target_include_directories(cedit_support PUBLIC src)
target_include_directories(cedit_support SYSTEM PRIVATE ${CLANG_INCLUDE_DIRS})
target_link_libraries(cedit_support PUBLIC fltk::fltk PRIVATE Threads::Threads libclang
    nlohmann_json::nlohmann_json ${CEDIT_UV})

add_executable(cedit
    src/main.cpp
    src/app.cpp
    src/appearance.cpp
    src/diagnostics.cpp
    src/documents.cpp
    src/editor_view.cpp
    src/find.cpp
    src/keyboard.cpp
    src/picker.cpp
    src/preferences.cpp
    src/workspace.cpp
)
target_link_libraries(cedit PRIVATE cedit_support)
if(WIN32)
    target_link_libraries(cedit PRIVATE shell32)
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(cedit_tests tests/cedit_tests.cpp)
    target_link_libraries(cedit_tests PRIVATE cedit_support nlohmann_json::nlohmann_json Threads::Threads)
    add_test(NAME settings-and-commands COMMAND cedit_tests settings)
    find_program(CEDIT_CLANGD clangd)
    if(CEDIT_CLANGD)
        add_test(NAME clangd-and-libclang COMMAND cedit_tests language)
        set_tests_properties(clangd-and-libclang PROPERTIES TIMEOUT 20)
    endif()
    add_test(NAME editing-without-clangd COMMAND cedit_tests missing-clangd)
    set_tests_properties(editing-without-clangd PROPERTIES TIMEOUT 10)
endif()

include(GNUInstallDirs)
install(TARGETS cedit RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
