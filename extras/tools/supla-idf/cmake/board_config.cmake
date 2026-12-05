#[[Common ESP-IDF sdkconfig layer selection for SUPLA boards.

Include this file from a product CMakeLists.txt before ESP-IDF's
project.cmake.  It only sets IDF_TARGET and SDKCONFIG_DEFAULTS; it does not
alter source files or provisioning settings.
]]

include_guard(GLOBAL)

foreach(_supla_setting IN ITEMS SUPLA_BOARD_DEFAULTS SUPLA_BOARD_PRODUCTION_DEFAULTS SUPLA_CERTIFICATE_BUNDLE)
    if(NOT DEFINED ${_supla_setting} AND DEFINED ENV{${_supla_setting}})
        set(${_supla_setting} "$ENV{${_supla_setting}}")
    endif()
endforeach()

if(NOT DEFINED SUPLA_TOOLS_PATH)
    if(DEFINED ENV{SUPLA_TOOLS_PATH})
        set(SUPLA_TOOLS_PATH "$ENV{SUPLA_TOOLS_PATH}")
    else()
        get_filename_component(SUPLA_TOOLS_PATH "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
    endif()
endif()

if(NOT DEFINED SUPLA_IDF_TARGET OR SUPLA_IDF_TARGET STREQUAL "")
    message(FATAL_ERROR "SUPLA_IDF_TARGET must be set before including board_config.cmake")
endif()
if(NOT SUPLA_IDF_TARGET MATCHES "^(esp32|esp32c2|esp32c3|esp32c6)$")
    message(FATAL_ERROR "Unsupported SUPLA_IDF_TARGET: ${SUPLA_IDF_TARGET}")
endif()

if(NOT DEFINED SUPLA_BUILD_PROFILE)
    set(SUPLA_BUILD_PROFILE "debug")
endif()
if(NOT SUPLA_BUILD_PROFILE MATCHES "^(debug|release|release_logs)$")
    message(FATAL_ERROR "Unsupported SUPLA_BUILD_PROFILE: ${SUPLA_BUILD_PROFILE}")
endif()

include("${SUPLA_TOOLS_PATH}/cmake/release_logging.cmake")

if(NOT DEFINED SUPLA_FLASH_ENCRYPTION)
    set(SUPLA_FLASH_ENCRYPTION ON)
endif()
set(IDF_TARGET "${SUPLA_IDF_TARGET}")

set(_supla_sdkconfig_dir "${SUPLA_TOOLS_PATH}/sdkconfig")
set(_supla_target_defaults "${_supla_sdkconfig_dir}/targets/${SUPLA_IDF_TARGET}.defaults")
if(NOT EXISTS "${_supla_sdkconfig_dir}/common.defaults")
    message(FATAL_ERROR "Shared sdkconfig directory is missing: ${_supla_sdkconfig_dir}")
endif()
if(NOT EXISTS "${_supla_target_defaults}")
    message(FATAL_ERROR "Target sdkconfig defaults are missing: ${_supla_target_defaults}")
endif()

set(_supla_sdkconfig_defaults "${_supla_sdkconfig_dir}/common.defaults")
list(APPEND _supla_sdkconfig_defaults "${_supla_target_defaults}")

if(DEFINED SUPLA_BOARD_DEFAULTS)
    foreach(_supla_board_default IN LISTS SUPLA_BOARD_DEFAULTS)
        if(IS_ABSOLUTE "${_supla_board_default}")
            list(APPEND _supla_sdkconfig_defaults "${_supla_board_default}")
        else()
            list(APPEND _supla_sdkconfig_defaults "${CMAKE_CURRENT_SOURCE_DIR}/${_supla_board_default}")
        endif()
    endforeach()
else()
    list(APPEND _supla_sdkconfig_defaults "${CMAKE_CURRENT_SOURCE_DIR}/sdkconfig.defaults")
endif()

if(SUPLA_BUILD_PROFILE STREQUAL "debug")
    list(APPEND _supla_sdkconfig_defaults "${_supla_sdkconfig_dir}/profiles/debug.defaults")
else()
    list(APPEND _supla_sdkconfig_defaults "${_supla_sdkconfig_dir}/common.prod.defaults")
    if(SUPLA_FLASH_ENCRYPTION)
        list(APPEND _supla_sdkconfig_defaults "${_supla_sdkconfig_dir}/features/flash-encryption.defaults")
    endif()

    set(_supla_target_production "${_supla_sdkconfig_dir}/targets/${SUPLA_IDF_TARGET}.prod.defaults")
    if(EXISTS "${_supla_target_production}")
        list(APPEND _supla_sdkconfig_defaults "${_supla_target_production}")
    endif()

    if(DEFINED SUPLA_BOARD_PRODUCTION_DEFAULTS)
        foreach(_supla_board_production_default IN LISTS SUPLA_BOARD_PRODUCTION_DEFAULTS)
            if(IS_ABSOLUTE "${_supla_board_production_default}")
                list(APPEND _supla_board_production "${_supla_board_production_default}")
            else()
                list(APPEND _supla_board_production "${CMAKE_CURRENT_SOURCE_DIR}/${_supla_board_production_default}")
            endif()
        endforeach()
    elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/sdkconfig.prod")
        set(_supla_board_production "${CMAKE_CURRENT_SOURCE_DIR}/sdkconfig.prod")
    elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/sdkconfig.prod_${SUPLA_IDF_TARGET}")
        set(_supla_board_production "${CMAKE_CURRENT_SOURCE_DIR}/sdkconfig.prod_${SUPLA_IDF_TARGET}")
    else()
        message(FATAL_ERROR "No board production sdkconfig file was found")
    endif()
    if(NOT _supla_board_production)
        message(FATAL_ERROR "SUPLA_BOARD_PRODUCTION_DEFAULTS must contain at least one file")
    endif()
    list(APPEND _supla_sdkconfig_defaults ${_supla_board_production})

    if(SUPLA_BUILD_PROFILE STREQUAL "release_logs")
        list(APPEND _supla_sdkconfig_defaults "${_supla_sdkconfig_dir}/profiles/release_logs.defaults")
    endif()
endif()

list(APPEND _supla_sdkconfig_defaults
    "${_supla_sdkconfig_dir}/features/event-loop.defaults"
    "${_supla_sdkconfig_dir}/features/tls.defaults"
)

if(SUPLA_IDF_TARGET MATCHES "^(esp32|esp32c3|esp32c6)$")
    list(APPEND _supla_sdkconfig_defaults "${_supla_sdkconfig_dir}/features/tls-hardware-mpi.defaults")
endif()

list(APPEND _supla_sdkconfig_defaults "${_supla_sdkconfig_dir}/features/wifi-rx.defaults")

if(SUPLA_CERTIFICATE_BUNDLE)
    list(APPEND _supla_sdkconfig_defaults "${_supla_sdkconfig_dir}/features/certificate-bundle.defaults")
endif()

foreach(_supla_layer IN LISTS _supla_sdkconfig_defaults)
    if(NOT EXISTS "${_supla_layer}")
        message(FATAL_ERROR "sdkconfig layer does not exist: ${_supla_layer}")
    endif()
endforeach()

set(SDKCONFIG_DEFAULTS "${_supla_sdkconfig_defaults}")
message(STATUS "SUPLA target: ${SUPLA_IDF_TARGET}")
message(STATUS "SUPLA build profile: ${SUPLA_BUILD_PROFILE}")
message(STATUS "SUPLA flash encryption: ${SUPLA_FLASH_ENCRYPTION}")
message(STATUS "SUPLA sdkconfig layers: ${SDKCONFIG_DEFAULTS}")
