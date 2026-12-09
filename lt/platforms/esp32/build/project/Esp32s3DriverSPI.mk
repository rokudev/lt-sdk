################################################################################
# Esp32s3DriverSPI.mk - project makefile for LT Library Esp32s3DriverSPI
#
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
# If a copy of the MPL was not distributed with this file, you can obtain one at
# https://mozilla.org/MPL/2.0/.
#
# Copyright 2026, Roku, Inc.  All rights reserved.
################################################################################

LT_PROJECT_SOURCE_DIR   := $(LT_PROJECT_SOURCE_DIR_BASE)/esp32/driver/spi
LT_PROJECT_SOURCE_FILES := Esp32s3DriverSPI.c

# the SPI and GDMA register structures come from the IDF headers vendored for the bootloader
LT_PUBLIC_INCLUDE_FLAGS += -I$(LT_PLATFORM_PUBLIC_INCLUDE_DIR)/esp32s3 \
                           -I$(LT_PROJECT_SOURCE_DIR_BASE)/esp32/ltbootloader/include/esp32s3

# The register fields are bitfields of volatile 32 bit structs.  Peripheral registers ignore sub-word
# writes, so every access must be a whole word.
LT_CFLAGS_GENERIC       += -fstrict-volatile-bitfields

include $(LT_PROJECT_RULES_MAKEFILE)

###############################################################################
#   LOG
###############################################################################
#   02-Dec-26   dwoodward   created
