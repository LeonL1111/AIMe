cmake_minimum_required(VERSION 3.28...3.31)
project(AIMe VERSION 2.1.2 LANGUAGES C CXX RC)
if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "AIMe v2 requires Windows x64 and the locked MSVC toolchain")
endif()
include(cmake/PeResources.cmake)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
# The locked compiler ships its Simplified Chinese resource pack.
get_filename_component(AIME_COMPILER_DIRECTORY "${CMAKE_CXX_COMPILER}" DIRECTORY)
if(EXISTS "${AIME_COMPILER_DIRECTORY}/2052/clui.dll"
        AND NOT EXISTS "${AIME_COMPILER_DIRECTORY}/1033/clui.dll")
    set(CMAKE_CL_SHOWINCLUDES_PREFIX "注意: 包含文件: ")
endif()
option(AIME_BUILD_DESKTOP "Build the Qt desktop process" ON)
option(AIME_BUILD_CORE "Build the original C++/CUDA Core" ON)
option(BUILD_TESTING "Build and register test targets" OFF)
if(BUILD_TESTING)
    enable_testing()
endif()
option(AIME_COPY_RUNTIME_DLLS "Copy independent r2 DLLs next to Core" OFF)

get_filename_component(AIME_PROJECT_ROOT "${PROJECT_SOURCE_DIR}/.." ABSOLUTE)
if(DEFINED AIME_CANDIDATE_ID AND NOT AIME_CANDIDATE_ID MATCHES "^[A-Za-z0-9][A-Za-z0-9._-]*$")
    message(FATAL_ERROR "full-release requires a safe nonempty AIME_CANDIDATE_ID")
endif()
if(DEFINED AIME_RELEASE_WORKSPACE_ROOT)
    if(NOT DEFINED AIME_CANDIDATE_ID)
        message(FATAL_ERROR "Frozen release inputs require a candidate identity")
    endif()
    get_filename_component(AIME_RELEASE_WORKSPACE_ROOT "${AIME_RELEASE_WORKSPACE_ROOT}" ABSOLUTE)
    set(AIME_EXPECTED_INPUT_ROOT "${AIME_RELEASE_WORKSPACE_ROOT}/build/release-inputs/${AIME_CANDIDATE_ID}")
    set(AIME_EXPECTED_BUILD_ROOT "${AIME_RELEASE_WORKSPACE_ROOT}/build/full-release/${AIME_CANDIDATE_ID}")
    if(NOT AIME_PROJECT_ROOT STREQUAL AIME_EXPECTED_INPUT_ROOT OR NOT CMAKE_BINARY_DIR STREQUAL AIME_EXPECTED_BUILD_ROOT)
        message(FATAL_ERROR "Frozen release inputs and build must use their independent candidate roots")
    endif()
    file(READ "${AIME_RELEASE_WORKSPACE_ROOT}/AIMe.json" AIME_RELEASE_OWNER_JSON)
else()
    cmake_path(IS_PREFIX AIME_PROJECT_ROOT "${CMAKE_BINARY_DIR}" NORMALIZE AIME_IN_ROOT)
    if(NOT AIME_IN_ROOT OR CMAKE_BINARY_DIR STREQUAL PROJECT_SOURCE_DIR)
        message(FATAL_ERROR "Use a separate build directory below the AIMe v2 root")
    endif()
endif()
file(READ "${AIME_PROJECT_ROOT}/AIMe.json" AIME_PROJECT_JSON)
string(JSON AIME_VERSION GET "${AIME_PROJECT_JSON}" version)
string(JSON AIME_RUNTIME_ID GET "${AIME_PROJECT_JSON}" runtime)
string(JSON AIME_APPLICATION_ID GET "${AIME_PROJECT_JSON}" application_id)
if(NOT AIME_VERSION STREQUAL "v${PROJECT_VERSION}" OR NOT AIME_RUNTIME_ID STREQUAL "r2"
        OR NOT AIME_APPLICATION_ID STREQUAL "AIMe2")
    message(FATAL_ERROR "This source graph requires the v${PROJECT_VERSION}/r2 project identity")
endif()
if(DEFINED AIME_RELEASE_WORKSPACE_ROOT)
    foreach(field IN ITEMS application_id version runtime workspace_id)
        string(JSON AIME_OWNER_VALUE GET "${AIME_RELEASE_OWNER_JSON}" "${field}")
        string(JSON AIME_INPUT_VALUE GET "${AIME_PROJECT_JSON}" "${field}")
        if(NOT AIME_OWNER_VALUE STREQUAL AIME_INPUT_VALUE)
            message(FATAL_ERROR "Frozen release inputs do not belong to this workspace")
        endif()
    endforeach()
