add_library(core_layout STATIC
    src/auto_router.cpp
    src/board.cpp
    src/enclosure_designer.cpp
    src/psim_project.cpp
    src/qr_code.cpp
    src/smart_bom.cpp
    src/svg_exporter.cpp
    src/validator.cpp
)

add_library(tonegrid::core_layout ALIAS core_layout)

target_include_directories(core_layout
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE
        ${TONEGRID_NLOHMANN_DIR}
)

target_compile_features(core_layout PUBLIC cxx_std_20)

if(MSVC)
    target_compile_options(core_layout PRIVATE /W4 /permissive-)
else()
    target_compile_options(core_layout PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(BUILD_TESTING)
    add_executable(core_layout_tests
        tests/layout_tests.cpp
    )
    target_link_libraries(core_layout_tests PRIVATE tonegrid::core_layout)
    target_compile_features(core_layout_tests PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(core_layout_tests PRIVATE /W4 /permissive-)
    else()
        target_compile_options(core_layout_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME core_layout_tests COMMAND core_layout_tests)
endif()
