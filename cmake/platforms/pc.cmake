if(UBUNTU_TOUCH)
	set(SE_DEFAULT_OUTPUT_NAME "scratch-ut")
else()
	set(SE_DEFAULT_OUTPUT_NAME "scratch-pc")
endif()

# TODO: re-add
# set(SE_RENDERER_VALID_OPTIONS "gdi" "sdl1" "sdl2" "sdl3" "opengl" "opengl_core")
set(SE_RENDERER_VALID_OPTIONS "sdl3" "sdl2" "opengl" "opengl_core")
set(SE_AUDIO_ENGINE_VALID_OPTIONS  "sdl2" "sdl3")
set(SE_DEPS_VALID_OPTIONS "source" "fallback" "system")
set(SE_LUA_BACKEND_VALID_OPTIONS "fallback" "lua51" "luajit")
set(SE_ALLOW_JS_EXTENSIONS ON)

if(CMAKE_SYSTEM_NAME MATCHES "^(Linux|FreeBSD|DragonFly|NetBSD|OpenBSD|SunOS)$")
	list(APPEND SE_AUDIO_ENGINE_VALID_OPTIONS "libpulse")
elseif(WIN32)
	list(APPEND SE_RENDERER_VALID_OPTIONS "gdi" "d3d9")
	list(APPEND SE_AUDIO_ENGINE_VALID_OPTIONS "winmm")
endif()

if(APPLE AND NOT IOS)
	list(APPEND SE_RENDERER_VALID_OPTIONS "metal")
	list(APPEND SE_AUDIO_ENGINE_VALID_OPTIONS "coreaudio")
endif()

if(NOT APPLE)
	list(APPEND SE_RENDERER_VALID_OPTIONS "sdl1")
	list(APPEND SE_AUDIO_ENGINE_VALID_OPTIONS "sdl1")
endif()

set(SE_AUDIO_ENGINE_DEFAULT "all")

set(SE_CACHING_DEFAULT ON)
set(SE_BUNDLE_DEFAULT ON)

set(SE_ALLOW_BUNDLE ON)
set(SE_ALLOW_CLOUDVARS ON)
set(SE_ALLOW_DOWNLOAD ON)
set(SE_ALLOW_SOUND_CACHE ON)
set(SE_SOUND_CACHE_MB_DEFAULT 96)
set(SE_SVG_GROWTH_PERCENT_DEFAULT 150)
set(SE_TLS_BACKEND_VALID_OPTIONS "openssl" "mbedtls")
if(APPLE)
	list(APPEND SE_TLS_BACKEND_VALID_OPTIONS "securetransport")
	set(SE_TLS_BACKEND_PRIORITY "securetransport")
elseif(WIN32)
	list(APPEND SE_TLS_BACKEND_VALID_OPTIONS "schannel")
	set(SE_TLS_BACKEND_PRIORITY "schannel")
else()
	set(SE_TLS_BACKEND_PRIORITY "openssl")
endif()
if(UBUNTU_TOUCH)
	set(SE_ALLOW_DISCORD_RPC OFF)
else()
	set(SE_ALLOW_DISCORD_RPC ON)
endif()
set(SE_DECTALK ON)

if(UBUNTU_TOUCH)
	set(SE_PLATFORM_DEFINITIONS "__UBUNTUTOUCH__" "__PC__")
	if(UBUNTU_TOUCH_1604)
		set(SE_PLATFORM_DEFINITIONS "__UBUNTUTOUCH__" "__UT1604__" "__PC__")
	endif()
	set(SE_EXTRA_SOURCE_DIRS "source/platforms/ut")
else()
	set(SE_PLATFORM_DEFINITIONS "__PC__")
endif()
set(SE_PLATFORM "pc")

set(SE_HAS_THREADS ON)

set(SE_HAS_TOUCH TRUE)
if(UBUNTU_TOUCH)
	set(SE_HAS_MOUSE FALSE)
else()
	set(SE_HAS_MOUSE TRUE)
endif()
set(SE_HAS_KEYBOARD TRUE)
set(SE_HAS_CONTROLLER TRUE)

if(CMAKE_BUILD_TYPE MATCHES "Debug" AND NOT CMAKE_CROSSCOMPILING AND NOT UBUNTU_TOUCH)
	set(SE_ASAN ON)
endif()

if(NOT BUILD_SHARED_LIBS AND MINGW)
	set(SE_STATIC_LIBGCC TRUE)
	set(SE_STATIC_LIBSTDCPP TRUE)
endif()

include(CheckSymbolExists)
check_symbol_exists(dlopen "dlfcn.h" SE_ALLOW_NATIVE_EXTENSIONS)

add_library(threads_interface INTERFACE)
find_package(Threads REQUIRED)
target_link_libraries(threads_interface INTERFACE Threads::Threads)


