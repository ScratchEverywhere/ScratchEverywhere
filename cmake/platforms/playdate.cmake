set(SE_DEFAULT_OUTPUT_NAME "scratch-everywhere")

set(SE_RENDERER_VALID_OPTIONS "playdate")
set(SE_AUDIO_ENGINE_VALID_OPTIONS "playdate")
set(SE_AUDIO_ENGINE_DEFAULT "playdate")
set(SE_DEPS_VALID_OPTIONS "fallback" "system")

set(SE_CACHING_DEFAULT OFF)

set(SE_ALLOW_BUNDLE ON)
set(SE_ALLOW_CLOUDVARS OFF)
set(SE_ALLOW_DOWNLOAD OFF)
set(SE_ALLOW_SOUND_CACHE OFF)

set(SE_PLATFORM_DEFINITIONS "__PLAYDATE__")
set(SE_PLATFORM "playdate")

set(SE_HAS_THREADS OFF)

set(SE_HAS_TOUCH FALSE)
set(SE_HAS_MOUSE FALSE)
set(SE_HAS_KEYBOARD FALSE)
set(SE_HAS_CONTROLLER TRUE)

if(NOT PLAYDATE_SDK_PATH)
	set(PLAYDATE_SDK_PATH "$ENV{PLAYDATE_SDK_PATH}")
endif()
if(NOT PLAYDATE_SDK_PATH AND EXISTS "$ENV{HOME}/.Playdate/config")
	file(STRINGS "$ENV{HOME}/.Playdate/config" _pd_cfg REGEX "^SDKRoot[ \t=]")
	if(_pd_cfg)
		string(REGEX REPLACE "^SDKRoot[ \t=]+" "" PLAYDATE_SDK_PATH "${_pd_cfg}")
		string(STRIP "${PLAYDATE_SDK_PATH}" PLAYDATE_SDK_PATH)
	endif()
endif()
if(NOT PLAYDATE_SDK_PATH OR NOT EXISTS "${PLAYDATE_SDK_PATH}/C_API/pd_api.h")
	message(FATAL_ERROR "Playdate SDK not found. Set the PLAYDATE_SDK_PATH environment variable.")
endif()
set(PLAYDATE_SDK_PATH "${PLAYDATE_SDK_PATH}" CACHE PATH "Playdate SDK root")

if(CMAKE_CROSSCOMPILING)
	set(SE_PLAYDATE_DEVICE TRUE)
	set(CL_STAGES "source")
	set(SE_EXTRA_SOURCE_DIRS "source/platforms/playdate/device")
else()
	set(SE_PLAYDATE_DEVICE FALSE)
endif()

macro(package_platform)
	target_include_directories(se-interface SYSTEM INTERFACE "${PLAYDATE_SDK_PATH}/C_API")

	set(SE_PDX_DIR "${CMAKE_CURRENT_BINARY_DIR}/pdx/Source")
	file(MAKE_DIRECTORY "${SE_PDX_DIR}")
	string(MAKE_C_IDENTIFIER "${SE_APP_AUTHOR}" _pd_author_id)
	file(WRITE "${SE_PDX_DIR}/pdxinfo"
"name=${SE_APP_NAME}
author=${SE_APP_AUTHOR}
description=${SE_APP_DESCRIPTION}
bundleID=io.github.scratcheverywhere.playdate
version=${SE_APP_VERSION}
")

	if(SE_PLAYDATE_DEVICE)
		file(READ "${PLAYDATE_SDK_PATH}/C_API/buildsupport/link_map.ld" _pd_ld)
		string(REPLACE "SECTIONS\n{" "SECTIONS\n{\n\tPROVIDE(__exidx_start = 0);\n\tPROVIDE(__exidx_end = 0);" _pd_ld "${_pd_ld}")
		file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/playdate_link_map.ld" "${_pd_ld}")

		target_compile_options(scratch-everywhere PRIVATE -Os -Wdouble-promotion)
		target_link_options(scratch-everywhere PRIVATE
												-nostartfiles
												"-T${CMAKE_CURRENT_BINARY_DIR}/playdate_link_map.ld"
												"-Wl,--gc-sections,--no-warn-mismatch,--emit-relocs,--no-warn-rwx-segments"
												--entry eventHandlerShim)
		set_target_properties(scratch-everywhere PROPERTIES OUTPUT_NAME "${SE_OUTPUT_NAME}.elf" SUFFIX "")
		add_custom_command(TARGET scratch-everywhere POST_BUILD
												COMMAND ${CMAKE_STRIP} --strip-unneeded -R .comment -g "$<TARGET_FILE:scratch-everywhere>" -o "${SE_PDX_DIR}/pdex.elf"
												COMMAND ${CMAKE_SIZE_UTIL} "$<TARGET_FILE:scratch-everywhere>")
	else()
		target_compile_definitions(se-interface INTERFACE TARGET_SIMULATOR=1 TARGET_EXTENSION=1)
		target_compile_options(scratch-everywhere PRIVATE -Os)
		if(APPLE)
			target_link_options(scratch-everywhere PRIVATE -dynamiclib)
		else()
			target_link_options(scratch-everywhere PRIVATE -shared)
		endif()
		set_target_properties(scratch-everywhere PROPERTIES
												OUTPUT_NAME "pdex" PREFIX "" SUFFIX "${CMAKE_SHARED_LIBRARY_SUFFIX}"
												RUNTIME_OUTPUT_DIRECTORY "${SE_PDX_DIR}")
	endif()

	set(SE_PDX_OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${SE_OUTPUT_NAME}.pdx")
	add_custom_target(scratch-everywhere-pdx ALL
								COMMAND "${PLAYDATE_SDK_PATH}/bin/pdc" -sdkpath "${PLAYDATE_SDK_PATH}" "${SE_PDX_DIR}" "${SE_PDX_OUTPUT}"
								DEPENDS scratch-everywhere
								COMMENT "Packaging ${SE_OUTPUT_NAME}.pdx")
endmacro()
