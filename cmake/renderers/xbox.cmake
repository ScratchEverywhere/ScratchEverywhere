# Original Xbox NV2A renderer; XODK supplies the public GPU adapter.
cl_add_dep(renderer_interface stb_truetype)

list(APPEND SE_WINDOWING_VALID_OPTIONS "xbox")

if(NOT DEFINED SE_AUDIO_ENGINE_DEFAULT)
    set(SE_AUDIO_ENGINE_DEFAULT "xbox")
endif()
