################################################################################
# LTThirdPartyLvgl.mk
#
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
# If a copy of the MPL was not distributed with this file, you can obtain one at
# https://mozilla.org/MPL/2.0/.
#
# Copyright 2026, Roku, Inc.  All rights reserved.
################################################################################

# targets
LT_PROJECT_BUILD_SHARED_LIB	:= no
LT_PROJECT_BUILD_STATIC_LIB	:= yes
LT_PROJECT_BUILD_EXECUTABLE	:= no

# set location of where lvgl lives in our repo
LT_PROJECT_SOURCE_DIR   := $(LT_OS_ROOT)/thirdparty/lvgl

# lvgl source directories built into LT (no drivers, osal ports, libs, or external-dependency widgets)
LT_LVGL_DIRS := src/core                  \
                src/display               \
                src/draw                  \
                src/draw/sw               \
                src/draw/sw/blend         \
                src/draw/convert          \
                src/font                  \
                src/font/fmt_txt          \
                src/font/binfont_loader   \
                src/image                 \
                src/indev                 \
                src/layouts               \
                src/layouts/flex          \
                src/layouts/grid          \
                src/logging               \
                src/misc                  \
                src/misc/cache            \
                src/misc/cache/class      \
                src/misc/cache/instance   \
                src/others/translation    \
                src/themes                \
                src/themes/default        \
                src/themes/simple         \
                src/themes/mono           \
                src/tick                  \
                src/widgets/animimage     \
                src/widgets/arc           \
                src/widgets/bar           \
                src/widgets/button        \
                src/widgets/calendar      \
                src/widgets/buttonmatrix  \
                src/widgets/canvas        \
                src/widgets/chart         \
                src/widgets/checkbox      \
                src/widgets/dropdown      \
                src/widgets/image         \
                src/widgets/imagebutton   \
                src/widgets/keyboard      \
                src/widgets/label         \
                src/widgets/led           \
                src/widgets/line          \
                src/widgets/msgbox        \
                src/widgets/roller        \
                src/widgets/scale         \
                src/widgets/slider        \
                src/widgets/span          \
                src/widgets/spinbox       \
                src/widgets/spinner       \
                src/widgets/switch        \
                src/widgets/table         \
                src/widgets/tabview       \
                src/widgets/textarea      \
                src/widgets/tileview

# the Roku UI fonts generated with lv_font_conv (every .c in the directory is built)
LT_LVGL_DIRS += roku-lt-port/fonts/generated

# set LT_PROJECT_SOURCE_SUBDIRS for obj file subdir generation
LT_PROJECT_SOURCE_SUBDIRS := roku-lt-port src/stdlib src/fs src/osal $(LT_LVGL_DIRS)

# our port files (lv_conf.h and the LT standard-header shim) come ahead of the lvgl include folders
LT_PUBLIC_INCLUDE_FLAGS += -I$(LT_PROJECT_SOURCE_DIR)/roku-lt-port  \
                           -I$(LT_PROJECT_SOURCE_DIR)/include/lvgl  \
                           -I$(LT_PROJECT_SOURCE_DIR)/include       \
                           -I$(LT_PROJECT_SOURCE_DIR)/src

LT_PROJECT_SOURCE_FILES += roku-lt-port/lv_lt_stdlib.c  \
                           src/lv_init.c                \
                           src/stdlib/lv_mem.c          \
                           src/fs/lv_fs.c               \
                           src/osal/lv_os.c             \
                           src/osal/lv_os_none.c        \
                           $(foreach d,$(LT_LVGL_DIRS),$(patsubst $(LT_PROJECT_SOURCE_DIR)/%,%,$(wildcard $(LT_PROJECT_SOURCE_DIR)/$(d)/*.c)))

LT_CFLAGS_GENERIC += -DLV_CONF_INCLUDE_SIMPLE
# keep gcc from turning lvgl copy loops into calls to libc memmove/memcpy/memset
LT_CFLAGS_GENERIC += -fno-tree-loop-distribute-patterns

# get Rules.mk and build-o-rama
include $(LT_PROJECT_RULES_MAKEFILE)
