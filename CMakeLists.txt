cmake_minimum_required(VERSION 3.20)
project(magog LANGUAGES CXX)

# Unity build: each executable is a single translation unit, a platform
# layer that includes the portable core. No C++ runtime library,
# exceptions, or RTTI.

include(CheckCXXCompilerFlag)
include(CheckLinkerFlag)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_compile_options(
  -fno-exceptions -fno-rtti -fno-threadsafe-statics
  -fno-asynchronous-unwind-tables
  -Wall -Wextra -Wconversion -Wno-sign-conversion
  -Wno-unused-parameter -Wno-unused-function
)

# Debug builds trap on undefined behavior, which includes failed asserts.
check_cxx_compiler_flag(-fsanitize-trap HAS_TRAP)
if(HAS_TRAP)
  set(TRAP -fsanitize=undefined -fsanitize-trap)
else()
  set(TRAP -fsanitize=undefined -fsanitize-undefined-trap-on-error)
endif()
add_compile_options("$<$<CONFIG:Debug>:-g3;${TRAP}>")
add_link_options("$<$<CONFIG:Debug>:${TRAP}>")

check_linker_flag(CXX -nostdlib++ HAS_NOSTDLIBXX)
if(HAS_NOSTDLIBXX)
  add_link_options(-nostdlib++)
endif()

# The development guard confines every file system change to the
# temporary and data folders. Only the build used on a real library
# turns it off, and says so in "magog version".
option(MAGOG_DEVGUARD "confine changes to the temporary and data folders" ON)

if(WIN32)
  # CRT-free: system DLLs only. Static libgcc keeps its helpers from
  # adding a DLL dependency.
  add_executable(magog src/main_win32.cpp)
  target_compile_definitions(magog PRIVATE
    MAGOG_DEVGUARD=$<IF:$<BOOL:${MAGOG_DEVGUARD}>,1,0>)
  target_link_options(magog PRIVATE -nostartfiles -static-libgcc
    -Wl,--disable-auto-import)
  target_link_libraries(magog PRIVATE kernel32 winhttp user32 shell32)
else()
  message(FATAL_ERROR "magog: only the Win32 layer exists so far")
endif()

# Unit tests: the core over an in-memory platform, with the C runtime
# for printing and memory.
enable_testing()
add_executable(magog_test src/main_test.cpp)
add_test(NAME unit COMMAND magog_test)
add_test(NAME lint COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR}/src
  -P ${CMAKE_SOURCE_DIR}/cmake/lint.cmake)
