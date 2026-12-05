set(SE_DEFAULT_OUTPUT_NAME "scratch-nx")

set(SE_RENDERER_VALID_OPTIONS "sdl2" "opengl_core")
set(SE_AUDIO_ENGINE_VALID_OPTIONS "sdl2")
set(SE_DEPS_VALID_OPTIONS "fallback" "system")
set(SE_LUA_BACKEND_VALID_OPTIONS "fallback" "lua51")
set(SE_ALLOW_JS_EXTENSIONS ON)

set(SE_CACHING_DEFAULT ON)
set(SE_DECTALK_DEFAULT ON)

set(SE_ALLOW_BUNDLE ON)
set(SE_ALLOW_CLOUDVARS ON)
set(SE_ALLOW_DOWNLOAD ON)
set(SE_ALLOW_SOUND_CACHE ON)
set(SE_SOUND_CACHE_MB_DEFAULT 48)
set(SE_SVG_GROWTH_PERCENT_DEFAULT 150)
set(SE_TLS_BACKEND_VALID_OPTIONS "mbedtls")
set(SE_TLS_BACKEND_PRIORITY "mbedtls")

set(SE_HAS_THREADS ON)

set(SE_HAS_TOUCH TRUE)
set(SE_HAS_MOUSE FALSE)
set(SE_HAS_KEYBOARD FALSE)
set(SE_HAS_CONTROLLER TRUE)

set(SE_PLATFORM "switch")

set(SE_SWITCH_MESA_DIR "" CACHE PATH "Path to the mesa-switch folder (containing include/ and lib/). No path uses devkitPro's switch-mesa.")

macro(package_platform)
	nx_generate_nacp(OUTPUT "${SE_OUTPUT_NAME}.nacp" NAME "${SE_APP_NAME}" AUTHOR "${SE_APP_AUTHOR}" VERSION "${SE_APP_VERSION}")
	if(SE_BUNDLE)
		nx_create_nro(scratch-everywhere OUTPUT "${SE_OUTPUT_NAME}.nro" ICON "${CMAKE_SOURCE_DIR}/gfx/switch/icon.jpg" NACP "${SE_OUTPUT_NAME}.nacp")
	else()
		nx_create_nro(scratch-everywhere OUTPUT "${SE_OUTPUT_NAME}.nro" ROMFS ${CMAKE_CURRENT_SOURCE_DIR}/romfs ICON "${CMAKE_SOURCE_DIR}/gfx/switch/icon.jpg" NACP "${SE_OUTPUT_NAME}.nacp")
	endif()
endmacro()
