function(_recipe_replxx_system)
    if(XBOX OR CMAKE_CROSSCOMPILING)
        return()
    endif()
    find_package(replxx CONFIG QUIET)
endfunction()

function(_recipe_replxx_source)
    # replxx only tags as "release-X.Y.Z"
    set(REPLXX_TAG "release-0.0.4")
    if(CL_REQ_VERSION)
        set(REPLXX_TAG "release-${CL_REQ_VERSION}")
    endif()

    cl_import_source(
        NAME replxx
        URL https://github.com/AmokHuginnsson/replxx/archive/refs/tags/${REPLXX_TAG}.tar.gz
        OPTIONS "REPLXX_BUILD_EXAMPLES" "OFF" "REPLXX_BUILD_PACKAGE" "OFF" "BUILD_SHARED_LIBS" "OFF" "CMAKE_POSITION_INDEPENDENT_CODE" "ON"
    )
endfunction()