endif()
set(AIME_RUNTIME_ROOT "${AIME_PROJECT_ROOT}/shared/runtime/${AIME_RUNTIME_ID}")
set(AIME_TRACKING_PARAMETERS "${PROJECT_SOURCE_DIR}/TRACKING_PARAMETERS.json")
set(AIME_MODEL_CONTRACT "${PROJECT_SOURCE_DIR}/MODEL_CONTRACT.json")
set(AIME_GENERATED_INCLUDE_DIR "${CMAKE_BINARY_DIR}/generated")
set(AIME_GENERATED_TRACKING_CONFIG "${AIME_GENERATED_INCLUDE_DIR}/GeneratedTrackingConfig.hpp")
set(AIME_GENERATED_MODEL_CONTRACT "${AIME_GENERATED_INCLUDE_DIR}/GeneratedModelContract.hpp")
set(AIME_NLOHMANN_JSON_INCLUDE_DIR "${PROJECT_SOURCE_DIR}/deps/nlohmann_json/single_include")
file(SHA256 "${AIME_NLOHMANN_JSON_INCLUDE_DIR}/nlohmann/json.hpp" AIME_JSON_HASH)
if(NOT AIME_JSON_HASH STREQUAL "9bea4c8066ef4a1c206b2be5a36302f8926f7fdc6087af5d20b417d0cf103ea6")
    message(FATAL_ERROR "Frozen nlohmann/json header changed")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${AIME_PROJECT_ROOT}/AIMe.json" "${AIME_TRACKING_PARAMETERS}"
    "${PROJECT_SOURCE_DIR}/cmake/GenerateTrackingConfig.cmake"
    "${PROJECT_SOURCE_DIR}/include/GeneratedTrackingConfig.hpp.in")
configure_file(include/GeneratedProjectConfig.hpp.in
    "${AIME_GENERATED_INCLUDE_DIR}/GeneratedProjectConfig.hpp" @ONLY)
execute_process(COMMAND "${CMAKE_COMMAND}"
    "-DTRACKING_PARAMETERS_FILE=${AIME_TRACKING_PARAMETERS}"
    "-DOUTPUT_FILE=${AIME_GENERATED_TRACKING_CONFIG}"
    -P "${PROJECT_SOURCE_DIR}/cmake/GenerateTrackingConfig.cmake"
    COMMAND_ERROR_IS_FATAL ANY)
add_custom_command(OUTPUT "${AIME_GENERATED_TRACKING_CONFIG}"
    COMMAND "${CMAKE_COMMAND}"
        "-DTRACKING_PARAMETERS_FILE=${AIME_TRACKING_PARAMETERS}"
        "-DOUTPUT_FILE=${AIME_GENERATED_TRACKING_CONFIG}"
        -P "${PROJECT_SOURCE_DIR}/cmake/GenerateTrackingConfig.cmake"
    DEPENDS "${AIME_TRACKING_PARAMETERS}" cmake/GenerateTrackingConfig.cmake
        include/GeneratedTrackingConfig.hpp.in
    VERBATIM)
