function(_recipe_stb_image_system)
  if(XODK)
    return()
  endif()
  find_path(STB_IMAGE_INCLUDE_DIR NAMES stb_image.h)
  if(STB_IMAGE_INCLUDE_DIR)
    add_library(_stb_image_system INTERFACE)
    target_include_directories(_stb_image_system INTERFACE "${STB_IMAGE_INCLUDE_DIR}")
    add_library(deps::stb_image ALIAS _stb_image_system)
  endif()
endfunction()

function(_recipe_stb_image_source)
  set(_ref master)
  set(_patches "")
  if(XODK)
    set(_ref 6b5799bae8a1fe3792691ef4b72ae26434c3e799)
    set(_patches "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/stb-truetype-allocation.patch")
  endif()
  cl_import_source(
    NAME stb_image
    DOWNLOAD_ONLY
    REPO https://github.com/nothings/stb.git
    REF ${_ref}
    PATCHES ${_patches}
  )
  if(CL_INSTALL_PREFIX)
    return()
  endif()

  if(NOT EXISTS "${CL_SOURCE_DIR}/stb_image.h")
    _catalog_log(FATAL_ERROR "stb_image: stb_image.h not found under ${CL_SOURCE_DIR}")
  endif()

  add_library(stb_image INTERFACE)
  target_include_directories(stb_image INTERFACE $<BUILD_INTERFACE:${CL_SOURCE_DIR}>)
endfunction()

function(_recipe_stb_image_install PREFIX)
  cl_install_files(DESTINATION include "${CL_SOURCE_DIR}/stb_image.h")
endfunction()
