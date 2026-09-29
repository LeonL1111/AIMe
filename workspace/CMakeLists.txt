cmake_minimum_required(VERSION 3.25)
project(AIMe LANGUAGES CXX)
if(MSVC)
    # Build entry sets VSLANG=1033 so Ninja can parse header dependencies reliably.
    set(CMAKE_CL_SHOWINCLUDES_PREFIX "Note: including file: ")
    set(CMAKE_CXX_CL_SHOWINCLUDES_PREFIX "Note: including file: ")
endif()

get_filename_component(AIME_PROJECT_ROOT "${PROJECT_SOURCE_DIR}/.." ABSOLUTE)
set(AIME_PROJECT_ROOT "${AIME_PROJECT_ROOT}" CACHE PATH "AIMe project root")
file(READ "${AIME_PROJECT_ROOT}/AIMe.json" AIME_PROJECT_JSON)
string(JSON AIME_VERSION GET "${AIME_PROJECT_JSON}" version)
string(JSON AIME_RUNTIME_ID GET "${AIME_PROJECT_JSON}" runtime)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${AIME_PROJECT_ROOT}/AIMe.json")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
option(AIME_COPY_RUNTIME_DLLS "Copy runtime DLLs next to the built executable" OFF)
set(AIME_IB_DIR "${PROJECT_SOURCE_DIR}/deps/IbInputSimulator" CACHE PATH "Path to IbInputSimulator runtime directory")
set(AIME_TRT_RTX_ROOT "D:/deps/TensorRT RTX" CACHE PATH "AIMe TensorRT RTX dependency root")
set(AIME_ORT_ROOT "${AIME_TRT_RTX_ROOT}/onnxruntime-win-x64-1.25.1" CACHE PATH "ONNX Runtime 1.25 root")
set(AIME_TRT_RTX_EP_ROOT "${AIME_TRT_RTX_ROOT}/TensorRT-RTX-EP-ABI-v0.3.0-cu12" CACHE PATH "TensorRT RTX EP bundle root")
set(CUDAToolkit_ROOT "${AIME_TRT_RTX_ROOT}/CUDA 12.9" CACHE PATH "CUDA 12.9 relocatable toolkit root")

set(AIME_MODEL_CONTRACT "${PROJECT_SOURCE_DIR}/MODEL_CONTRACT.json")
set(AIME_TRACKING_PARAMETERS "${PROJECT_SOURCE_DIR}/TRACKING_PARAMETERS.json")
set(AIME_NLOHMANN_JSON_INCLUDE_DIR
    "${PROJECT_SOURCE_DIR}/deps/nlohmann_json/single_include")
set(AIME_NLOHMANN_JSON_HEADER
    "${AIME_NLOHMANN_JSON_INCLUDE_DIR}/nlohmann/json.hpp")
set(AIME_NLOHMANN_JSON_SHA256
    "9bea4c8066ef4a1c206b2be5a36302f8926f7fdc6087af5d20b417d0cf103ea6")
if(NOT EXISTS "${AIME_NLOHMANN_JSON_HEADER}")
    message(FATAL_ERROR "vendored nlohmann/json 3.11.3 header is missing")
endif()
file(SHA256 "${AIME_NLOHMANN_JSON_HEADER}" AIME_NLOHMANN_JSON_ACTUAL_SHA256)
if(NOT AIME_NLOHMANN_JSON_ACTUAL_SHA256 STREQUAL AIME_NLOHMANN_JSON_SHA256)
    message(FATAL_ERROR
        "vendored nlohmann/json header SHA-256 mismatch: expected "
        "${AIME_NLOHMANN_JSON_SHA256}, got ${AIME_NLOHMANN_JSON_ACTUAL_SHA256}")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${AIME_MODEL_CONTRACT}"
    "${AIME_TRACKING_PARAMETERS}"
    "${PROJECT_SOURCE_DIR}/cmake/GenerateTrackingConfig.cmake"
    "${PROJECT_SOURCE_DIR}/include/GeneratedTrackingConfig.hpp.in")
set(AIME_GENERATED_INCLUDE_DIR "${CMAKE_BINARY_DIR}/generated")
configure_file("${PROJECT_SOURCE_DIR}/include/GeneratedProjectConfig.hpp.in"
    "${AIME_GENERATED_INCLUDE_DIR}/GeneratedProjectConfig.hpp" @ONLY)
