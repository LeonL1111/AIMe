if(NOT DEFINED TRACKING_PARAMETERS_FILE OR TRACKING_PARAMETERS_FILE STREQUAL "")
    message(FATAL_ERROR "TRACKING_PARAMETERS_FILE is required")
endif()
if(NOT DEFINED OUTPUT_FILE OR OUTPUT_FILE STREQUAL "")
    message(FATAL_ERROR "OUTPUT_FILE is required")
endif()
if(NOT EXISTS "${TRACKING_PARAMETERS_FILE}")
    message(FATAL_ERROR
        "tracking parameter manifest is missing: ${TRACKING_PARAMETERS_FILE}")
endif()

file(READ "${TRACKING_PARAMETERS_FILE}" TRACKING_JSON)

function(tracking_json_get output)
    string(JSON value ERROR_VARIABLE error GET "${TRACKING_JSON}" ${ARGN})
    if(NOT error STREQUAL "NOTFOUND")
        message(FATAL_ERROR
            "invalid tracking parameter field '${ARGN}': ${error}")
    endif()
    set(${output} "${value}" PARENT_SCOPE)
endfunction()

function(cpp_escape output input)
    set(value "${input}")
    string(REPLACE "\\" "\\\\" value "${value}")
    string(REPLACE "\"" "\\\"" value "${value}")
    string(REPLACE "\r" "\\r" value "${value}")
    string(REPLACE "\n" "\\n" value "${value}")
    set(${output} "${value}" PARENT_SCOPE)
endfunction()

function(json_array_join output)
    string(JSON count ERROR_VARIABLE error LENGTH "${TRACKING_JSON}" ${ARGN})
    if(NOT error STREQUAL "NOTFOUND")
        message(FATAL_ERROR "invalid tracking array '${ARGN}': ${error}")
    endif()
    set(values)
    if(count GREATER 0)
        math(EXPR last "${count} - 1")
        foreach(index RANGE 0 ${last})
            tracking_json_get(value ${ARGN} ${index})
            list(APPEND values "${value}")
        endforeach()
    endif()
    string(JOIN "|" joined ${values})
    set(${output} "${joined}" PARENT_SCOPE)
endfunction()

tracking_json_get(TRACKING_SCHEMA schema)
tracking_json_get(TRACKING_VERSION version)
tracking_json_get(DECLARED_PARAMETER_COUNT parameter_count)
if(NOT TRACKING_SCHEMA STREQUAL "aimer.v1.23.tracking-parameters.v1")
    message(FATAL_ERROR "tracking parameter schema must be aimer.v1.23.tracking-parameters.v1")
endif()
if(NOT TRACKING_VERSION STREQUAL "v1.23")
    message(FATAL_ERROR "tracking parameter version must be v1.23")
endif()

string(JSON MODULE_COUNT ERROR_VARIABLE module_count_error
    LENGTH "${TRACKING_JSON}" module_definitions)
if(NOT module_count_error STREQUAL "NOTFOUND")
    message(FATAL_ERROR "module_definitions must be an array: ${module_count_error}")
endif()
set(MODULE_DEFINITION_ROWS "")
if(MODULE_COUNT GREATER 0)
    math(EXPR MODULE_LAST "${MODULE_COUNT} - 1")
    foreach(index RANGE 0 ${MODULE_LAST})
        tracking_json_get(MODULE_ID module_definitions ${index} id)
        tracking_json_get(MODULE_LABEL module_definitions ${index} label_zh)
        tracking_json_get(MODULE_EDITABLE module_definitions ${index} editable)
        cpp_escape(MODULE_ID_ESCAPED "${MODULE_ID}")
        cpp_escape(MODULE_LABEL_ESCAPED "${MODULE_LABEL}")
        if(MODULE_EDITABLE)
            set(MODULE_EDITABLE_LITERAL "true")
        else()
            set(MODULE_EDITABLE_LITERAL "false")
        endif()
        string(APPEND MODULE_DEFINITION_ROWS
            "    {\"${MODULE_ID_ESCAPED}\", \"${MODULE_LABEL_ESCAPED}\", ${MODULE_EDITABLE_LITERAL}},\n")
    endforeach()
endif()

string(JSON PARAMETER_COUNT ERROR_VARIABLE parameter_count_error
    LENGTH "${TRACKING_JSON}" parameter_entries)
if(NOT parameter_count_error STREQUAL "NOTFOUND")
    message(FATAL_ERROR "parameter_entries must be an array: ${parameter_count_error}")
endif()
if(NOT PARAMETER_COUNT EQUAL DECLARED_PARAMETER_COUNT)
    message(FATAL_ERROR
        "parameter_count ${DECLARED_PARAMETER_COUNT} does not match ${PARAMETER_COUNT} entries")
endif()

