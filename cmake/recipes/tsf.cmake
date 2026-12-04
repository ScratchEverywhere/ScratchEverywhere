function(_recipe_tsf_system)
  if(XODK)
    return()
  endif()
  find_path(TSF_INCLUDE_DIR NAMES tsf.h)
  if(TSF_INCLUDE_DIR)
    add_library(_tsf_system INTERFACE)
    target_include_directories(_tsf_system INTERFACE "${TSF_INCLUDE_DIR}")
    add_library(deps::tsf ALIAS _tsf_system)
  endif()
endfunction()

function(_recipe_tsf_source)
  set(_ref main)
  set(_patches "")
  if(XODK)
    set(_ref a3621a19c6504885cd9583e6e26c35bc954fc8ec)
  endif()
  cl_import_source(
    NAME tsf
    DOWNLOAD_ONLY
    REPO https://github.com/schellingb/TinySoundFont.git
    REF ${_ref}
    PATCHES ${_patches}
  )
  if(CL_INSTALL_PREFIX)
    return()
  endif()

  if(NOT EXISTS "${CL_SOURCE_DIR}/tsf.h")
    _catalog_log(FATAL_ERROR "tsf: tsf.h not found under ${CL_SOURCE_DIR}")
  endif()

  add_library(tsf INTERFACE)
  target_include_directories(tsf INTERFACE $<BUILD_INTERFACE:${CL_SOURCE_DIR}>)
endfunction()

function(_recipe_tsf_install PREFIX)
  cl_install_files(DESTINATION include "${CL_SOURCE_DIR}/tsf.h" "${CL_SOURCE_DIR}/tml.h")
endfunction()
