add_executable(turnbinds-v3 WIN32 src/turnbinds.cpp src/turnbinds.rc)

set_source_files_properties(src/turnbinds.rc PROPERTIES
    OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/turnbinds.ico"
)

target_include_directories(turnbinds-v3 PRIVATE src)
set_property(TARGET turnbinds-v3 PROPERTY CXX_STANDARD 26)
target_compile_definitions(turnbinds-v3 PRIVATE _WIN32_WINNT=0x0A00)
target_compile_options(turnbinds-v3 PRIVATE
    -Wall -Werror
    -Wno-switch
    -Wno-vla-cxx-extension
)
target_link_libraries(turnbinds-v3 PRIVATE version pathcch gdiplus dwmapi)
target_link_options(turnbinds-v3 PRIVATE
    -static
    $<$<CONFIG:Release>:-Wl,--strip-all>
)

install(TARGETS turnbinds-v3 RUNTIME DESTINATION .)
