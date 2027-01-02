cmake_minimum_required(VERSION 3.21)

# Runtime-aware package probes for console toolchains
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake/modules")
if(XBOX)
    set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
endif()

project(ScratchEverywhere VERSION 2.0.0 LANGUAGES CXX C)

get_property(SE_MULTI_CONFIG GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(NOT SE_MULTI_CONFIG AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# The SDK toolchain may be selected directly as well as through our wrapper.
if(XSDK)
    set(XBOX360 TRUE)
endif()

if(APPLE)
    enable_language(OBJC)
    enable_language(OBJCXX)
endif()

# error C7555: use of designated initializers requires at least '/std:c++20'
# tldr: MSVC strictly enforces the standard as designated initializers were a compiler extension until C++20
if(XBOX)
    set(CMAKE_CXX_STANDARD 23)
elseif(MSVC)
    set(CMAKE_CXX_STANDARD 20)
else()
    set(CMAKE_CXX_STANDARD 17)
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS ON)
set(CMAKE_OBJCXX_STANDARD ${CMAKE_CXX_STANDARD})
set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
set(CMAKE_OBJCXX_EXTENSIONS ON)

set(CMAKE_POLICY_VERSION_MINIMUM 3.5) # Fixes a few dependencies using old cmake_minimum_required() versions

set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build all libraries as static")

include(CMakeDependentOption)

foreach(SE_LIST_VAR SE_RENDERER SE_WINDOWING SE_AUDIO_ENGINE)
    if(DEFINED ${SE_LIST_VAR})
        string(REPLACE "," ";" ${SE_LIST_VAR} "${${SE_LIST_VAR}}")
    endif()
endforeach()

if(DEFINED SE_WINDOWING AND (CMAKE_SYSTEM_NAME MATCHES "^(Windows|Darwin|Linux|FreeBSD|DragonFly|NetBSD|OpenBSD|SunOS)$") AND NOT IOS AND NOT ANDROID AND NOT WEBOS)
	if(NOT DEFINED CATALOG_REQ_TYPE)
		if(CMAKE_SYSTEM_NAME STREQUAL "OpenBSD")
			set(CATALOG_REQ_TYPE PREFER_SHARED)
		else()
			set(CATALOG_REQ_TYPE PREFER_STATIC)
		endif()
	endif()
	if(CATALOG_REQ_TYPE STREQUAL "PREFER_STATIC" OR CATALOG_REQ_TYPE STREQUAL "STATIC")
		set(CMAKE_POSITION_INDEPENDENT_CODE ON)
	endif()
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/cl-bootstrap.cmake")
cl_repo()
cl_repo("${CMAKE_CURRENT_SOURCE_DIR}/cmake/recipes")

if(APPLE AND NOT IOS)
    set(CL_SDL2_PATCHES "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/sdl2-macos-gpu.patch")
endif()

set(SE_APP_NAME "Scratch Everywhere!" CACHE STRING "Name of the outputed app.")
set(SE_APP_DESCRIPTION "Play Scratch games on anything!" CACHE STRING "Description of the outputed app.")
set(SE_APP_AUTHOR "Scratch Everywhere! Contributors" CACHE STRING "Author of the outputed app.")
set(SE_VERSION_PRERELEASE "alpha.1" CACHE STRING "Pre-release suffix of the version, empty for stable releases.")
if(SE_VERSION_PRERELEASE AND NOT SE_VERSION_PRERELEASE MATCHES "^(alpha|beta|rc)(\\.?[0-9]+)?$")
	message(FATAL_ERROR "Invalid SE_VERSION_PRERELEASE '${SE_VERSION_PRERELEASE}', expected something like 'alpha.1'")
endif()

set(SE_APP_VERSION "" CACHE STRING "Version of the outputed app. Defaults to the project version.")
if(NOT SE_APP_VERSION)
	set(SE_APP_VERSION "${PROJECT_VERSION}")
	if(SE_VERSION_PRERELEASE)
		string(APPEND SE_APP_VERSION "-${SE_VERSION_PRERELEASE}")
	endif()
endif()
string(REGEX REPLACE "[-+].*$" "" SE_APP_VERSION_NUMERIC "${SE_APP_VERSION}")

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/version.cmake")

if(VITA)
    set(SE_APP_TITLEID "NTXS00053" CACHE STRING "Title ID of the outputed app.")
else()
    set(SE_APP_TITLEID "NTXS10053" CACHE STRING "Title ID of the outputed app.")
endif()

find_package(PkgConfig QUIET)

if(PLAYDATE)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/platforms/playdate.cmake")
elseif(NOT CMAKE_CROSSCOMPILING OR CMAKE_SYSTEM_NAME STREQUAL "Darwin" OR CMAKE_SYSTEM_NAME STREQUAL "Windows")
    if(LIBRETRO)
        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/platforms/libretro.cmake")
    else()
        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/platforms/pc.cmake")
    endif()
elseif(NINTENDO_SWITCH)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/platforms/switch.cmake")
elseif(PSP)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/platforms/psp.cmake")
elseif(VITA)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/platforms/vita.cmake")
elseif(NINTENDO_DS)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/platforms/nds.cmake")
elseif(EMSCRIPTEN)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/platforms/wasm.cmake")
elseif(NINTENDO_GAMECUBE)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/platforms/gamecube.cmake")
elseif(NINTENDO_WII)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/platforms/wii.cmake")
elseif(PS4)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/platforms/ps4.cmake")
elseif(NINTENDO_3DS)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/platforms/3ds.cmake")
elseif(NINTENDO_WIIU)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/platforms/wiiu.cmake")
elseif(WEBOS)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/platforms/webos.cmake")
elseif(XBOX360 OR XSDK)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/platforms/xbox360.cmake")
elseif(XBOX)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/platforms/xbox.cmake")
elseif(CMAKE_SYSTEM_NAME STREQUAL "VFlash" OR VFLASH)
    set(VFLASH TRUE)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/platforms/vflash.cmake")
endif()

set(SE_OUTPUT_NAME "${SE_DEFAULT_OUTPUT_NAME}" CACHE STRING "File name of the outputed executable")

option(SE_LIBRARY "Build as a library instead of an executable" OFF)

option(SE_EXECUTABLE "Build the main executable." ON)

option(SE_AUDIO "Enables audio in SE!" ON)
cmake_dependent_option(SE_SOUND_CACHE "Cache extracted sound files in memory instead of re-extracting them from the project every time a sound starts." ON "SE_ALLOW_SOUND_CACHE;SE_AUDIO" OFF)
if(NOT DEFINED SE_SOUND_CACHE_MB_DEFAULT)
    set(SE_SOUND_CACHE_MB_DEFAULT 48)
endif()
set(SE_SOUND_CACHE_MB ${SE_SOUND_CACHE_MB_DEFAULT} CACHE STRING "Maximum size of the sound file cache in megabytes (only used when SE_SOUND_CACHE is ON).")

if(NOT DEFINED SE_SVG_GROWTH_PERCENT_DEFAULT)
    set(SE_SVG_GROWTH_PERCENT_DEFAULT 100)
endif()
set(SE_SVG_GROWTH_PERCENT ${SE_SVG_GROWTH_PERCENT_DEFAULT} CACHE STRING "Percent of the previous scale that a vector costume is rasterised ahead when it grows (100 disables it).")

option(SE_JIT "Compile hot bytecode to machine code with SLJIT." ON)
option(SE_JIT_SOFT_F64 "Make the SLJIT backend do double math with software routines instead of hardware instructions. Meant for CPUs lacking double-precision FPUs." OFF)
option(SE_CACHING "Enables pointer caching in Block, Monitor, and ParsedInput structs. This improves performance but at the cost of slightly longer load times and more RAM usage." ${SE_CACHING_DEFAULT})

cmake_dependent_option(SE_CLOUDVARS "Enable cloud variables." ON "SE_ALLOW_CLOUDVARS" OFF)

# This tbh should probably work on all of these platforms (except MAYBE PSP..) but i lowkey dont want to test it rn
cmake_dependent_option(SE_DOWNLOAD "Enable the ability to use the internet to download files, such as Text-To-Speech blocks." ON "SE_ALLOW_DOWNLOAD" OFF)

option(SE_MENU "Enables the SE! Main Menu." ON)

cmake_dependent_option(SE_DISCORD_RPC "Enable Discord Rich Presence." OFF "SE_ALLOW_DISCORD_RPC;NOT SE_LIBRARY" OFF)
set(SE_DISCORD_APP_ID "" CACHE STRING "Discord application ID used for Rich Presence (required when SE_DISCORD_RPC is ON).")
if(SE_DISCORD_RPC AND SE_DISCORD_APP_ID STREQUAL "")
    message(FATAL_ERROR "SE_DISCORD_RPC is ON but SE_DISCORD_APP_ID is not set. Create an application at https://discord.com/developers/applications and pass -DSE_DISCORD_APP_ID=<id>.")
endif()

if(SE_LIBRARY)
    set(SE_MENU OFF CACHE BOOL "Enables the SE! Main Menu." FORCE)
endif()

if(NOT DEFINED SE_DECTALK_DEFAULT)
    set(SE_DECTALK_DEFAULT OFF)
endif()
if(SE_DECTALK_DEFAULT)
    option(SE_DECTALK "Build DECtalk for TTS." ON)
else()
    option(SE_DECTALK "Build DECtalk for TTS." OFF)
endif()

# disable menu if a project is in RomFS
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/romfs/project" OR EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/romfs/project.sb3" OR LIBRETRO)
    set(SE_MENU OFF)
    set(SE_LOADSCREEN OFF)
