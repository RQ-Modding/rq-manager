/* Dear ImGui through cimgui, for ui.c and main.c. */
#ifndef GUI_H
#define GUI_H

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#define CIMGUI_USE_SDL2
#define CIMGUI_USE_OPENGL3
#ifndef CIMGUI_NO_EXPORT
#define CIMGUI_NO_EXPORT
#endif
#include <SDL.h>
#include "cimgui.h"
#include "cimgui_impl.h"

static inline ImVec2_c v2(float x, float y) { ImVec2_c r = { x, y }; return r; }
static inline ImVec4_c v4(float x, float y, float z, float w) { ImVec4_c r = { x, y, z, w }; return r; }

extern float g_scale;
#define S(x) ((x) * g_scale)

#endif
