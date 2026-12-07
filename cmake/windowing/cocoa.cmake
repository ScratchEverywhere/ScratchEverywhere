target_link_libraries(windowing_interface INTERFACE "-framework AppKit" "-framework QuartzCore" "-framework Foundation" "-framework OpenGL")
target_compile_definitions(windowing_interface INTERFACE GL_SILENCE_DEPRECATION)
