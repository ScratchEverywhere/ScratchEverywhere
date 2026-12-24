set(SE_DEFAULT_OUTPUT_NAME "scratch-xbox")

set(SE_RENDERER_VALID_OPTIONS "xbox")
set(SE_WINDOWING_VALID_OPTIONS "xbox")
set(SE_AUDIO_ENGINE_VALID_OPTIONS "xbox")
set(SE_AUDIO_ENGINE_DEFAULT "xbox")
set(SE_ZIP_BACKEND_VALID_OPTIONS "miniz")
set(SE_LUA_BACKEND_VALID_OPTIONS "fallback" "lua51")

set(SE_DECTALK_DEFAULT ON)
set(SE_CACHING_DEFAULT ON)
set(SE_BUNDLE_DEFAULT ON) # DO NOT TOUCH; Xbox relies on using bundle entirely.
set(SE_ALLOW_BUNDLE ON)
set(SE_ALLOW_CLOUDVARS ON)
set(SE_ALLOW_DOWNLOAD ON)
set(SE_ALLOW_SOUND_CACHE OFF)
set(SE_TLS_BACKEND_VALID_OPTIONS "xbox")
set(SE_TLS_BACKEND_PRIORITY "xbox")

set(SE_HAS_TOUCH OFF)
set(SE_HAS_MOUSE OFF)
set(SE_HAS_KEYBOARD OFF)
set(SE_HAS_CONTROLLER ON)

set(SE_HAS_THREADS ON)

set(SE_PLATFORM_DEFINITIONS "__XBOX__" "SE_NO_OPENGL" "STBI_NO_SIMD")
set(SE_PLATFORM "xbox")

# Misc new XODK flags
add_compile_definitions("__XBOX__" "SE_NO_OPENGL" "STBI_NO_SIMD")
set(HAVE_WINSOCK2_H "" CACHE INTERNAL "Use XODK POSIX sockets" FORCE)
set(HAVE_ARPA_INET_H 1 CACHE INTERNAL "XODK POSIX byte order" FORCE)
include_directories(BEFORE "${CMAKE_CURRENT_SOURCE_DIR}/include/platforms/xbox")

# Various Xbox-specific configuration settings
option(SE_XBOX_LOG_TO_DISK "Append Xbox log messages to E:/ScratchEverywhere/debug.txt" OFF)
set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/source/log.cpp"
    APPEND PROPERTY COMPILE_DEFINITIONS "SE_XBOX_LOG_TO_DISK=$<BOOL:${SE_XBOX_LOG_TO_DISK}>")
option(SE_NV2A_PROFILE "Enable NV2A profiling" OFF)
option(SE_XBOX_NV2A_HARDWARE_COLOR_ADJUSTMENTS "NV2A color effects" ON)
option(SE_XBOX_NV2A_HYBRID_HUE "Experimental hybrid hue" OFF)
option(SE_XBOX_FORCE_480P "Force base video mode" OFF)
option(SE_XBOX_TRACE_GAME_STATE "Log stage variables when opening the runtime pause menu" OFF)
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/udp_trace_config.cmake")
se_configure_udp_trace(XBOX
    OUT_ENABLED _XBOX_UDP_TRACE_ENABLED
    SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/source/log.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/source/platforms/xbox/os.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/source/runtime/udp_trace.cpp"
)
set(SE_XBOX_TRACE_WATCH_VARIABLES "" CACHE STRING "Optional comma-separated stage variables or sprite fields for live diagnostic samples")
option(SE_XBOX_TRACE_MENU_INPUT "Log bounded Xbox menu handoff input snapshots" OFF)
option(SE_XBOX_TRACE_RENDERER "Log render-cache statistics" OFF)

if(NOT SE_XBOX_TRACE_WATCH_VARIABLES STREQUAL "")
    if(NOT _XBOX_UDP_TRACE_ENABLED)
        message(FATAL_ERROR "SE_XBOX_TRACE_WATCH_VARIABLES requires SE_XBOX_TRACE_LOG_HOST")
    endif()
    string(LENGTH "${SE_XBOX_TRACE_WATCH_VARIABLES}" trace_watch_length)
    if(trace_watch_length GREATER 512 OR NOT SE_XBOX_TRACE_WATCH_VARIABLES MATCHES "^[-A-Za-z0-9_ #:,]+$")
        message(FATAL_ERROR "Watch names must use ASCII letters, digits, spaces, _, #, :, or -; separate names with commas")
    endif()
    string(REPLACE "," ";" trace_watch_names "${SE_XBOX_TRACE_WATCH_VARIABLES}")
    list(LENGTH trace_watch_names trace_watch_count)
    if(trace_watch_count GREATER 16)
        message(FATAL_ERROR "At most 16 fields may be watched")
    endif()
    set(trace_watch_normalized)
    foreach(name IN LISTS trace_watch_names)
        string(STRIP "${name}" name)
        string(LENGTH "${name}" name_length)
        if(name_length LESS 1 OR name_length GREATER 48)
            message(FATAL_ERROR "Each watched variable name must contain 1 to 48 characters")
        endif()
        list(APPEND trace_watch_normalized "${name}")
    endforeach()
    list(JOIN trace_watch_normalized "," trace_watch_definition)
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/cmake/xbox_variable_watch_config.hpp.in"
        "${CMAKE_CURRENT_BINARY_DIR}/generated/xbox_variable_watch_config.hpp" @ONLY)
    set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/source/runtime/runtime_loop.cpp"
        APPEND PROPERTY COMPILE_DEFINITIONS SE_XBOX_TRACE_WATCH_VARIABLES_ENABLED)
    set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/source/runtime/runtime_loop.cpp"
        APPEND PROPERTY INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}/generated")
