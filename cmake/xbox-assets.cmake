if(SE_BUNDLE)
    return()
endif()

if(NOT IS_DIRECTORY "${SE_ROMFS_DIR}/gfx")
    message(FATAL_ERROR "Xbox assets are missing: ${SE_ROMFS_DIR}/gfx")
endif()

# Match the assets and optional project accepted by the embedded distribution.
foreach(asset gfx extensions project project.sb3 project.sb3.json)
    if(EXISTS "${SE_ROMFS_DIR}/${asset}")
        file(COPY "${SE_ROMFS_DIR}/${asset}" DESTINATION "${SE_ISO_ROOT}")
    endif()
endforeach()
