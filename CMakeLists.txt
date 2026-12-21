cmake_minimum_required(VERSION 3.25)

project(ToneGrid
    VERSION 0.1.0
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Export compile_commands.json for tooling
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(CTest)

# Strict modular separation:
#   core_dsp    - Pure audio/DSP math. Zero UI or OS-window dependencies (WASM-ready).
#   core_layout - Pure board/layout models & validation. Zero UI dependencies.
#   app_ui      - Desktop UI (Dear ImGui) and platform/audio I/O.
add_subdirectory(core_dsp)
add_subdirectory(core_layout)
add_subdirectory(app_ui)
