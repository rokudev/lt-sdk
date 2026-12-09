################################################################################
# MockLinuxDriverTouch.mk - project makefile for LT Library MockLinuxDriverTouch
#
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
# If a copy of the MPL was not distributed with this file, you can obtain one at
# https://mozilla.org/MPL/2.0/.
#
# Copyright 2026, Roku, Inc.  All rights reserved.
################################################################################

LT_PROJECT_SOURCE_DIR        := $(LT_PROJECT_SOURCE_DIR_BASE)/linux/driver/touch

LT_PROJECT_SOURCE_FILES      := MockLinuxDriverTouchImpl.c

include $(LT_PROJECT_RULES_MAKEFILE)

###############################################################################
#   LOG
###############################################################################
#   08-Dec-26   dwoodward   created