endif()

cmake_dependent_option(SE_LOADSCREEN "Enables SE!'s load screen." ON "SE_MENU;SE_HAS_THREADS" OFF)

if(SE_LUA_BACKEND_VALID_OPTIONS)
    set(SE_ALLOW_CUSTOM_EXTENSIONS TRUE)
else()
    set(SE_ALLOW_CUSTOM_EXTENSIONS FALSE)
endif()
cmake_dependent_option(SE_CUSTOM_EXTENSIONS "Enables support for custom extensions." ON "SE_ALLOW_CUSTOM_EXTENSIONS" OFF)

cmake_dependent_option(SE_JS_EXTENSIONS "Enables support for JavaScript extensions (quickjs-ng)." ON "SE_ALLOW_JS_EXTENSIONS" OFF)

option(SE_SVG "Enable support for SVG images." ON)
option(SE_BITMAP "Enable support for Bitmap images." ON)

function(set_preferred_cache_var var_name priority_list valid_options_list doc_string)
    cmake_parse_arguments(PARSE_ARGV 4 ARG "ALLOW_LIST" "" "")
    if(DEFINED ${var_name} AND NOT "${${var_name}}" STREQUAL "")
        string(REPLACE "," ";" selected_value "${${var_name}}")
        list(LENGTH selected_value selected_count)
        if(selected_count GREATER 1)
            if(NOT ARG_ALLOW_LIST)
                message(FATAL_ERROR "${var_name} only accepts a single value, got: '${selected_value}'")
            endif()
            if("all" IN_LIST selected_value)
                set(selected_value "all")
            endif()
            list(REMOVE_DUPLICATES selected_value)
        endif()
    else()
        set(selected_value "")
        foreach(option ${priority_list})
            if(option IN_LIST valid_options_list)
                set(selected_value "${option}")
                break()
            endif()
        endforeach()
    endif()

    foreach(selected_item ${selected_value})
        if(NOT selected_item IN_LIST valid_options_list)
            message(
                FATAL_ERROR
                "Invalid value for ${var_name}: '${selected_item}'. Must be one of: ${valid_options_list}"
            )
        endif()
    endforeach()

    set(${var_name} "${selected_value}" CACHE STRING "${doc_string}" FORCE)
    set(${var_name} "${selected_value}" PARENT_SCOPE)
    set_property(CACHE ${var_name} PROPERTY STRINGS ${valid_options_list})
endfunction()

cmake_dependent_option(SE_INSPECTOR "Enables the runtime Inspector." ON "SE_PLATFORM STREQUAL pc" OFF)

if(SE_PLATFORM STREQUAL "pc")
    set(SE_JIT_BACKGROUND_DEFAULT ON)
else()
    set(SE_JIT_BACKGROUND_DEFAULT OFF)
endif()
option(SE_JIT_BACKGROUND "Compile hot loops on a worker thread." ${SE_JIT_BACKGROUND_DEFAULT})

set(SE_JIT_SUPPORTED FALSE)
set(SE_JIT_REASON "${SE_PLATFORM} is not supported")
if(SE_JIT)
    if(SE_PLATFORM STREQUAL "pc" OR SE_PLATFORM STREQUAL "libretro")
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64|aarch64|arm64|ARM64|i[3-6]86|x86|riscv64)$")
            set(SE_JIT_SUPPORTED TRUE)
        else()
            set(SE_JIT_REASON "${CMAKE_SYSTEM_PROCESSOR} is not supported yet")
        endif()
    elseif(SE_PLATFORM STREQUAL "webos")
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm|armv7.*|aarch64|arm64)$")
            set(SE_JIT_SUPPORTED TRUE)
        else()
            set(SE_JIT_REASON "${CMAKE_SYSTEM_PROCESSOR} is not supported yet")
        endif()
    elseif(SE_PLATFORM MATCHES "^(switch|wiiu|3ds|wii|gamecube|vita|ps4|xbox|xbox360)$")
        set(SE_JIT_SUPPORTED TRUE)
    elseif(SE_PLATFORM STREQUAL "nds")
        set(SE_JIT_REASON "the DS has no floating point unit")
    elseif(SE_PLATFORM STREQUAL "psp" OR (SE_PLATFORM STREQUAL "playdate" AND CMAKE_CROSSCOMPILING))
        set(SE_JIT_SUPPORTED TRUE)
    elseif(SE_PLATFORM STREQUAL "playdate")
        set(SE_JIT_REASON "the Playdate simulator is not supported, only the device")
    elseif(SE_PLATFORM STREQUAL "wasm")
        set(SE_JIT_SUPPORTED TRUE)
    elseif(SE_PLATFORM STREQUAL "vflash")
        set(SE_JIT_REASON "V.Flash has too little RAM")
    endif()
