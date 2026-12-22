target_sources(cedit PRIVATE documents.cpp document.hpp)
target_sources(cedit_support PRIVATE document_state.cpp)
target_sources(cedit_files PRIVATE file_io.cpp file_io.hpp)
target_include_directories(cedit_files PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
