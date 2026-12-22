# SPDX-License-Identifier: GPL-3.0-or-later
#
# Native build for the Fire TV mirroring receiver.
#
# Third party sources are not committed. Fetch them first:
#   scripts/fetch-deps.sh                     (UxPlay, libplist, OpenSSL sources)
#   fireos/scripts/build-openssl-android.sh   (static libcrypto per ABI)
# See BUILD.md.

cmake_minimum_required(VERSION 3.22.1)
project(mirrorreceiver C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

get_filename_component(REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../.." ABSOLUTE)
set(SHARED_DIR  "${REPO_ROOT}/shared/native")
set(THIRD_PARTY "${REPO_ROOT}/third_party")
set(UXPLAY_DIR  "${THIRD_PARTY}/UxPlay")
set(PLIST_DIR   "${THIRD_PARTY}/libplist")
set(OPENSSL_DIR "${THIRD_PARTY}/openssl-android/${ANDROID_ABI}")

foreach(required
        "${UXPLAY_DIR}/lib/raop.h"
        "${PLIST_DIR}/src/plist.c"
        "${OPENSSL_DIR}/lib/libcrypto.a")
    if(NOT EXISTS "${required}")
        message(FATAL_ERROR
            "Missing ${required}\n"
            "Run scripts/fetch-deps.sh and fireos/scripts/build-openssl-android.sh first (see BUILD.md).")
    endif()
endforeach()

# Keep absolute build paths out of the binaries so builds are reproducible.
set(PATH_MAP "-ffile-prefix-map=${REPO_ROOT}=.")
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} ${PATH_MAP}")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${PATH_MAP}")

# ---------------------------------------------------------------------------
# OpenSSL (libcrypto only), built by fireos/scripts/build-openssl-android.sh
# ---------------------------------------------------------------------------
add_library(openssl_crypto STATIC IMPORTED)
set_target_properties(openssl_crypto PROPERTIES
    IMPORTED_LOCATION "${OPENSSL_DIR}/lib/libcrypto.a"
    INTERFACE_INCLUDE_DIRECTORIES "${OPENSSL_DIR}/include")

# ---------------------------------------------------------------------------
# libplist 2.8.1, compiled from source (upstream uses autotools)
# ---------------------------------------------------------------------------
set(PLIST_SOURCES
    ${PLIST_DIR}/src/base64.c
    ${PLIST_DIR}/src/bplist.c
    ${PLIST_DIR}/src/bytearray.c
    ${PLIST_DIR}/src/common.c
    ${PLIST_DIR}/src/hashtable.c
    ${PLIST_DIR}/src/jplist.c
    ${PLIST_DIR}/src/jsmn.c
    ${PLIST_DIR}/src/oplist.c
    ${PLIST_DIR}/src/out-default.c
    ${PLIST_DIR}/src/out-limd.c
    ${PLIST_DIR}/src/out-plutil.c
    ${PLIST_DIR}/src/plist.c
    ${PLIST_DIR}/src/ptrarray.c
    ${PLIST_DIR}/src/time64.c
    ${PLIST_DIR}/src/xplist.c
    ${PLIST_DIR}/libcnary/node.c
    ${PLIST_DIR}/libcnary/node_list.c)
add_library(plist STATIC ${PLIST_SOURCES})
target_include_directories(plist
    PUBLIC  ${PLIST_DIR}/include
    PRIVATE ${PLIST_DIR}/src ${PLIST_DIR}/libcnary/include)
# Values normally produced by libplist's configure script; bionic provides all of these.
# (clang already defines __LITTLE_ENDIAN__ for Android's ARM targets.)
target_compile_definitions(plist PRIVATE
    PACKAGE_VERSION="2.8.1"
    LIBPLIST_STATIC
    _GNU_SOURCE
    HAVE_STDINT_H HAVE_STDLIB_H HAVE_STRING_H
    HAVE_STRDUP HAVE_STRNDUP HAVE_STRERROR
    HAVE_GMTIME_R HAVE_LOCALTIME_R HAVE_TIMEGM HAVE_STRPTIME HAVE_MEMMEM
    HAVE_TM_TM_GMTOFF HAVE_TM_TM_ZONE)
target_compile_definitions(plist PUBLIC LIBPLIST_STATIC)
target_compile_options(plist PRIVATE -w)

# ---------------------------------------------------------------------------
# UxPlay protocol library (lib/), unmodified.
# UxPlay's own DNS-SD backends (lib/dns_sd, lib/mdnsd) are replaced by
# dnssd_android.c, which hands the services to Android's NsdManager.
# ---------------------------------------------------------------------------
file(GLOB UXPLAY_CORE_SOURCES     "${UXPLAY_DIR}/lib/*.c")
file(GLOB UXPLAY_PLAYFAIR_SOURCES "${UXPLAY_DIR}/lib/playfair/*.c")
file(GLOB UXPLAY_LLHTTP_SOURCES   "${UXPLAY_DIR}/lib/llhttp/*.c")
# Present only in UxPlay commits after 17 Nov 2026; harmless when absent.
file(GLOB UXPLAY_FPV2_SOURCES     "${UXPLAY_DIR}/lib/fairplay_v2/*.c")

add_library(airplay STATIC
    ${UXPLAY_CORE_SOURCES}
    ${UXPLAY_PLAYFAIR_SOURCES}
    ${UXPLAY_LLHTTP_SOURCES}
    ${UXPLAY_FPV2_SOURCES}
    dnssd_android.c)
target_include_directories(airplay
    PUBLIC  ${UXPLAY_DIR}/lib
    PRIVATE ${UXPLAY_DIR}/lib/playfair
            ${UXPLAY_DIR}/lib/llhttp
            ${UXPLAY_DIR}/lib/fairplay_v2
            ${SHARED_DIR})
# Mirrors the definitions in UxPlay's lib/CMakeLists.txt for a POSIX build.
target_compile_definitions(airplay
    PRIVATE NOHOLD PLIST_210 PLIST_230
            STANDALONE TARGET_POSIX _LINUX _REENTRANT _GNU_SOURCE
            __STDC_CONSTANT_MACROS __STDC_LIMIT_MACROS
    PUBLIC  OPENSSL_API_COMPAT=0x10101000L)
target_compile_options(airplay PRIVATE -Wno-unused-parameter -Wno-unused-variable -Wno-unused-function)
target_link_libraries(airplay PUBLIC plist openssl_crypto)

# ---------------------------------------------------------------------------
# App library
# ---------------------------------------------------------------------------
add_library(mirrorreceiver SHARED
    jni_bridge.cpp
    ${SHARED_DIR}/receiver.cpp
    video_decoder.cpp)
target_include_directories(mirrorreceiver PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${SHARED_DIR})
# Only JNI_OnLoad and the Java_* functions (JNIEXPORT) need to be visible.
target_compile_options(mirrorreceiver PRIVATE -Wall -Wextra -Wno-unused-parameter
                       -fvisibility=hidden -fvisibility-inlines-hidden)
target_link_libraries(mirrorreceiver
    airplay
    mediandk
    android
    log)
# Do not re-export symbols from the static libraries.
target_link_options(mirrorreceiver PRIVATE "-Wl,--exclude-libs,ALL" "-Wl,--build-id=none")