endif()

if(SE_JIT_SUPPORTED AND SE_PLATFORM STREQUAL "wasm")
    set(SE_JIT_BACKEND_VALID_OPTIONS "wasm")
    set(SE_JIT_BACKEND "wasm")
    set(SE_JIT_OPT_BACKEND "none")
elseif(SE_JIT_SUPPORTED)
    list(APPEND SE_JIT_BACKEND_VALID_OPTIONS "sljit")
    if(SE_PLATFORM STREQUAL "pc" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
		set(SE_LLVM_PREFIX "" CACHE PATH "Prefix of a prebuilt LLVM shared library without CMake files (include/ and lib/libLLVM-*.dll.a), used for the Windows builds.")
		set(SE_LLVM_IMPLIBS "")
		if(SE_LLVM_PREFIX)
			file(GLOB SE_LLVM_IMPLIBS "${SE_LLVM_PREFIX}/lib/libLLVM-*.dll.a")
		endif()
		if(SE_LLVM_PREFIX AND SE_LLVM_IMPLIBS)
			set(LLVM_FOUND TRUE)
		else()
			find_package(LLVM CONFIG QUIET)
		endif()
		if(LLVM_FOUND)
			list(APPEND SE_JIT_BACKEND_VALID_OPTIONS "llvm")
		else()
			message(STATUS "LLVM not found on system.")
		endif()
    endif()
    if(SE_PLATFORM STREQUAL "pc" AND NOT WIN32 AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64)$")
        list(APPEND SE_JIT_BACKEND_VALID_OPTIONS "asmjit")
    endif()
    if(NOT DEFINED SE_JIT_BACKEND_PRIORITY)
        set(SE_JIT_BACKEND_PRIORITY "sljit" "asmjit" "llvm")
    endif()
    set_preferred_cache_var(SE_JIT_BACKEND "${SE_JIT_BACKEND_PRIORITY}" "${SE_JIT_BACKEND_VALID_OPTIONS}" "Select the desired JIT backend.")
    set(SE_JIT_OPT_BACKEND_VALID_OPTIONS ${SE_JIT_BACKEND_VALID_OPTIONS})
    list(REMOVE_ITEM SE_JIT_OPT_BACKEND_VALID_OPTIONS "${SE_JIT_BACKEND}")
    list(PREPEND SE_JIT_OPT_BACKEND_VALID_OPTIONS "none")
    if(NOT DEFINED SE_JIT_OPT_BACKEND_PRIORITY)
        set(SE_JIT_OPT_BACKEND_PRIORITY "llvm" "asmjit" "none")
    endif()
    set_preferred_cache_var(SE_JIT_OPT_BACKEND "${SE_JIT_OPT_BACKEND_PRIORITY}" "${SE_JIT_OPT_BACKEND_VALID_OPTIONS}" "Optimizing JIT backend used for hot-loop tier-up, in addition to SE_JIT_BACKEND (none disables the second tier).")
endif()

if(NOT LIBRETRO)
    list(APPEND SE_RENDERER_VALID_OPTIONS "headless" "all")
endif()

cmake_dependent_option(SE_FLATLAND "Enable the Flatland renderer." OFF "NOT LIBRETRO;NOT WIN32;NOT CMAKE_CROSSCOMPILING" OFF)
if(SE_FLATLAND OR "flatland" IN_LIST SE_RENDERER)
    list(APPEND SE_RENDERER_VALID_OPTIONS "flatland")
	set(SE_WINDOWING flatland)
	set(SE_AUDIO_ENGINE flatland)
endif()
if(NOT DEFINED SE_RENDERER_PRIORITY)
    set(SE_RENDERER_PRIORITY "all" "vflash" "metal" "d3d9" "opengl_core" "xbox" "gx2" "sdl2" "sdl3" "opengl" "gdi" "sdl1" "citro2d" "gl2d" "playdate" "headless")
endif()
set_preferred_cache_var(SE_RENDERER "${SE_RENDERER_PRIORITY}" "${SE_RENDERER_VALID_OPTIONS}" "Select the desired renderer backend." ALLOW_LIST)

add_library(renderer_interface INTERFACE)
if(SE_RENDERER STREQUAL "all")

    if("sdl3" IN_LIST SE_RENDERER_VALID_OPTIONS AND "sdl2" IN_LIST SE_RENDERER_VALID_OPTIONS)
        list(REMOVE_ITEM SE_RENDERER_VALID_OPTIONS "sdl3")
    endif()
    if("sdl3" IN_LIST SE_RENDERER_VALID_OPTIONS AND "sdl1" IN_LIST SE_RENDERER_VALID_OPTIONS)
        list(REMOVE_ITEM SE_RENDERER_VALID_OPTIONS "sdl1")
    endif()
    if("sdl2" IN_LIST SE_RENDERER_VALID_OPTIONS AND "sdl1" IN_LIST SE_RENDERER_VALID_OPTIONS)
        list(REMOVE_ITEM SE_RENDERER_VALID_OPTIONS "sdl1")
    endif()

    set(SE_RENDERER_ACTIVE ${SE_RENDERER_VALID_OPTIONS})
else()
    set(SE_RENDERER_ACTIVE ${SE_RENDERER})
endif()
foreach(RENDERER_OPT IN LISTS SE_RENDERER_ACTIVE)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/cmake/renderers/${RENDERER_OPT}.cmake")
        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/renderers/${RENDERER_OPT}.cmake")
    endif()
endforeach()

if(SE_WINDOWING_VALID_OPTIONS)
    list(APPEND SE_WINDOWING_VALID_OPTIONS "all")
    list(REMOVE_DUPLICATES SE_WINDOWING_VALID_OPTIONS)
endif()

set(SE_WINDOWING_PRIORITY "all" "xbox" "cocoa" "win32" "glfw" "sdl3" "sdl2" "sdl1" "3ds" "nds" "playdate" "wiiu" "headless" "libretro")
set_preferred_cache_var(SE_WINDOWING "${SE_WINDOWING_PRIORITY}" "${SE_WINDOWING_VALID_OPTIONS}" "Select the desired windowing backend." ALLOW_LIST)

add_library(windowing_interface INTERFACE)
if(SE_WINDOWING STREQUAL "all")
    if("sdl3" IN_LIST SE_WINDOWING_VALID_OPTIONS AND "sdl2" IN_LIST SE_WINDOWING_VALID_OPTIONS)
        list(REMOVE_ITEM SE_WINDOWING_VALID_OPTIONS "sdl3")
    endif()
    if("sdl3" IN_LIST SE_WINDOWING_VALID_OPTIONS AND "sdl1" IN_LIST SE_WINDOWING_VALID_OPTIONS)
        list(REMOVE_ITEM SE_WINDOWING_VALID_OPTIONS "sdl1")
    endif()
    if("sdl2" IN_LIST SE_WINDOWING_VALID_OPTIONS AND "sdl1" IN_LIST SE_WINDOWING_VALID_OPTIONS)
        list(REMOVE_ITEM SE_WINDOWING_VALID_OPTIONS "sdl1")
    endif()

    set(SE_WINDOWING_ACTIVE ${SE_WINDOWING_VALID_OPTIONS})
else()
    set(SE_WINDOWING_ACTIVE ${SE_WINDOWING})
endif()
foreach(WINDOWING_OPT IN LISTS SE_WINDOWING_ACTIVE)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/cmake/windowing/${WINDOWING_OPT}.cmake")
        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/windowing/${WINDOWING_OPT}.cmake")
    endif()
endforeach()

if(NOT DEFINED SE_ZIP_BACKEND_VALID_OPTIONS)
    set(SE_ZIP_BACKEND_VALID_OPTIONS "miniz" "minizip")
endif()
set_preferred_cache_var(SE_ZIP_BACKEND "miniz" "${SE_ZIP_BACKEND_VALID_OPTIONS}" "Select the zip library used to read .sb3 archives.")

if((SE_DOWNLOAD OR SE_CLOUDVARS) AND NOT EMSCRIPTEN)
    set_preferred_cache_var(SE_TLS_BACKEND "${SE_TLS_BACKEND_PRIORITY}" "${SE_TLS_BACKEND_VALID_OPTIONS}" "Select the TLS library used for https and wss connections.")
endif()

list(APPEND SE_AUDIO_ENGINE_VALID_OPTIONS "all" "libretro" "headless")
if(SE_AUDIO_ENGINE_DEFAULT IN_LIST SE_AUDIO_ENGINE_VALID_OPTIONS)
    set(
        SE_AUDIO_ENGINE
        ${SE_AUDIO_ENGINE_DEFAULT}
        CACHE STRING "Select the desired audio backend."
    )
else()
    set(
        SE_AUDIO_ENGINE
        "headless"
        CACHE STRING "Select the desired audio backend."
    )
endif()
string(REPLACE "," ";" SE_AUDIO_ENGINE "${SE_AUDIO_ENGINE}")
list(LENGTH SE_AUDIO_ENGINE SE_AUDIO_ENGINE_COUNT)
if(SE_AUDIO_ENGINE_COUNT GREATER 1)
    if("all" IN_LIST SE_AUDIO_ENGINE)
        set(SE_AUDIO_ENGINE "all")
    else()
        list(REMOVE_DUPLICATES SE_AUDIO_ENGINE)
    endif()
endif()
foreach(SE_AUDIO_ITEM ${SE_AUDIO_ENGINE})
    if(NOT SE_AUDIO_ITEM IN_LIST SE_AUDIO_ENGINE_VALID_OPTIONS)
        message(
            FATAL_ERROR
            "Invalid value for SE_AUDIO_ENGINE: '${SE_AUDIO_ITEM}'. Must be one of: ${SE_AUDIO_ENGINE_VALID_OPTIONS}"
        )
    endif()
endforeach()

if(SE_AUDIO)
    add_library(audio_interface INTERFACE)
    if(SE_AUDIO_ENGINE STREQUAL "all")

        if("sdl3" IN_LIST SE_AUDIO_ENGINE_VALID_OPTIONS AND "sdl2" IN_LIST SE_AUDIO_ENGINE_VALID_OPTIONS)
            list(REMOVE_ITEM SE_AUDIO_ENGINE_VALID_OPTIONS "sdl3")
        endif()
        if("sdl3" IN_LIST SE_AUDIO_ENGINE_VALID_OPTIONS AND "sdl1" IN_LIST SE_AUDIO_ENGINE_VALID_OPTIONS)
            list(REMOVE_ITEM SE_AUDIO_ENGINE_VALID_OPTIONS "sdl1")
        endif()
        if("sdl2" IN_LIST SE_AUDIO_ENGINE_VALID_OPTIONS AND "sdl1" IN_LIST SE_AUDIO_ENGINE_VALID_OPTIONS)
            list(REMOVE_ITEM SE_AUDIO_ENGINE_VALID_OPTIONS "sdl1")
        endif()

        set(SE_AUDIO_ENGINE_ACTIVE ${SE_AUDIO_ENGINE_VALID_OPTIONS})
    else()
        set(SE_AUDIO_ENGINE_ACTIVE ${SE_AUDIO_ENGINE})
    endif()
    foreach(AUDIO_OPT IN LISTS SE_AUDIO_ENGINE_ACTIVE)
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/cmake/audio/${AUDIO_OPT}.cmake")
            include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/audio/${AUDIO_OPT}.cmake")
        endif()
    endforeach()
    if(NOT SE_AUDIO_ENGINE STREQUAL "all" AND "flatland" IN_LIST SE_RENDERER_VALID_OPTIONS AND NOT "flatland" IN_LIST SE_AUDIO_ENGINE)
        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/audio/flatland.cmake")
    endif()
endif()

if(NOT DEFINED SE_BUNDLE_DEFAULT)
    set(SE_BUNDLE_DEFAULT OFF)
endif()
cmake_dependent_option(SE_BUNDLE "Embed assets and project into the executable with bundle.cmake instead of loading from the working directory" ${SE_BUNDLE_DEFAULT} "SE_ALLOW_BUNDLE" OFF)

set(CMAKE_FIND_LIBRARY_CUSTOM_LIB_DIRS OFF)

# Copy graphics files to romfs
if(SE_MENU)
    if(NINTENDO_DS)
        file(GLOB_RECURSE GFXFILES
            "${CMAKE_CURRENT_SOURCE_DIR}/gfx/menu/*"
            "${CMAKE_CURRENT_SOURCE_DIR}/gfx/ingame/*"
            "${CMAKE_CURRENT_SOURCE_DIR}/gfx/translations/*"
            "${CMAKE_CURRENT_SOURCE_DIR}/gfx/nds/mm_ds.wav"
        )
    else()
        file(GLOB_RECURSE GFXFILES
            "${CMAKE_CURRENT_SOURCE_DIR}/gfx/menu/*"
            "${CMAKE_CURRENT_SOURCE_DIR}/gfx/ingame/*"
            "${CMAKE_CURRENT_SOURCE_DIR}/gfx/translations/*"
        )
    endif()

else()
    if(NINTENDO_DS)
        file(GLOB_RECURSE GFXFILES
            "${CMAKE_CURRENT_SOURCE_DIR}/gfx/menu/Ubuntu-Bold.ttf"
            "${CMAKE_CURRENT_SOURCE_DIR}/gfx/ingame/*"
            "${CMAKE_CURRENT_SOURCE_DIR}/gfx/translations/*"
        )
    else()
        file(GLOB_RECURSE GFXFILES
            "${CMAKE_CURRENT_SOURCE_DIR}/gfx/ingame/*"
            "${CMAKE_CURRENT_SOURCE_DIR}/gfx/translations/*"
        )
    endif()
endif()

if(NOT SE_SVG)
    list(FILTER GFXFILES EXCLUDE REGEX ".*/gfx/ingame/fonts/.*")
endif()

if(SE_JS_EXTENSIONS)
    file(GLOB_RECURSE SE_JS_GFXFILES "${CMAKE_CURRENT_SOURCE_DIR}/gfx/js/*")
    list(APPEND GFXFILES ${SE_JS_GFXFILES})
endif()

if(NINTENDO_3DS OR NINTENDO_GAMECUBE OR PSP OR XBOX OR (SE_PLATFORM MATCHES "^(xbox|playdate)$"))
    list(FILTER GFXFILES EXCLUDE REGEX ".*/gfx/menu/RedditSansFudge-(Bold|Regular)(-small)?\\.ttf$")
elseif(NINTENDO_DS)
    list(FILTER GFXFILES EXCLUDE REGEX ".*/gfx/menu/RedditSans.*")
else()
    list(FILTER GFXFILES EXCLUDE REGEX ".*/gfx/menu/RedditSansFudge-(Bold|Regular)-small\\.ttf$")
endif()

if((SE_DOWNLOAD OR SE_CLOUDVARS) AND NOT EMSCRIPTEN AND SE_TLS_BACKEND MATCHES "^(mbedtls|openssl)$")
    list(APPEND GFXFILES "${CMAKE_CURRENT_SOURCE_DIR}/gfx/certs/cacert.pem")
endif()

foreach(file IN LISTS GFXFILES)
    file(RELATIVE_PATH REL_PATH "${CMAKE_CURRENT_SOURCE_DIR}/gfx" "${file}")

    set(DEST_PATH "${CMAKE_CURRENT_SOURCE_DIR}/romfs/gfx/${REL_PATH}")

    get_filename_component(DEST_DIR "${DEST_PATH}" DIRECTORY)
    file(MAKE_DIRECTORY "${DEST_DIR}")

    configure_file("${file}" "${DEST_PATH}" COPYONLY)
endforeach()

if(SE_MENU AND (NINTENDO_3DS OR NINTENDO_GAMECUBE OR PSP OR XBOX OR (SE_PLATFORM STREQUAL "xbox")))
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/gfx/menu/RedditSansFudge-Bold-small.ttf"
        "${CMAKE_CURRENT_SOURCE_DIR}/romfs/gfx/menu/RedditSansFudge-Bold.ttf"
        COPYONLY
    )
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/gfx/menu/RedditSansFudge-Regular-small.ttf"
        "${CMAKE_CURRENT_SOURCE_DIR}/romfs/gfx/menu/RedditSansFudge-Regular.ttf"
        COPYONLY
    )
