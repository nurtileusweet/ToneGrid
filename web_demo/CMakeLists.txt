cmake_minimum_required(VERSION 3.22)
project(ToneGridWasm LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Build with Emscripten:
#   emcmake cmake -S web_demo -B build_wasm -DCMAKE_BUILD_TYPE=Release
#   cmake --build build_wasm
set(CORE_DSP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../core_dsp")
set(EIGEN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/eigen")
set(NLOHMANN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/NeuralAmpModelerCore/Dependencies/nlohmann")

add_executable(tonegrid_wasm
    wasm_entry.cpp
    "${CORE_DSP_DIR}/src/spice/circuit_solver.cpp"
    "${CORE_DSP_DIR}/src/spice/mna_solver.cpp"
    "${CORE_DSP_DIR}/src/spice/netlist.cpp"
    "${CORE_DSP_DIR}/src/spice/spice_processor.cpp"
)

target_include_directories(tonegrid_wasm PRIVATE
    "${CORE_DSP_DIR}/include"
    "${EIGEN_DIR}"
    "${NLOHMANN_DIR}"
)

if(EMSCRIPTEN)
    set_target_properties(tonegrid_wasm PROPERTIES SUFFIX ".js")
    target_link_options(tonegrid_wasm PRIVATE
        "-O3"
        "-sWASM=1"
        "-sMODULARIZE=1"
        "-sEXPORT_NAME=createToneGridModule"
        "-sALLOW_MEMORY_GROWTH=1"
        "-sEXPORTED_RUNTIME_METHODS=['ccall','cwrap','HEAPF32']"
    )
endif()