add_library(aime_config STATIC src/TrackingConfig.cpp src/ProfileCodec.cpp include/ProfileCodec.hpp "${AIME_GENERATED_TRACKING_CONFIG}")
target_include_directories(aime_config PUBLIC include "${AIME_GENERATED_INCLUDE_DIR}"
    PRIVATE "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
target_link_libraries(aime_config PUBLIC Bcrypt)
add_library(aime_runtime STATIC common/BuildInfo.cpp common/RuntimeContext.cpp common/RuntimeContext.hpp
    common/CacheCompatibility.cpp common/CacheCompatibility.hpp common/JsonSupport.hpp common/WindowsPath.hpp
    common/CoreInstance.cpp common/CoreInstance.hpp)
target_sources(aime_runtime PRIVATE common/RuntimeLog.cpp common/RuntimeLog.hpp)
target_include_directories(aime_runtime PUBLIC common PRIVATE "${AIME_GENERATED_INCLUDE_DIR}")
target_include_directories(aime_runtime PRIVATE "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
target_link_libraries(aime_runtime PUBLIC Bcrypt Shell32 Ole32 Advapi32)
foreach(contract IN ITEMS RuntimeContext.schema.json MODEL_CONTRACT.json TRACKING_PARAMETERS.json DesktopSettings.schema.json)
    configure_file("contracts/${contract}" "${CMAKE_BINARY_DIR}/contracts/${contract}" COPYONLY)
endforeach()
foreach(template IN ITEMS settings.template.json profile.template.json)
    configure_file("defaults/${template}" "${CMAKE_BINARY_DIR}/defaults/${template}" COPYONLY)
endforeach()
file(GLOB_RECURSE AIME_BENCHMARK_CONTRACTS CONFIGURE_DEPENDS
    RELATIVE "${PROJECT_SOURCE_DIR}/benchmark/contracts"
    "${PROJECT_SOURCE_DIR}/benchmark/contracts/*.json")
foreach(contract IN LISTS AIME_BENCHMARK_CONTRACTS)
    configure_file("benchmark/contracts/${contract}"
        "${CMAKE_BINARY_DIR}/contracts/benchmark/${contract}" COPYONLY)
endforeach()
function(aime_compile_options target)
    target_compile_definitions(${target} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_compile_options(${target} PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:/utf-8>
        $<$<COMPILE_LANGUAGE:CUDA>:-Xcompiler=/utf-8>)
endfunction()
aime_compile_options(aime_config)
aime_compile_options(aime_runtime)
if(BUILD_TESTING)
    add_executable(RuntimeLogTests tests/RuntimeLogTests.cpp)
    target_link_libraries(RuntimeLogTests PRIVATE aime_runtime)
    target_include_directories(RuntimeLogTests PRIVATE "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
    target_compile_definitions(RuntimeLogTests PRIVATE "AIME_LOG_FIXTURE_ROOT=\"${CMAKE_BINARY_DIR}/log-fixtures\"")
    set_target_properties(RuntimeLogTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    aime_compile_options(RuntimeLogTests)
    add_test(NAME RuntimeLogTests COMMAND RuntimeLogTests)
    add_executable(CoreInstanceTests tests/CoreInstanceTests.cpp)
    target_link_libraries(CoreInstanceTests PRIVATE aime_runtime)
    target_include_directories(CoreInstanceTests PRIVATE "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
    target_compile_definitions(CoreInstanceTests PRIVATE
        "AIME_INSTANCE_FIXTURE_ROOT=\"${CMAKE_BINARY_DIR}/instance-fixtures\""
        "AIME_INSTANCE_CONTRACTS=\"${PROJECT_SOURCE_DIR}/contracts\"")
    set_target_properties(CoreInstanceTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    aime_compile_options(CoreInstanceTests)
    add_test(NAME CoreInstanceTests COMMAND CoreInstanceTests)
    add_executable(RuntimeContextTests tests/RuntimeContextTests.cpp)
    target_link_libraries(RuntimeContextTests PRIVATE aime_runtime)
    target_include_directories(RuntimeContextTests PRIVATE "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
    target_compile_definitions(RuntimeContextTests PRIVATE
        "AIME_CONTEXT_FIXTURE_ROOT=\"${CMAKE_BINARY_DIR}/context-fixtures\"")
    set_target_properties(RuntimeContextTests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    aime_compile_options(RuntimeContextTests)
    add_test(NAME RuntimeContextTests COMMAND RuntimeContextTests)
    set_tests_properties(RuntimeContextTests PROPERTIES FIXTURES_SETUP RuntimeContextFixtures)
    add_executable(CacheCompatibilityTests tests/CacheCompatibilityTests.cpp)
    target_link_libraries(CacheCompatibilityTests PRIVATE aime_runtime)
    target_include_directories(CacheCompatibilityTests PRIVATE "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
    target_compile_definitions(CacheCompatibilityTests PRIVATE
        "AIME_CONTEXT_FIXTURE_ROOT=\"${CMAKE_BINARY_DIR}/context-fixtures\""
        "AIME_MODEL_CONTRACT_FILE=\"${AIME_MODEL_CONTRACT}\""
        "AIME_WORKSPACE_ROOT=\"${PROJECT_SOURCE_DIR}\"")
    set_target_properties(CacheCompatibilityTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    aime_compile_options(CacheCompatibilityTests)
    add_test(NAME CacheCompatibilityTests COMMAND CacheCompatibilityTests)
    set_tests_properties(CacheCompatibilityTests PROPERTIES FIXTURES_REQUIRED RuntimeContextFixtures)
    add_test(NAME RuntimeContextPythonTests
        COMMAND "${AIME_RUNTIME_ROOT}/python/python.exe" -I -B -X utf8
            "${PROJECT_SOURCE_DIR}/tests/RuntimeContextTests.py"
            --cases "${CMAKE_BINARY_DIR}/context-fixtures/cases.json")
    set_tests_properties(RuntimeContextPythonTests PROPERTIES FIXTURES_REQUIRED RuntimeContextFixtures)
    add_test(NAME BenchmarkContractsTests
        COMMAND "${AIME_RUNTIME_ROOT}/python/python.exe" -I -B -X utf8
            "${PROJECT_SOURCE_DIR}/tests/BenchmarkContractsTests.py")
    add_test(NAME WorkerRuntimeTests
        COMMAND "${AIME_RUNTIME_ROOT}/python/python.exe" -I -B -X utf8
            "${PROJECT_SOURCE_DIR}/tests/WorkerRuntimeTests.py")
    set_tests_properties(WorkerRuntimeTests PROPERTIES RUN_SERIAL TRUE TIMEOUT 180)
    add_test(NAME CandidateTests
        COMMAND "${AIME_RUNTIME_ROOT}/python/python.exe" -I -B -X utf8
            "${PROJECT_SOURCE_DIR}/tests/CandidateTests.py")
    add_test(NAME CandidateRuntimeChecksTests
        COMMAND "${AIME_RUNTIME_ROOT}/python/python.exe" -I -B -X utf8
            "${PROJECT_SOURCE_DIR}/tests/CandidateRuntimeChecksTests.py")
    set_tests_properties(CandidateRuntimeChecksTests PROPERTIES TIMEOUT 120)
    add_test(NAME InternalZipTests
        COMMAND "${AIME_RUNTIME_ROOT}/python/python.exe" -I -B -X utf8
            "${PROJECT_SOURCE_DIR}/tests/InternalZipTests.py")
    add_test(NAME WorkerControlTests
        COMMAND "${AIME_RUNTIME_ROOT}/python/python.exe" -I -B -X utf8
            "${PROJECT_SOURCE_DIR}/tests/WorkerControlTests.py")
    set_tests_properties(WorkerControlTests PROPERTIES RUN_SERIAL TRUE TIMEOUT 60)
    add_test(NAME BenchmarkResultTests
        COMMAND "${AIME_RUNTIME_ROOT}/python/python.exe" -I -B -X utf8
            "${PROJECT_SOURCE_DIR}/tests/BenchmarkResultTests.py")
    set_tests_properties(BenchmarkResultTests PROPERTIES RUN_SERIAL TRUE TIMEOUT 60)
    add_test(NAME BenchmarkHistoryTests
        COMMAND "${AIME_RUNTIME_ROOT}/python/python.exe" -I -B -X utf8
            "${PROJECT_SOURCE_DIR}/tests/BenchmarkHistoryTests.py")
    set_tests_properties(BenchmarkHistoryTests PROPERTIES RUN_SERIAL TRUE TIMEOUT 120)
    add_executable(ProfileCodecTests tests/ProfileCodecTests.cpp)
    target_link_libraries(ProfileCodecTests PRIVATE aime_config)
    target_include_directories(ProfileCodecTests PRIVATE "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
    target_compile_definitions(ProfileCodecTests PRIVATE
        "AIME_PROFILE_DEFAULT_FIXTURE=\"${PROJECT_SOURCE_DIR}/defaults/profile.template.json\""
        "AIME_PROFILE_LEGACY_FIXTURE=\"${AIME_PROJECT_ROOT}/docs/baseline/fixtures/default_profile.json\""
        "AIME_PROFILE_LEGACY_VECTORS=\"${AIME_PROJECT_ROOT}/docs/baseline/fixtures/profile_vectors.json\""
        "AIME_PROFILE_LEGACY_MANIFEST=\"${AIME_PROJECT_ROOT}/docs/baseline/fixtures/TRACKING_PARAMETERS.json\""
        "AIME_PROFILE_CURRENT_MANIFEST=\"${PROJECT_SOURCE_DIR}/TRACKING_PARAMETERS.json\""
        "AIME_PROFILE_CANONICAL_FIXTURE=\"${AIME_PROJECT_ROOT}/docs/baseline/fixtures/default_profile.canonical.txt\""
        "AIME_PROFILE_VECTORS_FIXTURE=\"${PROJECT_SOURCE_DIR}/tests/fixtures/v2.1/profile_vectors.json\"")
    set_target_properties(ProfileCodecTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    aime_compile_options(ProfileCodecTests)
    add_test(NAME ProfileCodecTests COMMAND ProfileCodecTests)
endif()
include(cmake/ComponentMetadata.cmake)

add_subdirectory("${AIME_PROJECT_ROOT}/shared/third_party"
    "${CMAKE_BINARY_DIR}/third_party" EXCLUDE_FROM_ALL)
target_link_libraries(aime_runtime PUBLIC spdlog::spdlog)
if(AIME_BUILD_DESKTOP)
    # Scope Qt's automatic-generation defaults to the desktop target.
    block()
        find_package(Qt6 6.11.3 EXACT REQUIRED COMPONENTS Core Gui Widgets Network)
        qt_standard_project_setup(REQUIRES 6.11)
        add_subdirectory(desktop)
    endblock()
endif()

if(AIME_BUILD_CORE)
    file(READ "${AIME_PROJECT_ROOT}/shared/toolchain.lock.json" AIME_CORE_TOOLCHAIN_LOCK)
    string(JSON AIME_NVML_INCLUDE_DIR GET "${AIME_CORE_TOOLCHAIN_LOCK}" tools nvml_headers include_dir)
    string(JSON AIME_NVML_HEADER_SHA256 GET "${AIME_CORE_TOOLCHAIN_LOCK}" tools nvml_headers header_sha256)
    file(SHA256 "${AIME_NVML_INCLUDE_DIR}/nvml.h" AIME_ACTUAL_NVML_HEADER_SHA256)
    if(NOT AIME_ACTUAL_NVML_HEADER_SHA256 STREQUAL AIME_NVML_HEADER_SHA256)
        message(FATAL_ERROR "NVML header does not match the adopted toolchain lock")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${AIME_NVML_INCLUDE_DIR}/nvml.h")
    set(AIME_SDK_ROOT "D:/deps/TensorRT RTX" CACHE PATH "Locked GPU build SDK")
    set(AIME_ORT_ROOT "${AIME_SDK_ROOT}/onnxruntime-win-x64-1.25.1" CACHE PATH "Frozen ORT SDK")
    set(CUDAToolkit_ROOT "${AIME_SDK_ROOT}/CUDA 12.9" CACHE PATH "Frozen CUDA SDK")
    set(OpenCV_DIR "D:/deps/opencv/opencv/build" CACHE PATH "Frozen OpenCV SDK")
    set(CMAKE_CUDA_COMPILER "${CUDAToolkit_ROOT}/bin/nvcc.exe" CACHE FILEPATH "Locked CUDA compiler")
    set(CMAKE_CUDA_STANDARD 17)
    set(CMAKE_CUDA_STANDARD_REQUIRED ON)
    enable_language(CUDA)
    find_package(OpenCV 4.13.0 EXACT REQUIRED)
    find_package(CUDAToolkit 12.9 REQUIRED)
    if(NOT EXISTS "${AIME_ORT_ROOT}/include/onnxruntime_cxx_api.h"
            OR NOT EXISTS "${AIME_ORT_ROOT}/lib/onnxruntime.lib")
        message(FATAL_ERROR "Frozen ORT 1.25.1 build SDK is required")
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}"
        "-DCONTRACT_FILE=${AIME_MODEL_CONTRACT}"
        "-DAIME_PROJECT_ROOT=${AIME_PROJECT_ROOT}"
        "-DTRACKING_PARAMETERS_FILE=${AIME_TRACKING_PARAMETERS}"
        "-DOUTPUT_FILE=${AIME_GENERATED_MODEL_CONTRACT}"
        -P "${PROJECT_SOURCE_DIR}/cmake/ValidateModelContract.cmake"
        COMMAND_ERROR_IS_FATAL ANY)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${AIME_MODEL_CONTRACT}" cmake/ValidateModelContract.cmake include/GeneratedModelContract.hpp.in)
    set_source_files_properties(src/ModelContract.cpp PROPERTIES
        OBJECT_DEPENDS "${AIME_GENERATED_MODEL_CONTRACT}")
    include(cmake/GenerateInferenceInputs.cmake)
    aime_generate_inference_inputs()
    set(AIME_CORE_SOURCES
        src/main.cpp src/AimRegionPolicy.cpp src/AimRuntime.cpp src/CoordinateTransform.cpp
        src/DebugPreviewTypes.cpp src/DebugPreviewSlot.cpp src/DebugPreviewRenderer.cpp
        src/Win32PreviewWindow.cpp src/FramePipeline.cpp src/GlobalMotionEstimator.cpp
        src/HotkeyManager.cpp src/HotkeyVoice.cpp src/autoAim.cpp src/RuntimeControl.cpp src/RawInputMonitor.cpp
        src/ModelContract.cpp src/detector/Detector.cpp src/detector/EndToEndTopK300Adapter.cpp
        src/detector/OnnxDetector.cpp src/detector/CudaTensorPipeline.cu
        src/GameSettings.cpp src/ScreenCapture.cpp src/MouseController.cpp)
    add_subdirectory("${AIME_PROJECT_ROOT}/shared/third_party/CLI11"
        "${CMAKE_BINARY_DIR}/third_party/CLI11" EXCLUDE_FROM_ALL)
    add_executable(AIMeCore ${AIME_CORE_SOURCES} src/CoreHardwareIdentity.cpp include/CoreHardwareIdentity.hpp
        src/CoreRuntime.cpp include/CoreRuntime.hpp)
    aime_pe_resources(AIMeCore core)
    target_include_directories(AIMeCore PRIVATE ${OpenCV_INCLUDE_DIRS}
        "${AIME_NVML_INCLUDE_DIR}"
        "${PROJECT_SOURCE_DIR}/deps/IbInputSimulator"
        "${AIME_ORT_ROOT}/include" "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
    target_link_libraries(AIMeCore PRIVATE aime_config aime_runtime ${OpenCV_LIBS}
        CLI11::CLI11 d3d11 dxgi winmm Ws2_32 User32 Bcrypt Version Sapi Ole32
        "${AIME_ORT_ROOT}/lib/onnxruntime.lib" CUDA::cudart_static delayimp)
    target_link_options(AIMeCore PRIVATE "/DELAYLOAD:onnxruntime.dll" "/DELAYLOAD:opencv_world4130.dll")
    set_target_properties(AIMeCore PROPERTIES CUDA_ARCHITECTURES 89
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/core")
    aime_compile_options(AIMeCore)
    aime_component_metadata(AIMeCore core)
    if(BUILD_TESTING AND AIME_BUILD_DESKTOP)
        add_test(NAME SigningMetadataTests
            COMMAND "${AIME_RUNTIME_ROOT}/python/python.exe" -I -B -X utf8
                "${PROJECT_SOURCE_DIR}/tests/SigningMetadataTests.py"
                --desktop "$<TARGET_FILE:AIMeDesktop>" --core "$<TARGET_FILE:AIMeCore>")
        set_tests_properties(SigningMetadataTests PROPERTIES RUN_SERIAL TRUE TIMEOUT 90)
        add_test(NAME SignaturePolicyTests
            COMMAND "${AIME_RUNTIME_ROOT}/python/python.exe" -I -B -X utf8
                "${PROJECT_SOURCE_DIR}/tests/SignatureTests.py" SignaturePolicyTests)
        set_tests_properties(SignaturePolicyTests PROPERTIES RUN_SERIAL TRUE TIMEOUT 90)
    endif()
    if(DEFINED AIME_CANDIDATE_ID)
        install(TARGETS AIMeCore
            RUNTIME DESTINATION core
            COMPONENT Runtime)
    endif()
    if(AIME_COPY_RUNTIME_DLLS)
        set(AIME_CORE_DLLS "${AIME_RUNTIME_ROOT}/opencv/bin/opencv_world4130.dll"
            "${AIME_RUNTIME_ROOT}/IbInputSimulator.dll"
            "${AIME_RUNTIME_ROOT}/onnxruntime-win-x64-1.25.1/lib/onnxruntime.dll"
            "${AIME_RUNTIME_ROOT}/onnxruntime-win-x64-1.25.1/lib/onnxruntime_providers_shared.dll"
            "${AIME_RUNTIME_ROOT}/CUDA 12.9/bin/cudart64_12.dll")
        file(GLOB AIME_RTX_DLLS "${AIME_RUNTIME_ROOT}/TensorRT-RTX-EP-ABI-v0.3.0-cu12/*.dll")
        foreach(dll IN LISTS AIME_CORE_DLLS AIME_RTX_DLLS)
            add_custom_command(TARGET AIMeCore POST_BUILD COMMAND "${CMAKE_COMMAND}"
                -E copy_if_different "${dll}" "$<TARGET_FILE_DIR:AIMeCore>" VERBATIM)
        endforeach()
    endif()
    if(BUILD_TESTING)
        enable_testing()
        include(cmake/CoreTests.cmake)
    endif()
endif()
