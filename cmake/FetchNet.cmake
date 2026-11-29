# The POSIX HTTP stack: cpp-httplib (header-only) over mbedTLS, as the
# httpnet INTERFACE target, for src/http_httplib.cpp. Windows uses
# WinHTTP instead, so this is included only on POSIX. After prospero's
# cmake/FetchNet.cmake, without zlib: magog asks for no compression on
# POSIX, so the bytes arrive as sent.
#
#   mbedtls      3.6.7 (the LTS line; TLS 1.3 needs PSA crypto, which the
#                edge initializes with psa_crypto_init)
#   cpp-httplib  0.43.0
#
# Each is pinned by URL and SHA256, or taken from deps/<name> when present
# (FetchContentBundled.cmake).

include(FetchContent)
include(FetchContentBundled)

fetch_content_bundled(mbedtls mbedtls)
set(ENABLE_PROGRAMS        OFF CACHE BOOL "" FORCE)
set(ENABLE_TESTING         OFF CACHE BOOL "" FORCE)
set(MBEDTLS_AS_SUBPROJECT  ON  CACHE BOOL "" FORCE)
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
# Excluded from all, so that cmake --install installs magog alone, not
# mbedTLS's libraries and headers beside it. Before CMake 3.28 the
# declaration can't say so, and only add_subdirectory can.
if(CMAKE_VERSION VERSION_LESS 3.28)
  set(magog_mbedtls_exclude)
else()
  set(magog_mbedtls_exclude EXCLUDE_FROM_ALL)
endif()
FetchContent_Declare(
  mbedtls
  URL      https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.7/mbedtls-3.6.7.tar.bz2
  URL_HASH SHA256=a7e8bcbec0e6f761b4af24f25677626b35f762f68eef79c08677a363212d11f6
  ${magog_mbedtls_exclude}
)
if(CMAKE_VERSION VERSION_LESS 3.28)
  FetchContent_GetProperties(mbedtls)
  if(NOT mbedtls_POPULATED)
    FetchContent_Populate(mbedtls)
    add_subdirectory(${mbedtls_SOURCE_DIR} ${mbedtls_BINARY_DIR} EXCLUDE_FROM_ALL)
  endif()
else()
  FetchContent_MakeAvailable(mbedtls)
endif()

# SOURCE_SUBDIR names a missing directory so that only the sources are
# populated: cpp-httplib's own CMakeLists would look for OpenSSL.
fetch_content_bundled(cpp-httplib cpp-httplib)
FetchContent_Declare(
  cpp-httplib
  URL           https://github.com/yhirose/cpp-httplib/archive/refs/tags/v0.43.0.tar.gz
  URL_HASH      SHA256=28b88a7f0751c762cc9c70c91db0d6953554c40f49285907e716dd7943a824a5
  SOURCE_SUBDIR _no_cmake_
)
FetchContent_MakeAvailable(cpp-httplib)

if(NOT TARGET httpnet)
  add_library(httpnet INTERFACE)
  target_include_directories(httpnet SYSTEM INTERFACE "${cpp-httplib_SOURCE_DIR}")
  target_link_libraries(httpnet INTERFACE mbedtls mbedx509 mbedcrypto)
  # On macOS the system decides on each chain (http_httplib.cpp), through
  # Security.framework loaded at the first request.
  target_compile_definitions(httpnet INTERFACE
    CPPHTTPLIB_MBEDTLS_SUPPORT CPPHTTPLIB_NO_EXCEPTIONS
    CPPHTTPLIB_DISABLE_MACOSX_AUTOMATIC_ROOT_CERTIFICATES)
endif()
