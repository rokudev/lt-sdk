################################################################################
# LTMediaGraphics.mk - project makefile for LT Library LTMediaGraphics
#
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
# If a copy of the MPL was not distributed with this file, you can obtain one at
# https://mozilla.org/MPL/2.0/.
#
# Copyright 2026, Roku, Inc.  All rights reserved.
################################################################################

# source dir and files
LT_PROJECT_SOURCE_DIR		:=	$(LT_PROJECT_SOURCE_DIR_BASE)/lt/media/graphics
LT_PROJECT_SOURCE_FILES		:= 	LTMediaGraphics.c

# LVGL headers (and the lv_conf.h that selects the LT shim)
LT_PUBLIC_INCLUDE_FLAGS		+=	-I$(LT_OS_ROOT)/thirdparty/lvgl/roku-lt-port	\
								-I$(LT_OS_ROOT)/thirdparty/lvgl/include/lvgl	\
								-I$(LT_OS_ROOT)/thirdparty/lvgl/include			\
								-I$(LT_OS_ROOT)/thirdparty/lvgl/src
LT_CFLAGS_GENERIC			+=	-DLV_CONF_INCLUDE_SIMPLE

# Where libraries are dynamically loaded, LVGL must be inside this library; elsewhere the
# static LTThirdPartyLvgl is linked into the firmware image.
LT_LVGL_ARCHIVE                := $(LT_TARGET_LIB_DIR)/libLTThirdPartyLvgl.a

ifeq (no, $(LT_PLATFORM_HAS_RUNTIME_DYNAMIC_LOADER))
  LT_PROJECT_PREBUILT_OBJ_LIBS := $(LT_LVGL_ARCHIVE)
else
  LT_LDFLAGS_SHAREDLIB         += $(LT_LVGL_ARCHIVE)
endif

$(LT_LVGL_ARCHIVE):
	$(MAKE) LTThirdPartyLvgl

LT_PROJECT_PREBUILD_TARGETS    := $(LT_LVGL_ARCHIVE)

# make
include $(LT_PROJECT_RULES_MAKEFILE)

###############################################################################
#   LOG
###############################################################################
#   23-Nov-26   dwoodward   created
