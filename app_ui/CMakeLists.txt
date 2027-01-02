if(NOT WIN32)
    message(FATAL_ERROR "app_ui currently targets Windows (Win32 + DirectX 11 + WASAPI).")
endif()

include(FetchContent)

set(TONEGRID_LOCAL_IMGUI "${CMAKE_SOURCE_DIR}/third_party/imgui")
if(EXISTS "${TONEGRID_LOCAL_IMGUI}/imgui.h")
    set(IMGUI_DIR "${TONEGRID_LOCAL_IMGUI}")
else()
    FetchContent_Declare(
        imgui
        GIT_REPOSITORY https://github.com/ocornut/imgui.git
        GIT_TAG v1.91.9
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(imgui)
    set(IMGUI_DIR "${imgui_SOURCE_DIR}")
endif()

set(TONEGRID_LOCAL_MINIAUDIO "${CMAKE_SOURCE_DIR}/third_party/miniaudio")
if(EXISTS "${TONEGRID_LOCAL_MINIAUDIO}/miniaudio.h")
    set(MINIAUDIO_DIR "${TONEGRID_LOCAL_MINIAUDIO}")
else()
    FetchContent_Declare(
        miniaudio
        GIT_REPOSITORY https://github.com/mackron/miniaudio.git
        GIT_TAG 0.11.21
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(miniaudio)
    set(MINIAUDIO_DIR "${miniaudio_SOURCE_DIR}")
endif()

add_library(imgui STATIC
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_win32.cpp
    ${IMGUI_DIR}/backends/imgui_impl_dx11.cpp
)

target_include_directories(imgui
    PUBLIC
        ${IMGUI_DIR}
        ${IMGUI_DIR}/backends
)

target_link_libraries(imgui
    PUBLIC
        d3d11
        dxgi
)

add_library(miniaudio INTERFACE)
target_include_directories(miniaudio SYSTEM INTERFACE ${MINIAUDIO_DIR})

set(TONEGRID_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${TONEGRID_GENERATED_DIR}")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/src/tonegrid_version.hpp.in"
    "${TONEGRID_GENERATED_DIR}/tonegrid_version.hpp"
    @ONLY
)
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/src/tonegrid.rc.in"
    "${TONEGRID_GENERATED_DIR}/tonegrid.rc"
    @ONLY
)

add_executable(ToneGrid WIN32
    src/ai_debugger.cpp
    src/app_platform.cpp
    src/asset_loader.cpp
    src/audio_io.cpp
    src/board_view.cpp
    src/circuit_templates.cpp
    src/component_catalog.cpp
    src/ic_database.cpp
    src/image_importer.cpp
    src/llm_http_client.cpp
    src/main.cpp
    src/schematic_view.cpp
    src/spectrum_view.cpp
    src/theme.cpp
    src/v2_lab_panels.cpp
    src/win32_shell.cpp
    "${TONEGRID_GENERATED_DIR}/tonegrid.rc"
    src/widgets.cpp
)

target_include_directories(ToneGrid PRIVATE
    ${TONEGRID_NLOHMANN_DIR}
    "${TONEGRID_GENERATED_DIR}"
)

target_compile_features(ToneGrid PRIVATE cxx_std_20)
target_compile_definitions(ToneGrid PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    TONEGRID_ASSETS_DIR="${CMAKE_SOURCE_DIR}/assets"
    TONEGRID_CIRCUITS_DIR="${CMAKE_SOURCE_DIR}/assets/circuits"
)

target_link_libraries(ToneGrid
    PRIVATE
        tonegrid::core_dsp
        tonegrid::core_layout
        imgui
        miniaudio
        d3d11
        dxgi
        ole32
        shell32
        comdlg32
        crypt32
        winhttp
)

if(MSVC)
    target_compile_options(ToneGrid PRIVATE /W4 /permissive-)
else()
    target_compile_options(ToneGrid PRIVATE -Wall -Wextra -Wpedantic)
endif()
