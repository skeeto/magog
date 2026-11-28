# Dear ImGui, pinned by URL and SHA256, or taken from a local checkout
# under deps/imgui when present (FetchContentBundled.cmake).
#
#   imgui  v1.93.1 (the regular branch's tag tarball)
#
# Target: imgui, a static library with the Win32 and Direct3D 11
# backends, built with its own flags. Fonts are rasterized by its
# stb_truetype. Consumers see its headers as system headers, so the
# core's warnings stay quiet about them.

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

add_library(imgui STATIC
  ${IMGUI}/imgui.cpp
  ${IMGUI}/imgui_draw.cpp
  ${IMGUI}/imgui_tables.cpp
  ${IMGUI}/imgui_widgets.cpp
  ${IMGUI}/backends/imgui_impl_win32.cpp
  ${IMGUI}/backends/imgui_impl_dx11.cpp
)
target_include_directories(imgui SYSTEM PUBLIC ${IMGUI} ${IMGUI}/backends)
target_compile_definitions(imgui PUBLIC
  IMGUI_USER_CONFIG="${PROJECT_SOURCE_DIR}/src/imconfig.h"
  $<$<CONFIG:Debug>:MAGOG_IMTRAP=1>
)
target_compile_options(imgui PRIVATE
  $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti -fno-threadsafe-statics>
)
target_link_libraries(imgui PUBLIC d3d11 dxgi d3dcompiler dwmapi imm32 user32 gdi32)
