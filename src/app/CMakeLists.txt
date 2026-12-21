target_sources(cedit PRIVATE app.cpp app.hpp main.cpp)
target_include_directories(cedit PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_sources(cedit_support PRIVATE commands.cpp commands.hpp)
target_include_directories(cedit_support PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
