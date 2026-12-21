target_sources(cedit PRIVATE appearance.cpp debug_view.cpp diagnostics.cpp document_tabs.cpp document_tabs.hpp editor_view.cpp find.cpp
    font_dialog.hpp keyboard.cpp preferences.cpp project_view.cpp widgets.hpp workspace.cpp workspace_actions.cpp)
target_sources(cedit_support PRIVATE fonts.cpp fonts.hpp palette.cpp palette.hpp picker.cpp picker.hpp)
target_include_directories(cedit_support PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
