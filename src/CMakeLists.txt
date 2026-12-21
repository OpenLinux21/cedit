add_library(cedit_files STATIC)
add_library(cedit_process STATIC)
add_library(cedit_language STATIC)
add_library(cedit_support STATIC)
add_executable(cedit)

target_link_libraries(cedit_files PRIVATE fltk::fltk)
target_link_libraries(cedit_process PUBLIC cedit_files PRIVATE ${CEDIT_UV})
target_link_libraries(cedit_language PUBLIC cedit_files
    PRIVATE cedit_process Threads::Threads libclang nlohmann_json::nlohmann_json)
target_link_libraries(cedit_support PUBLIC cedit_language fltk::fltk
    PRIVATE nlohmann_json::nlohmann_json)
target_link_libraries(cedit PRIVATE cedit_support)
set_target_properties(cedit PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")

add_subdirectory(app)
add_subdirectory(document)
add_subdirectory(i18n)
add_subdirectory(language)
add_subdirectory(platform)
add_subdirectory(process)
add_subdirectory(settings)
add_subdirectory(ui)
