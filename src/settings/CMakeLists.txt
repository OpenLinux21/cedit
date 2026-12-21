target_sources(cedit_support PRIVATE settings.cpp settings.hpp)
target_include_directories(cedit_support PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(cedit_support PUBLIC "${PROJECT_SOURCE_DIR}/src/terminal")
