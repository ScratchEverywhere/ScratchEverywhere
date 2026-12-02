cmake_minimum_required(VERSION 3.16)
project(se_xodk_probe LANGUAGES C CXX)
if(NOT XODK)
    message(FATAL_ERROR "Use cmake/xodk-toolchain.cmake")
endif()
find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_executable(se-xodk-probe main.cpp c17.c)
set_target_properties(se-xodk-probe PROPERTIES C_STANDARD 17 CXX_STANDARD 23)
target_compile_options(se-xodk-probe PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fexceptions>)
add_custom_command(TARGET se-xodk-probe POST_BUILD
    COMMAND "${Python3_EXECUTABLE}" -I "${XODK_ROOT}/bin/check_kernel_imports.py"
        "${XODK_LLVM}/bin/llvm-readobj" "$<TARGET_FILE:se-xodk-probe>"
    COMMAND "${Python3_EXECUTABLE}" -I "${XODK_ROOT}/bin/compact_unwind_tables.py"
        "$<TARGET_FILE:se-xodk-probe>"
    COMMAND "${XODK_LLVM}/bin/llvm-objcopy" --strip-debug
        "$<TARGET_FILE:se-xodk-probe>" "${CMAKE_CURRENT_BINARY_DIR}/stripped.exe"
    COMMAND "${XODK_ROOT}/bin/cxbe" "-OUT:${CMAKE_CURRENT_BINARY_DIR}/default.xbe"
        "-TITLE:ScratchEverywhere XODK Probe" "-TITLEID:SE-053"
        "${CMAKE_CURRENT_BINARY_DIR}/stripped.exe"
    VERBATIM)
