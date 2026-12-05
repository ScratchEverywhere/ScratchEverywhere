set(CATALOG_RECIPES
    lua51:lua51.cmake
    sol2:sol2.cmake
    libdlgmod:libdlgmod.cmake
    ryuJS:ryujs.cmake
    plutovg:plutovg.cmake
    lunasvg:lunasvg.cmake
    miniz:miniz.cmake
	SDL2:sdl2.cmake
    SDL3:sdl3.cmake
    nxdk:nxdk.cmake
    mbedtls:mbedtls.cmake
    cafeglsl:cafeglsl.cmake
    nxaudio:nxaudio.cmake
    sljit:sljit.cmake
)

# Keep the console's locked inputs in Catalog; other platforms retain their recipes.
if(XBOX360)
    list(APPEND CATALOG_RECIPES
        dr_libs:dr_libs.cmake
        dtc:dtc.cmake
        stb_image:stb_image.cmake
        stb_truetype:stb_truetype.cmake
        stb_vorbis:stb_vorbis.cmake
        tsf:tsf.cmake
    )
endif()
