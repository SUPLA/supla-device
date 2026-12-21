# Include from the board before selecting SDK components and loading project.cmake.
if(CMAKE_PROJECT_INCLUDE_BEFORE AND NOT CMAKE_PROJECT_INCLUDE_BEFORE STREQUAL
        "${CMAKE_BINARY_DIR}/.supla-tools/cmake-overrides/sdkconfig.cmake")
    # An isolated supla-idf build already supplied its configuration.
    return()
endif()

get_filename_component(SUPLA_TOOLS_PATH "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
if(NOT PYTHON)
    find_program(PYTHON NAMES python3 REQUIRED)
endif()

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "PYTHONPATH=${SUPLA_TOOLS_PATH}/src"
        "${PYTHON}" -B -m supla_tools.native_debug "${CMAKE_BINARY_DIR}"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    RESULT_VARIABLE _supla_status
    OUTPUT_VARIABLE _supla_settings
    ERROR_VARIABLE _supla_error
)
if(NOT _supla_status STREQUAL "0")
    string(STRIP "${_supla_error}" _supla_error)
    message(FATAL_ERROR "Could not prepare SUPLA debug configuration: ${_supla_error}")
endif()

foreach(_supla_var IN ITEMS IDF_TARGET SDKCONFIG SDKCONFIG_DEFAULTS
        SUPLA_FLASH_ENCRYPTION SUPLA_CERTIFICATE_BUNDLE CMAKE_PROJECT_INCLUDE_BEFORE)
    string(JSON ${_supla_var} GET "${_supla_settings}" "${_supla_var}")
endforeach()
string(JSON _supla_device_path GET "${_supla_settings}" SUPLA_DEVICE_PATH)
set(ENV{SUPLA_DEVICE_PATH} "${_supla_device_path}")
set(SUPLA_IDF_TARGET "${IDF_TARGET}")
set(SUPLA_BUILD_PROFILE debug)
string(JSON _supla_inputs GET "${_supla_settings}" configure_inputs)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    ${_supla_inputs}
    "${SUPLA_TOOLS_PATH}/src/supla_tools/native_debug.py"
    "${SUPLA_TOOLS_PATH}/src/supla_tools/build.py"
    "${SUPLA_TOOLS_PATH}/src/supla_tools/development.py"
    "${SUPLA_TOOLS_PATH}/src/supla_tools/manifest.py"
    "${SUPLA_TOOLS_PATH}/src/supla_tools/project.py"
    "${SUPLA_TOOLS_PATH}/src/supla_tools/sdkconfig.py"
    "${SUPLA_TOOLS_PATH}/src/supla_tools/sdkconfig_normalize.py"
)
