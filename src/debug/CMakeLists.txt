target_sources(cedit_debug PRIVATE debugger.cpp debugger.hpp mi.cpp mi.hpp)
target_include_directories(cedit_debug PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(cedit_debug PUBLIC cedit_project PRIVATE Threads::Threads)
