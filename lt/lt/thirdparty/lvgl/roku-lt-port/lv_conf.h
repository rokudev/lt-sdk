/*******************************************************************************
 * lv_conf.h - LVGL configuration for the Roku LT Operating System
 *
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, you can obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * Copyright 2026, Roku, Inc.  All rights reserved.
 *
 * Only values that differ from LVGL's defaults (lv_conf_internal.h) are set here.
 ******************************************************************************/
#ifndef LV_CONF_H
#define LV_CONF_H

/* No compiler/libc headers: every standard include LVGL makes resolves to the LT shim. */
#define LV_STDINT_INCLUDE       "lv_lt_shim.h"
#define LV_STDDEF_INCLUDE       "lv_lt_shim.h"
#define LV_STDBOOL_INCLUDE      "lv_lt_shim.h"
#define LV_INTTYPES_INCLUDE     "lv_lt_shim.h"
#define LV_LIMITS_INCLUDE       "lv_lt_shim.h"
#define LV_STDARG_INCLUDE       "lv_lt_shim.h"

/* Memory, string and printf services are provided by lv_lt_stdlib.c on top of LT's stdlib. */
#define LV_USE_STDLIB_MALLOC    LV_STDLIB_CUSTOM
#define LV_USE_STDLIB_STRING    LV_STDLIB_CUSTOM
#define LV_USE_STDLIB_SPRINTF   LV_STDLIB_CUSTOM

/* RGB565 panels; LVGL's integer math (lv_math, lv_trigo) is used, no libm. */
#define LV_COLOR_FORMAT_DEFAULT LV_COLOR_FORMAT_RGB565
#define LV_USE_FLOAT            0

/* LVGL is only ever entered from the single LTMediaGraphics thread (or under its lock). */
#define LV_USE_OS               LV_OS_NONE

#define LV_USE_LOG              0

/* Footprint: the LT firmware image links every LVGL object that the theme, the display and the
   draw code can reach, so the feature set is trimmed here rather than left to the linker.
   Widgets: label, button, image, bar, slider, arc, switch, spinner, line, canvas, dropdown. */
#define LV_USE_ANIMIMG          0
#define LV_USE_ARCLABEL         0
#define LV_USE_CALENDAR         0
#define LV_USE_CHART            0
#define LV_USE_CHECKBOX         0
#define LV_USE_IMAGEBUTTON      0
#define LV_USE_LED              0
#define LV_USE_MSGBOX           0
#define LV_USE_ROLLER           0
#define LV_USE_SCALE            0
#define LV_USE_SPAN             0
#define LV_USE_SPINBOX          0
#define LV_USE_TABLE            0
#define LV_USE_TABVIEW          0
#define LV_USE_TILEVIEW         0
#define LV_USE_KEYBOARD         0   /* the keyboard is built on the button matrix and the textarea */
#define LV_USE_BUTTONMATRIX     0
#define LV_USE_TEXTAREA         0
#define LV_USE_GRID             0
#define LV_USE_OBSERVER         0

/* objects carry names, which LTMediaGraphics uses to say which object a UI event is about */
#define LV_USE_OBJ_NAME         1
#define LV_USE_THEME_SIMPLE     0
#define LV_USE_THEME_MONO       0

/* Software drawing only for the formats in use: RGB565 on the panel, ARGB8888 for images with alpha. */
#define LV_DRAW_SW_SUPPORT_RGB565_SWAPPED       0
#define LV_DRAW_SW_SUPPORT_RGB565A8             0
#define LV_DRAW_SW_SUPPORT_RGB888               0
#define LV_DRAW_SW_SUPPORT_XRGB8888             0
#define LV_DRAW_SW_SUPPORT_ARGB8888_PREMULTIPLIED 0
#define LV_DRAW_SW_SUPPORT_L8                   0
#define LV_DRAW_SW_SUPPORT_AL88                 0
#define LV_DRAW_SW_SUPPORT_A8                   0
#define LV_DRAW_SW_SUPPORT_I1                   0

/* Fonts: the Roku UI fonts in fonts/generated (ASCII 0x20-0x7E, so no LVGL symbol glyphs), with roku_medium_34 as
   the default.  None of LVGL's own fonts are compiled in.  Unreferenced fonts are removed by the linker. */
/* the generated fonts keep their glyph bitmaps compressed (lv_font_conv's default), which needs this to draw */
#define LV_USE_FONT_COMPRESSED  1
#define LV_FONT_MONTSERRAT_14   0
#define LV_FONT_UNSCII_8        0
#define LV_FONT_CUSTOM_DECLARE  \
    LV_FONT_DECLARE(roku_regular_14) \
    LV_FONT_DECLARE(roku_regular_16) \
    LV_FONT_DECLARE(roku_medium_20) \
    LV_FONT_DECLARE(roku_medium_24) \
    LV_FONT_DECLARE(roku_medium_28) \
    LV_FONT_DECLARE(roku_medium_32) \
    LV_FONT_DECLARE(roku_medium_33) \
    LV_FONT_DECLARE(roku_medium_34) \
    LV_FONT_DECLARE(roku_medium_35) \
    LV_FONT_DECLARE(roku_medium_36) \
    LV_FONT_DECLARE(roku_medium_38) \
    LV_FONT_DECLARE(roku_bold_32)
#define LV_FONT_DEFAULT         &roku_medium_34

#endif /* LV_CONF_H */
