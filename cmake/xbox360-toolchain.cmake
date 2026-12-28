# Delegate the ABI, runtime link rules and XEX packer to xsdk.
# Set XSDK_ROOT to use an existing, built checkout; otherwise the pinned one is fetched and built.
set(XSDK_ROOT "$ENV{XSDK_ROOT}" CACHE PATH "Path to the xsdk checkout")
set(XSDK_TOOLCHAIN "$ENV{XSDK_TOOLCHAIN}" CACHE PATH "Pinned xsdk cross compiler")
if(XSDK_ROOT AND NOT XSDK_TOOLCHAIN AND EXISTS "$ENV{HOME}/xsdk-gcc/bin/powerpc-xsdk-elf-gcc")
    set(XSDK_TOOLCHAIN "$ENV{HOME}/xsdk-gcc" CACHE PATH "Pinned xsdk cross compiler" FORCE)
endif()
include("${CMAKE_CURRENT_LIST_DIR}/xbox360-sdk.cmake")
xbox360_setup_sdk()
if(NOT EXISTS "${XSDK_ROOT}/cmake/xsdk.cmake")
    message(FATAL_ERROR "Set XSDK_ROOT to an xsdk checkout")
endif()
set(XBOX360 TRUE CACHE BOOL "Build for Xbox 360 using xsdk")
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES XSDK_ROOT)
include("${XSDK_ROOT}/cmake/xsdk.cmake")

# Optimize Release titles while preserving caller overrides and Debug settings.
set(CMAKE_C_FLAGS_RELEASE "-O3 -DNDEBUG" CACHE STRING "C compiler flags for Release builds")
set(CMAKE_CXX_FLAGS_RELEASE "-O3 -DNDEBUG" CACHE STRING "C++ compiler flags for Release builds")
