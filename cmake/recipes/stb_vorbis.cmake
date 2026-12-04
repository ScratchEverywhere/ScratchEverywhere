function(_recipe_stb_vorbis_system)
  if(XODK)
    return()
  endif()
  find_path(STB_VORBIS_INCLUDE_DIR NAMES stb_vorbis.c)
  if(STB_VORBIS_INCLUDE_DIR)
    add_library(_stb_vorbis_system STATIC "${STB_VORBIS_INCLUDE_DIR}/stb_vorbis.c")
    target_include_directories(_stb_vorbis_system PUBLIC "${STB_VORBIS_INCLUDE_DIR}")
    add_library(deps::stb_vorbis ALIAS _stb_vorbis_system)
  endif()
endfunction()

function(_recipe_stb_vorbis_source)
  set(_ref master)
  set(_patches "")
  if(XODK)
    set(_ref 6b5799bae8a1fe3792691ef4b72ae26434c3e799)
    set(_patches "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/stb-truetype-allocation.patch")
  endif()
  cl_import_source(
    NAME stb_vorbis
    DOWNLOAD_ONLY
    REPO https://github.com/nothings/stb.git
    REF ${_ref}
    PATCHES ${_patches}
  )
  if(CL_INSTALL_PREFIX)
    return()
  endif()

  if(NOT EXISTS "${CL_SOURCE_DIR}/stb_vorbis.c")
    _catalog_log(FATAL_ERROR "stb_vorbis: stb_vorbis.c not found under ${CL_SOURCE_DIR}")
  endif()

  add_library(stb_vorbis STATIC "${CL_SOURCE_DIR}/stb_vorbis.c")
  target_include_directories(stb_vorbis PUBLIC $<BUILD_INTERFACE:${CL_SOURCE_DIR}>)
endfunction()

function(_recipe_stb_vorbis_install PREFIX)
  cl_repo_file(install/project.cmake PROJECT_HELPER)
  include("${PROJECT_HELPER}")
  repo_install_project(stb_vorbis "${PREFIX}")
endfunction()
