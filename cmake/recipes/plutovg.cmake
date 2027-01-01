function(_recipe_plutovg_system)
    if(CL_REQ_VERSION)
        find_package(plutovg ${CL_REQ_VERSION} CONFIG QUIET)
    else()
        find_package(plutovg 1.3.2 CONFIG QUIET) # 1.3.2 fixed an issue with the CMake config setup
    endif()
endfunction()

function(_recipe_plutovg_source)
    set(PLUTOVG_TAG "v1.3.3")
    if(CL_REQ_VERSION)
        set(PLUTOVG_TAG "v${CL_REQ_VERSION}")
    endif()

    set(PLUTOVG_PATCHES PATCHES "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/plutovg-image-edges.patch")
    if(XBOX)
        list(APPEND PLUTOVG_PATCHES "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/plutovg.patch")
    endif()

    if(XBOX)
        list(APPEND PLUTOVG_PATCHES "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/plutovg-xbox.patch")
    endif()

    cl_import_source(
        NAME plutovg
        URL https://github.com/sammycage/plutovg/archive/refs/tags/${PLUTOVG_TAG}.tar.gz
        OPTIONS "PLUTOVG_DISABLE_FONT_FACE_CACHE_LOAD" "ON" "PLUTOVG_BUILD_EXAMPLES" "OFF"
        ${PLUTOVG_PATCHES}
    )

    # Not all platforms need these but there's no harm in adding them since we don't need a multithreaded plutovg
    if(TARGET plutovg)
        if(NOT XBOX)
            target_compile_definitions(plutovg PRIVATE __STDC_NO_THREADS__ __STDC_NO_ATOMICS__)
        endif()
        if(XBOX)
            target_compile_definitions(plutovg PRIVATE PLUTOVG_DISABLE_FONT_FACE_CACHE_LOAD=1)
        endif()
        target_compile_options(plutovg PRIVATE -Wno-error=incompatible-pointer-types)
    endif()
endfunction()
