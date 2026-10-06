function(aime_component_metadata target component)
    get_target_property(sources ${target} SOURCES)
    get_target_property(source_directory ${target} SOURCE_DIR)
    set(source_inputs)
    foreach(source IN LISTS sources)
        if(NOT IS_ABSOLUTE "${source}")
            set(source "${source_directory}/${source}")
        endif()
        list(APPEND source_inputs "${source}")
    endforeach()
    if(component STREQUAL "core")
        file(GLOB_RECURSE headers CONFIGURE_DEPENDS
            "${PROJECT_SOURCE_DIR}/include/*.hpp" "${PROJECT_SOURCE_DIR}/include/*.h")
    else()
        set(headers "${PROJECT_SOURCE_DIR}/include/TrackingConfig.hpp" "${PROJECT_SOURCE_DIR}/include/ProfileCodec.hpp")
    endif()
    set(inputs ${source_inputs} ${headers}
        cmake/PeResources.cmake resources/VersionInfo.rc.in resources/AIMe.ico
        src/TrackingConfig.cpp src/ProfileCodec.cpp common/BuildInfo.cpp common/BuildInfo.hpp
        common/RuntimeContext.cpp common/RuntimeContext.hpp
        common/RuntimeLog.cpp common/RuntimeLog.hpp
        common/CoreInstance.cpp common/CoreInstance.hpp
        common/CacheCompatibility.cpp common/CacheCompatibility.hpp common/JsonSupport.hpp common/WindowsPath.hpp
        contracts/RuntimeContext.schema.json contracts/MODEL_CONTRACT.json contracts/TRACKING_PARAMETERS.json
        defaults/settings.template.json defaults/profile.template.json
        CMakeLists.txt include/GeneratedProjectConfig.hpp.in include/GeneratedTrackingConfig.hpp.in
        cmake/GenerateTrackingConfig.cmake cmake/ComponentMetadata.cmake cmake/WriteComponentMetadata.cmake)
    file(GLOB_RECURSE log_dependency_inputs CONFIGURE_DEPENDS
        "${AIME_PROJECT_ROOT}/shared/third_party/spdlog/include/*"
        "${AIME_PROJECT_ROOT}/shared/third_party/spdlog/src/*")
    list(APPEND inputs ${log_dependency_inputs}
        "${AIME_PROJECT_ROOT}/shared/third_party/spdlog/CMakeLists.txt"
        "${AIME_PROJECT_ROOT}/shared/third_party/CMakeLists.txt")
    if(component STREQUAL "desktop")
        list(APPEND inputs "${AIME_PROJECT_ROOT}/shared/native-dependencies.lock.json"
            resources/Desktop.manifest desktop/CMakeLists.txt desktop/resources/theme.qss contracts/DesktopSettings.schema.json)
    else()
        list(APPEND inputs ${AIME_INFERENCE_SOURCE_FILES} "${AIME_PROJECT_ROOT}/shared/r2.lock.json" MODEL_CONTRACT.json
            resources/Core.manifest common/InferenceSources.inc include/GeneratedInferenceInputs.hpp.in cmake/GenerateInferenceInputs.cmake
            include/GeneratedCoreIdentity.hpp.in benchmark/contracts/registry.json
            benchmark/contracts/samples/1.0.0/definition.json
            cmake/ValidateModelContract.cmake include/GeneratedModelContract.hpp.in)
    endif()
    set(AIME_INPUT_JSON "{\"schema_version\":1,\"files\":{},\"toolchain\":{}}")
    foreach(input IN LISTS inputs)
        if(NOT IS_ABSOLUTE "${input}")
            set(input "${PROJECT_SOURCE_DIR}/${input}")
        endif()
        cmake_path(IS_PREFIX CMAKE_BINARY_DIR "${input}" NORMALIZE generated_input)
        if(generated_input)
            continue()
        endif()
        if(EXISTS "${input}" AND NOT IS_DIRECTORY "${input}")
            file(RELATIVE_PATH relative "${AIME_PROJECT_ROOT}" "${input}")
            file(SHA256 "${input}" digest)
            string(JSON AIME_INPUT_JSON SET "${AIME_INPUT_JSON}" files "${relative}" "\"${digest}\"")
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${input}")
        endif()
    endforeach()
    file(READ "${AIME_PROJECT_ROOT}/shared/toolchain.lock.json" tools)
    set(tool_fields msvc cmake ninja windows_sdk)
    if(component STREQUAL "desktop")
        list(APPEND tool_fields qt)
    else()
        list(APPEND tool_fields cuda opencv nvml_headers)
    endif()
    foreach(field IN LISTS tool_fields)
        string(JSON value GET "${tools}" tools "${field}")
        string(JSON AIME_INPUT_JSON SET "${AIME_INPUT_JSON}" toolchain "${field}" "${value}")
    endforeach()
    string(JSON AIME_INPUT_JSON SET "${AIME_INPUT_JSON}" component "\"${component}\"")
    string(JSON AIME_INPUT_JSON SET "${AIME_INPUT_JSON}" app_version "\"${AIME_VERSION}\"")
    string(JSON AIME_INPUT_JSON SET "${AIME_INPUT_JSON}" runtime "\"${AIME_RUNTIME_ID}\"")
    string(JSON AIME_INPUT_JSON SET "${AIME_INPUT_JSON}" build_type "\"${CMAKE_BUILD_TYPE}\"")
    string(JSON AIME_INPUT_JSON SET "${AIME_INPUT_JSON}" cxx_flags "\"${CMAKE_CXX_FLAGS_RELEASE}\"")
    if(component STREQUAL "core")
        string(SHA256 cuda_flags "${CMAKE_CUDA_FLAGS_RELEASE};89;17")
        string(JSON AIME_INPUT_JSON SET "${AIME_INPUT_JSON}" cuda_flags "\"${cuda_flags}\"")
    endif()
    set(manifest "${CMAKE_BINARY_DIR}/metadata/${component}.inputs.json")
    configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/ComponentInputs.json.in" "${manifest}" @ONLY NEWLINE_STYLE LF)
    if(component STREQUAL "core")
        file(SHA256 "${manifest}" AIME_ADOPTED_CORE_COMPONENT_ID)
        file(READ "${AIME_PROJECT_ROOT}/shared/r2.lock.json" runtime_lock)
        string(JSON AIME_ADOPTED_INPUT_LIBRARY_SHA256 GET "${runtime_lock}" files "shared/runtime/r2/IbInputSimulator.dll" sha256)
        file(READ "${PROJECT_SOURCE_DIR}/benchmark/contracts/registry.json" registry)
        string(JSON family GET "${registry}" entries 0 family)
        if(NOT family STREQUAL "samples")
            message(FATAL_ERROR "Samples capability must come from the adopted Benchmark registry")
        endif()
        string(JSON samples_schema GET "${registry}" entries 0 schema)
        string(JSON samples_version GET "${registry}" entries 0 schema_version)
        string(JSON samples_definition_sha256 GET "${registry}" entries 0 definition_sha256)
        set(AIME_ADOPTED_CAPTURE_CAPABILITIES
            "{\"schema\":\"aime.v2.capture-capabilities.v1\",\"samples_schema\":\"${samples_schema}\",\"samples_version\":\"${samples_version}\",\"samples_definition_sha256\":\"${samples_definition_sha256}\",\"commands\":[\"get_status\",\"start_tracking_trace\",\"stop_tracking_trace\",\"drain_tracking_trace\",\"drain_acquisition_trace\",\"drain_raw_input_trace\"]}")
        configure_file("${PROJECT_SOURCE_DIR}/include/GeneratedCoreIdentity.hpp.in"
            "${AIME_GENERATED_INCLUDE_DIR}/GeneratedCoreIdentity.hpp" @ONLY)
    endif()
    # Only this executable relinks when its adopted input fingerprint changes.
    set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${manifest}")
    get_target_property(output ${target} RUNTIME_OUTPUT_DIRECTORY)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" "-DROOT=${AIME_PROJECT_ROOT}"
            "-DMANIFEST=${manifest}" "-DARTIFACT=$<TARGET_FILE:${target}>"
            "-DOUTPUT=${output}/${target}.build.json"
            -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/WriteComponentMetadata.cmake"
        BYPRODUCTS "${output}/${target}.build.json"
        VERBATIM)
endfunction()
