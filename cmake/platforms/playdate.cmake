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
imagePath=launcher
")

	foreach(_launcher_image icon.png card.png launchImage.png)
		configure_file("${CMAKE_CURRENT_SOURCE_DIR}/gfx/playdate/launcher/${_launcher_image}" "${SE_PDX_DIR}/launcher/${_launcher_image}" COPYONLY)
	endforeach()

	configure_file("${CMAKE_CURRENT_SOURCE_DIR}/source/platforms/playdate/main.lua" "${SE_PDX_DIR}/main.lua" COPYONLY)

	if(SE_PLAYDATE_DEVICE)
		file(READ "${PLAYDATE_SDK_PATH}/C_API/buildsupport/link_map.ld" _pd_ld)
		string(REPLACE "SECTIONS\n{" "SECTIONS\n{\n\tPROVIDE(__exidx_start = 0);\n\tPROVIDE(__exidx_end = 0);" _pd_ld "${_pd_ld}")
		file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/playdate_link_map.ld" "${_pd_ld}")

		target_compile_options(scratch-everywhere PRIVATE -Os)
		target_link_options(scratch-everywhere PRIVATE
												-nostartfiles
												"-T${CMAKE_CURRENT_BINARY_DIR}/playdate_link_map.ld"
												"-Wl,--gc-sections,--no-warn-mismatch,--emit-relocs,--no-warn-rwx-segments"
												"-Wl,--wrap=malloc,--wrap=free,--wrap=realloc,--wrap=calloc,--wrap=_malloc_r,--wrap=_free_r,--wrap=_realloc_r,--wrap=_calloc_r"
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

	set(SE_PDX_ASSETS "${CMAKE_CURRENT_BINARY_DIR}/pdx/romfs")
	file(REMOVE_RECURSE "${SE_PDX_ASSETS}")
	list(FILTER GFXFILES EXCLUDE REGEX ".*/gfx/(ingame/scratch\\.sf2|menu/mm_splash\\.ogg|menu/logo\\.svg|menu/default-icon\\.svg)$")
	foreach(file IN LISTS GFXFILES)
		file(RELATIVE_PATH _rel "${CMAKE_CURRENT_SOURCE_DIR}/gfx" "${file}")
		configure_file("${file}" "${SE_PDX_ASSETS}/gfx/${_rel}" COPYONLY)
	endforeach()
	file(GLOB _playdate_art LIST_DIRECTORIES false "${CMAKE_CURRENT_SOURCE_DIR}/gfx/playdate/*")
	foreach(file IN LISTS _playdate_art)
		get_filename_component(_name "${file}" NAME)
		configure_file("${file}" "${SE_PDX_ASSETS}/gfx/menu/${_name}" COPYONLY)
	endforeach()
	if(SE_MENU)
		configure_file("${CMAKE_CURRENT_SOURCE_DIR}/gfx/menu/RedditSansFudge-Bold-small.ttf" "${SE_PDX_ASSETS}/gfx/menu/RedditSansFudge-Bold.ttf" COPYONLY)
		configure_file("${CMAKE_CURRENT_SOURCE_DIR}/gfx/menu/RedditSansFudge-Regular-small.ttf" "${SE_PDX_ASSETS}/gfx/menu/RedditSansFudge-Regular.ttf" COPYONLY)
	endif()
	foreach(_project project.sb3 project.sb3.json)
		if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/romfs/${_project}")
			configure_file("${CMAKE_CURRENT_SOURCE_DIR}/romfs/${_project}" "${SE_PDX_ASSETS}/${_project}" COPYONLY)
		endif()
	endforeach()
	if(IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/romfs/project")
		file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/romfs/project" DESTINATION "${SE_PDX_ASSETS}")
	endif()

	set(SE_PDX_OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${SE_OUTPUT_NAME}.pdx")
	add_custom_target(scratch-everywhere-pdx ALL
								COMMAND "${PLAYDATE_SDK_PATH}/bin/pdc" -sdkpath "${PLAYDATE_SDK_PATH}" "${SE_PDX_DIR}" "${SE_PDX_OUTPUT}"
								COMMAND ${CMAKE_COMMAND} -E rm -rf "${SE_PDX_OUTPUT}/romfs"
								COMMAND ${CMAKE_COMMAND} -E copy_directory "${SE_PDX_ASSETS}" "${SE_PDX_OUTPUT}/romfs"
								DEPENDS scratch-everywhere
								COMMENT "Packaging ${SE_OUTPUT_NAME}.pdx")
endmacro()
