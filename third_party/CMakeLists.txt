cmake_minimum_required(VERSION 3.16)

# Builds the vendored third-party libraries from the sources under src/ and
# installs them into a private prefix.  build.bat drives this; it sets
# FAP_MARCH (target instruction set), CMAKE_INSTALL_PREFIX (the private prefix)
# and PKG_CONFIG_LIBDIR (so pkg-config only sees the libraries built here).

project(fap_third_party LANGUAGES C CXX)

include(ExternalProject)

set(FAP_MARCH "-march=x86-64-v3" CACHE STRING "Target instruction set for the libraries")
set(FAP_LAME_SRC "${CMAKE_CURRENT_SOURCE_DIR}/src/lame-3.100" CACHE PATH "lame source tree")

set(DEP_CFLAGS "-O3 -DNDEBUG ${FAP_MARCH}")

set(DEP_CMAKE_ARGS
    -DCMAKE_BUILD_TYPE=Release
    -DBUILD_SHARED_LIBS=OFF
    -DCMAKE_POSITION_INDEPENDENT_CODE=OFF
    -DCMAKE_POLICY_VERSION_MINIMUM=3.5
    "-DCMAKE_C_FLAGS=${DEP_CFLAGS}"
    "-DCMAKE_CXX_FLAGS=${DEP_CFLAGS}"
    "-DCMAKE_INSTALL_PREFIX=${CMAKE_INSTALL_PREFIX}"
    "-DCMAKE_PREFIX_PATH=${CMAKE_INSTALL_PREFIX}"
    -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF
    -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF
)

# Every library below is a static archive installed into <prefix>/lib with its
# headers in <prefix>/include.  UPDATE_DISCONNECTED keeps the sub-builds from
# reaching for a VCS checkout of the vendored tree.

ExternalProject_Add(ogg
    SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src/libogg-1.3.6"
    INSTALL_DIR "${CMAKE_INSTALL_PREFIX}"
    CMAKE_ARGS ${DEP_CMAKE_ARGS} -DBUILD_TESTING=OFF
    UPDATE_DISCONNECTED ON
    LOG_CONFIGURE ON LOG_BUILD ON LOG_INSTALL ON
)

ExternalProject_Add(vorbis
    DEPENDS ogg
    SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src/libvorbis-1.3.7"
    INSTALL_DIR "${CMAKE_INSTALL_PREFIX}"
    CMAKE_ARGS ${DEP_CMAKE_ARGS}
               -DBUILD_TESTING=OFF
               "-DOGG_ROOT=<INSTALL_DIR>"
    UPDATE_DISCONNECTED ON
    LOG_CONFIGURE ON LOG_BUILD ON LOG_INSTALL ON
)

ExternalProject_Add(opus
    SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src/opus-1.5.2"
    INSTALL_DIR "${CMAKE_INSTALL_PREFIX}"
    CMAKE_ARGS ${DEP_CMAKE_ARGS}
               -DOPUS_BUILD_TESTING=OFF
               -DOPUS_BUILD_PROGRAMS=OFF
    UPDATE_DISCONNECTED ON
    LOG_CONFIGURE ON LOG_BUILD ON LOG_INSTALL ON
)

ExternalProject_Add(flac
    DEPENDS ogg
    SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src/flac-1.5.0"
    INSTALL_DIR "${CMAKE_INSTALL_PREFIX}"
    CMAKE_ARGS ${DEP_CMAKE_ARGS}
               -DBUILD_PROGRAMS=OFF
               -DBUILD_EXAMPLES=OFF
               -DBUILD_TESTING=OFF
               -DBUILD_CXXLIBS=OFF
               -DWITH_OGG=ON
               -DINSTALL_MANPAGES=OFF
               -DINSTALL_DOCS=OFF
               "-DOGG_INCLUDE_DIR=<INSTALL_DIR>/include"
               "-DOGG_LIBRARY=<INSTALL_DIR>/lib/libogg.a"
    UPDATE_DISCONNECTED ON
    LOG_CONFIGURE ON LOG_BUILD ON LOG_INSTALL ON
)

# mpg123 ships no top-level CMakeLists; ports/cmake is the maintained one.
ExternalProject_Add(mpg123
    SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src/mpg123-1.33.7/ports/cmake"
    INSTALL_DIR "${CMAKE_INSTALL_PREFIX}"
    CMAKE_ARGS ${DEP_CMAKE_ARGS}
    UPDATE_DISCONNECTED ON
    LOG_CONFIGURE ON LOG_BUILD ON LOG_INSTALL ON
)

# lame has no CMake build of its own; cmake/lame/ compiles the archive from the
# upstream sources with a self-contained config.h.
ExternalProject_Add(lame
    SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/cmake/lame"
    INSTALL_DIR "${CMAKE_INSTALL_PREFIX}"
    CMAKE_ARGS ${DEP_CMAKE_ARGS} "-DFAP_LAME_SRC=${FAP_LAME_SRC}"
    UPDATE_DISCONNECTED ON
    LOG_CONFIGURE ON LOG_BUILD ON LOG_INSTALL ON
)

# libsndfile links every codec above.  FLAC__NO_DLL is required because FLAC's
# headers declare the API dllimport by default, which does not link against a
# static libFLAC.
ExternalProject_Add(sndfile
    DEPENDS ogg vorbis opus flac mpg123 lame
    SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src/libsndfile-1.2.2"
    INSTALL_DIR "${CMAKE_INSTALL_PREFIX}"
    CMAKE_ARGS ${DEP_CMAKE_ARGS}
               "-DCMAKE_C_FLAGS=${DEP_CFLAGS} -DFLAC__NO_DLL"
               -DBUILD_PROGRAMS=OFF
               -DBUILD_EXAMPLES=OFF
               -DBUILD_TESTING=OFF
               -DBUILD_REGTEST=OFF
               -DENABLE_EXTERNAL_LIBS=ON
               -DENABLE_MPEG=ON
               "-DMP3LAME_INCLUDE_DIR=<INSTALL_DIR>/include"
               "-DMP3LAME_LIBRARY=<INSTALL_DIR>/lib/libmp3lame.a"
    UPDATE_DISCONNECTED ON
    LOG_CONFIGURE ON LOG_BUILD ON LOG_INSTALL ON
)