endif()

if(SE_XBOX_TRACE_MENU_INPUT)
    set_property(SOURCE
        "${CMAKE_CURRENT_SOURCE_DIR}/source/menus/projectMenu.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/source/menus/pauseMenu.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/source/windowing/sdl3/input_sdl3.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/source/windowing/xbox/input_xbox.cpp"
        APPEND PROPERTY COMPILE_DEFINITIONS SE_XBOX_TRACE_MENU_INPUT)
endif()

if(SE_XBOX_TRACE_RENDERER)
    set_property(SOURCE
        "${CMAKE_CURRENT_SOURCE_DIR}/source/renderers/xbox/renderer_xbox.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/source/renderers/xbox/renderer_xbox.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/source/renderers/xbox/image_xbox.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/source/renderers/xbox/image_xbox.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/source/windowing/sdl3/window_sdl3.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/source/windowing/xbox/window_xbox.cpp"
        APPEND PROPERTY COMPILE_DEFINITIONS SE_XBOX_TRACE_RENDERER)
endif()

if(SE_XBOX_TRACE_GAME_STATE)
    set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/source/menus/pauseMenu.cpp" APPEND PROPERTY
        COMPILE_DEFINITIONS SE_XBOX_TRACE_GAME_STATE)
endif()

if(SE_XBOX_FORCE_480P)
    add_compile_definitions(SE_XBOX_FORCE_480P)
endif()

if(SE_XBOX_NV2A_HYBRID_HUE)
    set_property(SOURCE
        "${CMAKE_CURRENT_SOURCE_DIR}/source/renderers/xbox/renderer_xbox.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/source/renderers/xbox/image_xbox.cpp"
        APPEND PROPERTY COMPILE_DEFINITIONS SE_XBOX_NV2A_HYBRID_HUE)
endif()

if(SE_XBOX_NV2A_HYBRID_HUE AND SE_XBOX_TRACE_RENDERER)
    # Separate tracing macro: keep production color definitions source-specific.
    set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/source/runtime/runtime_loop.cpp"
        APPEND PROPERTY COMPILE_DEFINITIONS SE_XBOX_NV2A_PIPELINE_TRACE)
endif()

if(SE_XBOX_NV2A_HARDWARE_COLOR_ADJUSTMENTS)
    set_property(SOURCE
        "${CMAKE_CURRENT_SOURCE_DIR}/source/renderers/xbox/renderer_xbox.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/source/renderers/xbox/image_xbox.cpp"
        APPEND PROPERTY COMPILE_DEFINITIONS SE_XBOX_NV2A_HARDWARE_COLOR_ADJUSTMENTS
    )
endif()

if(SE_NV2A_PROFILE)
    set_property(SOURCE
        "${CMAKE_CURRENT_SOURCE_DIR}/source/renderers/xbox/renderer_xbox.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/source/renderers/xbox/image_xbox.cpp"
        APPEND PROPERTY COMPILE_DEFINITIONS SE_NV2A_PROFILE
    )
endif()

# These allocation boundaries preserve existing content when an upload runs out of memory.
set_property(SOURCE
    "${CMAKE_CURRENT_SOURCE_DIR}/source/font_atlas.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/source/renderers/xbox/text_xbox.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/source/renderers/xbox/renderer_xbox.cpp"
    APPEND PROPERTY COMPILE_OPTIONS -fexceptions)

macro(package_platform)
    set_target_properties(scratch-everywhere PROPERTIES SUFFIX ".exe")
    foreach(_dep dtc miniz)
        if(TARGET ${_dep})
            target_compile_options(${_dep} PRIVATE -include "${CMAKE_CURRENT_SOURCE_DIR}/include/platforms/xbox/libc_compat.h")
        endif()
    endforeach()
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    find_program(SE_XODK_OBJCOPY objcopy REQUIRED)
    add_custom_command(TARGET scratch-everywhere POST_BUILD
        COMMAND "${Python3_EXECUTABLE}" -I "${XODK_ROOT}/bin/check_kernel_imports.py" "${XODK_LLVM}/bin/llvm-readobj" "$<TARGET_FILE:scratch-everywhere>"
        COMMAND "${Python3_EXECUTABLE}" -I "${XODK_ROOT}/bin/compact_unwind_tables.py" "$<TARGET_FILE:scratch-everywhere>"
        COMMAND "${SE_XODK_OBJCOPY}" -O elf32-i386 "$<TARGET_FILE:scratch-everywhere>" "${CMAKE_CURRENT_BINARY_DIR}/scratch-xbox-symbols.elf"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/xbox"
        COMMAND "${XODK_LLVM}/bin/llvm-objcopy" --strip-debug "$<TARGET_FILE:scratch-everywhere>" "${CMAKE_CURRENT_BINARY_DIR}/stripped.exe"
        COMMAND "${XODK_ROOT}/bin/cxbe" "-OUT:${CMAKE_CURRENT_BINARY_DIR}/xbox/default.xbe" "-TITLE:Scratch Everywhere" "-TITLEID:SE-053" "${CMAKE_CURRENT_BINARY_DIR}/stripped.exe"
        COMMAND "${CMAKE_COMMAND}" -E copy "${XODK_ROOT}/share/certificates/mozilla_ca_bundle.pem" "${CMAKE_CURRENT_BINARY_DIR}/xbox/ca_bundle.pem"
        COMMAND "${XODK_ROOT}/bin/extract-xiso" -c "${CMAKE_CURRENT_BINARY_DIR}/xbox" "${CMAKE_CURRENT_BINARY_DIR}/scratch-xbox.iso"
        VERBATIM)
endmacro()
