# Cross-compile Magog.exe on Linux with Clang and the distribution's
# Mingw-w64 (headers, CRT, binutils, libgcc), as the release does on
# Ubuntu 26.04, whose Mingw-w64 GCC (13) lacks #embed:
#
#   apt install clang g++-mingw-w64-x86-64-win32
#   cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel \
#       -DCMAKE_TOOLCHAIN_FILE=cmake/Toolchain-Mingw64-Clang.cmake
#
# Clang finds the runtime through x86_64-w64-mingw32-gcc on PATH, and
# links with its GNU ld.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(triple x86_64-w64-mingw32)
set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)
set(CMAKE_C_COMPILER_TARGET ${triple})
set(CMAKE_CXX_COMPILER_TARGET ${triple})
set(CMAKE_AR ${triple}-ar)
set(CMAKE_RANLIB ${triple}-ranlib)
set(CMAKE_RC_COMPILER ${triple}-windres)
set(CMAKE_FIND_ROOT_PATH /usr/${triple})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
