// Dear ImGui compile-time options (IMGUI_USER_CONFIG)
//
// Every translation unit that includes imgui.h sees these, the library
// and the core alike, so they agree on the data layouts.
//
// This is free and unencumbered software released into the public domain.
#pragma once

#define IMGUI_DISABLE_OBSOLETE_FUNCTIONS
#define IMGUI_DISABLE_DEMO_WINDOWS
// ImGui never writes a file: no imgui.ini, no imgui_log.txt
#define IMGUI_DISABLE_FILE_FUNCTIONS

#if _WIN32
// Places the IME's composition window at the text cursor. ImGui leaves
// this off for compilers other than MSVC; imm32 is linked.
#  define IMGUI_ENABLE_WIN32_DEFAULT_IME_FUNCTIONS
#else
// 32-bit indices: the OpenGL ES 3.0 renderer (Linux's fallback) can't
// offset vertices, so a 16-bit draw list would overflow.
#  define ImDrawIdx unsigned int
#endif

// Debug builds trap on a failed assertion, on its line in a debugger.
// Release builds have none (NDEBUG).
#if MAGOG_IMTRAP
#  define IM_ASSERT(e) ((e) ? (void)0 : __builtin_trap())
#endif
