# Shared CMake helper for optional console UDP diagnostic telemetry.
# Keeps Release builds disabled by default and rejects multicast/invalid hosts.

function(se_configure_udp_trace PREFIX)
    set(_options)
    set(_oneValueArgs OUT_ENABLED)
    set(_multiValueArgs SOURCES)
    cmake_parse_arguments(ARG "${_options}" "${_oneValueArgs}" "${_multiValueArgs}" ${ARGN})

    set(_host_var "SE_${PREFIX}_TRACE_LOG_HOST")
    set(_port_var "SE_${PREFIX}_TRACE_LOG_PORT")
    set(_agg_var "SE_${PREFIX}_TRACE_AGGREGATE_ONLY")

    set(${_host_var} "" CACHE STRING "Optional unicast IPv4 destination for diagnostic UDP logs")
    set(${_port_var} 18194 CACHE STRING "UDP port for optional diagnostic logs")
    option(${_agg_var} "Transmit only aggregate/summary UDP telemetry packets (reduces per-event traffic)" OFF)

    set(_effective_host "${${_host_var}}")
    if(_effective_host STREQUAL "" AND DEFINED SE_TRACE_LOG_HOST AND NOT "${SE_TRACE_LOG_HOST}" STREQUAL "")
        set(_effective_host "${SE_TRACE_LOG_HOST}")
    endif()

    set(_effective_port "${${_port_var}}")
    if(DEFINED SE_TRACE_LOG_PORT AND NOT "${SE_TRACE_LOG_PORT}" STREQUAL "" AND "${_effective_port}" STREQUAL "18194")
        set(_effective_port "${SE_TRACE_LOG_PORT}")
    endif()

    set(_effective_agg OFF)
    if(${_agg_var} OR SE_TRACE_AGGREGATE_ONLY)
        set(_effective_agg ON)
    endif()

    if(NOT _effective_host STREQUAL "")
        if(NOT _effective_host MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+\\.[0-9]+$")
            message(FATAL_ERROR "${_host_var} must be a unicast IPv4 literal")
        endif()
        string(REPLACE "." ";" _octets "${_effective_host}")
        list(LENGTH _octets _octet_count)
        if(NOT _octet_count EQUAL 4)
            message(FATAL_ERROR "${_host_var} must be a unicast IPv4 literal")
        endif()
        foreach(_octet IN LISTS _octets)
            if(NOT _octet MATCHES "^[0-9][0-9]?[0-9]?$" OR _octet MATCHES "^0[0-9]" OR _octet GREATER 255)
                message(FATAL_ERROR "${_host_var} must be a unicast IPv4 literal")
            endif()
        endforeach()
        list(GET _octets 0 _first_octet)
        if(_first_octet EQUAL 0 OR _first_octet GREATER_EQUAL 224)
            message(FATAL_ERROR "${_host_var} must be a unicast IPv4 literal")
        endif()
        if(NOT _effective_port MATCHES "^[0-9]+$" OR _effective_port MATCHES "^0[0-9]" OR _effective_port LESS 1 OR _effective_port GREATER 65535)
            message(FATAL_ERROR "${_port_var} must be between 1 and 65535")
        endif()

        foreach(_src IN LISTS ARG_SOURCES)
            set_property(SOURCE "${_src}"
                APPEND PROPERTY COMPILE_DEFINITIONS
                "${_host_var}=\"${_effective_host}\""
                "${_port_var}=${_effective_port}"
                "SE_TRACE_LOG_HOST=\"${_effective_host}\""
                "SE_TRACE_LOG_PORT=${_effective_port}")
            if(_effective_agg)
                set_property(SOURCE "${_src}"
                    APPEND PROPERTY COMPILE_DEFINITIONS
                    "SE_TRACE_AGGREGATE_ONLY=1")
            endif()
        endforeach()
        if(ARG_OUT_ENABLED)
            set(${ARG_OUT_ENABLED} TRUE PARENT_SCOPE)
        endif()
    else()
        if(ARG_OUT_ENABLED)
            set(${ARG_OUT_ENABLED} FALSE PARENT_SCOPE)
        endif()
    endif()
endfunction()
