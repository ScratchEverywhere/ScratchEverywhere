set(SE_DEFAULT_OUTPUT_NAME "scratch-xbox")

set(SE_RENDERER_VALID_OPTIONS "xbox")
set(SE_WINDOWING_VALID_OPTIONS "xbox")
set(SE_AUDIO_ENGINE_VALID_OPTIONS "xbox")
set(SE_AUDIO_ENGINE_DEFAULT "xbox")
set(SE_ZIP_BACKEND_VALID_OPTIONS "miniz")
set(SE_DEPS_VALID_OPTIONS "fallback" "system")
set(SE_ALLOW_JS_EXTENSIONS ON)
set(SE_LUA_BACKEND_VALID_OPTIONS "fallback" "lua51")

set(SE_DECTALK_DEFAULT ON)
set(SE_CACHING_DEFAULT ON)
set(SE_BUNDLE_DEFAULT OFF)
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

# SDK headers and POSIX socket probes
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
option(SE_XBOX_ALLOW_EXPANDED_RAM "Allow expanded consoles to use their additional RAM" ON)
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

# Match the Xbox CPU and retain the platform's existing optimization policy.
add_compile_options(-march=pentium3 -mtune=pentium3 -O1 -fomit-frame-pointer
    -msse -mfpmath=sse -fno-math-errno -falign-functions=16)

# These will run with -O3 optimizations.
#file(GLOB_RECURSE SE_MAX_OPTIMIZE_SOURCES CONFIGURE_DEPENDS
#    "${CMAKE_CURRENT_SOURCE_DIR}/source/runtime/*.cpp"
#    "${CMAKE_CURRENT_SOURCE_DIR}/source/renderers/*.cpp"
#    "${CMAKE_CURRENT_SOURCE_DIR}/source/audio/*.cpp"
#    "${CMAKE_CURRENT_SOURCE_DIR}/source/net/*.cpp"
#    "${CMAKE_CURRENT_SOURCE_DIR}/source/ui/*.cpp"
#    "${CMAKE_CURRENT_SOURCE_DIR}/source/audio.cpp"
#    "${CMAKE_CURRENT_SOURCE_DIR}/source/audiostack.cpp"
#   "${CMAKE_CURRENT_SOURCE_DIR}/source/windowing/*.cpp"
#    "${CMAKE_CURRENT_SOURCE_DIR}/source/platforms/*.cpp"
#    "${CMAKE_CURRENT_SOURCE_DIR}/source/menus/*.cpp")

# These will receive -O2 optimizations.
#file(GLOB_RECURSE SE_OPTIMIZE_SOURCES CONFIGURE_DEPENDS
#    "${CMAKE_CURRENT_SOURCE_DIR}/source/runtime/zip/*.cpp"
#    "${CMAKE_CURRENT_SOURCE_DIR}/source/runtime/unzip.cpp")

# These will receive -O1 optimizations.
#file(GLOB_RECURSE SE_BASIC_OPTIMIZE_SOURCES CONFIGURE_DEPENDS
#    "${CMAKE_CURRENT_SOURCE_DIR}/source/*.cpp")

# More specific optimization groups take precedence over the root source list.
#list(REMOVE_ITEM SE_MAX_OPTIMIZE_SOURCES ${SE_OPTIMIZE_SOURCES})
#list(REMOVE_ITEM SE_BASIC_OPTIMIZE_SOURCES ${SE_MAX_OPTIMIZE_SOURCES} ${SE_OPTIMIZE_SOURCES})
#set_source_files_properties(${SE_MAX_OPTIMIZE_SOURCES} PROPERTIES COMPILE_OPTIONS "-O3")
#set_source_files_properties(${SE_OPTIMIZE_SOURCES} PROPERTIES COMPILE_OPTIONS "-O2")
#set_source_files_properties(${SE_BASIC_OPTIMIZE_SOURCES} PROPERTIES COMPILE_OPTIONS "-O1")

