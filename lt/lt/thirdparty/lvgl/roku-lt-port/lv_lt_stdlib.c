/*******************************************************************************
 * lv_lt_stdlib.c - LVGL memory, string and printf services on top of LT's stdlib
 *
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, you can obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * Copyright 2026, Roku, Inc.  All rights reserved.
 *
 * Implements the LV_STDLIB_CUSTOM hooks declared in lvgl's stdlib/lv_mem.h,
 * lv_string.h and lv_sprintf.h.
 ******************************************************************************/
#include <lt/core/LTCore.h>
#include <lt/core/LTStdlib.h>
#include "lvgl.h"

/* ---- memory ---- */
void lv_mem_init(void)                                  { }
void lv_mem_deinit(void)                                { }
lv_mem_pool_t lv_mem_add_pool(void *mem, size_t bytes)  { LT_UNUSED(mem); LT_UNUSED(bytes); return NULL; }
void lv_mem_remove_pool(lv_mem_pool_t pool)             { LT_UNUSED(pool); }
void *lv_malloc_core(size_t size)                       { return lt_malloc(size); }
void *lv_realloc_core(void *p, size_t size)             { return lt_realloc(p, size); }
void lv_free_core(void *p)                              { lt_free(p); }
void lv_mem_monitor_core(lv_mem_monitor_t *mon)         { lt_memset(mon, 0, sizeof(*mon)); }
lv_result_t lv_mem_test_core(void)                      { return LV_RESULT_OK; }

/* ---- memory operations ---- */
void *lv_memcpy(void *dst, const void *src, size_t len)     { return lt_memcpy(dst, src, len); }
void lv_memset(void *dst, uint8_t v, size_t len)            { lt_memset(dst, v, len); }
void *lv_memmove(void *dst, const void *src, size_t len)    { return lt_memmove(dst, src, len); }
int lv_memcmp(const void *p1, const void *p2, size_t len)   { return lt_memcmp(p1, p2, len); }

/* ---- strings ---- */
size_t lv_strlen(const char *str)                           { return lt_strlen(str); }
int lv_strcmp(const char *s1, const char *s2)               { return lt_strcmp(s1, s2); }
int lv_strncmp(const char *s1, const char *s2, size_t len)  { return lt_strncmp(s1, s2, len); }
char *lv_strchr(const char *str, int c)                     { return lt_strchr(str, c); }

size_t lv_strnlen(const char *str, size_t max_len) {
    size_t n = 0;
    while (n < max_len && str[n]) n++;
    return n;
}

size_t lv_strlcpy(char *dst, const char *src, size_t dst_size) {
    size_t srcLen = lt_strlen(src);
    if (dst_size) {
        size_t n = (srcLen >= dst_size) ? dst_size - 1 : srcLen;
        lt_memcpy(dst, src, n);
        dst[n] = '\0';
    }
    return srcLen;
}

char *lv_strncpy(char *dst, const char *src, size_t dest_size) {
    size_t n = lv_strnlen(src, dest_size);
    lt_memcpy(dst, src, n);
    if (n < dest_size) lt_memset(dst + n, 0, dest_size - n);
    return dst;
}

char *lv_strcpy(char *dst, const char *src) {
    lt_memcpy(dst, src, lt_strlen(src) + 1);
    return dst;
}

char *lv_strndup(const char *src, size_t max_len) {
    size_t n = lv_strnlen(src, max_len);
    char *p = (char *)lv_malloc(n + 1);
    if (p) {
        lt_memcpy(p, src, n);
        p[n] = '\0';
    }
    return p;
}

char *lv_strdup(const char *src) {
    return lv_strndup(src, lt_strlen(src));
}

char *lv_strcat(char *dst, const char *src) {
    lt_memcpy(dst + lt_strlen(dst), src, lt_strlen(src) + 1);
    return dst;
}

char *lv_strncat(char *dst, const char *src, size_t src_len) {
    size_t n = lv_strnlen(src, src_len);
    char *end = dst + lt_strlen(dst);
    lt_memcpy(end, src, n);
    end[n] = '\0';
    return dst;
}

/* ---- printf ---- */
int lv_vsnprintf(char *buffer, size_t count, const char *format, va_list va) {
    return lt_vsnprintf(buffer, count, format, va);
}

int lv_snprintf(char *buffer, size_t count, const char *format, ...) {
    va_list va;
    va_start(va, format);
    int n = lt_vsnprintf(buffer, count, format, va);
    va_end(va);
    return n;
}