set(AIME_GENERATED_MODEL_CONTRACT
    "${AIME_GENERATED_INCLUDE_DIR}/GeneratedModelContract.hpp")
set(AIME_GENERATED_TRACKING_CONFIG
    "${AIME_GENERATED_INCLUDE_DIR}/GeneratedTrackingConfig.hpp")
execute_process(
    COMMAND "${CMAKE_COMMAND}"
        "-DCONTRACT_FILE=${AIME_MODEL_CONTRACT}"
        "-DAIME_PROJECT_ROOT=${AIME_PROJECT_ROOT}"
        "-DTRACKING_PARAMETERS_FILE=${AIME_TRACKING_PARAMETERS}"
        "-DOUTPUT_FILE=${AIME_GENERATED_MODEL_CONTRACT}"
        -P "${PROJECT_SOURCE_DIR}/cmake/ValidateModelContract.cmake"
    RESULT_VARIABLE AIME_MODEL_CONTRACT_RESULT
    OUTPUT_VARIABLE AIME_MODEL_CONTRACT_STDOUT
    ERROR_VARIABLE AIME_MODEL_CONTRACT_STDERR
)
if(NOT AIME_MODEL_CONTRACT_RESULT EQUAL 0)
    message(FATAL_ERROR
        "MODEL_CONTRACT.json validation failed:\n"
        "${AIME_MODEL_CONTRACT_STDOUT}${AIME_MODEL_CONTRACT_STDERR}")
endif()
execute_process(
    COMMAND "${CMAKE_COMMAND}"
        "-DTRACKING_PARAMETERS_FILE=${AIME_TRACKING_PARAMETERS}"
        "-DOUTPUT_FILE=${AIME_GENERATED_TRACKING_CONFIG}"
        -P "${PROJECT_SOURCE_DIR}/cmake/GenerateTrackingConfig.cmake"
    RESULT_VARIABLE AIME_TRACKING_CONFIG_RESULT
    OUTPUT_VARIABLE AIME_TRACKING_CONFIG_STDOUT
    ERROR_VARIABLE AIME_TRACKING_CONFIG_STDERR
)
if(NOT AIME_TRACKING_CONFIG_RESULT EQUAL 0)
    message(FATAL_ERROR
        "TRACKING_PARAMETERS.json generation failed:\n"
        "${AIME_TRACKING_CONFIG_STDOUT}${AIME_TRACKING_CONFIG_STDERR}")
endif()
set_source_files_properties(
    src/ModelContract.cpp
    PROPERTIES OBJECT_DEPENDS "${AIME_GENERATED_MODEL_CONTRACT}")
set_source_files_properties(
    src/TrackingConfig.cpp
    PROPERTIES OBJECT_DEPENDS "${AIME_GENERATED_TRACKING_CONFIG}")

set(EXECUTABLE_OUTPUT_PATH ${CMAKE_BINARY_DIR}/bin/${CMAKE_BUILD_TYPE})

