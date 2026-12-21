cmake_minimum_required(VERSION 3.22.1)
project(OpenTV C CXX)

set(OPENTV_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")
set(DEPS_ROOT "${OPENTV_ROOT}/../tools/native-deps")
set(TP_ROOT "${OPENTV_ROOT}/third_party")

# ---------------------------------------------------------------------------
# 1. mbedTLS 3.6.2 (with MBEDTLS_THREADING_PTHREAD enabled)
# ---------------------------------------------------------------------------
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
set(USE_STATIC_MBEDTLS_LIBRARY ON CACHE BOOL "" FORCE)
set(USE_SHARED_MBEDTLS_LIBRARY OFF CACHE BOOL "" FORCE)
set(CMAKE_POSITION_INDEPENDENT_CODE ON CACHE BOOL "" FORCE)
add_subdirectory("${DEPS_ROOT}/mbedtls-3.6.2" "${CMAKE_CURRENT_BINARY_DIR}/mbedtls-build" EXCLUDE_FROM_ALL)

# ---------------------------------------------------------------------------
# 2. libcurl 8.11.1 (mbedTLS backend, WebSockets ON, plain resolver for Android)
# ---------------------------------------------------------------------------
set(BUILD_SHARED_LIBS ON CACHE BOOL "" FORCE)
set(BUILD_STATIC_LIBS OFF CACHE BOOL "" FORCE)
set(BUILD_CURL_EXE OFF CACHE BOOL "" FORCE)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(BUILD_LIBCURL_DOCS OFF CACHE BOOL "" FORCE)
set(BUILD_MISC_DOCS OFF CACHE BOOL "" FORCE)
set(ENABLE_CURL_MANUAL OFF CACHE BOOL "" FORCE)
set(CURL_USE_MBEDTLS ON CACHE BOOL "" FORCE)
set(CURL_USE_OPENSSL OFF CACHE BOOL "" FORCE)
set(MBEDTLS_INCLUDE_DIR "${DEPS_ROOT}/mbedtls-3.6.2/include" CACHE PATH "" FORCE)
set(MBEDTLS_LIBRARY mbedtls CACHE STRING "" FORCE)
set(MBEDX509_LIBRARY mbedx509 CACHE STRING "" FORCE)
set(MBEDCRYPTO_LIBRARY mbedcrypto CACHE STRING "" FORCE)
set(CURL_USE_LIBPSL OFF CACHE BOOL "" FORCE)
set(CURL_USE_LIBSSH2 OFF CACHE BOOL "" FORCE)
set(USE_NGHTTP2 OFF CACHE BOOL "" FORCE)
set(CURL_BROTLI OFF CACHE BOOL "" FORCE)
set(CURL_ZSTD OFF CACHE BOOL "" FORCE)
set(USE_LIBIDN2 OFF CACHE BOOL "" FORCE)
set(CURL_DISABLE_LDAP ON CACHE BOOL "" FORCE)
set(ENABLE_WEBSOCKETS ON CACHE BOOL "" FORCE)
set(ENABLE_THREADED_RESOLVER OFF CACHE BOOL "" FORCE)
set(CURL_CA_BUNDLE "none" CACHE STRING "" FORCE)
set(CURL_CA_PATH "none" CACHE STRING "" FORCE)
add_subdirectory("${DEPS_ROOT}/curl-8.11.1" "${CMAKE_CURRENT_BINARY_DIR}/curl-build" EXCLUDE_FROM_ALL)

# ---------------------------------------------------------------------------
# 3. SDL2 2.30.12
# ---------------------------------------------------------------------------
set(SDL_SHARED ON CACHE BOOL "" FORCE)
set(SDL_STATIC OFF CACHE BOOL "" FORCE)
set(SDL_TEST OFF CACHE BOOL "" FORCE)
add_subdirectory("${DEPS_ROOT}/SDL2-2.30.12" "${CMAKE_CURRENT_BINARY_DIR}/sdl2-build" EXCLUDE_FROM_ALL)

# ---------------------------------------------------------------------------
# 4. Bundled Third-Party Libraries (FreeType, HarfBuzz, FriBidi, cJSON, WebP, QR, Crypto)
# ---------------------------------------------------------------------------
set(FT_SRCS
    "${TP_ROOT}/freetype/src/base/ftbase.c"
    "${TP_ROOT}/freetype/src/base/ftinit.c"
    "${TP_ROOT}/freetype/src/base/ftsystem.c"
    "${TP_ROOT}/freetype/src/base/ftdebug.c"
    "${TP_ROOT}/freetype/src/base/ftbitmap.c"
    "${TP_ROOT}/freetype/src/base/ftglyph.c"
    "${TP_ROOT}/freetype/src/base/ftmm.c"
    "${TP_ROOT}/freetype/src/base/ftbbox.c"
    "${TP_ROOT}/freetype/src/base/ftsynth.c"
    "${TP_ROOT}/freetype/src/base/ftstroke.c"
    "${TP_ROOT}/freetype/src/gzip/ftgzip.c"
    "${TP_ROOT}/freetype/src/truetype/truetype.c"
    "${TP_ROOT}/freetype/src/sfnt/sfnt.c"
    "${TP_ROOT}/freetype/src/smooth/smooth.c"
    "${TP_ROOT}/freetype/src/autofit/autofit.c"
    "${TP_ROOT}/freetype/src/psnames/psnames.c"
    "${TP_ROOT}/freetype/src/pshinter/pshinter.c"
    "${TP_ROOT}/freetype/src/cff/cff.c"
    "${TP_ROOT}/freetype/src/psaux/psaux.c"
)
set_source_files_properties(${FT_SRCS} PROPERTIES
    COMPILE_DEFINITIONS "FT2_BUILD_LIBRARY;FT_CONFIG_MODULES_H=<ftmodule-sb.h>"
)

file(GLOB FRIBIDI_SRCS "${TP_ROOT}/fribidi/lib/fribidi*.c")
set_source_files_properties(${FRIBIDI_SRCS} PROPERTIES COMPILE_DEFINITIONS "HAVE_CONFIG_H")

file(GLOB WEBP_ALL_SRCS
    "${TP_ROOT}/webp/src/dec/*.c"
    "${TP_ROOT}/webp/src/dsp/*.c"
    "${TP_ROOT}/webp/src/utils/*.c"
)
set(WEBP_SRCS "")
foreach(f ${WEBP_ALL_SRCS})
    get_filename_component(bn "${f}" NAME)
    if(NOT bn MATCHES "(enc|writer|quant_levels_utils|_sse|_msa|_mips)")
        list(APPEND WEBP_SRCS "${f}")
    endif()
endforeach()
set_source_files_properties(${WEBP_SRCS} PROPERTIES COMPILE_DEFINITIONS "WEBP_REDUCE_CSP")

file(GLOB CRYPTO_SRCS "${TP_ROOT}/crypto/*.c")

set(HB_SRC "${TP_ROOT}/harfbuzz/src/harfbuzz.cc")
set_source_files_properties("${HB_SRC}" PROPERTIES
    COMPILE_OPTIONS "-std=c++11;-fno-exceptions;-fno-rtti"
    COMPILE_DEFINITIONS "HAVE_FREETYPE=1;HAVE_PTHREAD=1"
)

add_library(opentv_tp STATIC
    ${FT_SRCS}
    ${HB_SRC}
    ${FRIBIDI_SRCS}
    "${TP_ROOT}/cjson/cJSON.c"
    "${TP_ROOT}/qrcodegen/qrcodegen.c"
    ${WEBP_SRCS}
    ${CRYPTO_SRCS}
)
target_include_directories(opentv_tp PRIVATE
    "${TP_ROOT}/config"
    "${TP_ROOT}/freetype/include"
    "${TP_ROOT}/harfbuzz/src"
    "${TP_ROOT}/fribidi/lib"
    "${TP_ROOT}/config/fribidi"
    "${TP_ROOT}/cjson"
    "${TP_ROOT}/qrcodegen"
    "${TP_ROOT}/webp"
    "${TP_ROOT}/crypto"
)
target_compile_options(opentv_tp PRIVATE -w -O2)

# ---------------------------------------------------------------------------
# 5. OpenTV Native Engine (libmain.so loaded by SDLActivity / MainActivity)
# ---------------------------------------------------------------------------
file(GLOB CORE_SRCS CONFIGURE_DEPENDS "${OPENTV_ROOT}/src/core/*.c")
file(GLOB UI_SRCS CONFIGURE_DEPENDS "${OPENTV_ROOT}/src/ui/*.c")
file(GLOB SCREEN_SRCS CONFIGURE_DEPENDS "${OPENTV_ROOT}/src/screens/*.c")
file(GLOB PLAT_SRCS CONFIGURE_DEPENDS "${OPENTV_ROOT}/src/platform/androidtv/*.c")

add_library(main SHARED
    "${OPENTV_ROOT}/src/main.c"
    ${CORE_SRCS}
    ${UI_SRCS}
    ${SCREEN_SRCS}
    ${PLAT_SRCS}
)

# Restrict Beta version changes to update.c instead of rebuilding every dependency.
set(BETA_METADATA "${OPENTV_ROOT}/pkg/appinfo-beta.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${BETA_METADATA}")
file(READ "${BETA_METADATA}" BETA_JSON)
string(JSON BETA_NAME GET "${BETA_JSON}" version)
string(JSON BETA_CODE GET "${BETA_JSON}" versionCode)
set_property(SOURCE "${OPENTV_ROOT}/src/core/update.c" APPEND PROPERTY
    COMPILE_DEFINITIONS "OTV_BETA_NAME=${BETA_NAME}" "OTV_BETA_CODE=${BETA_CODE}")

target_include_directories(main PRIVATE
    "${OPENTV_ROOT}/src"
    "${DEPS_ROOT}/SDL2-2.30.12/include"
    "${DEPS_ROOT}/curl-8.11.1/include"
    "${TP_ROOT}/freetype/include"
    "${TP_ROOT}/harfbuzz/src"
    "${TP_ROOT}/fribidi/lib"
    "${TP_ROOT}/config/fribidi"
    "${TP_ROOT}/cjson"
    "${TP_ROOT}/stb"
    "${TP_ROOT}/qrcodegen"
    "${TP_ROOT}/webp"
    "${TP_ROOT}/crypto"
)

target_compile_definitions(main PRIVATE
    SB_ANDROIDTV=1
    STBI_NEON=1
    _FILE_OFFSET_BITS=64
    _GNU_SOURCE=1
    SB_APP_ID="app.opentv.tv"
)

target_compile_options(main PRIVATE
    -O2
    -std=c11
    -fno-strict-aliasing
    -ffunction-sections
    -fdata-sections
    -Wall
    -Wextra
    -Wno-unused-parameter
    -Wno-missing-field-initializers
    -include "${OPENTV_ROOT}/src/platform/androidtv/compat.h"
)

target_link_libraries(main PRIVATE
    SDL2
    libcurl
    opentv_tp
    GLESv2
    EGL
    log
    android
    z
    m
    dl
)