# EXPERIMENT: make everything -O3
# So far works in xemu but my dumb aah xbox won't get a DHCP address
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/source/*.cpp" PROPERTIES COMPILE_OPTIONS "-O3")

# These allocation boundaries preserve existing content when an upload runs out of memory.
set_property(SOURCE
    "${CMAKE_CURRENT_SOURCE_DIR}/source/font_atlas.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/source/renderers/xbox/text_xbox.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/source/renderers/xbox/renderer_xbox.cpp"
    APPEND PROPERTY COMPILE_OPTIONS -fexceptions)

macro(package_platform)
    set_target_properties(scratch-everywhere PROPERTIES SUFFIX ".exe")
    foreach(dependency dtc miniz)
        if(TARGET ${dependency})
            target_compile_options(${dependency} PRIVATE
                -include "${CMAKE_CURRENT_SOURCE_DIR}/include/platforms/xbox/libc_compat.h")
        endif()
    endforeach()
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    find_program(XBOX_SYMBOL_OBJCOPY NAMES objcopy REQUIRED)
    set(xbox_memory_flag)
    if(SE_XBOX_ALLOW_EXPANDED_RAM)
        set(xbox_memory_flag "-LIMIT64MB:no")
    endif()
    find_program(XBOX_OBJCOPY NAMES llvm-objcopy HINTS "${XBOX_LLVM_BIN}" REQUIRED)
    add_custom_command(TARGET scratch-everywhere POST_BUILD
        COMMAND "${Python3_EXECUTABLE}" -I "${XODK_ROOT}/bin/check_kernel_imports.py"
            "${XBOX_LLVM_BIN}/llvm-readobj" "$<TARGET_FILE:scratch-everywhere>"
        COMMAND "${Python3_EXECUTABLE}" -I "${XODK_ROOT}/bin/compact_unwind_tables.py"
            "$<TARGET_FILE:scratch-everywhere>"
        COMMAND "${XBOX_SYMBOL_OBJCOPY}" --remove-leading-char -O elf32-i386
            "$<TARGET_FILE:scratch-everywhere>" "${CMAKE_CURRENT_BINARY_DIR}/scratch-xbox-symbols.elf"
        COMMAND "${XBOX_OBJCOPY}" --strip-debug "$<TARGET_FILE:scratch-everywhere>"
            "${CMAKE_CURRENT_BINARY_DIR}/stripped.exe"
        COMMAND "${XODK_ROOT}/bin/cxbe" "-OUT:${CMAKE_CURRENT_BINARY_DIR}/default.xbe"
            "-TITLE:${SE_APP_NAME}" "-TITLEID:SE-053" ${xbox_memory_flag}
            "${CMAKE_CURRENT_BINARY_DIR}/stripped.exe"
        VERBATIM
    )
    add_custom_target(xbox-package ALL
        DEPENDS scratch-everywhere
        COMMAND "${CMAKE_COMMAND}" -E remove_directory "${CMAKE_CURRENT_BINARY_DIR}/iso_root"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/iso_root"
        COMMAND "${CMAKE_COMMAND}" -E copy "${CMAKE_CURRENT_BINARY_DIR}/default.xbe"
            "${CMAKE_CURRENT_BINARY_DIR}/iso_root/default.xbe"
        COMMAND "${CMAKE_COMMAND}" "-DSE_BUNDLE=${SE_BUNDLE}"
            "-DSE_ROMFS_DIR=${CMAKE_CURRENT_SOURCE_DIR}/romfs"
            "-DSE_ISO_ROOT=${CMAKE_CURRENT_BINARY_DIR}/iso_root"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/xbox-assets.cmake"
        COMMAND "${XODK_ROOT}/bin/extract-xiso" -c "${CMAKE_CURRENT_BINARY_DIR}/iso_root"
            "${CMAKE_CURRENT_BINARY_DIR}/scratch-xbox.iso"
        VERBATIM
    )
endmacro()
