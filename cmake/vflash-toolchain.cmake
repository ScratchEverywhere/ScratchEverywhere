# V.Flash toolchain. The SDK's own toolchain file sets the compiler and flags.
# Set VFLASH_SDK_ROOT to use an existing SDK checkout, and VFLASH_CROSS_PREFIX (such as arm-none-eabi-)
# to use an installed compiler; otherwise the pinned ones are fetched.
set(VFLASH_SDK_ROOT "$ENV{VFLASH_SDK_ROOT}" CACHE PATH "Path to the V.Flash SDK")
set(VFLASH_CROSS_PREFIX "$ENV{VFLASH_CROSS_PREFIX}" CACHE STRING "GNU Arm executable prefix, optionally including its path")
include("${CMAKE_CURRENT_LIST_DIR}/vflash-sdk.cmake")
vflash_setup_sdk()

if(NOT EXISTS "${VFLASH_SDK_ROOT}/cmake/toolchain-vflash.cmake")
    message(FATAL_ERROR "Set VFLASH_SDK_ROOT to a V.Flash SDK checkout")
endif()
include("${VFLASH_SDK_ROOT}/cmake/toolchain-vflash.cmake")
set(VFlash_DIR "${VFLASH_SDK_ROOT}/cmake")
set(CMAKE_DISABLE_FIND_PACKAGE_Threads TRUE)
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES VFLASH_SDK_ROOT VFLASH_CROSS_PREFIX)
