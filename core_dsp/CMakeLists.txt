include(FetchContent)

set(TONEGRID_LOCAL_EIGEN "${CMAKE_SOURCE_DIR}/third_party/eigen")
if(EXISTS "${TONEGRID_LOCAL_EIGEN}/Eigen/Dense")
    set(EIGEN_DIR "${TONEGRID_LOCAL_EIGEN}")
else()
    FetchContent_Declare(
        eigen
        GIT_REPOSITORY https://gitlab.com/libeigen/eigen.git
        GIT_TAG 3.4.0
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(eigen)
    set(EIGEN_DIR "${eigen_SOURCE_DIR}")
endif()

set(TONEGRID_LOCAL_NAM "${CMAKE_SOURCE_DIR}/third_party/NeuralAmpModelerCore")
if(EXISTS "${TONEGRID_LOCAL_NAM}/NAM/dsp.h")
    set(NAM_DIR "${TONEGRID_LOCAL_NAM}")
else()
    FetchContent_Declare(
        nam_core_repo
        GIT_REPOSITORY https://github.com/sdatkinson/NeuralAmpModelerCore.git
        GIT_TAG 98e6836298529c130241c3a54fc990a2c841f3ec
    )
    FetchContent_MakeAvailable(nam_core_repo)
    set(NAM_DIR "${nam_core_repo_SOURCE_DIR}")
endif()
set(TONEGRID_NLOHMANN_DIR "${NAM_DIR}/Dependencies/nlohmann" CACHE INTERNAL "Path to nlohmann/json headers")

set(TONEGRID_LOCAL_FFTCONVOLVER "${CMAKE_SOURCE_DIR}/third_party/FFTConvolver")
if(EXISTS "${TONEGRID_LOCAL_FFTCONVOLVER}/FFTConvolver.h")
    set(FFTCONVOLVER_DIR "${TONEGRID_LOCAL_FFTCONVOLVER}")
else()
    FetchContent_Declare(
        fftconvolver_repo
        GIT_REPOSITORY https://github.com/HiFi-LoFi/FFTConvolver.git
        GIT_TAG f2cdeb04c42141d2caec19ca4f137398b2a76b85
    )
    FetchContent_MakeAvailable(fftconvolver_repo)
    set(FFTCONVOLVER_DIR "${fftconvolver_repo_SOURCE_DIR}")
endif()

file(GLOB NAM_SOURCES_TOP
    "${NAM_DIR}/NAM/*.cpp"
    "${NAM_DIR}/NAM/*.c"
)
file(GLOB NAM_SOURCES_SUB
    "${NAM_DIR}/NAM/*/*.cpp"
    "${NAM_DIR}/NAM/*/*/*.cpp"
)
set(NAM_CORE_SOURCES ${NAM_SOURCES_TOP} ${NAM_SOURCES_SUB})

add_library(nam_core STATIC ${NAM_CORE_SOURCES})
target_compile_features(nam_core PUBLIC cxx_std_20)
target_include_directories(nam_core
    SYSTEM PUBLIC
        "${NAM_DIR}"
        "${EIGEN_DIR}"
        "${NAM_DIR}/Dependencies/nlohmann"
)
target_compile_definitions(nam_core
    PUBLIC
        NAM_ENABLE_A2_FAST
)
if(WIN32)
    target_compile_definitions(nam_core PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()
if(MSVC)
    target_compile_options(nam_core PRIVATE /W0 "$<$<CONFIG:RELEASE>:/O2>")
else()
    target_compile_options(nam_core PRIVATE -w "$<$<CONFIG:RELEASE>:-O3>")
endif()

add_library(fft_convolver STATIC
    "${FFTCONVOLVER_DIR}/AudioFFT.cpp"
    "${FFTCONVOLVER_DIR}/FFTConvolver.cpp"
    "${FFTCONVOLVER_DIR}/Utilities.cpp"
)
target_compile_features(fft_convolver PUBLIC cxx_std_20)
target_include_directories(fft_convolver
    SYSTEM PUBLIC
        "${FFTCONVOLVER_DIR}"
)
if(MSVC)
    target_compile_options(fft_convolver PRIVATE /W0 "$<$<CONFIG:RELEASE>:/O2>")
else()
    target_compile_options(fft_convolver PRIVATE -w "$<$<CONFIG:RELEASE>:-O3>")
endif()

set(CORE_DSP_SOURCES
    src/builtin_irs.cpp
    src/di_library.cpp
    src/di_player.cpp
    src/di_looper.cpp
    src/engine.cpp
    src/ir_convolver.cpp
    src/nam_processor.cpp
    src/noise_gate.cpp
    src/spectrum_analyzer.cpp
    src/tuner.cpp
    src/wav_recorder.cpp
    src/spice/circuit_analyzer.cpp
    src/spice/circuit_solver.cpp
    src/spice/mna_solver.cpp
    src/spice/netlist.cpp
    src/spice/spice_processor.cpp
    src/spice/tone_matcher.cpp
)

add_library(core_dsp STATIC ${CORE_DSP_SOURCES})

add_library(tonegrid::core_dsp ALIAS core_dsp)

target_include_directories(core_dsp
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(core_dsp
    PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,nam_core>
        fft_convolver
)

target_compile_features(core_dsp PUBLIC cxx_std_20)

if(MSVC)
    target_compile_options(core_dsp PRIVATE /W4 /permissive- "$<$<CONFIG:RELEASE>:/O2>")
else()
    target_compile_options(core_dsp PRIVATE -Wall -Wextra -Wpedantic "$<$<CONFIG:RELEASE>:-O3>")
endif()

if(BUILD_TESTING)
    add_executable(core_dsp_tests
        tests/engine_tests.cpp
    )
    target_link_libraries(core_dsp_tests PRIVATE tonegrid::core_dsp)
    target_compile_features(core_dsp_tests PRIVATE cxx_std_20)
    if(EXISTS "${NAM_DIR}/example_models/wavenet.nam")
        target_compile_definitions(core_dsp_tests PRIVATE
            TONEGRID_NAM_EXAMPLE_MODELS_DIR="${NAM_DIR}/example_models"
        )
    endif()
    if(MSVC)
        target_compile_options(core_dsp_tests PRIVATE /W4 /permissive-)
    else()
        target_compile_options(core_dsp_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME core_dsp_tests COMMAND core_dsp_tests)

    add_executable(spice_netlist_tests
        tests/netlist_tests.cpp
    )
    target_link_libraries(spice_netlist_tests PRIVATE tonegrid::core_dsp)
    target_compile_features(spice_netlist_tests PRIVATE cxx_std_20)
    target_compile_definitions(spice_netlist_tests PRIVATE
        TONEGRID_CIRCUITS_DIR="${CMAKE_SOURCE_DIR}/assets/circuits"
    )
    if(MSVC)
        target_compile_options(spice_netlist_tests PRIVATE /W4 /permissive-)
    else()
        target_compile_options(spice_netlist_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME spice_netlist_tests COMMAND spice_netlist_tests)

    add_executable(spice_mna_tests
        tests/mna_tests.cpp
    )
    target_link_libraries(spice_mna_tests PRIVATE tonegrid::core_dsp)
    target_compile_features(spice_mna_tests PRIVATE cxx_std_20)
    target_compile_definitions(spice_mna_tests PRIVATE
        TONEGRID_CIRCUITS_DIR="${CMAKE_SOURCE_DIR}/assets/circuits"
    )
    if(EXISTS "${NAM_DIR}/example_models/wavenet.nam")
        target_compile_definitions(spice_mna_tests PRIVATE
            TONEGRID_NAM_EXAMPLE_MODELS_DIR="${NAM_DIR}/example_models"
        )
    endif()
    if(MSVC)
        target_compile_options(spice_mna_tests PRIVATE /W4 /permissive-)
    else()
        target_compile_options(spice_mna_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME spice_mna_tests COMMAND spice_mna_tests)

    # Dedicated Real-Time Zero-Malloc (EIGEN_RUNTIME_NO_MALLOC + operator new trap),
    # Windowed-Sinc IR fidelity, JSON Fuzzer, and 26-preset 48 kHz / 64-sample CPU Benchmark.
    add_executable(spice_rt_safety_tests
        tests/rt_safety_and_bench_tests.cpp
        ${CORE_DSP_SOURCES}
    )
    target_include_directories(spice_rt_safety_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
    )
    target_link_libraries(spice_rt_safety_tests PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,nam_core>
        fft_convolver
    )
    target_compile_features(spice_rt_safety_tests PRIVATE cxx_std_20)
    target_compile_definitions(spice_rt_safety_tests PRIVATE
        EIGEN_RUNTIME_NO_MALLOC
        TONEGRID_CIRCUITS_DIR="${CMAKE_SOURCE_DIR}/assets/circuits"
    )
    if(MSVC)
        target_compile_options(spice_rt_safety_tests PRIVATE
            /W4 /permissive-
            "$<$<CONFIG:RELEASE>:/O2>"
            "/FI${CMAKE_CURRENT_SOURCE_DIR}/tests/eigen_rt_assert.hpp"
        )
    else()
        target_compile_options(spice_rt_safety_tests PRIVATE
            -Wall -Wextra -Wpedantic
            "$<$<CONFIG:RELEASE>:-O3>"
            -include "${CMAKE_CURRENT_SOURCE_DIR}/tests/eigen_rt_assert.hpp"
        )
    endif()
    add_test(NAME spice_rt_safety_tests COMMAND spice_rt_safety_tests)
endif()
