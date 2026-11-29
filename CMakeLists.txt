cmake_minimum_required(VERSION 3.25)
project(magog VERSION 0.1.0 LANGUAGES C CXX)

# Unity build: each executable is a single translation unit, a platform
# layer that includes the portable core. The core has no C++ runtime
# library, exceptions, or RTTI. Third-party code at the edge (ImGui,
# Wuffs) keeps its own flags.

include(CheckCXXCompilerFlag)
include(CheckLinkerFlag)
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_C_STANDARD 17)

# The GUI and the command line are one program. OFF builds the CRT-free
# command line alone.
option(MAGOG_GUI "build the GUI (OFF: the command line alone)" ON)

# The development guard confines every file system change to the
# temporary and data folders. Only the build used on a real library
# turns it off, and says so in "magog version" and its title bar.
option(MAGOG_DEVGUARD "confine changes to the temporary and data folders" OFF)

# Flags for the core translation units only, carried by an interface
# target so third-party libraries keep their own.
add_library(magog_core_flags INTERFACE)
target_compile_options(magog_core_flags INTERFACE
  -fno-exceptions -fno-rtti -fno-threadsafe-statics
  -fno-asynchronous-unwind-tables
  -Wall -Wextra -Wconversion -Wno-sign-conversion
  -Wno-unused-parameter -Wno-unused-function
)
target_compile_definitions(magog_core_flags INTERFACE
  MAGOG_VERSION="${PROJECT_VERSION}"
  MAGOG_DEVGUARD=$<IF:$<BOOL:${MAGOG_DEVGUARD}>,1,0>
  MAGOG_DEBUG=$<IF:$<CONFIG:Debug>,1,0>
)

# Debug builds trap on undefined behavior, which includes failed asserts.
check_cxx_compiler_flag(-fsanitize-trap HAS_TRAP)
if(HAS_TRAP)
  set(TRAP -fsanitize=undefined -fsanitize-trap)
else()
  set(TRAP -fsanitize=undefined -fsanitize-undefined-trap-on-error)
endif()
target_compile_options(magog_core_flags INTERFACE "$<$<CONFIG:Debug>:-g3;${TRAP}>")
target_link_options(magog_core_flags INTERFACE "$<$<CONFIG:Debug>:${TRAP}>")

check_linker_flag(CXX -nostdlib++ HAS_NOSTDLIBXX)

# Every program with the core decodes PNG icons (src/wuffs.c)
include(FetchWuffs)

# The core embeds the GUI's fonts with #embed, which not every compiler
# lists as dependencies.
set_property(SOURCE src/main_win32.cpp src/main_test.cpp APPEND PROPERTY OBJECT_DEPENDS
  ${PROJECT_SOURCE_DIR}/assets/Roboto-Medium.ttf
  ${PROJECT_SOURCE_DIR}/assets/JetBrainsMono-Regular.ttf
  ${PROJECT_SOURCE_DIR}/assets/codicon.ttf)

if(NOT WIN32)
  message(FATAL_ERROR "magog: only the Win32 layer exists so far")
elseif(MAGOG_GUI)
  include(FetchGui)
  # The GUI build has CRT startup, since ImGui needs a CRT, though the
  # core still never calls it. windows.h, D3D11 and ImGui's backends stay
  # in the gui_win32.cpp edge, which embeds the icon (assets/) and the
  # manifest (configured into the build directory) through -Wa,-I.
  configure_file(assets/magog.manifest.in ${CMAKE_BINARY_DIR}/magog.manifest @ONLY)
  add_library(magog_gui OBJECT src/gui_win32.cpp)
  set_property(SOURCE src/gui_win32.cpp APPEND PROPERTY OBJECT_DEPENDS
    ${PROJECT_SOURCE_DIR}/assets/magog.ico ${CMAKE_BINARY_DIR}/magog.manifest)
  target_link_libraries(magog_gui PRIVATE imgui)
  target_compile_definitions(magog_gui PRIVATE MAGOG_GUIEDGE=1)
  target_compile_options(magog_gui PRIVATE
    -fno-exceptions -fno-rtti -Wa,-I${PROJECT_SOURCE_DIR} -Wa,-I${CMAKE_BINARY_DIR})
  # The version resource's: VS_FIXEDFILEINFO's two words, major.minor
  # and patch.0, and the text as UTF-16 code units
  math(EXPR magog_ms "(${PROJECT_VERSION_MAJOR} << 16) | ${PROJECT_VERSION_MINOR}"
       OUTPUT_FORMAT HEXADECIMAL)
  math(EXPR magog_ls "${PROJECT_VERSION_PATCH} << 16" OUTPUT_FORMAT HEXADECIMAL)
  set(magog_utf16 "")
  string(LENGTH "${PROJECT_VERSION}" n)
  math(EXPR n "${n} - 1")
  foreach(i RANGE ${n})
    string(SUBSTRING "${PROJECT_VERSION}" ${i} 1 c)
    if(c STREQUAL ".")
      list(APPEND magog_utf16 46)
    else()
      math(EXPR c "48 + ${c}")
      list(APPEND magog_utf16 ${c})
    endif()
  endforeach()
  list(JOIN magog_utf16 ", " magog_utf16)
  target_compile_definitions(magog_gui PRIVATE
    "MAGOG_VERSION_FIXED=\"${magog_ms}, ${magog_ls}\""
    "MAGOG_VERSION_UTF16=\"${magog_utf16}\"")

  add_executable(magog WIN32 src/main_win32.cpp)
  target_compile_definitions(magog PRIVATE MAGOG_GUI=1)
  target_link_libraries(magog PRIVATE magog_gui imgui magog_core_flags wuffs
    kernel32 advapi32 winhttp ole32 shell32 user32 gdi32)
  target_link_options(magog PRIVATE -static -municode)
else()
  # CRT-free: system DLLs only. Static libgcc keeps its helpers from
  # adding a DLL dependency.
  add_executable(magog src/main_win32.cpp)
  target_compile_definitions(magog PRIVATE MAGOG_GUI=0)
  target_link_libraries(magog PRIVATE magog_core_flags wuffs
    kernel32 advapi32 winhttp ole32 user32 shell32)
  target_link_options(magog PRIVATE -nostartfiles -static-libgcc
    -Wl,--disable-auto-import)
  if(HAS_NOSTDLIBXX)
    target_link_options(magog PRIVATE -nostdlib++)
  endif()
endif()
# Magog.exe: the name as people see it (Linux keeps "magog" for the
# command line)
set_target_properties(magog PROPERTIES OUTPUT_NAME Magog)
# A zero PE timestamp, so the same sources link the same program
target_link_options(magog PRIVATE -Wl,--no-insert-timestamp)

# Unit tests: the core over an in-memory platform, with the C runtime
# for printing and memory.
enable_testing()
add_executable(magog_test src/main_test.cpp)
target_link_libraries(magog_test PRIVATE magog_core_flags wuffs)
if(HAS_NOSTDLIBXX)
  target_link_options(magog_test PRIVATE -nostdlib++)
endif()
add_test(NAME unit COMMAND magog_test)
add_test(NAME lint COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR}/src
  -P ${CMAKE_SOURCE_DIR}/cmake/lint.cmake)
