set(SE_PLATFORM xodk)
set(SE_DEFAULT_OUTPUT_NAME scratch-xbox)
set(SE_PLATFORM_DEFINITIONS __XBOX__ SE_NO_OPENGL STBI_NO_SIMD)
add_compile_definitions(__XBOX__ SE_NO_OPENGL STBI_NO_SIMD)
set(SE_RENDERER_VALID_OPTIONS xbox)
set(SE_WINDOWING_VALID_OPTIONS xbox)
set(SE_AUDIO_ENGINE_VALID_OPTIONS xbox)
set(SE_AUDIO_ENGINE_DEFAULT xbox)
set(SE_ZIP_BACKEND_VALID_OPTIONS miniz)
set(SE_LUA_BACKEND_VALID_OPTIONS fallback lua51)
set(SE_DECTALK_DEFAULT ON)
set(SE_CACHING_DEFAULT ON)
set(SE_BUNDLE_DEFAULT ON)
set(SE_ALLOW_BUNDLE ON)
set(SE_ALLOW_CLOUDVARS ON)
set(SE_ALLOW_DOWNLOAD ON)
set(SE_ALLOW_SOUND_CACHE OFF) # Same policy as the NXDK reference.
set(SE_TLS_BACKEND_VALID_OPTIONS xodk)
set(SE_TLS_BACKEND_PRIORITY xodk)
set(SE_HAS_TOUCH OFF)
set(SE_HAS_MOUSE OFF)
set(SE_HAS_KEYBOARD OFF)
set(SE_HAS_CONTROLLER ON)
set(SE_HAS_THREADS ON)
set(HAVE_WINSOCK2_H "" CACHE INTERNAL "Use XODK POSIX sockets" FORCE)
set(HAVE_ARPA_INET_H 1 CACHE INTERNAL "XODK POSIX byte order" FORCE)
include_directories(BEFORE "${CMAKE_CURRENT_SOURCE_DIR}/include/platforms/xodk")
set(SE_XBOX_NV2A_HARDWARE_COLOR_ADJUSTMENTS ON CACHE BOOL "NV2A color effects")
option(SE_XBOX_NV2A_HYBRID_HUE "Experimental hybrid hue" OFF)
option(SE_XBOX_FORCE_480P "Force base video mode" OFF)
macro(package_platform)
    set_target_properties(scratch-everywhere PROPERTIES SUFFIX ".exe")
    foreach(_dep dtc miniz)
        if(TARGET ${_dep})
            target_compile_options(${_dep} PRIVATE -include "${CMAKE_CURRENT_SOURCE_DIR}/include/platforms/xodk/libc_compat.h")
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
