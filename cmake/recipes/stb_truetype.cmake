function(_recipe_stb_truetype_system)
  if(XODK)
    return()
  endif()
  find_path(STB_TRUETYPE_INCLUDE_DIR NAMES stb_truetype.h)
  if(STB_TRUETYPE_INCLUDE_DIR)
    add_library(_stb_truetype_system INTERFACE)
    target_include_directories(_stb_truetype_system INTERFACE "${STB_TRUETYPE_INCLUDE_DIR}")
    add_library(deps::stb_truetype ALIAS _stb_truetype_system)
  endif()
endfunction()

function(_recipe_stb_truetype_source)
  set(_ref master)
  set(_patches "")
  if(XODK)
    set(_ref 6b5799bae8a1fe3792691ef4b72ae26434c3e799)
    set(_patches "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/stb-truetype-allocation.patch")
  endif()
  cl_import_source(
    NAME stb_truetype
    DOWNLOAD_ONLY
    REPO https://github.com/nothings/stb.git
    REF ${_ref}
    PATCHES ${_patches}
  )
  if(CL_INSTALL_PREFIX)
    return()
  endif()

  if(NOT EXISTS "${CL_SOURCE_DIR}/stb_truetype.h")
    _catalog_log(FATAL_ERROR "stb_truetype: stb_truetype.h not found under ${CL_SOURCE_DIR}")
  endif()

  add_library(stb_truetype INTERFACE)
  target_include_directories(stb_truetype INTERFACE $<BUILD_INTERFACE:${CL_SOURCE_DIR}>)
endfunction()

function(_recipe_stb_truetype_install PREFIX)
  cl_install_files(DESTINATION include "${CL_SOURCE_DIR}/stb_truetype.h")
endfunction()
