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
    mbedtls:mbedtls.cmake
    cafeglsl:cafeglsl.cmake
    sljit:sljit.cmake
    metal-cpp:metal-cpp.cmake
)

if(XODK)
    list(APPEND CATALOG_RECIPES
        stb_truetype:stb_truetype.cmake
        stb_image:stb_image.cmake
        stb_vorbis:stb_vorbis.cmake
        dr_libs:dr_libs.cmake
        tsf:tsf.cmake
        dtc:dtc.cmake
    )
endif()
