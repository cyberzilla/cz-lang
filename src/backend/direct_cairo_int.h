#ifndef CZ_BACKEND_DIRECT_CAIRO_INT_H
#define CZ_BACKEND_DIRECT_CAIRO_INT_H

#include "direct_internal.h"

/*
 * Shared symbol/constant definitions and rodata layout for runtime-dlopened
 * libX11.so.6 + libcairo.so.2 renderers across linux-x64, linux-x86, and linux-arm64.
 */

enum CaSym {
    CX_OPEN_DISPLAY = 0,
    CX_CLOSE_DISPLAY,
    CX_DEFAULT_SCREEN,
    CX_ROOT_WINDOW,
    CX_DEFAULT_VISUAL,
    CX_CREATE_SIMPLE_WIN,
    CX_SELECT_INPUT,
    CX_STORE_NAME,
    CX_MAP_WINDOW,
    CX_NEXT_EVENT,
    CX_PENDING,
    CX_CONN_NUMBER,
    CX_INTERN_ATOM,
    CX_SET_WM_PROTOCOLS,
    CX_LOOKUP_STRING,
    CX_FLUSH,
    CA_XLIB_SURF_CREATE,
    CA_XLIB_SURF_SET_SIZE,
    CA_CREATE,
    CA_DESTROY,
    CA_SURF_DESTROY,
    CA_SURF_FLUSH,
    CA_PUSH_GROUP,
    CA_POP_GROUP_TO_SRC,
    CA_PAINT,
    CA_SET_SOURCE_RGB,
    CA_SET_ANTIALIAS,
    CA_SET_LINE_WIDTH,
    CA_SET_LINE_CAP,
    CA_SET_LINE_JOIN,
    CA_NEW_SUB_PATH,
    CA_ARC,
    CA_CLOSE_PATH,
    CA_FILL,
    CA_FILL_PRESERVE,
    CA_STROKE,
    CA_RECTANGLE,
    CA_MOVE_TO,
    CA_LINE_TO,
    CA_SAVE,
    CA_RESTORE,
    CA_CLIP,
    CA_SELECT_FONT_FACE,
    CA_SET_FONT_SIZE,
    CA_TEXT_EXTENTS,
    CA_SHOW_TEXT,
    CA_SYM_COUNT
};

enum CaDbl {
    CD_0 = 0, CD_HALF, CD_1, CD_1_5, CD_2, CD_3, CD_4, CD_5, CD_6,
    CD_7_5, CD_8, CD_9, CD_10, CD_12, CD_12_8, CD_13, CD_14, CD_16,
    CD_18, CD_20, CD_26, CD_255, CD_NEG_HALF_PI, CD_HALF_PI, CD_PI,
    CD_1_5_PI, CD_2_PI, CD_COUNT
};

#endif /* CZ_BACKEND_DIRECT_CAIRO_INT_H */