endif()

set(PLATFORM_DIRS ${SE_PLATFORM})
list(TRANSFORM PLATFORM_DIRS PREPEND "source/platforms/")

set(SOURCES "source" "source/runtime"  "source/ui" "source/menus" "source/runtime/executor" "source/runtime/blocks" "source/runtime/parser" "source/runtime/jit" "source/runtime/jit/ir" "source/runtime/zip/${SE_ZIP_BACKEND}" "source/platforms" ${PLATFORM_DIRS} ${SE_EXTRA_SOURCE_DIRS})

if(SE_JIT_SUPPORTED)
    list(APPEND SOURCES "source/runtime/jit/backends/${SE_JIT_BACKEND}")
    if(NOT SE_JIT_OPT_BACKEND STREQUAL "none")
        list(APPEND SOURCES "source/runtime/jit/backends/${SE_JIT_OPT_BACKEND}")
    endif()
endif()

foreach(RENDERER_OPT IN LISTS SE_RENDERER_ACTIVE)
    list(APPEND SOURCES "source/renderers/${RENDERER_OPT}")
endforeach()

foreach(WINDOWING_OPT IN LISTS SE_WINDOWING_ACTIVE)
    list(APPEND SOURCES "source/windowing/${WINDOWING_OPT}")
endforeach()

