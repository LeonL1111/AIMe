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
    file(GLOB headers CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/include/*.hpp")
    set(inputs ${source_inputs} ${headers} src/TrackingConfig.cpp common/BuildInfo.cpp common/BuildInfo.hpp
        common/RuntimeContext.cpp common/RuntimeContext.hpp
        common/CacheCompatibility.cpp common/CacheCompatibility.hpp common/JsonSupport.hpp common/WindowsPath.hpp
        contracts/RuntimeContext.schema.json contracts/MODEL_CONTRACT.json contracts/TRACKING_PARAMETERS.json
        defaults/settings.template.json defaults/profile.template.json
        CMakeLists.txt include/GeneratedProjectConfig.hpp.in include/GeneratedTrackingConfig.hpp.in
        cmake/GenerateTrackingConfig.cmake cmake/ComponentMetadata.cmake cmake/WriteComponentMetadata.cmake)
    if(component STREQUAL "desktop")
        list(APPEND inputs "${AIME_PROJECT_ROOT}/shared/native-dependencies.lock.json"
            desktop/CMakeLists.txt desktop/resources/theme.qss)
    else()
        list(APPEND inputs ${AIME_INFERENCE_SOURCE_FILES} "${AIME_PROJECT_ROOT}/shared/r2.lock.json" MODEL_CONTRACT.json
            common/InferenceSources.inc include/GeneratedInferenceInputs.hpp.in cmake/GenerateInferenceInputs.cmake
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
    configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/ComponentInputs.json.in" "${manifest}" @ONLY)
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