set(PARAMETER_DEFINITION_ROWS "")
set(DEFAULT_PROFILE_CANONICAL "")
if(PARAMETER_COUNT GREATER 0)
    math(EXPR PARAMETER_LAST "${PARAMETER_COUNT} - 1")
    foreach(index RANGE 0 ${PARAMETER_LAST})
        foreach(field IN ITEMS name label_zh module type default unit hot_reload
                               reset_scope coordinate_space read_only source
                               conversion_reason audit_status)
            tracking_json_get(PARAM_${field} parameter_entries ${index} ${field})
        endforeach()
        if(PARAM_type STREQUAL "boolean")
            if(PARAM_default)
                set(PARAM_DEFAULT_LITERAL "true")
            else()
                set(PARAM_DEFAULT_LITERAL "false")
            endif()
            set(PARAM_MIN "")
            set(PARAM_MAX "")
            set(PARAM_STEP "")
        elseif(PARAM_type STREQUAL "integer" OR PARAM_type STREQUAL "float")
            set(PARAM_DEFAULT_LITERAL "${PARAM_default}")
            tracking_json_get(PARAM_MIN parameter_entries ${index} min)
            tracking_json_get(PARAM_MAX parameter_entries ${index} max)
            tracking_json_get(PARAM_STEP parameter_entries ${index} step)
        else()
            message(FATAL_ERROR
                "parameter_entries[${index}].type is unsupported: ${PARAM_type}")
        endif()
        if(PARAM_hot_reload)
            set(PARAM_HOT_RELOAD "true")
        else()
            set(PARAM_HOT_RELOAD "false")
        endif()
        if(PARAM_read_only)
            set(PARAM_READ_ONLY "true")
        else()
            set(PARAM_READ_ONLY "false")
        endif()
        json_array_join(PARAM_CONSTRAINTS parameter_entries ${index} constraints)
        foreach(field IN ITEMS name label_zh module type unit reset_scope
                               coordinate_space source conversion_reason audit_status)
            cpp_escape(PARAM_${field}_ESCAPED "${PARAM_${field}}")
        endforeach()
        cpp_escape(PARAM_CONSTRAINTS_ESCAPED "${PARAM_CONSTRAINTS}")
        string(APPEND PARAMETER_DEFINITION_ROWS
            "    {\"${PARAM_name_ESCAPED}\", \"${PARAM_label_zh_ESCAPED}\", "
            "\"${PARAM_module_ESCAPED}\", \"${PARAM_type_ESCAPED}\", "
            "\"${PARAM_DEFAULT_LITERAL}\", \"${PARAM_MIN}\", \"${PARAM_MAX}\", "
            "\"${PARAM_STEP}\", \"${PARAM_unit_ESCAPED}\", ${PARAM_HOT_RELOAD}, "
            "\"${PARAM_reset_scope_ESCAPED}\", \"${PARAM_coordinate_space_ESCAPED}\", "
            "\"${PARAM_CONSTRAINTS_ESCAPED}\", ${PARAM_READ_ONLY}, "
            "\"${PARAM_source_ESCAPED}\", \"${PARAM_conversion_reason_ESCAPED}\", "
            "\"${PARAM_audit_status_ESCAPED}\"},\n")
        string(APPEND DEFAULT_PROFILE_CANONICAL
            "${PARAM_name}=${PARAM_DEFAULT_LITERAL}\n")
    endforeach()
endif()

string(JSON CONSTRAINT_COUNT ERROR_VARIABLE constraint_count_error
    LENGTH "${TRACKING_JSON}" cross_field_constraints)
if(NOT constraint_count_error STREQUAL "NOTFOUND")
    message(FATAL_ERROR
        "cross_field_constraints must be an array: ${constraint_count_error}")
endif()
set(CONSTRAINT_DEFINITION_ROWS "")
if(CONSTRAINT_COUNT GREATER 0)
    math(EXPR CONSTRAINT_LAST "${CONSTRAINT_COUNT} - 1")
    foreach(index RANGE 0 ${CONSTRAINT_LAST})
        tracking_json_get(CONSTRAINT_ID cross_field_constraints ${index} id)
        tracking_json_get(CONSTRAINT_TYPE cross_field_constraints ${index} type)
        tracking_json_get(CONSTRAINT_RULE cross_field_constraints ${index} rule)
        json_array_join(CONSTRAINT_PARAMETERS
            cross_field_constraints ${index} parameters)
        if(CONSTRAINT_TYPE STREQUAL "sum_equals" OR
           CONSTRAINT_TYPE STREQUAL "greater_equal")
            tracking_json_get(CONSTRAINT_VALUE
                cross_field_constraints ${index} value)
        else()
            set(CONSTRAINT_VALUE "")
        endif()
        foreach(field IN ITEMS CONSTRAINT_ID CONSTRAINT_TYPE
                               CONSTRAINT_PARAMETERS CONSTRAINT_RULE)
            cpp_escape(${field}_ESCAPED "${${field}}")
        endforeach()
        string(APPEND CONSTRAINT_DEFINITION_ROWS
            "    {\"${CONSTRAINT_ID_ESCAPED}\", \"${CONSTRAINT_TYPE_ESCAPED}\", "
            "\"${CONSTRAINT_PARAMETERS_ESCAPED}\", \"${CONSTRAINT_VALUE}\", "
            "\"${CONSTRAINT_RULE_ESCAPED}\"},\n")
    endforeach()
endif()

file(SHA256 "${TRACKING_PARAMETERS_FILE}" TRACKING_PARAMETERS_SHA256)
string(TOUPPER "${TRACKING_PARAMETERS_SHA256}" TRACKING_PARAMETERS_SHA256)
string(SHA256 DEFAULT_PROFILE_SHA256 "${DEFAULT_PROFILE_CANONICAL}")
string(TOUPPER "${DEFAULT_PROFILE_SHA256}" DEFAULT_PROFILE_SHA256)
get_filename_component(OUTPUT_DIRECTORY "${OUTPUT_FILE}" DIRECTORY)
file(MAKE_DIRECTORY "${OUTPUT_DIRECTORY}")
configure_file(
    "${CMAKE_CURRENT_LIST_DIR}/../include/GeneratedTrackingConfig.hpp.in"
    "${OUTPUT_FILE}"
    @ONLY
    NEWLINE_STYLE LF)