foreach(AUDIO_OPT IN LISTS SE_AUDIO_ENGINE_ACTIVE)
    list(APPEND SOURCES "source/audio/${AUDIO_OPT}")
endforeach()
if("flatland" IN_LIST SE_RENDERER_VALID_OPTIONS AND NOT SE_AUDIO_ENGINE STREQUAL "all" AND NOT "flatland" IN_LIST SE_AUDIO_ENGINE) # Flatland needs its own audio backend
    list(APPEND SOURCES "source/audio/flatland")
endif()

if((SE_DOWNLOAD OR SE_CLOUDVARS) AND NOT EMSCRIPTEN)
    list(APPEND SOURCES "source/net" "source/net/tls/${SE_TLS_BACKEND}")
endif()

if(SE_CUSTOM_EXTENSIONS)
    list(APPEND SOURCES "source/runtime/extensions")
endif()

if(SE_JS_EXTENSIONS)
    list(APPEND SOURCES "source/runtime/js" "source/runtime/jsext")
endif()

set(ABSOLUTE_SOURCES "")
foreach(src IN LISTS SOURCES)
    list(APPEND ABSOLUTE_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/${src}")
endforeach()

set(ABSOLUTE_INCLUDES "")
foreach(src IN LISTS SOURCES)
    string(REPLACE "source" "include" inc "${src}")
    list(APPEND ABSOLUTE_INCLUDES "${CMAKE_CURRENT_SOURCE_DIR}/${inc}")
    list(APPEND ABSOLUTE_INCLUDES "${CMAKE_CURRENT_SOURCE_DIR}/${src}")
endforeach()

set(SOURCE_FILES)
foreach(DIR IN LISTS ABSOLUTE_SOURCES)
    file(GLOB DIR_SOURCES
        ${DIR}/*.cpp
        ${DIR}/*.c
        ${DIR}/*.cc
        ${DIR}/*.mm
    )
    list(APPEND SOURCE_FILES ${DIR_SOURCES})
endforeach()

if(APPLE)
    set(SE_OBJCXX_FILES ${SOURCE_FILES})
    list(FILTER SE_OBJCXX_FILES INCLUDE REGEX ".*\\.mm$")
    if(SE_OBJCXX_FILES)
        set_source_files_properties(${SE_OBJCXX_FILES} PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    endif()
endif()

if(NOT SE_PLATFORM MATCHES "^(xbox|xbox360)$")
    list(FILTER SOURCE_FILES EXCLUDE REGEX ".*/source/runtime/udp_trace\\.cpp$")
endif()

if(XBOX360)
    list(FILTER SOURCE_FILES EXCLUDE REGEX ".*/source/log\\.cpp$")
endif()

if(WIN32 AND NOT XBOX)
    list(APPEND SOURCE_FILES "${CMAKE_CURRENT_BINARY_DIR}/resource.rc")
endif()

if(XBOX)
    list(FILTER SOURCE_FILES EXCLUDE REGEX ".*/source/filesystem\\.cpp$")
endif()

if(SE_LIBRARY)
    list(FILTER SOURCE_FILES EXCLUDE REGEX ".*/main\\.cpp$")
    list(FILTER SOURCE_FILES EXCLUDE REGEX ".*/libretro\\.cpp$")
endif()

add_library(se-interface INTERFACE)

# Force no exceptions or rtti
target_compile_options(se-interface INTERFACE
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-fno-exceptions -fno-rtti>
  $<$<CXX_COMPILER_ID:MSVC>:/EHs-c- /GR->
)
target_compile_options(se-interface INTERFACE
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off> # JavaScript doesn't use fused add/multiply and if we do it we can introduce parity issues at large numbers
)
target_compile_definitions(se-interface INTERFACE nsel_CONFIG_NO_EXCEPTIONS=1)

if(SE_EXECUTABLE)
    if(LIBRETRO)
        add_library(scratch-everywhere SHARED ${SOURCE_FILES})
        set_target_properties(scratch-everywhere PROPERTIES PREFIX "")
        cl_add_dep(scratch-everywhere libretro)
    elseif(SE_LIBRARY)
        add_library(scratch-everywhere ${SOURCE_FILES})
    elseif(VFLASH)
        vflash_create_executable()
    else()
        add_executable(scratch-everywhere WIN32 ${SOURCE_FILES})
    endif()

    if(SE_LIBRARY)
        target_compile_definitions(scratch-everywhere PRIVATE SE_BUILD_LIBRARY)
    endif()

    set_target_properties(scratch-everywhere PROPERTIES OUTPUT_NAME "${SE_OUTPUT_NAME}")
    target_link_libraries(scratch-everywhere PRIVATE se-interface)

    if(SE_ASAN)
        target_compile_options(scratch-everywhere PRIVATE -fsanitize=address -fno-omit-frame-pointer)
        target_link_libraries(scratch-everywhere PRIVATE -fsanitize=address)
        target_compile_definitions(scratch-everywhere PRIVATE SE_ASAN_BUILD)
    endif()

    set_target_properties(scratch-everywhere PROPERTIES ENABLE_EXPORTS TRUE)

    if(SE_STATIC_LIBGCC)
        target_link_options(scratch-everywhere PRIVATE "-static-libgcc")
    endif()
    if(SE_STATIC_LIBSTDCPP)
        target_link_options(scratch-everywhere PRIVATE "-static-libstdc++")
    endif()

    if(UBUNTU_TOUCH_1604)
        target_link_libraries(scratch-everywhere PRIVATE c++fs)
	elseif(UBUNTU_TOUCH)
		find_library(CXXFS_LIBRARY c++fs)
		if(CXXFS_LIBRARY)
			target_link_libraries(scratch-everywhere PRIVATE ${CXXFS_LIBRARY})
		endif()
		find_library(STDCXXFS_LIBRARY stdc++fs)
		if(STDCXXFS_LIBRARY)
			target_link_libraries(scratch-everywhere PRIVATE ${STDCXXFS_LIBRARY})
		endif()
	endif()

    if(NOT BUILD_SHARED_LIBS AND MINGW)
        if("${SE_JIT_OPT_BACKEND}" STREQUAL "llvm")
            target_link_options(scratch-everywhere PRIVATE "-static-libgcc" "-static-libstdc++")
        else()
            target_link_options(scratch-everywhere PRIVATE "-static" "-static-libgcc" "-static-libstdc++")
        endif()
    endif()

    # TODO: Move to cmake/platforms/wasm.cmake
    if(EMSCRIPTEN)
        set_target_properties(scratch-everywhere PROPERTIES SUFFIX ".html")
        set(PRELOAD_OPTIONS)
        if(NOT SE_BUNDLE)
            set(PRELOAD_OPTIONS "--preload-file" "${CMAKE_CURRENT_SOURCE_DIR}/romfs@/romfs" "--use-preload-plugins")
        endif()
        target_link_options(scratch-everywhere PRIVATE ${PRELOAD_OPTIONS} "-sALLOW_MEMORY_GROWTH=1" "-sALLOW_TABLE_GROWTH=1" "-sEXPORTED_RUNTIME_METHODS=[ccall,HEAPU8,FS,addRunDependency,removeRunDependency,wasmTable,wasmMemory]" "-sEXPORTED_FUNCTIONS=[_main,_malloc,_free]" "--shell-file" "${CMAKE_CURRENT_SOURCE_DIR}/gfx/wasm/shell.html")
    endif()
endif()

target_include_directories(se-interface INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/external-include)
if(DEFINED SE_PLATFORM_DEFINITIONS)
    target_compile_definitions(se-interface INTERFACE ${SE_PLATFORM_DEFINITIONS})
endif()

if(SE_BUNDLE)
    if(SE_ZIP_BACKEND STREQUAL "minizip")
        set(BUNDLE_USE_ZLIB ON)
    endif()

    cl_import_source(
        NAME bundle_cmake
        DOWNLOAD_ONLY
        REPO https://github.com/gradylink/bundle.cmake.git
        REF 21611e9b619952e64eb6d8f57f1c521eccf49b03
    )
    include("${CL_SOURCE_DIR}/cmake/bundle.cmake")

    function(_bundle_ensure_runtime_target)
        if(TARGET bundle_runtime)
            return()
        endif()

        _bundle_ensure_catalog()

        add_library(bundle_runtime STATIC "${_BUNDLE_ROOT_DIR}/src/bundle_runtime.c")
        target_include_directories(bundle_runtime PUBLIC "${_BUNDLE_ROOT_DIR}/src")

        if(BUNDLE_USE_ZLIB)
            cl_add_dep(bundle_runtime zlib PUBLIC)
            target_compile_definitions(bundle_runtime PUBLIC BUNDLE_USE_ZLIB=1)
            _bundle_log(STATUS "using zlib (via Catalog) for DEFLATE decompression")
        else()
            cl_add_dep(bundle_runtime miniz PUBLIC STATIC)
            _bundle_log(STATUS "using miniz (via Catalog) for DEFLATE decompression")
        endif()
    endfunction()

    set(SE_ROMFS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/romfs")

    set(SE_ASSET_DIRS "${SE_ROMFS_DIR}/gfx")
    if(IS_DIRECTORY "${SE_ROMFS_DIR}/extensions")
        list(APPEND SE_ASSET_DIRS "${SE_ROMFS_DIR}/extensions")
    endif()

    bundle_add(se_assets
        BASE_DIR "${SE_ROMFS_DIR}"
        DIRECTORIES ${SE_ASSET_DIRS}
        COMPRESSION DEFLATE
    )

    set(SE_PROJECT_FILES "")
    set(SE_PROJECT_DIRS "")
    if(IS_DIRECTORY "${SE_ROMFS_DIR}/project")
        list(APPEND SE_PROJECT_DIRS "${SE_ROMFS_DIR}/project")
    endif()
    if(EXISTS "${SE_ROMFS_DIR}/project.sb3")
        list(APPEND SE_PROJECT_FILES "${SE_ROMFS_DIR}/project.sb3")
    endif()
    if(EXISTS "${SE_ROMFS_DIR}/project.sb3.json")
        list(APPEND SE_PROJECT_FILES "${SE_ROMFS_DIR}/project.sb3.json")
    endif()
    if(NOT SE_PROJECT_FILES AND NOT SE_PROJECT_DIRS)
        set(SE_PROJECT_PLACEHOLDER "${SE_ROMFS_DIR}/.bundle_project_empty") # bundle.cmake requires at least 1 file
        file(WRITE "${SE_PROJECT_PLACEHOLDER}" "")
        list(APPEND SE_PROJECT_FILES "${SE_PROJECT_PLACEHOLDER}")
    endif()

    bundle_add(se_project
        BASE_DIR "${SE_ROMFS_DIR}"
        FILES ${SE_PROJECT_FILES}
        DIRECTORIES ${SE_PROJECT_DIRS}
        COMPRESSION STORE
    )

    # Translate bundle symbols to a format compatible with xbox
    if(XBOX OR (WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 4))
        foreach(_b se_assets se_project)
            set(_s "${CMAKE_CURRENT_BINARY_DIR}/bundle/${_b}/${_b}_data.S")
            file(READ "${_s}" _src)
            if(NOT _src MATCHES "_bundle_${_b}_data")
                string(REPLACE "bundle_${_b}_data" "_bundle_${_b}_data" _src "${_src}")
                file(WRITE "${_s}" "${_src}")
            endif()
        endforeach()
    endif()

    target_link_libraries(se-interface INTERFACE se_assets se_project)
    target_compile_definitions(se-interface INTERFACE USE_BUNDLE)
endif()

foreach(WINDOWING_OPT IN LISTS SE_WINDOWING_ACTIVE)
    string(TOUPPER "WINDOWING_${WINDOWING_OPT}" WINDOWING_DEFINITION)
    target_compile_definitions(se-interface INTERFACE ${WINDOWING_DEFINITION})
endforeach()

foreach(RENDERER_OPT IN LISTS SE_RENDERER_ACTIVE)
    string(TOUPPER "RENDERER_${RENDERER_OPT}" RENDERER_DEFINITION)
    target_compile_definitions(se-interface INTERFACE ${RENDERER_DEFINITION})
endforeach()

if(SE_AUDIO)
    foreach(AUDIO_OPT IN LISTS SE_AUDIO_ENGINE_ACTIVE)
        string(TOUPPER "AUDIO_${AUDIO_OPT}" AUDIO_DEFINITION)
        target_compile_definitions(se-interface INTERFACE ${AUDIO_DEFINITION})
    endforeach()
    if(NOT SE_AUDIO_ENGINE STREQUAL "all" AND "flatland" IN_LIST SE_RENDERER_VALID_OPTIONS AND NOT "flatland" IN_LIST SE_AUDIO_ENGINE)
        target_compile_definitions(se-interface INTERFACE AUDIO_FLATLAND)
    endif()
endif()

if(TARGET threads_interface)
    target_link_libraries(se-interface INTERFACE threads_interface)
endif()

target_link_libraries(se-interface INTERFACE renderer_interface)
target_link_libraries(se-interface INTERFACE windowing_interface)
if(SE_AUDIO)
    target_link_libraries(se-interface INTERFACE audio_interface)
    if(NOT NINTENDO_DS AND NOT VFLASH AND NOT SE_PLATFORM STREQUAL "playdate")
        cl_add_dep(se-interface stb_vorbis)
        cl_add_dep(se-interface tsf)
    endif()
    cl_add_dep(se-interface dr_libs)
endif()

if(SE_ALLOW_NATIVE_EXTENSIONS)
    target_compile_definitions(se-interface INTERFACE ENABLE_NATIVE_EXTENSIONS)
endif()
if(SE_CACHING)
    target_compile_definitions(se-interface INTERFACE ENABLE_CACHING)
endif()
if(SE_AUDIO)
    target_compile_definitions(se-interface INTERFACE ENABLE_AUDIO)
endif()
if(SE_SOUND_CACHE)
    target_compile_definitions(se-interface INTERFACE ENABLE_SOUND_CACHE SE_SOUND_CACHE_MB=${SE_SOUND_CACHE_MB})
endif()
target_compile_definitions(se-interface INTERFACE SE_SVG_GROWTH_PERCENT=${SE_SVG_GROWTH_PERCENT})
if(SE_MENU)
    target_compile_definitions(se-interface INTERFACE ENABLE_MENU)
endif()
if(SE_LOADSCREEN)
    target_compile_definitions(se-interface INTERFACE ENABLE_LOADSCREEN)
endif()
if((SE_DOWNLOAD OR SE_CLOUDVARS) AND NOT EMSCRIPTEN)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/tls/${SE_TLS_BACKEND}.cmake")
endif()
if(SE_DOWNLOAD)
    target_compile_definitions(se-interface INTERFACE ENABLE_DOWNLOAD)
    if(EMSCRIPTEN)
        target_compile_options(se-interface INTERFACE "-sFETCH=1")
        target_link_options(se-interface INTERFACE "-sFETCH=1")
    endif()
endif()
if(SE_CLOUDVARS)
    target_compile_definitions(se-interface INTERFACE ENABLE_CLOUDVARS)
    if(EMSCRIPTEN)
        target_link_options(se-interface INTERFACE "-lwebsocket.js")
    else()
        cl_add_dep(se-interface wslay)
    endif()
endif()
if(WIN32 AND (SE_DOWNLOAD OR SE_CLOUDVARS))
    target_link_libraries(se-interface INTERFACE ws2_32 bcrypt)
endif()

if(SE_DECTALK)
	if(NOT DEFINED SE_DECTALK_BACKEND_VALID_OPTIONS)
		set(SE_DECTALK_BACKEND_VALID_OPTIONS kontalk sharpvox dectalkmini)
	endif()
	set(SE_DECTALK_BACKEND_PRIORITY kontalk sharpvox dectalkmini)
	set_preferred_cache_var(SE_DECTALK_BACKEND "${SE_DECTALK_BACKEND_PRIORITY}" "${SE_DECTALK_BACKEND_VALID_OPTIONS}" "Which DECTalk implementation to use for local TTS, SharpVox is an independent implementation free of the licensing issues of dectalkmini.")

    target_compile_definitions(se-interface INTERFACE ENABLE_DECTALK)

	if(SE_DECTALK_BACKEND STREQUAL "dectalkmini")
		cl_add_dep(se-interface dtc)
	else()
		cl_add_dep(se-interface gh:dectalk/SharpVoxTTS)
		target_compile_definitions(se-interface INTERFACE DECTALK_USE_KONTALK)
	endif()
endif()

if(SE_DISCORD_RPC)
    target_compile_definitions(se-interface INTERFACE ENABLE_DISCORD_RPC "SE_DISCORD_APP_ID=\"${SE_DISCORD_APP_ID}\"")
    cl_add_dep(se-interface gh:gradylink/drpc)
endif()

if(SE_DECTALK_DEFAULT)
    target_compile_definitions(se-interface INTERFACE DECTALK_DEFAULT)
endif()

if(SE_CUSTOM_EXTENSIONS)
    target_compile_definitions(se-interface INTERFACE ENABLE_CUSTOM_EXTENSIONS)
endif()

if(SE_BITMAP)
    target_compile_definitions(se-interface INTERFACE ENABLE_BITMAP)
endif()

if(SE_SVG)
    target_compile_definitions(se-interface INTERFACE ENABLE_SVG)
endif()

if(SE_INSPECTOR)
    target_compile_definitions(se-interface INTERFACE ENABLE_INSPECTOR)
endif()

if(SE_HAS_TOUCH)
    target_compile_definitions(se-interface INTERFACE PLATFORM_HAS_TOUCH)
endif()
if(SE_HAS_MOUSE)
    target_compile_definitions(se-interface INTERFACE PLATFORM_HAS_MOUSE)
endif()
if(SE_HAS_KEYBOARD)
    target_compile_definitions(se-interface INTERFACE PLATFORM_HAS_KEYBOARD)
endif()
if(SE_HAS_CONTROLLER)
    target_compile_definitions(se-interface INTERFACE PLATFORM_HAS_CONTROLLER)
endif()

cl_add_dep(se-interface ryuJS)

if(SE_JIT)
    if(SE_JIT_SUPPORTED)
        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/jit/${SE_JIT_BACKEND}.cmake")
        target_compile_definitions(se-interface INTERFACE SE_JIT)
        if(SE_JIT_SOFT_F64 OR SE_PLATFORM MATCHES "^(psp|playdate)$")
            target_compile_definitions(se-interface INTERFACE SE_SLJIT_SOFT_F64)
        endif()
        string(TOUPPER "JIT_BACKEND_${SE_JIT_BACKEND}" JIT_BACKEND_DEFINITION)
        target_compile_definitions(se-interface INTERFACE ${JIT_BACKEND_DEFINITION})
        if(NOT SE_JIT_OPT_BACKEND STREQUAL "none")
            include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/jit/${SE_JIT_OPT_BACKEND}.cmake")
            string(TOUPPER "JIT_OPT_BACKEND_${SE_JIT_OPT_BACKEND}" JIT_OPT_BACKEND_DEFINITION)
            target_compile_definitions(se-interface INTERFACE ${JIT_OPT_BACKEND_DEFINITION})
        endif()
        if(SE_JIT_BACKGROUND)
            target_compile_definitions(se-interface INTERFACE JIT_BACKGROUND_COMPILE)
        endif()
    else()
        message(STATUS "SE_JIT is on but ${SE_JIT_REASON}, building without the JIT")
    endif()
endif()

cl_add_dep(se-interface yyjson)
if(SE_ZIP_BACKEND STREQUAL "minizip")
    set(CL_DISABLE_system_minizip TRUE)
    set(CL_DISABLE_package_minizip TRUE)
    cl_add_dep(se-interface minizip)
else()
    cl_add_dep(se-interface miniz)
endif()
cl_add_dep(se-interface expected-lite)
if(NOT XBOX AND NOT XBOX360 AND NOT VFLASH)
    cl_add_dep(se-interface __getexecname)
endif()
if(DEFINED SE_WINDOWING AND (CMAKE_SYSTEM_NAME MATCHES "^(Windows|Darwin|Linux|FreeBSD|DragonFly|NetBSD|OpenBSD|SunOS)$") AND NOT IOS AND NOT ANDROID AND NOT WEBOS AND NOT LIBRETRO AND NOT XBOX AND NOT PS4)
    if(SE_WINDOWING STREQUAL "flatland" OR PLAYDATE)
        target_compile_definitions(se-interface INTERFACE SE_NO_LIBDLGMOD)
    else()
        cl_add_dep(se-interface libdlgmod)
    endif()
endif()

if(SE_JS_EXTENSIONS)
    if(NOT SE_ALLOW_NATIVE_EXTENSIONS)
        set(CMAKE_DL_LIBS "")
    endif()
    if(XBOX)
        set(CL_quickjs-ng_PATCHES "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/quickjs-xbox.patch")
    endif()
    set(QJS_ENABLE_INSTALL OFF CACHE BOOL "Enable quickjs installation" FORCE)
    cl_add_dep(se-interface quickjs-ng OPTIONS QJS_BUILD_LIBC OFF)
    if(TARGET qjs)
        target_compile_definitions(qjs PRIVATE __STDC_NO_THREADS__ __STDC_NO_ATOMICS__)

        get_target_property(_qjs_source_dir qjs SOURCE_DIR)
        get_property(_qjs_targets DIRECTORY "${_qjs_source_dir}" PROPERTY BUILDSYSTEM_TARGETS)
        foreach(_qjs_target IN LISTS _qjs_targets)
            if(NOT _qjs_target STREQUAL "qjs")
                set_target_properties(${_qjs_target} PROPERTIES EXCLUDE_FROM_ALL TRUE)
            endif()
        endforeach()
    endif()
    target_compile_definitions(se-interface INTERFACE ENABLE_JS_EXTENSIONS)
endif()

if(SE_CUSTOM_EXTENSIONS)
    cl_add_dep(se-interface lua51) # No idea why i fucking need this, it should be handled by sol2.cmake but it wasn't working with the system deps so...
    cl_add_dep(se-interface sol2)

    if(SE_LUA_INCLUDE_DIR)
        set(_se_lua_shim_dir "${CMAKE_BINARY_DIR}/_lua_shim")
        file(MAKE_DIRECTORY "${_se_lua_shim_dir}/lua")
        foreach(_se_lua_hdr lua.h lauxlib.h lualib.h lua.hpp luaconf.h luajit.h)
            if(EXISTS "${SE_LUA_INCLUDE_DIR}/${_se_lua_hdr}")
                file(WRITE "${_se_lua_shim_dir}/${_se_lua_hdr}" "#include \"${SE_LUA_INCLUDE_DIR}/${_se_lua_hdr}\"\n")
                file(WRITE "${_se_lua_shim_dir}/lua/${_se_lua_hdr}" "#include \"${SE_LUA_INCLUDE_DIR}/${_se_lua_hdr}\"\n")
            endif()
        endforeach()
        target_include_directories(se-interface BEFORE INTERFACE "${_se_lua_shim_dir}")
    endif()
endif()

if(SE_SVG)
    cl_add_dep(se-interface lunasvg)
    cl_add_dep(se-interface plutovg)
endif()

if(SE_BITMAP)
    cl_add_dep(se-interface stb_image)
endif()

target_include_directories(se-interface INTERFACE ${ABSOLUTE_INCLUDES} ${CMAKE_CURRENT_BINARY_DIR})

if(COMMAND package_platform)
    package_platform()
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/add_extension.cmake")
