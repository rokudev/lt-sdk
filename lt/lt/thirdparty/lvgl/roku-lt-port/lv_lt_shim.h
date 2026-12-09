/*******************************************************************************
 * lv_lt_shim.h - maps the standard C headers LVGL expects onto LT types
 *
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, you can obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * Copyright 2026, Roku, Inc.  All rights reserved.
 *
 * Stands in for stdint.h, stddef.h, stdbool.h, inttypes.h, limits.h and stdarg.h.
 * Limits come from the compiler's predefined __XXX_MAX__ macros, which need no header.
 ******************************************************************************/
#ifndef LV_LT_SHIM_H
#define LV_LT_SHIM_H

#include <lt/LT.h>

/* stdint.h */
typedef u8          uint8_t;
typedef u16         uint16_t;
typedef u32         uint32_t;
typedef u64         uint64_t;
typedef s8          int8_t;
typedef s16         int16_t;
typedef s32         int32_t;
typedef s64         int64_t;
typedef LT_SIZE     uintptr_t;
typedef LT_SSIZE    intptr_t;
typedef s8          int_fast8_t;
typedef u8          uint_fast8_t;
typedef s16         int_fast16_t;
typedef u16         uint_fast16_t;
typedef s32         int_fast32_t;
typedef u32         uint_fast32_t;

#define INT8_MAX    __INT8_MAX__
#define INT8_MIN    (-INT8_MAX - 1)
#define INT16_MAX   __INT16_MAX__
#define INT16_MIN   (-INT16_MAX - 1)
#define INT32_MAX   __INT32_MAX__
#define INT32_MIN   (-INT32_MAX - 1)
#define INT64_MAX   __INT64_MAX__
#define INT64_MIN   (-INT64_MAX - 1)
#define UINT8_MAX   __UINT8_MAX__
#define UINT16_MAX  __UINT16_MAX__
#define UINT32_MAX  __UINT32_MAX__
#define UINT64_MAX  __UINT64_MAX__
#define UINTPTR_MAX __UINTPTR_MAX__
#define SIZE_MAX    __SIZE_MAX__

/* stddef.h */
typedef LT_SIZE     size_t;
typedef LT_SSIZE    ssize_t;
typedef __PTRDIFF_TYPE__ ptrdiff_t;
#define offsetof(type, member)  __builtin_offsetof(type, member)

/* limits.h */
#define CHAR_BIT    __CHAR_BIT__
#define INT_MAX     __INT_MAX__
#define INT_MIN     (-INT_MAX - 1)
#define UINT_MAX    (INT_MAX * 2U + 1U)
#define LONG_MAX    __LONG_MAX__
#define ULONG_MAX   (LONG_MAX * 2UL + 1UL)

/* float.h values LVGL references */
#define FLT_MAX     __FLT_MAX__
#define FLT_EPSILON __FLT_EPSILON__
#define DBL_MAX     __DBL_MAX__

/* stdarg.h: LT builds define va_* to a compile error, so rebind them to the lt_ set */
#undef  va_list
#undef  va_start
#undef  va_arg
#undef  va_end
#undef  va_copy
#define va_list             lt_va_list
#define va_start            lt_va_start
#define va_arg              lt_va_arg
#define va_end              lt_va_end
#define va_copy             lt_va_copy

/* inttypes.h printf conversions matching the LT fixed-width types */
#define PRId32      "d"
#define PRIu32      "u"
#define PRIx32      "x"
#define PRId64      "lld"
#define PRIu64      "llu"
#define PRIx64      "llx"
#define PRIuPTR     "lu"

#endif /* LV_LT_SHIM_H */
