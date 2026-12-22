target_sources(cedit_project PRIVATE project.cpp project.hpp build_adapter.hpp
    cmake_adapter.cpp make_adapter.cpp workspace_files.hpp workspace_files.cpp
    workspace_search.hpp workspace_search.cpp git_status.cpp)
target_include_directories(cedit_project PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(cedit_project PUBLIC cedit_process
    PRIVATE Threads::Threads nlohmann_json::nlohmann_json ${CEDIT_UV} fltk::fltk)