# CLI11
include(FetchContent)
set(FETCHCONTENT_SOURCE_DIR_CLI11 "${AIME_PROJECT_ROOT}/shared/third_party/CLI11")
set(FETCHCONTENT_FULLY_DISCONNECTED ON)
FetchContent_Declare(CLI11 GIT_REPOSITORY https://github.com/CLIUtils/CLI11.git GIT_TAG v2.4.2)
FetchContent_MakeAvailable(CLI11)

# OpenCV
find_package(OpenCV REQUIRED)

enable_language(CUDA)
set(CMAKE_CUDA_STANDARD 17)
set(CMAKE_CUDA_STANDARD_REQUIRED ON)
find_package(CUDAToolkit 12.9 REQUIRED)

if (NOT EXISTS "${AIME_ORT_ROOT}/include/onnxruntime_cxx_api.h" OR
    NOT EXISTS "${AIME_ORT_ROOT}/lib/onnxruntime.lib")
    message(FATAL_ERROR "AIME_ORT_ROOT must point to ONNX Runtime 1.25.1")
endif ()
if (NOT EXISTS "${AIME_TRT_RTX_EP_ROOT}/onnxruntime_providers_nv_tensorrt_rtx.dll")
    message(FATAL_ERROR "AIME_TRT_RTX_EP_ROOT must point to TensorRT RTX EP ABI 0.3.0 cu12")
endif ()

set(ORT_DLL_FILES
        ${AIME_ORT_ROOT}/lib/onnxruntime.dll
        ${AIME_ORT_ROOT}/lib/onnxruntime_providers_shared.dll
        ${AIME_TRT_RTX_EP_ROOT}/onnxruntime_providers_nv_tensorrt_rtx.dll
        ${AIME_TRT_RTX_EP_ROOT}/tensorrt_rtx_1_5.dll
        ${AIME_TRT_RTX_EP_ROOT}/tensorrt_onnxparser_rtx_1_5.dll
        ${AIME_TRT_RTX_EP_ROOT}/tensorrt_plugins.dll
        ${CUDAToolkit_ROOT}/bin/cudart64_12.dll
)

set(AIME_SOURCES
        src/main.cpp
        src/AimRegionPolicy.cpp
        src/AimRuntime.cpp
        src/CoordinateTransform.cpp
        src/DebugPreviewTypes.cpp
        src/DebugPreviewSlot.cpp
        src/DebugPreviewRenderer.cpp
        src/Win32PreviewWindow.cpp
        src/FramePipeline.cpp
        src/GlobalMotionEstimator.cpp
        src/HotkeyManager.cpp
        src/autoAim.cpp
        src/RuntimeControl.cpp
        src/RawInputMonitor.cpp
        src/ModelContract.cpp
        src/TrackingConfig.cpp
        src/detector/Detector.cpp
        src/detector/EndToEndTopK300Adapter.cpp
        src/detector/OnnxDetector.cpp
        src/detector/CudaTensorPipeline.cu
        src/GameSettings.cpp
        src/ScreenCapture.cpp
        src/MouseController.cpp
)

# AIMe
add_executable(AIMe ${AIME_SOURCES})

target_include_directories(AIMe PRIVATE
        ${OpenCV_INCLUDE_DIRS}
        ${AIME_IB_DIR}
        ${AIME_NLOHMANN_JSON_INCLUDE_DIR}
        ${PROJECT_SOURCE_DIR}/include
        ${AIME_GENERATED_INCLUDE_DIR}
)

target_link_libraries(AIMe PRIVATE
        ${OpenCV_LIBS}
        CLI11::CLI11
        d3d11
        dxgi
        winmm
        Ws2_32
        User32
        Bcrypt
)

target_include_directories(AIMe PRIVATE ${AIME_ORT_ROOT}/include)
target_link_directories(AIMe PRIVATE ${AIME_ORT_ROOT}/lib)
target_link_libraries(AIMe PRIVATE
        onnxruntime.lib
        CUDA::cudart_static
)
set_target_properties(AIMe PROPERTIES CUDA_ARCHITECTURES 89)
if (MSVC)
    target_link_options(AIMe PRIVATE "/DELAYLOAD:onnxruntime.dll")
    target_link_libraries(AIMe PRIVATE delayimp)
endif ()

if (AIME_COPY_RUNTIME_DLLS)
    foreach (DLL_FILE ${ORT_DLL_FILES})
        add_custom_command(TARGET AIMe POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${DLL_FILE}
                $<TARGET_FILE_DIR:AIMe>
                COMMENT "Copying ONNX/TensorRT RTX runtime DLLs to output directory"
        )
    endforeach ()
endif ()

# copy IbInputSimulator dll
if (AIME_COPY_RUNTIME_DLLS)
    add_custom_command(TARGET AIMe POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${AIME_IB_DIR}/IbInputSimulator.dll
            $<TARGET_FILE_DIR:AIMe>
            COMMENT "Copying IbInputSimulator dll to output directory"
    )
endif ()

enable_testing()

add_executable(AimRuntimeTests
        tests/AimRuntimeTests.cpp
        src/AimRegionPolicy.cpp
        src/AimRuntime.cpp
        src/CoordinateTransform.cpp
        src/DebugPreviewTypes.cpp
        src/DebugPreviewSlot.cpp
        src/DebugPreviewRenderer.cpp
        src/Win32PreviewWindow.cpp
        src/FramePipeline.cpp
        src/GlobalMotionEstimator.cpp
        src/HotkeyManager.cpp
        src/autoAim.cpp
        src/detector/Detector.cpp
        src/ModelContract.cpp
        src/GameSettings.cpp
        src/RuntimeControl.cpp
        src/RawInputMonitor.cpp
        src/ScreenCapture.cpp
        src/TrackingConfig.cpp
        src/detector/EndToEndTopK300Adapter.cpp
)

target_include_directories(AimRuntimeTests PRIVATE
        ${OpenCV_INCLUDE_DIRS}
        ${AIME_NLOHMANN_JSON_INCLUDE_DIR}
        ${PROJECT_SOURCE_DIR}/include
        ${AIME_GENERATED_INCLUDE_DIR}
)

target_link_libraries(AimRuntimeTests PRIVATE
        ${OpenCV_LIBS}
        d3d11
        dxgi
        Ws2_32
        User32
        Gdi32
        Bcrypt
)

add_test(NAME AimRuntimeTests COMMAND AimRuntimeTests)

add_executable(CoordinateTransformTests
        tests/CoordinateTransformTests.cpp
        src/CoordinateTransform.cpp
        src/FramePipeline.cpp
)
target_include_directories(CoordinateTransformTests PRIVATE
        ${OpenCV_INCLUDE_DIRS}
        ${PROJECT_SOURCE_DIR}/include
        ${AIME_GENERATED_INCLUDE_DIR}
)
target_link_libraries(CoordinateTransformTests PRIVATE ${OpenCV_LIBS})
add_test(NAME CoordinateTransformTests COMMAND CoordinateTransformTests)

add_executable(DebugPreviewTests
        tests/DebugPreviewTests.cpp
        src/DebugPreviewTypes.cpp
        src/DebugPreviewSlot.cpp
        src/DebugPreviewRenderer.cpp
        src/Win32PreviewWindow.cpp
)
target_include_directories(DebugPreviewTests PRIVATE
        ${OpenCV_INCLUDE_DIRS}
        ${PROJECT_SOURCE_DIR}/include
        ${AIME_GENERATED_INCLUDE_DIR}
)
target_link_libraries(DebugPreviewTests PRIVATE ${OpenCV_LIBS} User32 Gdi32)
add_test(NAME DebugPreviewTests COMMAND DebugPreviewTests)

add_executable(ModelContractTests
        tests/ModelContractTests.cpp
        src/ModelContract.cpp
        src/detector/EndToEndTopK300Adapter.cpp
)
target_include_directories(ModelContractTests PRIVATE
        ${PROJECT_SOURCE_DIR}/include
        ${AIME_GENERATED_INCLUDE_DIR}
)
target_link_libraries(ModelContractTests PRIVATE Bcrypt)
add_test(NAME ModelContractTests COMMAND ModelContractTests)

add_executable(TrackingConfigTests
        tests/TrackingConfigTests.cpp
        src/AimRegionPolicy.cpp
        src/TrackingConfig.cpp
)
target_include_directories(TrackingConfigTests PRIVATE
        ${PROJECT_SOURCE_DIR}/include
        ${AIME_GENERATED_INCLUDE_DIR}
)
target_link_libraries(TrackingConfigTests PRIVATE Bcrypt)
add_test(NAME TrackingConfigTests COMMAND TrackingConfigTests)

find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(
        NAME BenchmarkTests
        COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tests/BenchmarkTests.py"
    )
    set_tests_properties(BenchmarkTests PROPERTIES
        ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
    add_test(
        NAME BenchmarkSessionTests
        COMMAND "${Python3_EXECUTABLE}"
                "${PROJECT_SOURCE_DIR}/tests/BenchmarkSessionTests.py"
    )
    set_tests_properties(BenchmarkSessionTests PROPERTIES
        ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
    add_test(
        NAME ControlPanelTests
        COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tests/ControlPanelTests.py"
    )
    set_tests_properties(ControlPanelTests PROPERTIES
        ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
    add_test(
        NAME TrackingProfileTests
        COMMAND "${Python3_EXECUTABLE}"
                "${PROJECT_SOURCE_DIR}/tests/TrackingProfileTests.py"
    )
    set_tests_properties(TrackingProfileTests PROPERTIES
        ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
    add_test(
        NAME RuntimeCliContractTests
        COMMAND "${Python3_EXECUTABLE}"
                "${PROJECT_SOURCE_DIR}/tests/RuntimeCliContractTests.py"
                --exe "$<TARGET_FILE:AIMe>"
    )
    set_tests_properties(RuntimeCliContractTests PROPERTIES
        ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
    add_test(
        NAME TrackingParameterManifestTests
        COMMAND "${Python3_EXECUTABLE}"
                "${PROJECT_SOURCE_DIR}/tests/TrackingParameterManifestTests.py"
    )
    set_tests_properties(TrackingParameterManifestTests PROPERTIES
        ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
    add_test(
        NAME TrackingParameterDocsTests
        COMMAND "${Python3_EXECUTABLE}"
                "${PROJECT_SOURCE_DIR}/tests/TrackingParameterDocsTests.py"
    )
    set_tests_properties(TrackingParameterDocsTests PROPERTIES
        ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
    add_test(
        NAME ToolchainConsistencyTests
        COMMAND "${Python3_EXECUTABLE}"
                "${PROJECT_SOURCE_DIR}/tests/ToolchainConsistencyTests.py"
    )
    set_tests_properties(ToolchainConsistencyTests PROPERTIES
        ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
    add_test(
        NAME ReleaseCandidateEntrypointTests
        COMMAND "${Python3_EXECUTABLE}"
                "${PROJECT_SOURCE_DIR}/tests/ReleaseCandidateEntrypointTests.py"
    )
    set_tests_properties(ReleaseCandidateEntrypointTests PROPERTIES
        ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
    add_test(
        NAME ReleaseMetadataTests
        COMMAND "${Python3_EXECUTABLE}"
                "${PROJECT_SOURCE_DIR}/tests/ReleaseMetadataTests.py"
    )
    set_tests_properties(ReleaseMetadataTests PROPERTIES
        ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
    add_test(
        NAME A8PerformanceEvidenceTests
        COMMAND "${Python3_EXECUTABLE}"
                "${PROJECT_SOURCE_DIR}/tests/A8PerformanceEvidenceTests.py"
    )
    set_tests_properties(A8PerformanceEvidenceTests PROPERTIES
        ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
    add_test(
        NAME ModelContractCMakeTests
        COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tests/ModelContractCMakeTests.py"
    )
    set_tests_properties(ModelContractCMakeTests PROPERTIES
        ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1;AIME_CMAKE_COMMAND=${CMAKE_COMMAND}")
endif()

# AIME_V105_MSVC_COMPATIBILITY_PATCH
if(MSVC)
    target_compile_definitions(AIMe PRIVATE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
    )

    target_compile_options(AIMe PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:/utf-8>
        $<$<COMPILE_LANGUAGE:CUDA>:-Xcompiler=/utf-8>
    )

    if(TARGET AimRuntimeTests)
        target_compile_definitions(AimRuntimeTests PRIVATE
            NOMINMAX
            WIN32_LEAN_AND_MEAN
        )

        target_compile_options(AimRuntimeTests PRIVATE
            /utf-8
        )
    endif()

    if(TARGET ModelContractTests)
        target_compile_definitions(ModelContractTests PRIVATE
            NOMINMAX
            WIN32_LEAN_AND_MEAN
        )
        target_compile_options(ModelContractTests PRIVATE /utf-8)
    endif()

    if(TARGET TrackingConfigTests)
        target_compile_definitions(TrackingConfigTests PRIVATE
            NOMINMAX
            WIN32_LEAN_AND_MEAN
        )
        target_compile_options(TrackingConfigTests PRIVATE /utf-8)
    endif()

    if(TARGET CoordinateTransformTests)
        target_compile_definitions(CoordinateTransformTests PRIVATE
            NOMINMAX
            WIN32_LEAN_AND_MEAN
        )
        target_compile_options(CoordinateTransformTests PRIVATE /utf-8)
    endif()

    if(TARGET DebugPreviewTests)
        target_compile_definitions(DebugPreviewTests PRIVATE
            NOMINMAX
            WIN32_LEAN_AND_MEAN
        )
        target_compile_options(DebugPreviewTests PRIVATE /utf-8)
    endif()

endif()
