# Enable ordinary SUPLA logs in release_logs without enabling SUPLA_DEBUG or
# development interfaces. The producer and supla-device sources stay untouched.
include_guard(GLOBAL)

function(supla_tools_apply_release_logging)
    if(NOT TARGET __idf_supla-device)
        message(FATAL_ERROR "release_logs requires the supla-device ESP-IDF component")
    endif()
    if(CONFIG_SUPLA_DEBUG_BUILD)
        message(FATAL_ERROR "release_logs must not enable SUPLA_DEBUG_BUILD")
    endif()
    foreach(_property COMPILE_DEFINITIONS INTERFACE_COMPILE_DEFINITIONS)
        get_target_property(_definitions __idf_supla-device ${_property})
        if(_definitions)
            # Remove only the component's ordinary production-mode definition.
            # Value-bearing definitions and compiler-wide overrides are retained.
            list(REMOVE_ITEM _definitions SUPLA_DISABLE_LOGS)
            set_property(TARGET __idf_supla-device PROPERTY ${_property} "${_definitions}")
        endif()
    endforeach()
    message(STATUS "SUPLA release logs enabled; debug mode remains disabled")
endfunction()

if(SUPLA_BUILD_PROFILE STREQUAL "release_logs")
    if(CMAKE_VERSION VERSION_LESS 3.19)
        message(FATAL_ERROR "release_logs requires CMake 3.19 or newer")
    endif()
    # ESP-IDF creates component targets inside project(). Apply the policy only
    # after all top-level component and producer target configuration has run.
    cmake_language(DEFER CALL supla_tools_apply_release_logging)
endif()
