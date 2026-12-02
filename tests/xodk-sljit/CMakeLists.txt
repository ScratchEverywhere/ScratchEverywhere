cmake_minimum_required(VERSION 3.16)
project(se_xodk_sljit LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 23)
get_filename_component(SE_ROOT ../.. ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
set(SE_SLJIT_SOURCE "${SE_ROOT}/build/xodk-app/.cache/catalog/src_331dd0a5bdbc/sljit_src" CACHE PATH "Pinned, patched SLJIT source prepared by production configure")
add_library(sljit STATIC "${SE_SLJIT_SOURCE}/sljitLir.c" "${SE_ROOT}/cmake/sljit/se_exec_xodk.c")
target_include_directories(sljit PUBLIC "${SE_SLJIT_SOURCE}" "${SE_ROOT}/cmake/sljit")
target_compile_definitions(sljit PUBLIC SLJIT_HAVE_CONFIG_PRE=1 SE_SLJIT_CUSTOM_EXEC PRIVATE SE_SLJIT_X87=1)
add_executable(probe main.cpp)
target_include_directories(probe PRIVATE "${SE_ROOT}/source/runtime/jit" "${SE_ROOT}/source/runtime/jit/backends/sljit")
target_link_libraries(probe PRIVATE sljit)
find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_custom_command(TARGET probe POST_BUILD
 COMMAND "${Python3_EXECUTABLE}" -I "${XODK_ROOT}/bin/check_kernel_imports.py" "${XODK_LLVM}/bin/llvm-readobj" "$<TARGET_FILE:probe>"
 COMMAND "${XODK_LLVM}/bin/llvm-objcopy" --strip-debug "$<TARGET_FILE:probe>" "${CMAKE_CURRENT_BINARY_DIR}/stripped.exe"
 COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/xbox"
 COMMAND "${XODK_ROOT}/bin/cxbe" "-OUT:${CMAKE_CURRENT_BINARY_DIR}/xbox/default.xbe" "-TITLE:SLJIT Verification" "-TITLEID:SE-054" "${CMAKE_CURRENT_BINARY_DIR}/stripped.exe"
 COMMAND "${XODK_ROOT}/bin/extract-xiso" -c "${CMAKE_CURRENT_BINARY_DIR}/xbox" "${CMAKE_CURRENT_BINARY_DIR}/probe.iso"
 VERBATIM)
