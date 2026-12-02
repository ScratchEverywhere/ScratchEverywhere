cmake_minimum_required(VERSION 3.16)
project(se_xodk_sljit LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 23)
get_filename_component(SE_ROOT ../.. ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
add_executable(probe main.cpp "${SE_ROOT}/source/platforms/xodk/compat.cpp" "${SE_ROOT}/source/renderers/xbox/swizzle.c")
target_include_directories(probe PRIVATE "${SE_ROOT}/include/platforms/xodk" "${SE_ROOT}/include" "${SE_ROOT}/include/renderers/xbox")
find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_custom_command(TARGET probe POST_BUILD
 COMMAND "${Python3_EXECUTABLE}" -I "${XODK_ROOT}/bin/check_kernel_imports.py" "${XODK_LLVM}/bin/llvm-readobj" "$<TARGET_FILE:probe>"
 COMMAND "${XODK_LLVM}/bin/llvm-objcopy" --strip-debug "$<TARGET_FILE:probe>" "${CMAKE_CURRENT_BINARY_DIR}/stripped.exe"
 COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/xbox"
 COMMAND "${XODK_ROOT}/bin/cxbe" "-OUT:${CMAKE_CURRENT_BINARY_DIR}/xbox/default.xbe" "-TITLE:NV2A Verification" "-TITLEID:SE-055" "${CMAKE_CURRENT_BINARY_DIR}/stripped.exe"
 COMMAND "${XODK_ROOT}/bin/extract-xiso" -c "${CMAKE_CURRENT_BINARY_DIR}/xbox" "${CMAKE_CURRENT_BINARY_DIR}/probe.iso"
 VERBATIM)
