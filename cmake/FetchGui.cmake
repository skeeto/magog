# GUI dependencies, each pinned by URL and SHA256, or taken from a local
# checkout under deps/<dir> when present (FetchContentBundled.cmake).
#
#   imgui  v1.93.1 (the regular branch's tag tarball)
#   SDL3   3.4.18 (macOS and Linux only)
#
# Target: imgui, a static library with the platform's backends, built
# with its own flags: Win32 and Direct3D 11 on Windows, SDL3 (static)
# and OpenGL 3 elsewhere. Fonts are rasterized by its stb_truetype.
# Consumers see its headers as system headers, so the core's warnings
# stay quiet about them. After prospero's cmake/FetchGui.cmake.

include(FetchContent)
include(FetchContentBundled)
set(FETCHCONTENT_QUIET ON)

fetch_content_bundled(imgui imgui)
FetchContent_Declare(imgui
  URL https://github.com/ocornut/imgui/archive/refs/tags/v1.93.1.tar.gz
  URL_HASH SHA256=ab054563b427b32d3096a1bd975813d355aaabecfeb537f13cfda9d1dedfe2af
)
FetchContent_MakeAvailable(imgui)
set(IMGUI ${imgui_SOURCE_DIR})

if(NOT WIN32)
  fetch_content_bundled(SDL3 sdl3)
  # A fix to the macOS clipboard (patches/sdl3-clipboard.cmake), for
  # macOS alone: only it compiles that file
  set(magog_sdl3_patch)
  if(APPLE)
    set(magog_sdl3_patch
      PATCH_COMMAND ${CMAKE_COMMAND} -DSRC=<SOURCE_DIR>
                    -P ${CMAKE_CURRENT_LIST_DIR}/patches/sdl3-clipboard.cmake)
  endif()
  FetchContent_Declare(SDL3
    URL https://github.com/libsdl-org/SDL/releases/download/release-3.4.18/SDL3-3.4.18.tar.gz
    URL_HASH SHA256=9c75cf16330322c217dedd2e0609f1124f1b54b8633e763467b4684d0f4334a3
    ${magog_sdl3_patch}
    SYSTEM
  )
  if(APPLE AND FETCHCONTENT_SOURCE_DIR_SDL3)
    execute_process(
      COMMAND ${CMAKE_COMMAND} -DSRC=${FETCHCONTENT_SOURCE_DIR_SDL3}
              -P ${CMAKE_CURRENT_LIST_DIR}/patches/sdl3-clipboard.cmake
      COMMAND_ERROR_IS_FATAL ANY)
  endif()
  # Video and events only. X11, Wayland and GL stay dlopened, so one
  # Linux binary still runs its command line where no display libraries
  # exist.
  set(SDL_SHARED        OFF CACHE BOOL "" FORCE)
  set(SDL_STATIC        ON  CACHE BOOL "" FORCE)
  set(SDL_TEST_LIBRARY  OFF CACHE BOOL "" FORCE)
  set(SDL_TESTS         OFF CACHE BOOL "" FORCE)
  set(SDL_EXAMPLES      OFF CACHE BOOL "" FORCE)
  set(SDL_INSTALL       OFF CACHE BOOL "" FORCE)
  set(SDL_AUDIO         OFF CACHE BOOL "" FORCE)
  set(SDL_GPU           OFF CACHE BOOL "" FORCE)
  set(SDL_RENDER        OFF CACHE BOOL "" FORCE)
  set(SDL_CAMERA        OFF CACHE BOOL "" FORCE)
  set(SDL_JOYSTICK      OFF CACHE BOOL "" FORCE)
  set(SDL_HAPTIC        OFF CACHE BOOL "" FORCE)
  set(SDL_HIDAPI        OFF CACHE BOOL "" FORCE)
  set(SDL_POWER         OFF CACHE BOOL "" FORCE)
  set(SDL_SENSOR        OFF CACHE BOOL "" FORCE)
  set(SDL_TRAY          OFF CACHE BOOL "" FORCE)
  set(SDL_VULKAN        OFF CACHE BOOL "" FORCE)
  set(SDL_KMSDRM        OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(SDL3)
endif()

add_library(imgui STATIC
  ${IMGUI}/imgui.cpp
  ${IMGUI}/imgui_draw.cpp
  ${IMGUI}/imgui_tables.cpp
  ${IMGUI}/imgui_widgets.cpp
)
target_include_directories(imgui SYSTEM PUBLIC ${IMGUI} ${IMGUI}/backends)
target_compile_definitions(imgui PUBLIC
  IMGUI_USER_CONFIG="${PROJECT_SOURCE_DIR}/src/imconfig.h"
  $<$<CONFIG:Debug>:MAGOG_IMTRAP=1>
)
target_compile_options(imgui PRIVATE
  $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti -fno-threadsafe-statics>
)
if(WIN32)
  target_sources(imgui PRIVATE
    ${IMGUI}/backends/imgui_impl_win32.cpp
    ${IMGUI}/backends/imgui_impl_dx11.cpp
  )
  target_link_libraries(imgui PUBLIC d3d11 dxgi d3dcompiler dwmapi imm32 user32 gdi32)
else()
  target_sources(imgui PRIVATE
    ${IMGUI}/backends/imgui_impl_sdl3.cpp
    ${IMGUI}/backends/imgui_impl_opengl3.cpp
  )
  target_link_libraries(imgui PUBLIC SDL3::SDL3-static)
endif()
