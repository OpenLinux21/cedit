target_sources(cedit_language PRIVATE
    language.cpp language.hpp
    highlight.cpp highlight.hpp clang_highlight.cpp clang_highlight.hpp
    clangd_session.cpp clangd_session.hpp
    compilation_index.cpp compilation_index.hpp
    toolchain_probe.cpp toolchain_probe.hpp)
target_include_directories(cedit_language PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(cedit_language SYSTEM PRIVATE ${CLANG_INCLUDE_DIRS})