macro(package_platform)
	if(WIN32)
		set(CMAKE_SKIP_INSTALL_ALL_DEPENDENCY ON)
		install(TARGETS scratch-everywhere RUNTIME DESTINATION .)

		if(SE_RUNTIME_DLLS)
			install(FILES ${SE_RUNTIME_DLLS} DESTINATION .)
		endif()

		if(NOT SE_BUNDLE AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/romfs")
			install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/romfs" DESTINATION .)
		endif()

		set(CPACK_PACKAGE_NAME "${SE_APP_NAME}")
		set(CPACK_PACKAGE_VENDOR "${SE_APP_AUTHOR}")
		set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "${SE_APP_DESCRIPTION}")
		set(CPACK_PACKAGE_VERSION "${SE_APP_VERSION}")
		set(CPACK_PACKAGE_INSTALL_DIRECTORY "${SE_APP_NAME}")
		set(CPACK_PACKAGE_FILE_NAME "${SE_OUTPUT_NAME}-installer")
		set(CPACK_PACKAGE_EXECUTABLES "${SE_OUTPUT_NAME}" "${SE_APP_NAME}")
		set(CPACK_CREATE_DESKTOP_LINKS "${SE_OUTPUT_NAME}")
		set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")

		set(CPACK_GENERATOR "NSIS")
		set(CPACK_NSIS_MUI_ICON "${CMAKE_CURRENT_SOURCE_DIR}/gfx/windows/icon.ico")
		set(CPACK_NSIS_MUI_UNIICON "${CMAKE_CURRENT_SOURCE_DIR}/gfx/windows/icon.ico")
		set(CPACK_NSIS_EXECUTABLES_DIRECTORY ".")
		set(CPACK_NSIS_INSTALLED_ICON_NAME "${SE_OUTPUT_NAME}.exe")
		set(CPACK_NSIS_DISPLAY_NAME "${SE_APP_NAME}")
		set(CPACK_NSIS_PACKAGE_NAME "${SE_APP_NAME}")
		set(CPACK_NSIS_URL_INFO_ABOUT "https://github.com/ScratchEverywhere/ScratchEverywhere")
		set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)
		set(CPACK_NSIS_MODIFY_PATH OFF)

		include(CPack)
	endif()

	if(UBUNTU_TOUCH)
		set(CMAKE_SKIP_INSTALL_ALL_DEPENDENCY ON)
		install(TARGETS scratch-everywhere RUNTIME DESTINATION .)

		# Ubuntu Touch drives the on-screen keyboard (maliit) over D-Bus
		if(PkgConfig_FOUND)
			pkg_check_modules(SE_MALIIT_DBUS REQUIRED IMPORTED_TARGET dbus-1)
			target_link_libraries(scratch-everywhere PRIVATE PkgConfig::SE_MALIIT_DBUS)
		else()
			target_link_libraries(scratch-everywhere PRIVATE dbus-1)
		endif()

		install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/gfx/certs/" DESTINATION "gfx/certs")
		install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/gfx/ingame/" DESTINATION "gfx/ingame")
		install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/gfx/menu/" DESTINATION "gfx/menu")
		install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/gfx/translations/" DESTINATION "gfx/translations")
		install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/gfx/ut/" DESTINATION .)

		if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/romfs")
			install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/romfs/" DESTINATION .)
		endif()

		if(UBUNTU_TOUCH_1604)
			find_file(SE_LIBCXX_SO "libc++.so.1" PATHS "/usr/lib/arm-linux-gnueabihf" "/usr/lib/llvm-8/lib")
			find_file(SE_LIBCXXABI_SO "libc++abi.so.1" PATHS "/usr/lib/arm-linux-gnueabihf" "/usr/lib/llvm-8/lib")
			if(SE_LIBCXX_SO)
				get_filename_component(SE_LIBCXX_REAL "${SE_LIBCXX_SO}" REALPATH)
				install(FILES "${SE_LIBCXX_REAL}" DESTINATION "lib" RENAME "libc++.so.1")
			endif()
			if(SE_LIBCXXABI_SO)
				get_filename_component(SE_LIBCXXABI_REAL "${SE_LIBCXXABI_SO}" REALPATH)
				install(FILES "${SE_LIBCXXABI_REAL}" DESTINATION "lib" RENAME "libc++abi.so.1")
			endif()
		endif()
	endif()

	if(APPLE AND NOT IOS AND NOT SE_LIBRARY AND TARGET scratch-everywhere)
		set(SE_MACOS_PACKAGE_ARGS
			--binary "$<TARGET_FILE:scratch-everywhere>"
			--out "${CMAKE_CURRENT_BINARY_DIR}/macos"
			--version "${SE_APP_VERSION}"
			--name "${SE_APP_NAME}"
		)
		if(CMAKE_OSX_DEPLOYMENT_TARGET)
			list(APPEND SE_MACOS_PACKAGE_ARGS --min-macos "${CMAKE_OSX_DEPLOYMENT_TARGET}")
		endif()

		add_custom_target(macos-app
			COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/macos/package.sh" ${SE_MACOS_PACKAGE_ARGS} --app-only
			DEPENDS scratch-everywhere
			COMMENT "Creating the macOS .app bundle"
			VERBATIM
		)
		add_custom_target(macos-installer
			COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/scripts/macos/package.sh" ${SE_MACOS_PACKAGE_ARGS}
			DEPENDS scratch-everywhere
			COMMENT "Creating the macOS .app and .dmg"
			VERBATIM
		)
	endif()

	# "multiple definition of `wp_fractional_scale_manager_v1_interface'"
	list(LENGTH SE_WINDOWING_ACTIVE SE_WINDOWING_ACTIVE_COUNT)
	if(SE_WINDOWING_ACTIVE_COUNT GREATER 1 AND CMAKE_SYSTEM_NAME MATCHES "^(Linux|FreeBSD|DragonFly|NetBSD|OpenBSD|SunOS)$")
		target_link_options(scratch-everywhere PRIVATE "-Wl,--allow-multiple-definition")
	endif()
endmacro()
