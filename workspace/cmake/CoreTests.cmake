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
        src/HotkeyVoice.cpp
        src/autoAim.cpp
        src/detector/Detector.cpp
        src/ModelContract.cpp
        src/GameSettings.cpp
        src/RuntimeControl.cpp
        src/RawInputMonitor.cpp
        src/ScreenCapture.cpp
        src/detector/EndToEndTopK300Adapter.cpp
)

target_include_directories(AimRuntimeTests PRIVATE
        ${PROJECT_SOURCE_DIR}/deps/IbInputSimulator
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
        Sapi
        Ole32
)

add_test(NAME AimRuntimeTests COMMAND AimRuntimeTests)

get_target_property(key_tracking_test_sources AimRuntimeTests SOURCES)
list(REMOVE_ITEM key_tracking_test_sources tests/AimRuntimeTests.cpp)
add_executable(KeyTrackingTests tests/KeyTrackingTests.cpp ${key_tracking_test_sources})
target_include_directories(KeyTrackingTests PRIVATE
    ${PROJECT_SOURCE_DIR}/deps/IbInputSimulator ${OpenCV_INCLUDE_DIRS}
    ${AIME_NLOHMANN_JSON_INCLUDE_DIR} ${PROJECT_SOURCE_DIR}/include ${AIME_GENERATED_INCLUDE_DIR})
target_link_libraries(KeyTrackingTests PRIVATE ${OpenCV_LIBS} d3d11 dxgi Ws2_32 User32 Gdi32 Bcrypt Sapi Ole32)
add_test(NAME KeyTrackingTests COMMAND KeyTrackingTests)

add_executable(HotkeyVoiceTests tests/HotkeyVoiceTests.cpp src/HotkeyVoice.cpp)
target_include_directories(HotkeyVoiceTests PRIVATE "${PROJECT_SOURCE_DIR}/include")
target_link_libraries(HotkeyVoiceTests PRIVATE aime_runtime aime_config Sapi Ole32)
aime_compile_options(HotkeyVoiceTests)
set_target_properties(HotkeyVoiceTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
add_test(NAME HotkeyVoiceTests COMMAND HotkeyVoiceTests)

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
target_include_directories(ModelContractTests PRIVATE "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
add_test(NAME ModelContractTests COMMAND ModelContractTests)

add_executable(CorePathContractTests tests/CorePathContractTests.cpp src/ModelContract.cpp)
target_include_directories(CorePathContractTests PRIVATE "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
target_link_libraries(CorePathContractTests PRIVATE aime_config aime_runtime)
target_compile_definitions(CorePathContractTests PRIVATE
    "AIME_CORE_PATH_FIXTURE_ROOT=\"${CMAKE_BINARY_DIR}/core-path-fixtures\"")
aime_compile_options(CorePathContractTests)
set_target_properties(CorePathContractTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
add_test(NAME CorePathContractTests COMMAND CorePathContractTests)
add_executable(MouseControllerTests tests/MouseControllerTests.cpp src/MouseController.cpp)
target_include_directories(MouseControllerTests PRIVATE "${PROJECT_SOURCE_DIR}/include"
    "${PROJECT_SOURCE_DIR}/deps/IbInputSimulator")
target_link_libraries(MouseControllerTests PRIVATE aime_runtime aime_config User32)
target_compile_definitions(MouseControllerTests PRIVATE
    AIME_MOUSE_CONTROLLER_TESTING
    "AIME_TEST_INVALID_INPUT_LIBRARY=\"${PROJECT_SOURCE_DIR}/LICENSE\""
    "AIME_TEST_INPUT_LIBRARY=\"${AIME_RUNTIME_ROOT}/IbInputSimulator.dll\"")
aime_compile_options(MouseControllerTests)
set_target_properties(MouseControllerTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
add_test(NAME MouseControllerTests COMMAND MouseControllerTests)
add_executable(CoreInferenceInputsTests tests/CoreInferenceInputsTests.cpp)
target_link_libraries(CoreInferenceInputsTests PRIVATE aime_runtime aime_config)
target_include_directories(CoreInferenceInputsTests PRIVATE "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
target_compile_definitions(CoreInferenceInputsTests PRIVATE
    "AIME_INFERENCE_WORKSPACE=\"${PROJECT_SOURCE_DIR}\""
    "AIME_INFERENCE_RUNTIME=\"${AIME_RUNTIME_ROOT}\"")
aime_compile_options(CoreInferenceInputsTests)
set_target_properties(CoreInferenceInputsTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
add_test(NAME CoreInferenceInputsTests COMMAND CoreInferenceInputsTests)
add_test(NAME CoreContextBoundaryTests
    COMMAND "${AIME_RUNTIME_ROOT}/python/python.exe" -I -B -X utf8
        "${PROJECT_SOURCE_DIR}/tests/CoreContextTests.py" --build-dir "${CMAKE_BINARY_DIR}")

add_executable(CoreHardwareProbe tests/CoreHardwareProbe.cpp src/CoreHardwareIdentity.cpp)
target_include_directories(CoreHardwareProbe PRIVATE "${PROJECT_SOURCE_DIR}/include"
    "${AIME_NVML_INCLUDE_DIR}" "${AIME_NLOHMANN_JSON_INCLUDE_DIR}")
target_link_libraries(CoreHardwareProbe PRIVATE aime_runtime Psapi)
target_compile_definitions(CoreHardwareProbe PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
aime_compile_options(CoreHardwareProbe)
set_target_properties(CoreHardwareProbe PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")

add_executable(TrackingConfigTests
        tests/TrackingConfigTests.cpp
        src/AimRegionPolicy.cpp
)
target_include_directories(TrackingConfigTests PRIVATE
        ${PROJECT_SOURCE_DIR}/include
        ${AIME_GENERATED_INCLUDE_DIR}
)
target_link_libraries(TrackingConfigTests PRIVATE Bcrypt)
add_test(NAME TrackingConfigTests COMMAND TrackingConfigTests)

set(Python3_EXECUTABLE "${AIME_RUNTIME_ROOT}/python/python.exe")
set(Python3_Interpreter_FOUND FALSE)
if(EXISTS "${Python3_EXECUTABLE}")
    set(Python3_Interpreter_FOUND TRUE)
endif()
if(Python3_Interpreter_FOUND)
    add_test(
        NAME CompatibilityChecksTests
        COMMAND "${Python3_EXECUTABLE}" -I -B -X utf8
                "${PROJECT_SOURCE_DIR}/tests/CompatibilityChecksTests.py"
    )
    set_tests_properties(CompatibilityChecksTests PROPERTIES TIMEOUT 30 LABELS compatibility)
    add_test(
        NAME TrackingProfileTests
        COMMAND "${Python3_EXECUTABLE}"
                "${PROJECT_SOURCE_DIR}/tests/TrackingProfileTests.py"
    )
    set_tests_properties(TrackingProfileTests PROPERTIES
        ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
    add_test(
        NAME RuntimeCliContractTests
        COMMAND "${Python3_EXECUTABLE}" -I -B -X utf8
                "${PROJECT_SOURCE_DIR}/tests/CoreContextTests.py"
                --build-dir "${CMAKE_BINARY_DIR}" --cli-contract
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


foreach(test_target IN ITEMS AimRuntimeTests KeyTrackingTests CoordinateTransformTests DebugPreviewTests ModelContractTests TrackingConfigTests)
    target_link_libraries(${test_target} PRIVATE aime_config aime_runtime)
    aime_compile_options(${test_target})
    set_target_properties(${test_target} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
endforeach()
