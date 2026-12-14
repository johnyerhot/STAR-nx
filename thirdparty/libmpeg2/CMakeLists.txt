# libmpeg2 0.5.1 (plain C, no assembly): STAR's native intro-movie decoder (src/star/native_mpeg.cpp).
add_library(libmpeg2 STATIC
    libmpeg2/alloc.c libmpeg2/cpu_accel.c libmpeg2/cpu_state.c libmpeg2/decode.c
    libmpeg2/header.c libmpeg2/idct.c libmpeg2/motion_comp.c libmpeg2/slice.c)
target_include_directories(libmpeg2 PUBLIC include)
target_compile_definitions(libmpeg2 PRIVATE HAVE_CONFIG_H)
set_target_properties(libmpeg2 PROPERTIES C_STANDARD 99 POSITION_INDEPENDENT_CODE ON)
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(libmpeg2 PRIVATE -O2 -w)
endif()
