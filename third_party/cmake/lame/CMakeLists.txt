cmake_minimum_required(VERSION 3.16)

# Minimal build for the LAME library.  Upstream ships autotools only; the source
# list below is the one in libmp3lame/Makefile.am, and config.h replaces what
# configure would generate.

project(lame_build LANGUAGES C)

set(FAP_LAME_SRC "" CACHE PATH "lame source tree")
if(NOT EXISTS "${FAP_LAME_SRC}/libmp3lame/lame.c")
    message(FATAL_ERROR "FAP_LAME_SRC does not point at a lame tree: ${FAP_LAME_SRC}")
endif()

set(LAME_SOURCES)
foreach(src
        VbrTag bitstream encoder fft gain_analysis id3tag lame newmdct presets
        psymodel quantize quantize_pvt reservoir set_get tables takehiro util
        vbrquantize version mpglib_interface)
    list(APPEND LAME_SOURCES "${FAP_LAME_SRC}/libmp3lame/${src}.c")
endforeach()

add_library(mp3lame STATIC ${LAME_SOURCES})

target_include_directories(mp3lame
    PUBLIC  "${FAP_LAME_SRC}/include"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${FAP_LAME_SRC}/libmp3lame"
)

target_compile_definitions(mp3lame PRIVATE HAVE_CONFIG_H)
target_compile_options(mp3lame PRIVATE -w)

install(TARGETS mp3lame ARCHIVE DESTINATION lib)
install(FILES "${FAP_LAME_SRC}/include/lame.h" DESTINATION include/lame)
