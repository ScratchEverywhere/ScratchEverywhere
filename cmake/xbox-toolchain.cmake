# Original Xbox toolchain. Use the flags supplied by the installed XODK SDK.
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR i686)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(XBOX TRUE CACHE BOOL "Build for Original Xbox")
set(XODK_ROOT "$ENV{XODK_ROOT}" CACHE PATH "Installed XODK SDK")
set(XODK_LLVM "$ENV{XODK_LLVM}" CACHE PATH "LLVM installation used by XODK")

find_program(XBOX_MAKE NAMES make REQUIRED)
include("${CMAKE_CURRENT_LIST_DIR}/xbox-sdk.cmake")
xbox_setup_sdk()

if(NOT EXISTS "${XODK_ROOT}/make/print_flags.mk")
    message(FATAL_ERROR "Set XODK_ROOT to an installed XODK SDK")
endif()
function(xbox_sdk_flags key result)
    set(environment)
    if(XODK_LLVM)
        list(APPEND environment "XODK_LLVM=${XODK_LLVM}")
    endif()
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env ${environment}
            "${XBOX_MAKE}" -s --no-print-directory
            -f "${XODK_ROOT}/make/print_flags.mk" "${key}"
        OUTPUT_VARIABLE flags OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_VARIABLE error RESULT_VARIABLE status
    )
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "XODK ${key}: ${error}")
    endif()
    set(${result} "${flags}" PARENT_SCOPE)
endfunction()

xbox_sdk_flags(cc CMAKE_C_COMPILER)
xbox_sdk_flags(cxx CMAKE_CXX_COMPILER)
xbox_sdk_flags(archiver CMAKE_AR)
xbox_sdk_flags(linker CMAKE_LINKER)
xbox_sdk_flags(cflags CMAKE_C_FLAGS_INIT)
xbox_sdk_flags(cxxflags CMAKE_CXX_FLAGS_INIT)
xbox_sdk_flags(linkflags XBOX_LINK_FLAGS)
get_filename_component(XBOX_LLVM_BIN "${CMAKE_AR}" DIRECTORY)
set(CMAKE_RANLIB "${XBOX_LLVM_BIN}/llvm-ranlib")
set(CMAKE_ASM_COMPILER "${CMAKE_C_COMPILER}")
string(REGEX REPLACE "-std=[^ ]+" "" CMAKE_ASM_FLAGS_INIT "${CMAKE_C_FLAGS_INIT}")

set(XBOX_RUNTIME_LIBRARIES "")
foreach(library xodk c++ c++abi unwind c clang_rt.builtins)
    string(APPEND XBOX_RUNTIME_LIBRARIES " \"${XODK_ROOT}/lib/lib${library}.a\"")
endforeach()
set(CMAKE_C_LINK_EXECUTABLE "\"${CMAKE_LINKER}\" ${XBOX_LINK_FLAGS} <LINK_FLAGS> -out:<TARGET> <OBJECTS> <LINK_LIBRARIES>${XBOX_RUNTIME_LIBRARIES}")
set(CMAKE_CXX_LINK_EXECUTABLE "${CMAKE_C_LINK_EXECUTABLE}")
set(CMAKE_FIND_ROOT_PATH "${XODK_ROOT}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES XODK_ROOT XODK_LLVM)
