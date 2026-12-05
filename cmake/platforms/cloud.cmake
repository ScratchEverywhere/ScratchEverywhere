# SE! Cloud Node
#
# This is intentionally an extension of the PC port: it reuses the PC platform
# sources (window creation, OS helpers, filesystem layout) but only enables the
# streaming renderer/windowing/audio backends, and strips everything that does
# not make sense for a headless server process (menu, load screen, inspector,
# Discord RPC, DECtalk, custom/native extensions, downloads, cloud variables).

include("${CMAKE_CURRENT_LIST_DIR}/pc.cmake")

set(SE_DEFAULT_OUTPUT_NAME "scratch-cloud")

set(SE_RENDERER_VALID_OPTIONS "cloud")
set(SE_WINDOWING_VALID_OPTIONS "cloud")
set(SE_AUDIO_ENGINE_VALID_OPTIONS "cloud")

set(SE_RENDERER "cloud")
set(SE_WINDOWING "cloud")
set(SE_AUDIO_ENGINE "cloud")
set(SE_AUDIO_ENGINE_DEFAULT "cloud")

set(SE_PLATFORM "cloud")
set(SE_PLATFORM_DEFINITIONS "__PC__" "SE_CLOUD")

set(SE_EXTRA_SOURCE_DIRS "source/platforms/pc")

set(SE_HAS_TOUCH FALSE)
set(SE_HAS_MOUSE TRUE)
set(SE_HAS_KEYBOARD TRUE)
set(SE_HAS_CONTROLLER TRUE)
set(SE_HAS_THREADS ON)

set(SE_ALLOW_BUNDLE OFF)
set(SE_BUNDLE_DEFAULT OFF)
set(SE_ALLOW_CLOUDVARS OFF)
set(SE_ALLOW_DOWNLOAD OFF)
set(SE_ALLOW_DISCORD_RPC OFF)
set(SE_ALLOW_NATIVE_EXTENSIONS OFF)
set(SE_ALLOW_CUSTOM_EXTENSIONS OFF)
set(SE_ASAN OFF)
set(SE_CACHING_DEFAULT ON)

set(SE_MENU OFF CACHE BOOL "Enables the SE! Main Menu." FORCE)
set(SE_LOADSCREEN OFF CACHE BOOL "Enables SE!'s load screen." FORCE)
set(SE_INSPECTOR OFF CACHE BOOL "Enables the runtime Inspector." FORCE)
set(SE_DISCORD_RPC OFF CACHE BOOL "Enable Discord Rich Presence." FORCE)
set(SE_DECTALK OFF CACHE BOOL "Build DECtalk for TTS." FORCE)
set(SE_DECTALK OFF)
set(SE_CUSTOM_EXTENSIONS OFF CACHE BOOL "Enables support for custom extensions." FORCE)
set(SE_BUNDLE OFF CACHE BOOL "Embed assets and project into the executable" FORCE)
set(SE_CLOUDVARS OFF CACHE BOOL "Enable cloud variables." FORCE)
set(SE_DOWNLOAD OFF CACHE BOOL "Enable the ability to use the internet to download files." FORCE)
set(SE_ALLOW_NATIVE_EXTENSIONS OFF CACHE BOOL "" FORCE)
set(SE_ALLOW_NATIVE_EXTENSIONS OFF)
