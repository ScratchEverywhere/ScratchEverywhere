# Original Xbox audio uses the native XODK APU adapter in platforms/xodk/audio.cpp.
if(NOT XODK)
    message(FATAL_ERROR "Original Xbox audio requires the XODK toolchain")
endif()
